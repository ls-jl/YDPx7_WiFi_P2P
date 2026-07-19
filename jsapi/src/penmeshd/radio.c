#include "daemon.h"

#include <arpa/inet.h>
#include <errno.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

int pm_radio_open(struct pm_daemon *d)
{
    struct sockaddr_ll addr;
    struct ifreq ifr;
    int fd = socket(AF_PACKET, SOCK_RAW | SOCK_NONBLOCK, htons(ETH_P_ALL));
    if (fd < 0) return -1;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", d->ifname);
    if (ioctl(fd, SIOCGIFINDEX, &ifr) < 0) { close(fd); return -1; }
    memset(&addr, 0, sizeof(addr));
    addr.sll_family = AF_PACKET; addr.sll_protocol = htons(ETH_P_ALL);
    addr.sll_ifindex = ifr.ifr_ifindex;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) { close(fd); return -1; }
    if (ioctl(fd, SIOCGIFHWADDR, &ifr) < 0) { close(fd); return -1; }
    memcpy(d->mac, ifr.ifr_hwaddr.sa_data, 6);
    d->radio_fd = fd;
    return 0;
}

ssize_t pm_radio_receive(struct pm_daemon *d, uint8_t *buffer, size_t capacity)
{
    return recv(d->radio_fd, buffer, capacity, 0);
}

int pm_radio_resend(struct pm_daemon *d, const void *frame, size_t length)
{
    ssize_t n = send(d->radio_fd, frame, length, 0);
    if (n == (ssize_t)length) { d->tx_frames++; return 0; }
    return -1;
}

int pm_radio_send(struct pm_daemon *d, const uint8_t receiver[6],
                  const struct pm_header *header, const void *payload,
                  int reliable)
{
    uint8_t frame[1400];
    size_t n = pm_encode_action_frame(frame, sizeof(frame), receiver, d->mac,
                                      (uint16_t)(d->wifi_seq++ << 4), header, payload);
    int copies = reliable ? 1 : 2, i;
    if (!d->tx_enabled) return -1;
    if (!n) return -1;
    for (i = 0; i < copies; ++i)
        if (pm_radio_resend(d, frame, n) != 0) return -1;
    if (reliable) {
        for (i = 0; i < PM_MAX_PENDING; ++i) {
            struct pm_pending *p = &d->pending[i];
            if (p->active) continue;
            p->origin = header->origin; p->boot_id = header->boot_id;
            p->seq = header->packet_seq; memcpy(p->peer_mac, receiver, 6);
            memcpy(p->frame, frame, n); p->frame_len = n;
            p->retry_at_ms = pm_now_ms() + 50; p->attempts = 0; p->active = 1;
            return 0;
        }
        d->dropped++;
        return -1;
    }
    return 0;
}
