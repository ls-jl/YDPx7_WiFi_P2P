#include "daemon.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <unistd.h>

static struct pm_daemon *g_daemon;
static void stop_handler(int sig) { (void)sig; if (g_daemon) g_daemon->running = 0; }

static void usage(const char *name)
{
    fprintf(stderr, "usage: %s [--interface mon0] [--tun penmesh0] [--state-dir /tmp/penmesh] [--tx-disabled] [--probe-radio|--probe-tun]\n", name);
}

static int add_epoll(int epfd, int fd)
{
    struct epoll_event ev; memset(&ev, 0, sizeof(ev)); ev.events = EPOLLIN; ev.data.fd = fd;
    return epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev);
}

static void load_salt(struct pm_daemon *d)
{
    char path[320]; FILE *f; unsigned value;
    snprintf(path, sizeof(path), "%s/identity", d->state_dir);
    f = fopen(path, "r"); if (!f) return;
    if (fscanf(f, "%u", &value) == 1 && value <= 65535) d->salt = (uint16_t)value;
    fclose(f);
}

int main(int argc, char **argv)
{
    struct pm_daemon d; struct itimerspec timer; struct epoll_event events[16];
    int i, n; uint8_t buffer[4096];
    int probe_radio=0, probe_tun=0;
    /* The Falcon host ignores SIGCHLD; restore normal child waiting for ip helpers. */
    signal(SIGCHLD, SIG_DFL);
    memset(&d, 0, sizeof(d)); d.radio_fd=d.tun_fd=d.ipc_fd=d.epoll_fd=d.timer_fd=-1;
    d.tun_events[0]=d.tun_events[1]=-1;
    for (i=0;i<PM_MAX_IPC_CLIENTS;i++) d.clients[i]=-1;
    snprintf(d.ifname,sizeof(d.ifname),"mon0"); snprintf(d.tun_name,sizeof(d.tun_name),"penmesh0");
    snprintf(d.state_dir,sizeof(d.state_dir),"/tmp/penmesh");
    d.tx_enabled=1;
    for(i=1;i<argc;i++) {
        if(!strcmp(argv[i],"--interface")&&i+1<argc) snprintf(d.ifname,sizeof(d.ifname),"%s",argv[++i]);
        else if(!strcmp(argv[i],"--tun")&&i+1<argc) snprintf(d.tun_name,sizeof(d.tun_name),"%s",argv[++i]);
        else if(!strcmp(argv[i],"--state-dir")&&i+1<argc) snprintf(d.state_dir,sizeof(d.state_dir),"%s",argv[++i]);
        else if(!strcmp(argv[i],"--tx-disabled")) d.tx_enabled=0;
        else if(!strcmp(argv[i],"--probe-radio")) probe_radio=1;
        else if(!strcmp(argv[i],"--probe-tun")) probe_tun=1;
        else { usage(argv[0]); return 2; }
    }
    mkdir(d.state_dir,0755); load_salt(&d);
    if(probe_tun){d.node_id=0x1234;if(pm_tun_open(&d)!=0){perror("probe tun");return 1;}printf("tun probe ok: %s\n",d.tun_name);fflush(stdout);sleep(30);return 0;}
    if(pm_radio_open(&d)!=0){perror("open monitor interface");return 1;}
    if(probe_radio){printf("radio probe ok: %s\n",d.ifname);return 0;}
    getrandom(&d.boot_id,sizeof(d.boot_id),0); if(!d.boot_id)d.boot_id=(uint32_t)pm_now_ms();
    pm_mesh_init(&d);
    if(pm_tun_open(&d)!=0){perror("open tun");return 1;}
    d.epoll_fd=epoll_create1(EPOLL_CLOEXEC); d.timer_fd=timerfd_create(CLOCK_MONOTONIC,TFD_NONBLOCK|TFD_CLOEXEC);
    d.running=1;
    if(d.epoll_fd<0||d.timer_fd<0||pm_ipc_open(&d)!=0||pm_tun_start_reader(&d)!=0){perror("initialize event loop");return 1;}
    memset(&timer,0,sizeof(timer));timer.it_value.tv_nsec=50000000;timer.it_interval.tv_nsec=50000000;
    timerfd_settime(d.timer_fd,0,&timer,NULL);
    add_epoll(d.epoll_fd,d.radio_fd);add_epoll(d.epoll_fd,d.tun_events[0]);add_epoll(d.epoll_fd,d.timer_fd);add_epoll(d.epoll_fd,d.ipc_fd);
    g_daemon=&d;signal(SIGINT,stop_handler);signal(SIGTERM,stop_handler);
    while(d.running){
        n=epoll_wait(d.epoll_fd,events,16,1000);
        if(n<0&&errno==EINTR) continue;
        if(n<0) break;
        for(i=0;i<n;i++){
            int fd=events[i].data.fd;
            if(fd==d.radio_fd){ssize_t r;while((r=pm_radio_receive(&d,buffer,sizeof(buffer)))>0)pm_mesh_receive(&d,buffer,(size_t)r);}
            else if(fd==d.tun_events[0]){ssize_t r;while((r=recv(fd,buffer,sizeof(buffer),MSG_DONTWAIT))>0)pm_mesh_tun_packet(&d,buffer,(size_t)r);}
            else if(fd==d.timer_fd){uint64_t ticks;read(fd,&ticks,sizeof(ticks));pm_mesh_tick(&d);}
            else if(fd==d.ipc_fd)pm_ipc_accept(&d);
            else pm_ipc_handle(&d,fd);
        }
    }
    return 0;
}
