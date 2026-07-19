#include "daemon.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static void send_json(int fd, const char *json)
{
    send(fd, json, strlen(json), MSG_NOSIGNAL);
}

int pm_ipc_open(struct pm_daemon *d)
{
    struct sockaddr_un addr;
    char socket_path[sizeof(addr.sun_path)];
    mkdir(d->state_dir, 0755);
    snprintf(socket_path, sizeof(socket_path), "%s/penmesh.sock", d->state_dir);
    if (strlen(socket_path) >= sizeof(addr.sun_path)) return -1;
    d->ipc_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK, 0);
    if (d->ipc_fd < 0) return -1;
    memset(&addr, 0, sizeof(addr)); addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", socket_path);
    unlink(socket_path);
    if (bind(d->ipc_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
        listen(d->ipc_fd, PM_MAX_IPC_CLIENTS) < 0) return -1;
    chmod(socket_path, 0600);
    return 0;
}

void pm_ipc_accept(struct pm_daemon *d)
{
    int fd = accept4(d->ipc_fd, NULL, NULL, SOCK_NONBLOCK), i;
    struct epoll_event ev;
    if (fd < 0) return;
    for (i = 0; i < PM_MAX_IPC_CLIENTS; ++i) if (d->clients[i] < 0) {
        d->clients[i] = fd; ev.events = EPOLLIN | EPOLLRDHUP; ev.data.fd = fd;
        epoll_ctl(d->epoll_fd, EPOLL_CTL_ADD, fd, &ev); return;
    }
    close(fd);
}

void pm_ipc_close_client(struct pm_daemon *d, int fd)
{
    int i;
    epoll_ctl(d->epoll_fd, EPOLL_CTL_DEL, fd, NULL); close(fd);
    for (i = 0; i < PM_MAX_IPC_CLIENTS; ++i) if (d->clients[i] == fd) d->clients[i] = -1;
}

void pm_ipc_publish(struct pm_daemon *d, const char *event, const char *json)
{
    char out[8192]; int i;
    snprintf(out, sizeof(out), "{\"event\":\"%s\",\"data\":%s}", event, json);
    for (i = 0; i < PM_MAX_IPC_CLIENTS; ++i)
        if (d->clients[i] >= 0) send_json(d->clients[i], out);
}

static uint32_t request_id(const char *s)
{
    const char *p = strstr(s, "\"id\"");
    return p && (p = strchr(p, ':')) ? (uint32_t)strtoul(p + 1, NULL, 10) : 0;
}

static uint32_t json_uint(const char *s, const char *key)
{
    const char *p = strstr(s, key);
    return p && (p = strchr(p, ':')) ? (uint32_t)strtoul(p + 1, NULL, 10) : 0;
}

static size_t json_text(const char *s, const char *key, char *out, size_t capacity)
{
    const char *p = strstr(s, key); size_t n = 0;
    if (!p || !(p = strchr(p, ':')) || !(p = strchr(p, '\"'))) return 0;
    ++p;
    while (*p && *p != '\"' && n + 1 < capacity) {
        if (*p == '\\' && p[1]) ++p;
        out[n++] = *p++;
    }
    out[n] = 0; return n;
}

void pm_ipc_handle(struct pm_daemon *d, int fd)
{
    char request[4096], result[32768], response[33000];
    ssize_t n = recv(fd, request, sizeof(request) - 1, 0);
    uint32_t id;
    if (n <= 0) { pm_ipc_close_client(d, fd); return; }
    request[n] = 0; id = request_id(request);
    if (strstr(request, "\"getStatus\"")) pm_mesh_status_json(d, result, sizeof(result));
    else if (strstr(request, "\"getNeighbors\"")) pm_mesh_neighbors_json(d, result, sizeof(result));
    else if (strstr(request, "\"getRoutes\"")) pm_mesh_routes_json(d, result, sizeof(result));
    else if (strstr(request, "\"getTopology\"")) pm_mesh_topology_json(d, result, sizeof(result));
    else if (strstr(request, "\"sendMessage\"")) {
        char message[1200]; uint32_t destination = json_uint(request, "\"destination\"");
        size_t length = json_text(request, "\"text\"", message, sizeof(message));
        if (!length || destination == 0 || destination >= 0xffff ||
            pm_mesh_send_message(d, (uint16_t)destination, message, length) != 0) {
            snprintf(response, sizeof(response), "{\"id\":%u,\"ok\":false,\"error\":\"message could not be routed\"}", id);
            send_json(fd, response); return;
        }
        snprintf(result, sizeof(result), "true");
    }
    else if (strstr(request, "\"enableTx\"")) {
        d->tx_enabled = 1; d->next_hello_ms = d->next_lsa_ms = 0;
        snprintf(result, sizeof(result), "true");
    }
    else if (strstr(request, "\"stop\"")) { d->running = 0; snprintf(result, sizeof(result), "true"); }
    else {
        snprintf(response, sizeof(response), "{\"id\":%u,\"ok\":false,\"error\":\"unknown method\"}", id);
        send_json(fd, response); return;
    }
    snprintf(response, sizeof(response), "{\"id\":%u,\"ok\":true,\"result\":%s}", id, result);
    send_json(fd, response);
}
