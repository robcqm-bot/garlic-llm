/*
 * expert_catalog.h - Portable Garlic Expert Library catalog & LRU swap planner (Phase 4, PR-25).
 *
 * Strict C99, zero dynamic allocation. Indexes LoRA experts on disk by exact model fingerprint,
 * size, SHA-256, measured quality delta (bps vs base), and hardware validation state, and plans
 * deterministic LRU arena evictions so specialists load on demand within the active VRAM budget.
 */

#ifndef CHAT_EXPERT_CATALOG_H
#define CHAT_EXPERT_CATALOG_H

#include <stddef.h>
#include <stdint.h>

#include "api_proto.h"
#include "capability_router.h"
#include "lora.h"

#define EXPERT_CATALOG_MAX 32u
#define EXPERT_DOMAIN_MAX  32u

typedef enum ExpertCatalogStatus {
    ECAT_OK = 0,
    ECAT_ERR_ARG = -1,
    ECAT_ERR_FULL = -2,
    ECAT_ERR_EXISTS = -3,
    ECAT_ERR_NOT_FOUND = -4,
    ECAT_ERR_MODEL_MISMATCH = -5,
    ECAT_ERR_BUDGET = -6,
    ECAT_ERR_INVALID_SHA = -7
} ExpertCatalogStatus;

typedef struct ExpertEntry {
    char name[LORA_MAX_NAME];
    char domain[EXPERT_DOMAIN_MAX];
    LoraModelInfo fingerprint;
    uint64_t size_bytes;
    uint64_t arena_bytes;       /* 256-aligned size required inside LoraArena */
    char sha256[65];            /* 64 lowercase hex chars + NUL */
    uint32_t rank;
    uint32_t targets_mask;      /* bitmask of CAP_MOD_* */
    int32_t quality_delta_bps;  /* signed basis points vs base (e.g. +500 = +5.00%) */
    int hw_validated;
    int resident;
    uint64_t lru_tick;
} ExpertEntry;

typedef struct ExpertCatalog {
    LoraModelInfo runtime_model;
    uint64_t arena_budget;
    ExpertEntry entries[EXPERT_CATALOG_MAX];
    uint32_t count;
    uint64_t tick;
    int initialized;
} ExpertCatalog;

const char* expert_catalog_status_str(int status);
int expert_catalog_init(ExpertCatalog* cat, const LoraModelInfo* model, uint64_t arena_budget);
int expert_catalog_register(ExpertCatalog* cat, const ExpertEntry* entry);
int expert_catalog_select(const ExpertCatalog* cat, const char* domain, int require_hw_validated,
                          int32_t min_quality_delta_bps, uint64_t max_arena_bytes, uint32_t* out_idx);
int expert_catalog_mark_used(ExpertCatalog* cat, const char* name, int resident);
int expert_catalog_plan_swap(const ExpertCatalog* cat, const char* target_name,
                             uint32_t evict_indices[EXPERT_CATALOG_MAX], uint32_t* out_evict_count,
                             uint64_t* out_resident_after);
int expert_catalog_load_json(ExpertCatalog* cat, const char* json, size_t len,
                             JNode* pool, int max_nodes,
                             uint32_t* out_loaded, uint32_t* out_rejected);
void expert_catalog_json(const ExpertCatalog* cat, Sb* out);

#endif /* CHAT_EXPERT_CATALOG_H */
