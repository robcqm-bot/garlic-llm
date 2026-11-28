/* moe_cache.c - Portable P3-01 MoE streaming expert cache & lookahead prefetch scheduler. */
#include "moe_cache.h"

#include <string.h>

static int find_slot(const MoeCache* c, uint32_t layer_id, uint32_t expert_id)
{
    for (uint32_t i = 0u; i < c->cfg.max_slots; i++) {
        const MoeSlot* s = &c->slots[i];
        if (s->used && s->layer_id == layer_id && s->expert_id == expert_id) {
            return (int)i;
        }
    }
    return -1;
}

static void remove_from_prefetch_queue(MoeCache* c, uint32_t layer_id, uint32_t expert_id)
{
    uint32_t kept = 0u;
    MoePrefetchReq tmp[MOE_PREFETCH_CAP];
    for (uint32_t i = 0u; i < c->q_count; i++) {
        uint32_t idx = (c->q_head + i) % MOE_PREFETCH_CAP;
        if (c->queue[idx].layer_id == layer_id && c->queue[idx].expert_id == expert_id) {
            continue;
        }
        tmp[kept++] = c->queue[idx];
    }
    memset(c->queue, 0, sizeof(c->queue));
    for (uint32_t i = 0u; i < kept; i++) {
        c->queue[i] = tmp[i];
    }
    c->q_head = 0u;
    c->q_count = kept;
}

static int can_fit_with_eviction(const MoeCache* c, uint64_t bytes)
{
    uint64_t reclaimable = 0u;
    uint32_t unpinned = 0u;
    uint64_t floor_bytes;
    uint32_t floor_slots;

    if (bytes == 0u || bytes > c->cfg.budget_bytes) { return 0; }
    for (uint32_t i = 0u; i < c->cfg.max_slots; i++) {
        const MoeSlot* s = &c->slots[i];
        if (s->used && s->pins == 0u) {
            reclaimable += s->bytes;
            unpinned++;
        }
    }
    floor_bytes = c->used_bytes - reclaimable;
    floor_slots = c->resident_slots - unpinned;
    if (bytes > c->cfg.budget_bytes - floor_bytes) { return 0; }
    if (floor_slots >= c->cfg.max_slots) { return 0; }
    return 1;
}

static void evict_for(MoeCache* c, uint64_t bytes)
{
    while (c->used_bytes + bytes > c->cfg.budget_bytes ||
           c->resident_slots >= c->cfg.max_slots) {
        int victim = -1;
        uint64_t best_seq = UINT64_MAX;
        for (uint32_t i = 0u; i < c->cfg.max_slots; i++) {
            const MoeSlot* s = &c->slots[i];
            if (s->used && s->pins == 0u && s->last_use_seq <= best_seq) {
                best_seq = s->last_use_seq;
                victim = (int)i;
            }
        }
        if (victim < 0) { break; }
        c->used_bytes -= c->slots[victim].bytes;
        c->resident_slots--;
        c->stats.evictions++;
        memset(&c->slots[victim], 0, sizeof(c->slots[victim]));
    }
}

static int insert_slot(MoeCache* c, uint32_t layer_id, uint32_t expert_id,
                       uint64_t bytes, uint32_t pins, int prefetched)
{
    for (uint32_t i = 0u; i < c->cfg.max_slots; i++) {
        if (!c->slots[i].used) {
            MoeSlot* s = &c->slots[i];
            memset(s, 0, sizeof(*s));
            s->layer_id = layer_id;
            s->expert_id = expert_id;
            s->bytes = bytes;
            s->last_use_seq = ++c->seq;
            s->pins = pins;
            s->prefetched = prefetched ? 1 : 0;
            s->used = 1;
            c->used_bytes += bytes;
            c->resident_slots++;
            c->stats.bytes_loaded += bytes;
            return MOE_OK;
        }
    }
    return MOE_ERR_FULL;
}

const char* moe_status_str(int status)
{
    switch (status) {
        case MOE_OK:            return "ok";
        case MOE_ERR_ARG:       return "err-arg";
        case MOE_ERR_BUDGET:    return "err-budget";
        case MOE_ERR_NOT_FOUND: return "err-not-found";
        case MOE_ERR_FULL:      return "err-full";
        case MOE_ERR_STATE:     return "err-state";
        default:                return "unknown-status";
    }
}

int moe_init(MoeCache* c, const MoeConfig* cfg)
{
    if (!c || !cfg) { return MOE_ERR_ARG; }
    if (cfg->budget_bytes == 0u || cfg->max_slots == 0u ||
        cfg->max_slots > MOE_MAX_SLOTS) {
        return MOE_ERR_ARG;
    }
    memset(c, 0, sizeof(*c));
    c->cfg = *cfg;
    c->initialized = 1;
    return MOE_OK;
}

