#ifndef PENMESH_H
#define PENMESH_H

#include <stddef.h>
#include <stdint.h>

#define PM_VERSION 1
#define PM_WIRE_HEADER_LEN 32
#define PM_MAX_FRAME_PAYLOAD 1200
#define PM_MAX_NODES 32
#define PM_NODE_NONE 0x0000u
#define PM_NODE_BROADCAST 0xffffu
#define PM_DEFAULT_TTL 8

enum pm_frame_type {
    PM_FRAME_HELLO = 1,
    PM_FRAME_LSA = 2,
    PM_FRAME_DATA = 3,
    PM_FRAME_ACK = 4
};

enum pm_data_kind {
    PM_DATA_IPV4 = 1,
    PM_DATA_MESSAGE = 2
};

struct pm_header {
    uint8_t type;
    uint8_t flags;
    uint16_t origin;
    uint16_t destination;
    uint32_t boot_id;
    uint32_t packet_seq;
    uint8_t ttl;
    uint8_t hop;
    uint16_t payload_len;
};

struct pm_decoded_frame {
    uint8_t receiver[6];
    uint8_t transmitter[6];
    int8_t rssi;
    struct pm_header header;
    const uint8_t *payload;
};

struct pm_route_edge {
    uint16_t from;
    uint16_t to;
    uint16_t cost_q8;
};

struct pm_route_entry {
    uint16_t destination;
    uint16_t next_hop;
    uint32_t cost_q8;
};

size_t pm_encode_wire_header(uint8_t *out, size_t capacity,
                             const struct pm_header *header);
int pm_decode_wire_header(const uint8_t *data, size_t length,
                          struct pm_header *header, size_t *header_length);
size_t pm_encode_action_frame(uint8_t *out, size_t capacity,
                              const uint8_t receiver[6],
                              const uint8_t transmitter[6],
                              uint16_t sequence_control,
                              const struct pm_header *header,
                              const void *payload);
int pm_decode_action_frame(const uint8_t *frame, size_t length,
                           struct pm_decoded_frame *decoded);

uint16_t pm_node_id(const uint8_t mac[6], uint16_t salt);
uint16_t pm_resolve_collision(const uint8_t self_mac[6], uint16_t *salt,
                              uint16_t occupied_id);

size_t pm_dijkstra(uint16_t self,
                   const uint16_t *nodes, size_t node_count,
                   const struct pm_route_edge *edges, size_t edge_count,
                   struct pm_route_entry *routes, size_t route_capacity);

#endif
