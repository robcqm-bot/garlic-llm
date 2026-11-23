/* Unit tests for chat/quant_budget.{h,c} (Phase 3, PR-26). */
#include "quant_budget.h"

#include <stdio.h>
#include <string.h>

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        g_checks++;                                                              \
        if (!(cond)) {                                                           \
            g_failed++;                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #cond);                       \
        }                                                                        \
    } while (0)

int main(void) {
    QbConfig cfg;
    QbPlan plan;

    /* 1. Default PS4 1.49 9B configuration: 4510 / 4512 MiB direct used, 2 MiB headroom. */
    qb_default_9b_149(&cfg);
    CHECK(qb_plan(&cfg, &plan) == QB_OK);
    CHECK(plan.fits_budget == 1);
    CHECK(plan.direct_used_bytes == 4510ull * QB_MIB);
    CHECK(plan.headroom_bytes == 2ull * QB_MIB);
    CHECK(plan.q3s_layer_count == 0u);
    CHECK(plan.perf_benchmark_pending == 0);
    CHECK(strcmp(qb_status_str(QB_OK), "ok") == 0);
    CHECK(strcmp(qb_status_str(QB_ERR_VRAM_OVERFLOW), "err-vram-overflow") == 0);

    /* 2. Asking for a 64 MiB LoRA arena on Base PS4 9B without mixed-precision must fail closed! */
    cfg.lora_arena_bytes = 64ull * QB_MIB;
    CHECK(qb_plan(&cfg, &plan) == QB_ERR_VRAM_OVERFLOW);
    CHECK(plan.fits_budget == 0);

    /* 3. Opt-in sensitivity-guided q3s on middle DeltaNet layers (18 MiB saved per layer) recovers 64 MiB LoRA headroom. */
    cfg.allow_q3s_downgrade = 1;
    CHECK(qb_plan(&cfg, &plan) == QB_OK);
    CHECK(plan.fits_budget == 1);
    CHECK(plan.q3s_layer_count == 18u);
    CHECK(plan.q3s_savings_bytes == 18ull * 18ull * QB_MIB);
    CHECK(plan.perf_benchmark_pending == 1);
    CHECK(plan.headroom_bytes >= 64ull * QB_MIB);
    /* Full-attention layers remain protected at q4s. */
    for (uint32_t i = 0u; i < QB_MAX_LAYERS; i++) {
        if ((cfg.full_mask >> i) & 1u) CHECK(plan.layer_quant[i] == QB_QUANT_Q4S);
    }

    /* 4. 8-bit KV at 16384 tokens on 9B without q3s overflows; 4B with 64 MiB arena fits with ample headroom. */
    qb_default_9b_149(&cfg);
    cfg.kv_bits = 8u;
    CHECK(qb_plan(&cfg, &plan) == QB_ERR_VRAM_OVERFLOW);

    qb_default_4b(&cfg);
    CHECK(qb_plan(&cfg, &plan) == QB_OK);
    CHECK(plan.fits_budget == 1);
    CHECK(plan.headroom_bytes > 1500ull * QB_MIB);

    /* 5. Invalid sensitivity (> 1000) and 4B + MTP fail closed. */
    cfg.with_mtp_head = 1;
    CHECK(qb_plan(&cfg, &plan) == QB_ERR_ARG);
    cfg.with_mtp_head = 0;
    cfg.layer_sensitivity[5] = 1001u;
    CHECK(qb_plan(&cfg, &plan) == QB_ERR_SENSITIVITY);

    printf("quant_budget_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