int moe_request_expert(MoeCache* c, uint32_t layer_id, uint32_t expert_id,
                       uint64_t bytes, int pin, int* was_hit)
{
    int idx;
    if (was_hit) { *was_hit = 0; }
    if (!c || !c->initialized || bytes == 0u) { return MOE_ERR_ARG; }

    idx = find_slot(c, layer_id, expert_id);
    if (idx >= 0) {
        MoeSlot* s = &c->slots[idx];
        if (s->bytes != bytes) { return MOE_ERR_ARG; }
        s->last_use_seq = ++c->seq;
        if (pin) { s->pins++; }
        c->stats.hits++;
        if (s->prefetched) {
            c->stats.prefetches_hit++;
            s->prefetched = 0;
        }
        if (was_hit) { *was_hit = 1; }
        return MOE_OK;
    }

    c->stats.misses++;
    c->stats.stall_count++;
    if (!can_fit_with_eviction(c, bytes)) {
        return MOE_ERR_BUDGET;
    }
    remove_from_prefetch_queue(c, layer_id, expert_id);
    evict_for(c, bytes);
    return insert_slot(c, layer_id, expert_id, bytes, pin ? 1u : 0u, 0);
}

int moe_unpin_expert(MoeCache* c, uint32_t layer_id, uint32_t expert_id)
{
    int idx;
    if (!c || !c->initialized) { return MOE_ERR_ARG; }
    idx = find_slot(c, layer_id, expert_id);
    if (idx < 0) { return MOE_ERR_NOT_FOUND; }
    if (c->slots[idx].pins == 0u) { return MOE_ERR_STATE; }
    c->slots[idx].pins--;
    return MOE_OK;
}

int moe_queue_prefetch(MoeCache* c, uint32_t layer_id, uint32_t expert_id,
                       uint64_t bytes)
{
    uint32_t tail;
    if (!c || !c->initialized || bytes == 0u) { return MOE_ERR_ARG; }
    if (bytes > c->cfg.budget_bytes) { return MOE_ERR_BUDGET; }
    if (find_slot(c, layer_id, expert_id) >= 0) { return MOE_OK; }
    for (uint32_t i = 0u; i < c->q_count; i++) {
        uint32_t idx = (c->q_head + i) % MOE_PREFETCH_CAP;
        if (c->queue[idx].layer_id == layer_id &&
            c->queue[idx].expert_id == expert_id) {
            return MOE_OK;
        }
    }
    if (c->q_count >= MOE_PREFETCH_CAP) { return MOE_ERR_FULL; }
    tail = (c->q_head + c->q_count) % MOE_PREFETCH_CAP;
    c->queue[tail].layer_id = layer_id;
    c->queue[tail].expert_id = expert_id;
    c->queue[tail].bytes = bytes;
    c->q_count++;
    c->stats.prefetches_queued++;
    return MOE_OK;
}

int moe_prefetch_step(MoeCache* c, uint32_t max_items, uint32_t* loaded_out)
{
    uint32_t loaded = 0u;
    uint64_t step_bytes = 0u;

    if (loaded_out) { *loaded_out = 0u; }
    if (!c || !c->initialized) { return MOE_ERR_ARG; }

    while (c->q_count > 0u && loaded < max_items) {
        MoePrefetchReq req = c->queue[c->q_head];
        if (find_slot(c, req.layer_id, req.expert_id) >= 0) {
            c->q_head = (c->q_head + 1u) % MOE_PREFETCH_CAP;
            c->q_count--;
            continue;
        }
        if (step_bytes > c->cfg.prefetch_step_budget_bytes ||
            req.bytes > c->cfg.prefetch_step_budget_bytes - step_bytes) {
            break;
        }
        if (!can_fit_with_eviction(c, req.bytes)) {
            break;
        }
        c->q_head = (c->q_head + 1u) % MOE_PREFETCH_CAP;
        c->q_count--;
        evict_for(c, req.bytes);
        if (insert_slot(c, req.layer_id, req.expert_id, req.bytes, 0u, 1) != MOE_OK) {
            break;
        }
        step_bytes += req.bytes;
        c->stats.prefetches_issued++;
        loaded++;
    }

    if (loaded_out) { *loaded_out = loaded; }
    return MOE_OK;
}

int moe_stats(const MoeCache* c, MoeStats* out)
{
    if (!c || !c->initialized || !out) { return MOE_ERR_ARG; }
    *out = c->stats;
    out->used_bytes = c->used_bytes;
    out->resident_slots = c->resident_slots;
    out->queued_prefetches = c->q_count;
    return MOE_OK;
}
