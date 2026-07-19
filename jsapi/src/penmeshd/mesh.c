#include "daemon.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const uint8_t kBroadcast[6] = {0xff,0xff,0xff,0xff,0xff,0xff};

static void put16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
static void put32(uint8_t *p, uint32_t v) { p[0]=v>>24; p[1]=v>>16; p[2]=v>>8; p[3]=v; }
static uint16_t get16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t get32(const uint8_t *p) { return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3]; }

uint64_t pm_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int is_seen(struct pm_daemon *d, const struct pm_header *h, int insert)
{
    size_t i;
    for (i = 0; i < PM_DEDUP_SIZE; ++i)
        if (d->seen[i].origin == h->origin && d->seen[i].boot_id == h->boot_id &&
            d->seen[i].seq == h->packet_seq) return 1;
    if (insert) {
        struct pm_seen *s = &d->seen[d->seen_cursor++ % PM_DEDUP_SIZE];
        s->origin = h->origin; s->boot_id = h->boot_id; s->seq = h->packet_seq;
        s->seen_ms = pm_now_ms();
    }
    return 0;
}

static struct pm_neighbor *neighbor_by_id(struct pm_daemon *d, uint16_t id)
{
    int i;
    for (i = 0; i < PM_MAX_NEIGHBORS; ++i)
        if (d->neighbors[i].active && d->neighbors[i].id == id) return &d->neighbors[i];
    return NULL;
}

static struct pm_neighbor *upsert_neighbor(struct pm_daemon *d, uint16_t id,
                                           const uint8_t mac[6])
{
    int i; struct pm_neighbor *free_slot = NULL;
    for (i = 0; i < PM_MAX_NEIGHBORS; ++i) {
        if (d->neighbors[i].active && d->neighbors[i].id == id) return &d->neighbors[i];
        if (!d->neighbors[i].active && !free_slot) free_slot = &d->neighbors[i];
    }
    if (!free_slot) return NULL;
    memset(free_slot, 0, sizeof(*free_slot)); free_slot->active = 1;
    free_slot->id = id; memcpy(free_slot->mac, mac, 6);
    free_slot->fwd_pdr_q8 = free_slot->rev_pdr_q8 = 256;
    free_slot->etx_q8 = 256; d->topology_dirty = 1;
    return free_slot;
}

static struct pm_route_entry *route_to(struct pm_daemon *d, uint16_t destination)
{
    size_t i;
    for (i = 0; i < d->route_count; ++i)
        if (d->routes[i].destination == destination) return &d->routes[i];
    return NULL;
}

static void save_identity(struct pm_daemon *d)
{
    char path[320], tmp[328]; FILE *f;
    snprintf(path, sizeof(path), "%s/identity", d->state_dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "%u\n", d->salt); fclose(f); rename(tmp, path);
}

static void send_hello(struct pm_daemon *d)
{
    uint8_t payload[15 + PM_MAX_NEIGHBORS * 4];
    struct pm_header h; size_t pos = 15; int i, count = 0;
    memcpy(payload, d->mac, 6); put16(payload + 6, d->salt);
    put16(payload + 8, d->node_id); put32(payload + 10, ++d->hello_seq);
    payload[14] = 0;
    for (i = 0; i < PM_MAX_NEIGHBORS; ++i) if (d->neighbors[i].active) {
        put16(payload + pos, d->neighbors[i].id);
        put16(payload + pos + 2, d->neighbors[i].fwd_pdr_q8);
        pos += 4; count++;
    }
    payload[14] = (uint8_t)count;
    memset(&h, 0, sizeof(h)); h.type = PM_FRAME_HELLO; h.origin = d->node_id;
    h.destination = PM_NODE_BROADCAST; h.boot_id = d->boot_id;
    h.packet_seq = ++d->packet_seq; h.ttl = 1; h.payload_len = (uint16_t)pos;
    pm_radio_send(d, kBroadcast, &h, payload, 0);
}

