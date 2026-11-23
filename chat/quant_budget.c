/* quant_budget.c - Adaptive Memory & Mixed-Precision Quantization Planner (Phase 3, PR-26). */
#include "quant_budget.h"

#include <string.h>

const char* qb_status_str(int status) {
    switch (status) {
        case QB_OK:                return "ok";
        case QB_ERR_ARG:           return "err-arg";
        case QB_ERR_VRAM_OVERFLOW: return "err-vram-overflow";
        case QB_ERR_SENSITIVITY:   return "err-sensitivity";
        default:                   return "unknown-status";
    }
}

void qb_default_9b_149(QbConfig* cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->console = QB_CONSOLE_BASE_SLIM;
    cfg->model = QB_MODEL_9B;
    cfg->kv_bits = 4u;
    cfg->kv_context_tokens = 16384u;
    cfg->with_t3_voice = 1;
    cfg->with_mtp_head = 1;
    cfg->lora_arena_bytes = 16ull * QB_MIB;
    cfg->min_reserve_bytes = 2ull * QB_MIB;
    cfg->full_mask = 0x88888888u;
    for (uint32_t i = 0u; i < QB_MAX_LAYERS; i++) {
        /* Early & final layers and full-attention layers marked higher sensitivity by default. */
        uint16_t sens = (i < 4u || i >= 28u) ? 900u : (((cfg->full_mask >> i) & 1u) ? 750u : 450u);
        cfg->layer_sensitivity[i] = sens;
    }
    cfg->max_q3_sensitivity = 500u;
    cfg->protect_full_attn_from_q3 = 1;
    cfg->allow_q3s_downgrade = 0;
}

void qb_default_4b(QbConfig* cfg) {
    if (!cfg) return;
    qb_default_9b_149(cfg);
    cfg->model = QB_MODEL_4B;
    cfg->with_mtp_head = 0;
    cfg->lora_arena_bytes = 64ull * QB_MIB;
    cfg->min_reserve_bytes = 16ull * QB_MIB;
}

int qb_plan(const QbConfig* cfg, QbPlan* out) {
    uint64_t hidden, inter, base_weights, kv_per_16k_4bit;
    uint64_t per_layer_savings, mtp_gross, kv_bytes, t3_bytes, mtp_net;
    uint64_t savings = 0u;
    uint32_t q3_cnt = 0u;
    uint32_t q3_mask = 0u;

    if (!out) return QB_ERR_ARG;
    memset(out, 0, sizeof(*out));
    if (!cfg) return QB_ERR_ARG;
    if ((cfg->kv_bits != 4u && cfg->kv_bits != 8u) || cfg->kv_context_tokens == 0u ||
        cfg->kv_context_tokens > 32768u) {
        return QB_ERR_ARG;
    }
    if (cfg->model == QB_MODEL_4B && cfg->with_mtp_head) return QB_ERR_ARG;
    for (uint32_t i = 0u; i < QB_MAX_LAYERS; i++) {
        if (cfg->layer_sensitivity[i] > 1000u) return QB_ERR_SENSITIVITY;
    }

    out->direct_limit_bytes = (cfg->console == QB_CONSOLE_PRO) ? (5120ull * QB_MIB) : (4512ull * QB_MIB);
    if (cfg->model == QB_MODEL_9B) {
        hidden = 4096ull;
        inter = 12288ull;
        /* Measured PS4 1.49 base 9B region before KV/T3/MTP/LoRA: 3880 MiB (gpu_region + workspace). */
        base_weights = 3880ull * QB_MIB;
        /* Measured 16384-token 4-bit TurboQuant KV = 239 MiB (4119 - 3880). */
        kv_per_16k_4bit = 239ull * QB_MIB;
        mtp_gross = 234ull * QB_MIB;
    } else if (cfg->model == QB_MODEL_4B) {
        hidden = 2560ull;
        inter = 9216ull;
        base_weights = 2259ull * QB_MIB;
        kv_per_16k_4bit = 160ull * QB_MIB;
        mtp_gross = 0u;
    } else {
        return QB_ERR_ARG;
    }

    uint64_t kv_mult = (cfg->kv_bits == 8u) ? 2ull : 1ull;
    kv_bytes = (kv_per_16k_4bit * (uint64_t)cfg->kv_context_tokens * kv_mult) / 16384ull;
    t3_bytes = cfg->with_t3_voice ? (320ull * QB_MIB) : 0u;
    /* On 1.49, voice+MTP borrows half of KV when context >= 16384 (yielding 4494 MiB before LoRA). */
    if (cfg->with_mtp_head) {
        uint64_t lend_offset = (cfg->with_t3_voice && cfg->kv_context_tokens >= 16384u) ? (179ull * QB_MIB) : 0u;
        mtp_net = mtp_gross > lend_offset ? (mtp_gross - lend_offset) : 0u;
    } else {
        mtp_net = 0u;
    }

    /* 1 bit saved per weight element across wgu (2*inter*hidden) + wdown (hidden*inter) = 3*inter*hidden / 8 bytes. */
    per_layer_savings = (3ull * inter * hidden) / 8ull;
    for (uint32_t i = 0u; i < QB_MAX_LAYERS; i++) {
        int is_full = (int)((cfg->full_mask >> i) & 1u);
        int eligible = cfg->allow_q3s_downgrade &&
                       cfg->layer_sensitivity[i] <= cfg->max_q3_sensitivity &&
                       (!cfg->protect_full_attn_from_q3 || !is_full);
        if (eligible) {
            out->layer_quant[i] = QB_QUANT_Q3S;
            q3_cnt++;
            q3_mask |= (1u << i);
            savings += per_layer_savings;
        } else {
            out->layer_quant[i] = QB_QUANT_Q4S;
        }
    }

    uint64_t gross = base_weights + kv_bytes + t3_bytes + mtp_net + cfg->lora_arena_bytes;
    uint64_t net_used = gross > savings ? (gross - savings) : 0u;

    out->base_weights_bytes = base_weights;
    out->kv_cache_bytes = kv_bytes;
    out->voice_t3_bytes = t3_bytes;
    out->mtp_net_bytes = mtp_net;
    out->lora_arena_bytes = cfg->lora_arena_bytes;
    out->q3s_savings_bytes = savings;
    out->direct_used_bytes = net_used;
    out->q3s_layer_count = q3_cnt;
    out->q3s_layer_mask = q3_mask;
    out->perf_benchmark_pending = q3_cnt > 0u ? 1 : 0;

    if (net_used > out->direct_limit_bytes ||
        (out->direct_limit_bytes - net_used) < cfg->min_reserve_bytes) {
        out->headroom_bytes = net_used <= out->direct_limit_bytes ? (out->direct_limit_bytes - net_used) : 0u;
        out->fits_budget = 0;
        return QB_ERR_VRAM_OVERFLOW;
    }
    out->headroom_bytes = out->direct_limit_bytes - net_used;
    out->fits_budget = 1;
    return QB_OK;
}
