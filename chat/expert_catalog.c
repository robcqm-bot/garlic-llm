/* expert_catalog.c - Portable Garlic Expert Library catalog & LRU swap planner (Phase 4, PR-25). */
#include "expert_catalog.h"

#include <stdio.h>
#include <string.h>

static uint64_t align256(uint64_t bytes) {
    if (bytes > UINT64_MAX - 255u) return 0u;
    return ((bytes + 255u) / 256u) * 256u;
}

static int valid_domain(const char* s) {
    size_t n = 0u;
    if (!s) return 0;
    while (s[n] != '\0') {
        char c = s[n];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return 0;
        n++;
        if (n >= EXPERT_DOMAIN_MAX) return 0;
    }
    return n > 0u;
}

static int valid_hex64(const char* s) {
    if (!s) return 0;
    for (size_t i = 0u; i < 64u; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return s[64] == '\0';
}

static int model_valid(const LoraModelInfo* m) {
    size_t alen = 0u;
    if (!m) return 0;
    while (alen < sizeof(m->arch) && m->arch[alen] != '\0') alen++;
    if (alen == 0u || alen >= sizeof(m->arch)) return 0;
    return m->layers > 0u && m->hidden > 0u && m->inter > 0u && m->heads > 0u && m->kv_heads > 0u &&
           m->head_dim > 0u && m->vocab > 0u && m->rope_dim > 0u;
}

static int model_equal(const LoraModelInfo* a, const LoraModelInfo* b) {
    return strcmp(a->arch, b->arch) == 0 && a->layers == b->layers && a->hidden == b->hidden &&
           a->inter == b->inter && a->heads == b->heads && a->kv_heads == b->kv_heads &&
           a->head_dim == b->head_dim && a->vocab == b->vocab && a->rope_dim == b->rope_dim;
}

const char* expert_catalog_status_str(int status) {
    switch (status) {
        case ECAT_OK:                return "ok";
        case ECAT_ERR_ARG:           return "err-arg";
        case ECAT_ERR_FULL:          return "err-full";
        case ECAT_ERR_EXISTS:        return "err-exists";
        case ECAT_ERR_NOT_FOUND:     return "err-not-found";
        case ECAT_ERR_MODEL_MISMATCH:return "err-model-mismatch";
        case ECAT_ERR_BUDGET:        return "err-budget";
        case ECAT_ERR_INVALID_SHA:   return "err-invalid-sha";
        default:                     return "unknown-status";
    }
}

int expert_catalog_init(ExpertCatalog* cat, const LoraModelInfo* model, uint64_t arena_budget) {
    if (!cat || !model_valid(model) || arena_budget == 0u || arena_budget > (uint64_t)LORA_MAX_BIN) {
        return ECAT_ERR_ARG;
    }
    memset(cat, 0, sizeof(*cat));
    cat->runtime_model = *model;
    cat->arena_budget = arena_budget;
    cat->initialized = 1;
    return ECAT_OK;
}

int expert_catalog_register(ExpertCatalog* cat, const ExpertEntry* entry) {
    uint64_t aligned;
    if (!cat || !cat->initialized || !entry) return ECAT_ERR_ARG;
    if (!lora_name_ok(entry->name) || !valid_domain(entry->domain)) return ECAT_ERR_ARG;
    if (!model_valid(&entry->fingerprint)) return ECAT_ERR_ARG;
    if (!valid_hex64(entry->sha256)) return ECAT_ERR_INVALID_SHA;
    if (entry->size_bytes == 0u || entry->size_bytes > (uint64_t)LORA_MAX_BIN) return ECAT_ERR_BUDGET;
    aligned = align256(entry->size_bytes);
    if (aligned == 0u || aligned > (uint64_t)LORA_MAX_BIN) return ECAT_ERR_BUDGET;
    if (entry->rank == 0u || entry->rank > LORA_MAX_RANK || entry->targets_mask == 0u ||
        (entry->targets_mask & ~CAP_MOD_VALID_MASK) != 0u) {
        return ECAT_ERR_ARG;
    }
    if (!model_equal(&entry->fingerprint, &cat->runtime_model)) return ECAT_ERR_MODEL_MISMATCH;
    for (uint32_t i = 0u; i < cat->count; i++) {
        if (strcmp(cat->entries[i].name, entry->name) == 0) return ECAT_ERR_EXISTS;
    }
    if (cat->count >= EXPERT_CATALOG_MAX) return ECAT_ERR_FULL;

    ExpertEntry* dst = &cat->entries[cat->count];
    *dst = *entry;
    dst->arena_bytes = aligned;
    dst->hw_validated = entry->hw_validated ? 1 : 0;
    dst->resident = 0;
    dst->lru_tick = 0u;
    cat->count++;
    return ECAT_OK;
}

static int is_better(const ExpertEntry* cand, const ExpertEntry* cur) {
    if (!cur) return 1;
    if (cand->hw_validated != cur->hw_validated) return cand->hw_validated > cur->hw_validated;
    if (cand->quality_delta_bps != cur->quality_delta_bps) return cand->quality_delta_bps > cur->quality_delta_bps;
    if (cand->arena_bytes != cur->arena_bytes) return cand->arena_bytes < cur->arena_bytes;
    return strcmp(cand->name, cur->name) < 0;
}

int expert_catalog_select(const ExpertCatalog* cat, const char* domain, int require_hw_validated,
                          int32_t min_quality_delta_bps, uint64_t max_arena_bytes, uint32_t* out_idx) {
    uint32_t best_idx = 0u;
    int found = 0;
    if (!cat || !cat->initialized || !out_idx) return ECAT_ERR_ARG;
    uint64_t cap = (max_arena_bytes > 0u && max_arena_bytes < cat->arena_budget) ? max_arena_bytes : cat->arena_budget;
    for (uint32_t i = 0u; i < cat->count; i++) {
        const ExpertEntry* e = &cat->entries[i];
        if (!model_equal(&e->fingerprint, &cat->runtime_model)) continue;
        if (e->arena_bytes > cap) continue;
        if (require_hw_validated && !e->hw_validated) continue;
        if (e->quality_delta_bps < min_quality_delta_bps) continue;
        if (domain && domain[0] != '\0' && strcmp(domain, "*") != 0 && strcmp(e->domain, domain) != 0) continue;
        if (!found || is_better(e, &cat->entries[best_idx])) {
            best_idx = i;
            found = 1;
        }
    }
    if (!found) return ECAT_ERR_NOT_FOUND;
    *out_idx = best_idx;
    return ECAT_OK;
}

int expert_catalog_mark_used(ExpertCatalog* cat, const char* name, int resident) {
    if (!cat || !cat->initialized || !name || !name[0]) return ECAT_ERR_ARG;
    for (uint32_t i = 0u; i < cat->count; i++) {
        if (strcmp(cat->entries[i].name, name) == 0) {
            cat->tick++;
            cat->entries[i].resident = resident ? 1 : 0;
            cat->entries[i].lru_tick = resident ? cat->tick : 0u;
            return ECAT_OK;
        }
    }
    return ECAT_ERR_NOT_FOUND;
}

int expert_catalog_plan_swap(const ExpertCatalog* cat, const char* target_name,
                             uint32_t evict_indices[EXPERT_CATALOG_MAX], uint32_t* out_evict_count,
                             uint64_t* out_resident_after) {
    int target_idx = -1;
    uint64_t resident_total = 0u;
    uint32_t res[EXPERT_CATALOG_MAX];
    uint32_t nres = 0u;

    if (!cat || !cat->initialized || !target_name || !target_name[0] || !evict_indices ||
        !out_evict_count || !out_resident_after) {
        return ECAT_ERR_ARG;
    }
    *out_evict_count = 0u;
    *out_resident_after = 0u;

    for (uint32_t i = 0u; i < cat->count; i++) {
        if (strcmp(cat->entries[i].name, target_name) == 0) target_idx = (int)i;
        if (cat->entries[i].resident) {
            resident_total += cat->entries[i].arena_bytes;
            res[nres++] = i;
        }
    }
    if (target_idx < 0) return ECAT_ERR_NOT_FOUND;
    const ExpertEntry* target = &cat->entries[target_idx];
    if (target->arena_bytes > cat->arena_budget) return ECAT_ERR_BUDGET;
    if (target->resident) {
        *out_resident_after = resident_total;
        return ECAT_OK;
    }
    if (resident_total + target->arena_bytes <= cat->arena_budget) {
        *out_resident_after = resident_total + target->arena_bytes;
        return ECAT_OK;
    }

    /* Insertion sort resident indices by ascending lru_tick (oldest evicted first). */
    for (uint32_t i = 1u; i < nres; i++) {
        uint32_t key = res[i];
        uint32_t j = i;
        while (j > 0u && cat->entries[res[j - 1u]].lru_tick > cat->entries[key].lru_tick) {
            res[j] = res[j - 1u];
            j--;
        }
        res[j] = key;
    }

    uint64_t freed = 0u;
    uint32_t nevict = 0u;
    for (uint32_t i = 0u; i < nres && (resident_total - freed + target->arena_bytes) > cat->arena_budget; i++) {
        uint32_t idx = res[i];
        evict_indices[nevict++] = idx;
        freed += cat->entries[idx].arena_bytes;
    }
    if ((resident_total - freed + target->arena_bytes) > cat->arena_budget) return ECAT_ERR_BUDGET;
    *out_evict_count = nevict;
    *out_resident_after = resident_total - freed + target->arena_bytes;
    return ECAT_OK;
}

void expert_catalog_json(const ExpertCatalog* cat, Sb* out) {
    char buf[128];
    uint64_t res_bytes = 0u;
    if (!cat || !cat->initialized || !out) {
        if (out) sb_str(out, "{\"error\":\"uninitialized\"}");
        return;
    }
    for (uint32_t i = 0u; i < cat->count; i++) {
        if (cat->entries[i].resident) res_bytes += cat->entries[i].arena_bytes;
    }
    sb_str(out, "{\"arena_budget\":");
    sb_int(out, (long long)cat->arena_budget);
    sb_str(out, ",\"resident_bytes\":");
    sb_int(out, (long long)res_bytes);
    sb_str(out, ",\"count\":");
    sb_int(out, (long long)cat->count);
    sb_str(out, ",\"experts\":[");
    for (uint32_t i = 0u; i < cat->count; i++) {
        const ExpertEntry* e = &cat->entries[i];
        if (i > 0u) sb_str(out, ",");
        sb_str(out, "{\"name\":");
        sb_json_str(out, e->name, strlen(e->name));
        sb_str(out, ",\"domain\":");
        sb_json_str(out, e->domain, strlen(e->domain));
        sb_str(out, ",\"size_bytes\":");
        sb_int(out, (long long)e->size_bytes);
        sb_str(out, ",\"arena_bytes\":");
        sb_int(out, (long long)e->arena_bytes);
        snprintf(buf, sizeof(buf),
                 ",\"rank\":%u,\"targets_mask\":%u,\"quality_delta_bps\":%d,"
                 "\"hw_validated\":%s,\"resident\":%s}",
                 (unsigned)e->rank, (unsigned)e->targets_mask, (int)e->quality_delta_bps,
                 e->hw_validated ? "true" : "false", e->resident ? "true" : "false");
        sb_str(out, buf);
    }
    sb_str(out, "]}");
}
