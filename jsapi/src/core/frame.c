#include "penmesh.h"

#include <string.h>

static const uint8_t kOui[3] = {0x02, 0x50, 0x4d};
static const uint8_t kBroadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

static void put16(uint8_t *p, uint16_t value)
{
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void put32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static int8_t radiotap_rssi(const uint8_t *frame, size_t length)
{
    static const uint8_t alignments[6] = {8, 1, 1, 2, 2, 1};
    static const uint8_t sizes[6] = {8, 1, 1, 4, 2, 1};
    uint32_t present, word; size_t offset = 8; unsigned bit;
    if (!frame || length < 8) return -127;
    present = word = (uint32_t)frame[4] | ((uint32_t)frame[5] << 8) |
                     ((uint32_t)frame[6] << 16) | ((uint32_t)frame[7] << 24);
    while (word & 0x80000000u) {
        if (offset + 4 > length) return -127;
        word = (uint32_t)frame[offset] | ((uint32_t)frame[offset + 1] << 8) |
               ((uint32_t)frame[offset + 2] << 16) | ((uint32_t)frame[offset + 3] << 24);
        offset += 4;
    }
    for (bit = 0; bit <= 5; ++bit) if (present & (1u << bit)) {
        size_t align = alignments[bit];
        offset = (offset + align - 1) & ~(align - 1);
        if (offset + sizes[bit] > length) return -127;
        if (bit == 5) return (int8_t)frame[offset];
        offset += sizes[bit];
    }
    return -127;
}

size_t pm_encode_wire_header(uint8_t *out, size_t capacity,
                             const struct pm_header *h)
{
    if (!out || !h || capacity < PM_WIRE_HEADER_LEN ||
        h->payload_len > PM_MAX_FRAME_PAYLOAD) {
        return 0;
    }
    memset(out, 0, PM_WIRE_HEADER_LEN);
    out[0] = 'P'; out[1] = 'M'; out[2] = PM_VERSION;
    out[3] = PM_WIRE_HEADER_LEN; out[4] = h->type; out[5] = h->flags;
    put16(out + 6, h->origin); put16(out + 8, h->destination);
    put32(out + 10, h->boot_id); put32(out + 14, h->packet_seq);
    out[18] = h->ttl; out[19] = h->hop;
    put16(out + 20, h->payload_len);
    return PM_WIRE_HEADER_LEN;
}

int pm_decode_wire_header(const uint8_t *data, size_t length,
                          struct pm_header *h, size_t *header_length)
{
    uint8_t hlen;
    if (!data || !h || length < PM_WIRE_HEADER_LEN ||
        data[0] != 'P' || data[1] != 'M' || data[2] != PM_VERSION) {
        return -1;
    }
    hlen = data[3];
    if (hlen < PM_WIRE_HEADER_LEN || hlen > length) return -1;
    h->type = data[4]; h->flags = data[5];
    h->origin = get16(data + 6); h->destination = get16(data + 8);
    h->boot_id = get32(data + 10); h->packet_seq = get32(data + 14);
    h->ttl = data[18]; h->hop = data[19]; h->payload_len = get16(data + 20);
    if (h->payload_len > PM_MAX_FRAME_PAYLOAD || hlen + h->payload_len > length)
        return -1;
    if (header_length) *header_length = hlen;
    return 0;
}

size_t pm_encode_action_frame(uint8_t *out, size_t capacity,
                              const uint8_t receiver[6],
                              const uint8_t transmitter[6],
                              uint16_t sequence_control,
                              const struct pm_header *header,
                              const void *payload)
{
    const size_t prefix = 8 + 24 + 5;
    size_t total;
    if (!out || !receiver || !transmitter || !header) return 0;
    total = prefix + PM_WIRE_HEADER_LEN + header->payload_len;
    if (capacity < total) return 0;
    memset(out, 0, total);
    out[2] = 8; /* minimal radiotap length, little endian */
    out[8] = 0xd0; out[9] = 0x00; /* management/action */
    /* BES2600 has no station table in monitor-only mode, so over-air RA must broadcast. */
    memcpy(out + 12, kBroadcast, 6);
    memcpy(out + 18, transmitter, 6);
    memcpy(out + 24, kBroadcast, 6);
    out[30] = (uint8_t)sequence_control;
    out[31] = (uint8_t)(sequence_control >> 8);
    out[32] = 4; /* WLAN_CATEGORY_PUBLIC */
    out[33] = 9; /* WLAN_PUB_ACTION_VENDOR_SPECIFIC */
    memcpy(out + 34, kOui, sizeof(kOui));
    if (!pm_encode_wire_header(out + prefix, capacity - prefix, header)) return 0;
    /* Reserved bytes carry the logical next-hop MAC while all 802.11 addresses stay broadcast. */
    memcpy(out + prefix + 22, receiver, 6);
    if (header->payload_len && payload)
        memcpy(out + prefix + PM_WIRE_HEADER_LEN, payload, header->payload_len);
    return total;
}

int pm_decode_action_frame(const uint8_t *frame, size_t length,
                           struct pm_decoded_frame *decoded)
{
    size_t rt_len, body, hlen;
    if (!frame || !decoded || length < 8) return -1;
    rt_len = (size_t)frame[2] | ((size_t)frame[3] << 8);
    if (rt_len < 8 || rt_len + 24 + 5 + PM_WIRE_HEADER_LEN > length) return -1;
    if (frame[rt_len] != 0xd0 || (frame[rt_len + 1] & 0x0c) != 0) return -1;
    body = rt_len + 24;
    if (frame[body] != 4 || frame[body + 1] != 9 ||
        memcmp(frame + body + 2, kOui, 3) != 0) return -1;
    memcpy(decoded->receiver, frame + body + 5 + 22, 6);
    memcpy(decoded->transmitter, frame + rt_len + 10, 6);
    decoded->rssi = radiotap_rssi(frame, rt_len);
    if (pm_decode_wire_header(frame + body + 5, length - body - 5,
                              &decoded->header, &hlen) != 0) return -1;
    decoded->payload = frame + body + 5 + hlen;
    return 0;
}
