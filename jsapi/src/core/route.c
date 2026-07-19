#include "penmesh.h"

#include <limits.h>

size_t pm_dijkstra(uint16_t self,
                   const uint16_t *nodes, size_t node_count,
                   const struct pm_route_edge *edges, size_t edge_count,
                   struct pm_route_entry *routes, size_t route_capacity)
{
    uint32_t dist[PM_MAX_NODES];
    int prev[PM_MAX_NODES];
    uint8_t used[PM_MAX_NODES] = {0};
    size_t i, j, source = PM_MAX_NODES, out = 0;
    if (!nodes || !routes || node_count > PM_MAX_NODES) return 0;
    for (i = 0; i < node_count; ++i) {
        dist[i] = UINT_MAX; prev[i] = -1;
        if (nodes[i] == self) source = i;
    }
    if (source == PM_MAX_NODES) return 0;
    dist[source] = 0;
    for (i = 0; i < node_count; ++i) {
        size_t u = PM_MAX_NODES;
        for (j = 0; j < node_count; ++j)
            if (!used[j] && dist[j] != UINT_MAX &&
                (u == PM_MAX_NODES || dist[j] < dist[u])) u = j;
        if (u == PM_MAX_NODES) break;
        used[u] = 1;
        for (j = 0; j < edge_count; ++j) {
            size_t v;
            uint32_t alt;
            if (edges[j].from != nodes[u] || edges[j].cost_q8 == 0) continue;
            for (v = 0; v < node_count && nodes[v] != edges[j].to; ++v) {}
            if (v == node_count || dist[u] > UINT_MAX - edges[j].cost_q8) continue;
            alt = dist[u] + edges[j].cost_q8;
            if (alt < dist[v]) { dist[v] = alt; prev[v] = (int)u; }
        }
    }
    for (i = 0; i < node_count && out < route_capacity; ++i) {
        int cursor, parent;
        if (i == source || dist[i] == UINT_MAX) continue;
        cursor = (int)i; parent = prev[cursor];
        while (parent >= 0 && (size_t)parent != source) {
            cursor = parent; parent = prev[cursor];
        }
        if (parent < 0) continue;
        routes[out].destination = nodes[i];
        routes[out].next_hop = nodes[cursor];
        routes[out].cost_q8 = dist[i];
        ++out;
    }
    return out;
}
