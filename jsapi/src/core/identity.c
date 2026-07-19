#include "penmesh.h"

static uint16_t hash_mac(const uint8_t mac[6], uint16_t salt)
{
    uint32_t h = 2166136261u;
    int i;
    for (i = 0; i < 6; ++i) { h ^= mac[i]; h *= 16777619u; }
    h ^= (uint8_t)(salt >> 8); h *= 16777619u;
    h ^= (uint8_t)salt; h *= 16777619u;
    h ^= h >> 16;
    return (uint16_t)h;
}

uint16_t pm_node_id(const uint8_t mac[6], uint16_t salt)
{
    uint16_t id = hash_mac(mac, salt);
    while (id == PM_NODE_NONE || id == PM_NODE_BROADCAST) {
        id = hash_mac(mac, ++salt);
    }
    return id;
}

uint16_t pm_resolve_collision(const uint8_t self_mac[6], uint16_t *salt,
                              uint16_t occupied_id)
{
    uint16_t id;
    if (!salt) return PM_NODE_NONE;
    do { id = pm_node_id(self_mac, ++(*salt)); } while (id == occupied_id);
    return id;
}
