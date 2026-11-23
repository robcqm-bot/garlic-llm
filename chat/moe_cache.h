/*
 * moe_cache.h - Portable P3-01 MoE streaming expert cache & lookahead prefetch scheduler.
 *
 * Strict C99, zero dynamic allocation. Enforces pin protection, LRU eviction under
 * a strict byte budget, deduplicated lookahead prefetch queues, and zero-corruption
 * atomic saturation handling.
 */

#ifndef CHAT_MOE_CACHE_H
#define CHAT_MOE_CACHE_H

#include <stddef.h>
#include <stdint.h>

#define MOE_MAX_SLOTS    64u
#define MOE_PREFETCH_CAP 16u

typedef enum MoeStatus {
    MOE_OK = 0,
    MOE_ERR_ARG = -1,
    MOE_ERR_BUDGET = -2,
    MOE_ERR_NOT_FOUND = -3,
    MOE_ERR_FULL = -4,
    MOE_ERR_STATE = -5
} MoeStatus;

typedef struct MoeConfig {
    uint64_t budget_bytes;
    uint64_t prefetch_step_budget_bytes;
    uint32_t max_slots;
} MoeConfig;

typedef struct MoeSlot {
    uint32_t layer_id;
    uint32_t expert_id;
    uint64_t bytes;
    uint64_t last_use_seq;
    uint32_t pins;
    int prefetched;
    int used;
} MoeSlot;

typedef struct MoePrefetchReq {
    uint32_t layer_id;
    uint32_t expert_id;
    uint64_t bytes;
} MoePrefetchReq;

typedef struct MoeStats {
    uint64_t hits;
    uint64_t misses;
    uint64_t evictions;
    uint64_t prefetches_queued;
    uint64_t prefetches_issued;
    uint64_t prefetches_hit;
    uint64_t bytes_loaded;
    uint64_t stall_count;
    uint64_t used_bytes;
    uint32_t resident_slots;
    uint32_t queued_prefetches;
} MoeStats;

typedef struct MoeCache {
    MoeConfig cfg;
    MoeSlot slots[MOE_MAX_SLOTS];
    MoePrefetchReq queue[MOE_PREFETCH_CAP];
    uint32_t q_head;
    uint32_t q_count;
    uint64_t seq;
    uint64_t used_bytes;
    uint32_t resident_slots;
    MoeStats stats;
    int initialized;
} MoeCache;

const char* moe_status_str(int status);
int moe_init(MoeCache* c, const MoeConfig* cfg);
int moe_request_expert(MoeCache* c, uint32_t layer_id, uint32_t expert_id,
                       uint64_t bytes, int pin, int* was_hit);
int moe_unpin_expert(MoeCache* c, uint32_t layer_id, uint32_t expert_id);
int moe_queue_prefetch(MoeCache* c, uint32_t layer_id, uint32_t expert_id,
                       uint64_t bytes);
int moe_prefetch_step(MoeCache* c, uint32_t max_items, uint32_t* loaded_out);
int moe_stats(const MoeCache* c, MoeStats* out);

#endif /* CHAT_MOE_CACHE_H */
