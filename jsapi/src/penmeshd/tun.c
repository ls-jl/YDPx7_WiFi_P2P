#include "daemon.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static int run_ip(const char *a, const char *b, const char *c,
                  const char *d, const char *e, const char *f)
{
    pid_t pid = fork(); int status;
    if (pid < 0) return -1;
    if (pid == 0) {
        const char *argv[9] = {"ip", a, b, c, d, e, f, NULL};
        execv("/sbin/ip", (char *const *)argv);
        _exit(127);
    }
    return waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

int pm_tun_open(struct pm_daemon *d)
{
    struct ifreq ifr;
    char cidr[32];
    int fd = open("/dev/net/tun", O_RDWR);
    if (fd < 0) return -1;
    memset(&ifr, 0, sizeof(ifr));
    ifr.ifr_flags = IFF_TUN | IFF_NO_PI;
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", d->tun_name);
    if (ioctl(fd, TUNSETIFF, &ifr) < 0) { close(fd); return -1; }
    snprintf(d->tun_name, sizeof(d->tun_name), "%s", ifr.ifr_name);
    snprintf(cidr, sizeof(cidr), "10.42.%u.%u/16", d->node_id >> 8, d->node_id & 255);
    run_ip("addr", "flush", "dev", d->tun_name, NULL, NULL);
    if (run_ip("addr", "add", cidr, "dev", d->tun_name, NULL) != 0) {
        close(fd); return -1;
    }
    /* The compact helper above cannot append both MTU and UP; use ioctl for both. */
    {
        int s = socket(AF_INET, SOCK_DGRAM, 0);
        if (s < 0) { close(fd); return -1; }
        memset(&ifr, 0, sizeof(ifr)); snprintf(ifr.ifr_name, IFNAMSIZ, "%s", d->tun_name);
        ifr.ifr_mtu = 1200;
        if (ioctl(s, SIOCSIFMTU, &ifr) < 0 || ioctl(s, SIOCGIFFLAGS, &ifr) < 0) {
            close(s); close(fd); return -1;
        }
        ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
        if (ioctl(s, SIOCSIFFLAGS, &ifr) < 0) { close(s); close(fd); return -1; }
        close(s);
    }
    d->tun_fd = fd;
    return 0;
}

static void *tun_reader(void *opaque)
{
    struct pm_daemon *d = opaque;
    uint8_t packet[PM_MAX_FRAME_PAYLOAD];
    while (d->running) {
        ssize_t n = read(d->tun_fd, packet, sizeof(packet));
        if (n > 0) {
            if (send(d->tun_events[1], packet, (size_t)n, MSG_NOSIGNAL) < 0 && errno != EINTR)
                break;
        } else if (n < 0 && errno == EINTR) continue;
        else break;
    }
    return NULL;
}

int pm_tun_start_reader(struct pm_daemon *d)
{
    if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, d->tun_events) != 0) return -1;
    return pthread_create(&d->tun_thread, NULL, tun_reader, d);
}

int pm_tun_readdress(struct pm_daemon *d)
{
    char cidr[32];
    snprintf(cidr, sizeof(cidr), "10.42.%u.%u/16", d->node_id >> 8, d->node_id & 255);
    run_ip("addr", "flush", "dev", d->tun_name, NULL, NULL);
    return run_ip("addr", "add", cidr, "dev", d->tun_name, NULL);
}

int pm_ipv4_decrement_ttl(uint8_t *packet, size_t length)
{
    unsigned ihl, i; uint32_t sum = 0;
    if (length < 20 || (packet[0] >> 4) != 4) return -1;
    ihl = (packet[0] & 15u) * 4u;
    if (ihl < 20 || ihl > length || packet[8] <= 1) return -1;
    packet[8]--; packet[10] = packet[11] = 0;
    for (i = 0; i < ihl; i += 2) sum += ((uint32_t)packet[i] << 8) | packet[i + 1];
    while (sum >> 16) sum = (sum & 0xffffu) + (sum >> 16);
    sum = ~sum; packet[10] = (uint8_t)(sum >> 8); packet[11] = (uint8_t)sum;
    return 0;
}

int pm_tun_write_ipv4(struct pm_daemon *d, uint8_t *packet, size_t length,
                      int forwarded)
{
    if (length < 20 || (packet[0] >> 4) != 4) return -1;
    if (forwarded && pm_ipv4_decrement_ttl(packet, length) != 0) return -1;
    return write(d->tun_fd, packet, length) == (ssize_t)length ? 0 : -1;
}
