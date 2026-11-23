/* cluster_coord.c - Portable P3-07 heterogeneous PS4 + PS4 Pro cluster planner. */
#include "cluster_coord.h"

#include <string.h>

static int valid_node_id(const char* s)
{
    size_t n = 0u;
    if (!s) { return 0; }
    while (s[n] != '\0') {
        char c = s[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) {
            return 0;
        }
        n++;
        if (n >= CLUSTER_MAX_NODE_ID) { return 0; }
    }
    return n > 0u;
}

static int find_node(const ClusterCoord* c, const char* node_id)
{
    for (uint32_t i = 0u; i < CLUSTER_MAX_NODES; i++) {
        if (c->nodes[i].active && strcmp(c->nodes[i].node_id, node_id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

const char* cluster_status_str(int status)
{
    switch (status) {
        case CLUSTER_OK:            return "ok";
        case CLUSTER_ERR_ARG:       return "err-arg";
        case CLUSTER_ERR_FULL:      return "err-full";
        case CLUSTER_ERR_EXISTS:    return "err-exists";
        case CLUSTER_ERR_NOT_FOUND: return "err-not-found";
        case CLUSTER_ERR_CAPACITY:  return "err-capacity";
        case CLUSTER_ERR_CLOCK:     return "err-clock";
        default:                    return "unknown-status";
    }
}

int cluster_init(ClusterCoord* c, uint64_t heartbeat_timeout_ms,
                 uint32_t max_sync_overhead_ms)
{
    if (!c || heartbeat_timeout_ms == 0u || max_sync_overhead_ms == 0u) {
        return CLUSTER_ERR_ARG;
    }
    memset(c, 0, sizeof(*c));
    c->heartbeat_timeout_ms = heartbeat_timeout_ms;
    c->max_sync_overhead_ms = max_sync_overhead_ms;
    c->initialized = 1;
    return CLUSTER_OK;
}

int cluster_register_node(ClusterCoord* c, const char* node_id, ClusterRole role,
                          uint32_t usable_vram_mb, int is_local, uint64_t now_ms)
{
    size_t len;
    int local_idx = -1;

    if (!c || !c->initialized || !valid_node_id(node_id) || usable_vram_mb == 0u) {
        return CLUSTER_ERR_ARG;
    }
    if ((int)role < (int)CLUSTER_NODE_PS4_BASE ||
        (int)role > (int)CLUSTER_NODE_PS4_PRO) {
        return CLUSTER_ERR_ARG;
    }
    if (c->has_clock && now_ms < c->last_ms) { return CLUSTER_ERR_CLOCK; }
    if (find_node(c, node_id) >= 0) { return CLUSTER_ERR_EXISTS; }

    for (uint32_t i = 0u; i < CLUSTER_MAX_NODES; i++) {
        if (c->nodes[i].active && c->nodes[i].is_local) {
            local_idx = (int)i;
        }
    }
    if (is_local && local_idx >= 0) { return CLUSTER_ERR_EXISTS; }
    if (c->count >= CLUSTER_MAX_NODES) { return CLUSTER_ERR_FULL; }

    for (uint32_t i = 0u; i < CLUSTER_MAX_NODES; i++) {
        if (!c->nodes[i].active) {
            ClusterNode* n = &c->nodes[i];
            memset(n, 0, sizeof(*n));
            len = strlen(node_id);
            memcpy(n->node_id, node_id, len);
            n->role = role;
            n->usable_vram_mb = usable_vram_mb;
            n->rtt_ms = 0u;
            n->last_seen_ms = now_ms;
            n->is_local = is_local ? 1 : 0;
            n->active = 1;
            c->count++;
            c->has_clock = 1;
            c->last_ms = now_ms;
            return CLUSTER_OK;
        }
    }
    return CLUSTER_ERR_FULL;
}

int cluster_heartbeat(ClusterCoord* c, const char* node_id, uint64_t now_ms,
                      uint32_t rtt_ms, uint32_t usable_vram_mb)
{
    int idx;
    ClusterNode* n;
    if (!c || !c->initialized || !valid_node_id(node_id) || usable_vram_mb == 0u) {
        return CLUSTER_ERR_ARG;
    }
    if (c->has_clock && now_ms < c->last_ms) { return CLUSTER_ERR_CLOCK; }
    idx = find_node(c, node_id);
    if (idx < 0) { return CLUSTER_ERR_NOT_FOUND; }
    n = &c->nodes[idx];
    if (now_ms < n->last_seen_ms) { return CLUSTER_ERR_CLOCK; }
    n->last_seen_ms = now_ms;
    n->rtt_ms = n->is_local ? 0u : rtt_ms;
    n->usable_vram_mb = usable_vram_mb;
    c->has_clock = 1;
    c->last_ms = now_ms;
    return CLUSTER_OK;
}

int cluster_plan_layers(const ClusterCoord* c, uint32_t total_layers,
                        uint32_t layer_vram_mb, uint32_t per_hop_sync_ms,
                        uint64_t now_ms, ClusterPlan* out)
{
    const ClusterNode* live[CLUSTER_MAX_NODES];
    const ClusterNode* local = NULL;
    uint32_t live_n = 0u;
    uint64_t sum_vram = 0u;
    uint64_t sync_est = 0u;
    uint32_t assigned = 0u;
    uint32_t cursor = 0u;
    uint32_t cap_layers[CLUSTER_MAX_NODES];
    uint32_t layers[CLUSTER_MAX_NODES];

    if (out) { memset(out, 0, sizeof(*out)); }
    if (!c || !c->initialized || !out || total_layers == 0u ||
        layer_vram_mb == 0u) {
        return CLUSTER_ERR_ARG;
    }
    if (c->has_clock && now_ms < c->last_ms) { return CLUSTER_ERR_CLOCK; }

    for (uint32_t i = 0u; i < CLUSTER_MAX_NODES; i++) {
        const ClusterNode* n = &c->nodes[i];
        uint32_t fit;
        if (!n->active) { continue; }
        if ((now_ms - n->last_seen_ms) > c->heartbeat_timeout_ms) { continue; }
        fit = n->usable_vram_mb / layer_vram_mb;
        if (fit == 0u) { continue; }
        if (n->is_local) { local = n; }
        live[live_n] = n;
        cap_layers[live_n] = fit;
        sum_vram += (uint64_t)fit * (uint64_t)layer_vram_mb;
        if (!n->is_local) { sync_est += (uint64_t)n->rtt_ms; }
        live_n++;
    }

    if (live_n >= 2u) {
        sync_est += (uint64_t)(live_n - 1u) * (uint64_t)per_hop_sync_ms;
    }

    if (live_n < 2u || sync_est > (uint64_t)c->max_sync_overhead_ms) {
        uint32_t local_fit = local ? (local->usable_vram_mb / layer_vram_mb) : 0u;
        if (!local || local_fit < total_layers) { return CLUSTER_ERR_CAPACITY; }
        out->mode = CLUSTER_MODE_LOCAL_FALLBACK;
        out->node_count = 1u;
        out->total_layers = total_layers;
        out->estimated_sync_ms = 0u;
        memcpy(out->nodes[0].node_id, local->node_id, strlen(local->node_id) + 1u);
        out->nodes[0].start_layer = 0u;
        out->nodes[0].end_layer = total_layers;
        out->nodes[0].layer_count = total_layers;
        return CLUSTER_OK;
    }

    if (sum_vram < (uint64_t)total_layers * (uint64_t)layer_vram_mb) {
        return CLUSTER_ERR_CAPACITY;
    }

    memset(layers, 0, sizeof(layers));
    {
        uint64_t total_vram = 0u;
        for (uint32_t i = 0u; i < live_n; i++) {
            total_vram += live[i]->usable_vram_mb;
        }
        for (uint32_t i = 0u; i < live_n; i++) {
            uint64_t share = ((uint64_t)total_layers * live[i]->usable_vram_mb) / total_vram;
            uint32_t take = (share > cap_layers[i]) ? cap_layers[i] : (uint32_t)share;
            if (take > total_layers - assigned) { take = total_layers - assigned; }
            layers[i] = take;
            assigned += take;
        }
        while (assigned < total_layers) {
            int progressed = 0;
            for (uint32_t i = 0u; i < live_n && assigned < total_layers; i++) {
                if (layers[i] < cap_layers[i]) {
                    layers[i]++;
                    assigned++;
                    progressed = 1;
                }
            }
            if (!progressed) { return CLUSTER_ERR_CAPACITY; }
        }
    }

    out->mode = CLUSTER_MODE_DISTRIBUTED;
    out->total_layers = total_layers;
    out->estimated_sync_ms = (sync_est > UINT32_MAX) ? UINT32_MAX : (uint32_t)sync_est;
    out->node_count = 0u;
    for (uint32_t i = 0u; i < live_n; i++) {
        ClusterAssignment* a;
        if (layers[i] == 0u) { continue; }
        a = &out->nodes[out->node_count++];
        memcpy(a->node_id, live[i]->node_id, strlen(live[i]->node_id) + 1u);
        a->start_layer = cursor;
        a->end_layer = cursor + layers[i];
        a->layer_count = layers[i];
        cursor += layers[i];
    }
    return CLUSTER_OK;
}
