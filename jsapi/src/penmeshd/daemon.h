#ifndef PENMESHD_DAEMON_H
#define PENMESHD_DAEMON_H

#include "penmesh.h"

#include <net/if.h>
#include <pthread.h>
#include <stdint.h>
#include <sys/types.h>

#define PM_MAX_NEIGHBORS 31
#define PM_MAX_LSAS 32
#define PM_MAX_PENDING 32
#define PM_DEDUP_SIZE 256
#define PM_MAX_IPC_CLIENTS 8

struct pm_neighbor {
    uint16_t id;
    uint8_t mac[6];
    uint16_t salt;
    uint16_t fwd_pdr_q8;
    uint16_t rev_pdr_q8;
    uint16_t etx_q8;
    uint32_t last_hello_seq;
    uint32_t received_hellos;
    uint32_t expected_hellos;
    uint64_t last_seen_ms;
    int8_t rssi;
    int active;
};

struct pm_lsa {
    uint16_t origin;
    uint32_t boot_id;
    uint32_t seq;
    uint64_t updated_ms;
    size_t edge_count;
    struct pm_route_edge edges[PM_MAX_NEIGHBORS];
    int active;
};

struct pm_pending {
    uint16_t origin;
    uint32_t boot_id;
    uint32_t seq;
    uint8_t peer_mac[6];
    uint8_t frame[1400];
    size_t frame_len;
    uint64_t retry_at_ms;
    unsigned attempts;
    int active;
};

struct pm_seen {
    uint16_t origin;
    uint32_t boot_id;
    uint32_t seq;
    uint64_t seen_ms;
};

struct pm_daemon {
    int radio_fd;
    int tun_fd;
    int ipc_fd;
    int epoll_fd;
    int timer_fd;
    int tun_events[2];
    pthread_t tun_thread;
    int clients[PM_MAX_IPC_CLIENTS];
    char ifname[IFNAMSIZ];
    char tun_name[IFNAMSIZ];
    char state_dir[256];
    uint8_t mac[6];
    uint16_t node_id;
    uint16_t salt;
    uint32_t boot_id;
    uint32_t packet_seq;
    uint32_t hello_seq;
    uint16_t wifi_seq;
    uint64_t next_hello_ms;
    uint64_t next_lsa_ms;
    int topology_dirty;
    int tx_enabled;
    int running;
    struct pm_neighbor neighbors[PM_MAX_NEIGHBORS];
    struct pm_lsa lsas[PM_MAX_LSAS];
    struct pm_route_entry routes[PM_MAX_NODES];
    size_t route_count;
    struct pm_pending pending[PM_MAX_PENDING];
    struct pm_seen seen[PM_DEDUP_SIZE];
    size_t seen_cursor;
    uint64_t tx_frames, rx_frames, tx_retries, rx_duplicates, dropped;
};

uint64_t pm_now_ms(void);
int pm_radio_open(struct pm_daemon *d);
ssize_t pm_radio_receive(struct pm_daemon *d, uint8_t *buffer, size_t capacity);
int pm_radio_send(struct pm_daemon *d, const uint8_t receiver[6],
                  const struct pm_header *header, const void *payload,
                  int reliable);
int pm_radio_resend(struct pm_daemon *d, const void *frame, size_t length);
int pm_tun_open(struct pm_daemon *d);
int pm_tun_write_ipv4(struct pm_daemon *d, uint8_t *packet, size_t length,
                      int forwarded);
int pm_ipv4_decrement_ttl(uint8_t *packet, size_t length);
int pm_tun_readdress(struct pm_daemon *d);
int pm_tun_start_reader(struct pm_daemon *d);
int pm_ipc_open(struct pm_daemon *d);
void pm_ipc_accept(struct pm_daemon *d);
void pm_ipc_handle(struct pm_daemon *d, int fd);
void pm_ipc_publish(struct pm_daemon *d, const char *event, const char *json);
void pm_ipc_close_client(struct pm_daemon *d, int fd);
void pm_mesh_init(struct pm_daemon *d);
void pm_mesh_tick(struct pm_daemon *d);
void pm_mesh_receive(struct pm_daemon *d, const uint8_t *frame, size_t length);
void pm_mesh_tun_packet(struct pm_daemon *d, const uint8_t *packet, size_t length);
void pm_mesh_recompute(struct pm_daemon *d);
int pm_mesh_status_json(struct pm_daemon *d, char *out, size_t capacity);
int pm_mesh_neighbors_json(struct pm_daemon *d, char *out, size_t capacity);
int pm_mesh_routes_json(struct pm_daemon *d, char *out, size_t capacity);
int pm_mesh_topology_json(struct pm_daemon *d, char *out, size_t capacity);
int pm_mesh_send_message(struct pm_daemon *d, uint16_t destination,
                         const char *message, size_t length);

#endif
