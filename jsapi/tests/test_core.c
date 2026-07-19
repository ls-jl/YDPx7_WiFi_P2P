#include "penmesh.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_frame(void)
{
    const uint8_t a[6] = {2, 0, 0, 0, 0, 1};
    const uint8_t b[6] = {2, 0, 0, 0, 0, 2};
    const char payload[] = "hello";
    uint8_t frame[1600];
    struct pm_header h = {PM_FRAME_DATA, 0, 0x1234, 0x5678,
                          0x11223344, 0xaabbccdd, 8, 0, sizeof(payload)};
    struct pm_decoded_frame d;
    size_t n = pm_encode_action_frame(frame, sizeof(frame), b, a, 16, &h, payload);
    assert(n > 0);
    assert(memcmp(frame + 12, "\xff\xff\xff\xff\xff\xff", 6) == 0);
    assert(memcmp(frame + 24, "\xff\xff\xff\xff\xff\xff", 6) == 0);
    assert(pm_decode_action_frame(frame, n, &d) == 0);
    assert(memcmp(d.receiver, b, 6) == 0);
    assert(d.header.origin == h.origin && d.header.boot_id == h.boot_id);
    assert(d.header.packet_seq == h.packet_seq && d.header.payload_len == sizeof(payload));
    assert(memcmp(d.payload, payload, sizeof(payload)) == 0);
    frame[33] = 1;
    assert(pm_decode_action_frame(frame, n, &d) != 0);

    n = pm_encode_action_frame(frame, sizeof(frame), b, a, 16, &h, payload);
    memmove(frame + 15, frame + 8, n - 8);
    memset(frame, 0, 15); frame[2] = 15; frame[4] = 0x2a;
    frame[8] = 0x10; frame[10] = 0x71; frame[11] = 0x16; frame[14] = (uint8_t)-47;
    assert(pm_decode_action_frame(frame, n + 7, &d) == 0);
    assert(d.rssi == -47);
}

static void test_route(void)
{
    uint16_t nodes[] = {1, 2, 3, 4};
    struct pm_route_edge edges[] = {
        {1, 2, 256}, {2, 1, 256}, {2, 3, 256}, {3, 2, 256},
        {1, 4, 768}, {4, 1, 768}, {4, 3, 768}, {3, 4, 768}
    };
    struct pm_route_entry routes[4];
    size_t n = pm_dijkstra(1, nodes, 4, edges, 8, routes, 4), i;
    assert(n == 3);
    for (i = 0; i < n; ++i)
        if (routes[i].destination == 3) assert(routes[i].next_hop == 2);
}

static void test_identity(void)
{
    uint8_t mac[6] = {0x60, 0x7d, 9, 0x98, 0xb7, 0x19};
    uint16_t salt = 0, first = pm_node_id(mac, salt);
    uint16_t second = pm_resolve_collision(mac, &salt, first);
    assert(first != 0 && first != 0xffff && second != first && salt == 1);
}

int main(void)
{
    test_frame(); test_route(); test_identity();
    puts("penmesh core tests passed");
    return 0;
}