static void send_lsa(struct pm_daemon *d)
{
    uint8_t payload[1 + PM_MAX_NEIGHBORS * 4];
    struct pm_header h; size_t pos = 1; int i, count = 0;
    for (i = 0; i < PM_MAX_NEIGHBORS; ++i) if (d->neighbors[i].active && d->neighbors[i].rev_pdr_q8) {
        put16(payload + pos, d->neighbors[i].id);
        put16(payload + pos + 2, d->neighbors[i].etx_q8);
        pos += 4; count++;
    }
    payload[0] = (uint8_t)count;
    memset(&h, 0, sizeof(h)); h.type = PM_FRAME_LSA; h.origin = d->node_id;
    h.destination = PM_NODE_BROADCAST; h.boot_id = d->boot_id;
    h.packet_seq = ++d->packet_seq; h.ttl = PM_DEFAULT_TTL; h.payload_len = (uint16_t)pos;
    is_seen(d, &h, 1); pm_radio_send(d, kBroadcast, &h, payload, 0);
}

static void send_ack(struct pm_daemon *d, const struct pm_decoded_frame *f)
{
    struct pm_header h = f->header;
    h.type = PM_FRAME_ACK; h.destination = f->header.origin;
    h.ttl = 1; h.hop = 0; h.payload_len = 0;
    pm_radio_send(d, f->transmitter, &h, NULL, 0);
}

static int send_routed(struct pm_daemon *d, const struct pm_header *header,
                       const void *payload)
{
    struct pm_route_entry *r = route_to(d, header->destination);
    struct pm_neighbor *n = r ? neighbor_by_id(d, r->next_hop) : NULL;
    if (!n) { d->dropped++; return -1; }
    return pm_radio_send(d, n->mac, header, payload, 1);
}

static void handle_hello(struct pm_daemon *d, const struct pm_decoded_frame *f)
{
    const uint8_t *p = f->payload; struct pm_neighbor *n;
    uint16_t advertised, salt, reverse = 0; uint32_t hello_seq, delta; size_t i; int fresh;
    if (f->header.payload_len < 15) return;
    salt = get16(p + 6); advertised = get16(p + 8); hello_seq = get32(p + 10);
    if (advertised != f->header.origin || pm_node_id(p, salt) != advertised) return;
    if (advertised == d->node_id && memcmp(p, d->mac, 6) != 0) {
        if (memcmp(d->mac, p, 6) > 0) {
            d->node_id = pm_resolve_collision(d->mac, &d->salt, advertised);
            d->boot_id ^= (uint32_t)pm_now_ms(); save_identity(d); pm_tun_readdress(d);
            d->topology_dirty = 1;
            pm_ipc_publish(d, "status", "{\"reason\":\"nodeIdCollision\"}");
        }
        return;
    }
    n = upsert_neighbor(d, advertised, f->transmitter); if (!n) return;
    fresh = hello_seq != n->last_hello_seq;
    memcpy(n->mac, f->transmitter, 6); n->salt = salt; n->last_seen_ms = pm_now_ms();
    if (f->rssi > -127) n->rssi = n->rssi ? (int8_t)((3 * n->rssi + f->rssi) / 4) : f->rssi;
    if (n->last_hello_seq) {
        delta = hello_seq - n->last_hello_seq;
        if (delta > 0 && delta < 1024) { n->expected_hellos += delta; n->received_hellos++; }
        if (n->expected_hellos > 64) { n->expected_hellos /= 2; n->received_hellos /= 2; }
        n->fwd_pdr_q8 = n->expected_hellos ?
            (uint16_t)((n->received_hellos * 256u) / n->expected_hellos) : 256;
        if (n->fwd_pdr_q8 > 256) n->fwd_pdr_q8 = 256;
    } else { n->received_hellos = n->expected_hellos = 1; }
    n->last_hello_seq = hello_seq;
    for (i = 0; i < p[14] && 15 + (i + 1) * 4 <= f->header.payload_len; ++i)
        if (get16(p + 15 + i * 4) == d->node_id) reverse = get16(p + 17 + i * 4);
    n->rev_pdr_q8 = reverse;
    if (reverse && n->fwd_pdr_q8) {
        uint32_t product = (uint32_t)reverse * n->fwd_pdr_q8;
        uint32_t etx = 16777216u / product;
        if (etx > 65535) etx = 65535;
        if (n->etx_q8 != etx) d->topology_dirty = 1;
        n->etx_q8 = (uint16_t)etx;
    }
    if (fresh) {
        char stats[160];
        snprintf(stats, sizeof(stats), "{\"id\":%u,\"rssi\":%d,\"etx\":%.2f,\"pdr\":%.2f}",
                 n->id, n->rssi, n->etx_q8 / 256.0, n->fwd_pdr_q8 / 256.0);
        pm_ipc_publish(d, "linkStats", stats);
    }
}

