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

static int jnode_copy_str(const JNode* pool, int obj, const char* key, char* dst, size_t cap) {
    int n = json_get(pool, obj, key);
    if (n < 0 || pool[n].type != J_STR || pool[n].slen == 0u || pool[n].slen >= cap) return 0;
    if (memchr(pool[n].s, '\\', pool[n].slen) != NULL) return 0;
    memcpy(dst, pool[n].s, pool[n].slen);
    dst[pool[n].slen] = '\0';
    return 1;
}

static int jnode_read_u32(const JNode* pool, int obj, const char* key, uint32_t* out) {
    int n = json_get(pool, obj, key);
    if (n < 0 || pool[n].type != J_NUM) return 0;
    double v = pool[n].num;
    if (!(v >= 0.0 && v <= (double)UINT32_MAX)) return 0;
    uint32_t u = (uint32_t)v;
    if ((double)u != v) return 0;
    *out = u;
    return 1;
}

static int jnode_read_u64(const JNode* pool, int obj, const char* key, uint64_t* out) {
    int n = json_get(pool, obj, key);
    if (n < 0 || pool[n].type != J_NUM) return 0;
    double v = pool[n].num;
    if (!(v >= 0.0 && v <= 9007199254740991.0)) return 0;
    uint64_t u = (uint64_t)v;
    if ((double)u != v) return 0;
    *out = u;
    return 1;
}

static int jnode_read_i32_opt(const JNode* pool, int obj, const char* key, int32_t def_val, int32_t* out) {
    int n = json_get(pool, obj, key);
    if (n < 0) {
        *out = def_val;
        return 1;
    }
    if (pool[n].type != J_NUM) return 0;
    double v = pool[n].num;
    if (!(v >= -1000000.0 && v <= 1000000.0)) return 0;
    int32_t iv = (int32_t)v;
    if ((double)iv != v) return 0;
    *out = iv;
    return 1;
}

static uint32_t module_bit_from_slice(const char* s, size_t n) {
    if (n == 3u && memcmp(s, "wgu", 3u) == 0) return CAP_MOD_WGU;
    if (n == 5u && memcmp(s, "wdown", 5u) == 0) return CAP_MOD_WDOWN;
    if (n == 2u && memcmp(s, "wo", 2u) == 0) return CAP_MOD_WO;
    if (n == 4u && memcmp(s, "wout", 4u) == 0) return CAP_MOD_WOUT;
    if (n == 4u && memcmp(s, "wqkv", 4u) == 0) return CAP_MOD_WQKV;
    if (n == 4u && memcmp(s, "w_in", 4u) == 0) return CAP_MOD_WIN;
    return 0u;
}

static int parse_expert_item(const JNode* pool, int item, ExpertEntry* out) {
    memset(out, 0, sizeof(*out));
    if (!jnode_copy_str(pool, item, "name", out->name, sizeof(out->name))) return 0;
    int dom = json_get(pool, item, "domain");
    if (dom < 0) {
        snprintf(out->domain, sizeof(out->domain), "%s", "general");
    } else if (!jnode_copy_str(pool, item, "domain", out->domain, sizeof(out->domain))) {
        return 0;
    }

    int fp = json_get(pool, item, "fingerprint");
    if (fp < 0 || pool[fp].type != J_OBJ) return 0;
    if (!jnode_copy_str(pool, fp, "arch", out->fingerprint.arch, sizeof(out->fingerprint.arch))) return 0;
    if (!jnode_read_u32(pool, fp, "layers", &out->fingerprint.layers) ||
        !jnode_read_u32(pool, fp, "hidden", &out->fingerprint.hidden) ||
        !jnode_read_u32(pool, fp, "inter", &out->fingerprint.inter) ||
        !jnode_read_u32(pool, fp, "heads", &out->fingerprint.heads) ||
        !jnode_read_u32(pool, fp, "kv_heads", &out->fingerprint.kv_heads) ||
        !jnode_read_u32(pool, fp, "head_dim", &out->fingerprint.head_dim) ||
        !jnode_read_u32(pool, fp, "vocab", &out->fingerprint.vocab) ||
        !jnode_read_u32(pool, fp, "rope_dim", &out->fingerprint.rope_dim)) {
        return 0;
    }

    if (!jnode_read_u64(pool, item, "size_bytes", &out->size_bytes)) return 0;
    if (!jnode_copy_str(pool, item, "sha256", out->sha256, sizeof(out->sha256))) return 0;
    if (!jnode_read_i32_opt(pool, item, "quality_delta_bps", 0, &out->quality_delta_bps)) return 0;

    int hw = json_get(pool, item, "hw_validated");
    if (hw >= 0) {
        if (pool[hw].type == J_BOOL) out->hw_validated = pool[hw].b ? 1 : 0;
        else if (pool[hw].type == J_NUM && (pool[hw].num == 0.0 || pool[hw].num == 1.0)) out->hw_validated = (int)pool[hw].num;
        else return 0;
    }

    int targets = json_get(pool, item, "targets");
    if (targets >= 0) {
        if (pool[targets].type != J_ARR || pool[targets].first < 0) return 0;
        uint32_t mask = 0u, max_rank = 0u;
        for (int t = pool[targets].first; t >= 0; t = pool[t].next) {
            if (pool[t].type != J_OBJ) return 0;
            int m = json_get(pool, t, "module");
            if (m < 0 || pool[m].type != J_STR) return 0;
            uint32_t bit = module_bit_from_slice(pool[m].s, pool[m].slen);
            if (bit == 0u) return 0;
            uint32_t r = 0u;
            if (!jnode_read_u32(pool, t, "rank", &r) || r == 0u || r > LORA_MAX_RANK) return 0;
            mask |= bit;
            if (r > max_rank) max_rank = r;
        }
        out->targets_mask = mask;
        out->rank = max_rank;
    } else {
        if (!jnode_read_u32(pool, item, "targets_mask", &out->targets_mask)) return 0;
        if (!jnode_read_u32(pool, item, "rank", &out->rank)) return 0;
    }
    return 1;
}

int expert_catalog_load_json(ExpertCatalog* cat, const char* json, size_t len,
                             JNode* pool, int max_nodes,
                             uint32_t* out_loaded, uint32_t* out_rejected) {
    if (out_loaded) *out_loaded = 0u;
    if (out_rejected) *out_rejected = 0u;
    if (!cat || !cat->initialized || !json || len == 0u || !pool || max_nodes <= 0) return ECAT_ERR_ARG;

    int root = json_parse(json, len, pool, max_nodes);
    if (root < 0 || pool[root].type != J_OBJ) return ECAT_ERR_ARG;
    int arr = json_get(pool, root, "experts");
    if (arr < 0 || pool[arr].type != J_ARR) return ECAT_ERR_ARG;

    uint32_t loaded = 0u, rejected = 0u;
    ExpertEntry entry;
    for (int item = pool[arr].first; item >= 0; item = pool[item].next) {
        if (pool[item].type != J_OBJ || !parse_expert_item(pool, item, &entry)) {
            rejected++;
            continue;
        }
        if (expert_catalog_register(cat, &entry) == ECAT_OK) loaded++;
        else rejected++;
    }
    if (out_loaded) *out_loaded = loaded;
    if (out_rejected) *out_rejected = rejected;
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
