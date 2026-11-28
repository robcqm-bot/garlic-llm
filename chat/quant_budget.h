/*
 * quant_budget.h - Adaptive Memory & Mixed-Precision Quantization Planner (Phase 3, PR-26).
 *
 * Strict C99, zero dynamic allocation. Models PS4 shared-RAM direct VRAM pools (4512 MiB
 * measured on PS4 Base/Slim 1.49), KV cache bits/context, voice+MTP allocations, LoRA arena,
 * and per-layer sensitivity-guided q4s vs q3s mixed-precision assignments. Fails closed when
 * direct headroom drops below min_reserve_bytes.
 */

#ifndef CHAT_QUANT_BUDGET_H
#define CHAT_QUANT_BUDGET_H

#include <stddef.h>
#include <stdint.h>

#define QB_MAX_LAYERS 32u
#define QB_MIB        (1024ull * 1024ull)

typedef enum QbStatus {
    QB_OK = 0,
    QB_ERR_ARG = -1,
    QB_ERR_VRAM_OVERFLOW = -2,
    QB_ERR_SENSITIVITY = -3
} QbStatus;

typedef enum QbConsoleKind {
    QB_CONSOLE_BASE_SLIM = 0,
    QB_CONSOLE_PRO = 1
} QbConsoleKind;

typedef enum QbModelKind {
    QB_MODEL_9B = 0,
    QB_MODEL_4B = 1
} QbModelKind;

typedef enum QbLayerQuant {
    QB_QUANT_Q4S = 4,
    QB_QUANT_Q3S = 3
} QbLayerQuant;

typedef struct QbConfig {
    QbConsoleKind console;
    QbModelKind model;
    uint32_t kv_bits;              /* 4 (TurboQuant 4-bit) or 8 */
    uint32_t kv_context_tokens;    /* e.g. 8192 or 16384 */
    int with_t3_voice;             /* Chatterbox T3 (320 MiB direct on 9B/4B) */
    int with_mtp_head;             /* Speculative MTP head (234 MiB on 9B; refused on 4B) */
    uint64_t lora_arena_bytes;     /* e.g. 16 MiB or 64 MiB */
    uint64_t min_reserve_bytes;    /* fail-closed safety floor (e.g. 2 MiB) */
    uint32_t full_mask;            /* bitmask of full-attention layers */
    uint16_t layer_sensitivity[QB_MAX_LAYERS]; /* 0..1000; higher = more sensitive */
    uint16_t max_q3_sensitivity;   /* layers <= threshold may downgrade wgu+wdown to q3s */
    int protect_full_attn_from_q3; /* keep full-attention layers at q4s */
    int allow_q3s_downgrade;       /* opt-in mixed precision; requires benchmark gate on PS4 */
} QbConfig;

typedef struct QbPlan {
    uint64_t direct_limit_bytes;
    uint64_t base_weights_bytes;
    uint64_t kv_cache_bytes;
    uint64_t voice_t3_bytes;
    uint64_t mtp_net_bytes;
    uint64_t lora_arena_bytes;
    uint64_t q3s_savings_bytes;
    uint64_t direct_used_bytes;
    uint64_t headroom_bytes;
    uint32_t q3s_layer_count;
    uint32_t q3s_layer_mask;
    QbLayerQuant layer_quant[QB_MAX_LAYERS];
    int fits_budget;
    int perf_benchmark_pending;    /* always 1 when q3s layers > 0 until PS4 kernel timed */
} QbPlan;

const char* qb_status_str(int status);
void qb_default_9b_149(QbConfig* cfg);
void qb_default_4b(QbConfig* cfg);
int qb_plan(const QbConfig* cfg, QbPlan* out);

#endif /* CHAT_QUANT_BUDGET_H */