static void handle_lsa(struct pm_daemon *d, const struct pm_decoded_frame *f)
{
    struct pm_lsa *lsa = NULL; size_t i, count;
    if (f->header.payload_len < 1 || is_seen(d, &f->header, 1)) { d->rx_duplicates++; return; }
    for (i = 0; i < PM_MAX_LSAS; ++i) {
        if (d->lsas[i].active && d->lsas[i].origin == f->header.origin) { lsa = &d->lsas[i]; break; }
        if (!d->lsas[i].active && !lsa) lsa = &d->lsas[i];
    }
    if (!lsa) return;
    if (lsa->active && lsa->boot_id == f->header.boot_id && lsa->seq >= f->header.packet_seq) return;
    memset(lsa, 0, sizeof(*lsa)); lsa->active = 1; lsa->origin = f->header.origin;
    lsa->boot_id = f->header.boot_id; lsa->seq = f->header.packet_seq; lsa->updated_ms = pm_now_ms();
    count = f->payload[0];
    for (i = 0; i < count && 1 + (i + 1) * 4 <= f->header.payload_len; ++i) {
        lsa->edges[i].from = lsa->origin; lsa->edges[i].to = get16(f->payload + 1 + i * 4);
        lsa->edges[i].cost_q8 = get16(f->payload + 3 + i * 4);
        lsa->edge_count++;
    }
    d->topology_dirty = 1;
    if (f->header.ttl > 1) {
        struct pm_header forwarded = f->header;
        forwarded.ttl--; forwarded.hop++;
        pm_radio_send(d, kBroadcast, &forwarded, f->payload, 0);
    }
}

static void clear_ack(struct pm_daemon *d, const struct pm_decoded_frame *f)
{
    int i;
    for (i = 0; i < PM_MAX_PENDING; ++i) {
        struct pm_pending *p = &d->pending[i];
        if (p->active && p->origin == f->header.origin && p->boot_id == f->header.boot_id &&
            p->seq == f->header.packet_seq && memcmp(p->peer_mac, f->transmitter, 6) == 0)
            p->active = 0;
    }
}

static void handle_data(struct pm_daemon *d, const struct pm_decoded_frame *f)
{
    struct pm_header h;
    if (f->header.payload_len < 1) return;
    if (is_seen(d, &f->header, 1)) { d->rx_duplicates++; send_ack(d, f); return; }
    if (f->header.destination == d->node_id) {
        if (f->payload[0] == PM_DATA_IPV4) {
            uint8_t packet[PM_MAX_FRAME_PAYLOAD]; size_t n = f->header.payload_len - 1;
            memcpy(packet, f->payload + 1, n); pm_tun_write_ipv4(d, packet, n, 0);
        } else if (f->payload[0] == PM_DATA_MESSAGE) {
            char json[1500]; size_t n = f->header.payload_len - 1, i, pos = 0;
            pos += snprintf(json + pos, sizeof(json) - pos, "{\"from\":%u,\"text\":\"", f->header.origin);
            for (i = 0; i < n && pos + 3 < sizeof(json); ++i) {
                unsigned char c = f->payload[i + 1];
                if (c == '\"' || c == '\\') json[pos++] = '\\';
                if (c >= 0x20) json[pos++] = (char)c;
            }
            snprintf(json + pos, sizeof(json) - pos, "\"}"); pm_ipc_publish(d, "message", json);
        }
        send_ack(d, f); return;
    }
    if (f->header.ttl <= 1) { d->dropped++; return; }
    h = f->header; h.ttl--; h.hop++;
    if (f->payload[0] == PM_DATA_IPV4) {
        uint8_t forwarded[PM_MAX_FRAME_PAYLOAD];
        memcpy(forwarded, f->payload, f->header.payload_len);
        if (pm_ipv4_decrement_ttl(forwarded + 1, f->header.payload_len - 1) != 0) { d->dropped++; return; }
        if (send_routed(d, &h, forwarded) == 0) send_ack(d, f);
    } else if (send_routed(d, &h, f->payload) == 0) send_ack(d, f);
}

void pm_mesh_receive(struct pm_daemon *d, const uint8_t *frame, size_t length)
{
    struct pm_decoded_frame f;
    if (pm_decode_action_frame(frame, length, &f) != 0) return;
    if (memcmp(f.transmitter, d->mac, 6) == 0) return;
    if (memcmp(f.receiver, kBroadcast, 6) != 0 && memcmp(f.receiver, d->mac, 6) != 0) return;
    d->rx_frames++;
    switch (f.header.type) {
    case PM_FRAME_HELLO: handle_hello(d, &f); break;
    case PM_FRAME_LSA: handle_lsa(d, &f); break;
    case PM_FRAME_DATA: handle_data(d, &f); break;
    case PM_FRAME_ACK: clear_ack(d, &f); break;
    default: break;
    }
}

void pm_mesh_recompute(struct pm_daemon *d)
{
    uint16_t nodes[PM_MAX_NODES]; struct pm_route_edge edges[PM_MAX_NODES * PM_MAX_NODES];
    size_t nn = 1, en = 0, i, j; nodes[0] = d->node_id;
    for (i = 0; i < PM_MAX_NEIGHBORS; ++i) if (d->neighbors[i].active && d->neighbors[i].rev_pdr_q8) {
        nodes[nn++] = d->neighbors[i].id;
        edges[en++] = (struct pm_route_edge){d->node_id, d->neighbors[i].id, d->neighbors[i].etx_q8};
    }
    for (i = 0; i < PM_MAX_LSAS; ++i) if (d->lsas[i].active) {
        int found = 0;
        for (j = 0; j < nn; ++j) if (nodes[j] == d->lsas[i].origin) found = 1;
        if (!found && nn < PM_MAX_NODES) nodes[nn++] = d->lsas[i].origin;
        for (j = 0; j < d->lsas[i].edge_count && en < PM_MAX_NODES * PM_MAX_NODES; ++j) {
            size_t k; found = 0; edges[en++] = d->lsas[i].edges[j];
            for (k = 0; k < nn; ++k) if (nodes[k] == d->lsas[i].edges[j].to) found = 1;
            if (!found && nn < PM_MAX_NODES) nodes[nn++] = d->lsas[i].edges[j].to;
        }
    }
    d->route_count = pm_dijkstra(d->node_id, nodes, nn, edges, en, d->routes, PM_MAX_NODES);
    d->topology_dirty = 0; pm_ipc_publish(d, "topology", "{\"changed\":true}");
}

void pm_mesh_tick(struct pm_daemon *d)
{
    uint64_t now = pm_now_ms(); int i;
    if (!d->tx_enabled) return;
    if (now >= d->next_hello_ms) { send_hello(d); d->next_hello_ms = now + 1000; }
    if (now >= d->next_lsa_ms || d->topology_dirty) {
        pm_mesh_recompute(d); send_lsa(d); d->next_lsa_ms = now + 5000;
    }
    for (i = 0; i < PM_MAX_NEIGHBORS; ++i)
        if (d->neighbors[i].active && now - d->neighbors[i].last_seen_ms > 5000) {
            d->neighbors[i].active = 0; d->topology_dirty = 1;
        }
    for (i = 0; i < PM_MAX_LSAS; ++i)
        if (d->lsas[i].active && now - d->lsas[i].updated_ms > 15000) {
            d->lsas[i].active = 0; d->topology_dirty = 1;
        }
    for (i = 0; i < PM_MAX_PENDING; ++i) if (d->pending[i].active && now >= d->pending[i].retry_at_ms) {
        struct pm_pending *p = &d->pending[i];
        if (p->attempts >= 3) { p->active = 0; d->dropped++; continue; }
        pm_radio_resend(d, p->frame, p->frame_len); d->tx_retries++;
        p->retry_at_ms = now + (50u << ++p->attempts);
    }
}

void pm_mesh_tun_packet(struct pm_daemon *d, const uint8_t *packet, size_t length)
{
    uint8_t payload[PM_MAX_FRAME_PAYLOAD]; struct pm_header h; uint16_t destination;
    if (length < 20 || length + 1 > sizeof(payload) || (packet[0] >> 4) != 4 ||
        packet[16] != 10 || packet[17] != 42) { d->dropped++; return; }
    destination = (uint16_t)((packet[18] << 8) | packet[19]);
    if (destination == d->node_id || destination == PM_NODE_NONE || destination == PM_NODE_BROADCAST) return;
    payload[0] = PM_DATA_IPV4; memcpy(payload + 1, packet, length);
    memset(&h, 0, sizeof(h)); h.type = PM_FRAME_DATA; h.origin = d->node_id;
    h.destination = destination; h.boot_id = d->boot_id; h.packet_seq = ++d->packet_seq;
    h.ttl = PM_DEFAULT_TTL; h.payload_len = (uint16_t)(length + 1);
    is_seen(d, &h, 1); send_routed(d, &h, payload);
}

int pm_mesh_send_message(struct pm_daemon *d, uint16_t destination,
                         const char *message, size_t length)
{
    uint8_t payload[PM_MAX_FRAME_PAYLOAD]; struct pm_header h;
    if (!message || length + 1 > sizeof(payload)) return -1;
    payload[0] = PM_DATA_MESSAGE; memcpy(payload + 1, message, length);
    memset(&h, 0, sizeof(h)); h.type = PM_FRAME_DATA; h.origin = d->node_id;
    h.destination = destination; h.boot_id = d->boot_id; h.packet_seq = ++d->packet_seq;
    h.ttl = PM_DEFAULT_TTL; h.payload_len = (uint16_t)(length + 1);
    is_seen(d, &h, 1); return send_routed(d, &h, payload);
}

void pm_mesh_init(struct pm_daemon *d)
{
    d->node_id = pm_node_id(d->mac, d->salt); d->packet_seq = 1;
    d->next_hello_ms = pm_now_ms(); d->next_lsa_ms = pm_now_ms(); d->topology_dirty = 1;
}

int pm_mesh_status_json(struct pm_daemon *d, char *o, size_t c)
{
    return snprintf(o,c,"{\"running\":true,\"txEnabled\":%s,\"nodeId\":%u,\"ip\":\"10.42.%u.%u\",\"interface\":\"%s\",\"txFrames\":%llu,\"rxFrames\":%llu,\"retries\":%llu,\"dropped\":%llu}",d->tx_enabled?"true":"false",d->node_id,d->node_id>>8,d->node_id&255,d->ifname,(unsigned long long)d->tx_frames,(unsigned long long)d->rx_frames,(unsigned long long)d->tx_retries,(unsigned long long)d->dropped);
}

int pm_mesh_neighbors_json(struct pm_daemon *d, char *o, size_t c)
{
    size_t p=0; int i, first=1; p+=snprintf(o+p,c-p,"[");
    for(i=0;i<PM_MAX_NEIGHBORS&&p<c;i++) if(d->neighbors[i].active){
        p+=snprintf(o+p,c-p,"%s{\"id\":%u,\"rssi\":%d,\"etx\":%.2f,\"pdr\":%.2f}",first?"":",",d->neighbors[i].id,d->neighbors[i].rssi,d->neighbors[i].etx_q8/256.0,d->neighbors[i].fwd_pdr_q8/256.0); first=0; }
    return snprintf(o+p,c-p,"]")+(int)p;
}

int pm_mesh_routes_json(struct pm_daemon *d, char *o, size_t c)
{
    size_t p=0,i; p+=snprintf(o+p,c-p,"[");
    for(i=0;i<d->route_count&&p<c;i++) p+=snprintf(o+p,c-p,"%s{\"destination\":%u,\"nextHop\":%u,\"cost\":%.2f}",i?",":"",d->routes[i].destination,d->routes[i].next_hop,d->routes[i].cost_q8/256.0);
    return snprintf(o+p,c-p,"]")+(int)p;
}

int pm_mesh_topology_json(struct pm_daemon *d, char *o, size_t c)
{
    size_t p=0,j; int i, first=1; p+=snprintf(o+p,c-p,"{\"self\":%u,\"links\":[",d->node_id);
    for(i=0;i<PM_MAX_NEIGHBORS&&p<c;i++)if(d->neighbors[i].active){p+=snprintf(o+p,c-p,"%s{\"from\":%u,\"to\":%u,\"cost\":%.2f}",first?"":",",d->node_id,d->neighbors[i].id,d->neighbors[i].etx_q8/256.0);first=0;}
    for(i=0;i<PM_MAX_LSAS&&p<c;i++)if(d->lsas[i].active)for(j=0;j<d->lsas[i].edge_count&&p<c;j++){struct pm_route_edge *e=&d->lsas[i].edges[j];p+=snprintf(o+p,c-p,"%s{\"from\":%u,\"to\":%u,\"cost\":%.2f}",first?"":",",e->from,e->to,e->cost_q8/256.0);first=0;}
    return snprintf(o+p,c-p,"]}")+(int)p;
}
