/* Unit tests for chat/expert_catalog.{h,c} (Phase 4, PR-25). */
#include "expert_catalog.h"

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

static LoraModelInfo make_9b_model(void) {
    LoraModelInfo m;
    memset(&m, 0, sizeof(m));
    snprintf(m.arch, sizeof(m.arch), "%s", "PMQ5");
    m.layers = 32u;
    m.hidden = 4096u;
    m.inter = 12288u;
    m.heads = 16u;
    m.kv_heads = 4u;
    m.head_dim = 256u;
    m.vocab = 248070u;
    m.rope_dim = 64u;
    return m;
}

static ExpertEntry make_entry(const char* name, const char* domain, LoraModelInfo model,
                              uint64_t size_bytes, uint32_t rank, uint32_t mask,
                              int32_t qbps, int hw_ok) {
    ExpertEntry e;
    memset(&e, 0, sizeof(e));
    snprintf(e.name, sizeof(e.name), "%s", name);
    snprintf(e.domain, sizeof(e.domain), "%s", domain);
    e.fingerprint = model;
    e.size_bytes = size_bytes;
    memset(e.sha256, 'a', 64u);
    e.sha256[64] = '\0';
    e.rank = rank;
    e.targets_mask = mask;
    e.quality_delta_bps = qbps;
    e.hw_validated = hw_ok;
    return e;
}

int main(void) {
    LoraModelInfo m9 = make_9b_model();
    LoraModelInfo m4 = m9;
    m4.hidden = 2560u;

    ExpertCatalog cat;
    CHECK(expert_catalog_init(&cat, &m9, 16u << 20) == ECAT_OK);
    CHECK(strcmp(expert_catalog_status_str(ECAT_OK), "ok") == 0);
    CHECK(strcmp(expert_catalog_status_str(ECAT_ERR_MODEL_MISMATCH), "err-model-mismatch") == 0);
    CHECK(strcmp(expert_catalog_status_str(-999), "unknown-status") == 0);

    ExpertCatalog bad_cat;
    CHECK(expert_catalog_init(&bad_cat, &m9, 0u) == ECAT_ERR_ARG);
    CHECK(expert_catalog_init(&bad_cat, &m9, (uint64_t)LORA_MAX_BIN + 1u) == ECAT_ERR_ARG);

    /* Register 3 experts fitting within 16 MiB and 1 larger disk entry (24 MiB) + rejected mismatched entry. */
    ExpertEntry e_chart = make_entry("chart-qa-real", "chart", m9, 13107360u, 16u, CAP_MOD_WQKV | CAP_MOD_WO, 250, 1);
    ExpertEntry e_code_a = make_entry("code-r8-attn", "code", m9, 6u << 20, 8u, CAP_MOD_WQKV | CAP_MOD_WO, 120, 1);
    ExpertEntry e_code_b = make_entry("code-r4-attn", "code", m9, 3u << 20, 4u, CAP_MOD_WQKV | CAP_MOD_WO, 400, 0);
    ExpertEntry e_code_best = make_entry("code-r16-attn", "code", m9, 9u << 20, 16u, CAP_MOD_WQKV | CAP_MOD_WO, 350, 1);
    ExpertEntry e_big = make_entry("big-wdown-24m", "math", m9, 24u << 20, 16u, CAP_MOD_WDOWN, 600, 0);
    ExpertEntry e_4b = make_entry("wrong-4b", "code", m4, 4u << 20, 8u, CAP_MOD_WQKV, 100, 0);
    ExpertEntry e_badsha = make_entry("bad-sha", "code", m9, 4u << 20, 8u, CAP_MOD_WQKV, 100, 0);
    e_badsha.sha256[3] = 'Z';

    CHECK(expert_catalog_register(&cat, &e_chart) == ECAT_OK);
    CHECK(expert_catalog_register(&cat, &e_chart) == ECAT_ERR_EXISTS);
    CHECK(expert_catalog_register(&cat, &e_4b) == ECAT_ERR_MODEL_MISMATCH);
    CHECK(expert_catalog_register(&cat, &e_badsha) == ECAT_ERR_INVALID_SHA);
    CHECK(expert_catalog_register(&cat, &e_code_a) == ECAT_OK);
    CHECK(expert_catalog_register(&cat, &e_code_b) == ECAT_OK);
    CHECK(expert_catalog_register(&cat, &e_code_best) == ECAT_OK);
    CHECK(expert_catalog_register(&cat, &e_big) == ECAT_OK);
    CHECK(cat.count == 5u);
    CHECK(cat.entries[0].arena_bytes == 13107456u);

    /* Select best code expert: hw_validated beats non-validated; among hw_validated, higher quality wins. */
    uint32_t sel = 99u;
    CHECK(expert_catalog_select(&cat, "code", 0, 0, 0u, &sel) == ECAT_OK);
    CHECK(sel == 3u); /* code-r16-attn */
    CHECK(expert_catalog_select(&cat, "code", 1, 200, 8u << 20, &sel) == ECAT_ERR_NOT_FOUND);
    CHECK(expert_catalog_select(&cat, "math", 0, 0, 0u, &sel) == ECAT_ERR_NOT_FOUND); /* 24 MiB > 16 MiB arena */

    /* Mark code-r8-attn (6 MiB) and code-r4-attn (3 MiB) resident, total 9 MiB <= 16 MiB. */
    CHECK(expert_catalog_mark_used(&cat, "code-r8-attn", 1) == ECAT_OK);
    CHECK(expert_catalog_mark_used(&cat, "code-r4-attn", 1) == ECAT_OK);
    /* Touch code-r8-attn so code-r4-attn becomes oldest LRU. */
    CHECK(expert_catalog_mark_used(&cat, "code-r8-attn", 1) == ECAT_OK);

    /* Loading code-r16-attn (9 MiB) needs 9 + 9 = 18 MiB -> must evict code-r4-attn (3 MiB), leaving 6 + 9 = 15 MiB. */
    uint32_t evict[EXPERT_CATALOG_MAX];
    uint32_t nevict = 0u;
    uint64_t after_bytes = 0u;
    CHECK(expert_catalog_plan_swap(&cat, "code-r16-attn", evict, &nevict, &after_bytes) == ECAT_OK);
    CHECK(nevict == 1u && evict[0] == 2u); /* index 2 = code-r4-attn */
    CHECK(after_bytes == ((6u + 9u) << 20));

    /* Loading chart-qa-real (13.1 MiB) needs evicting BOTH resident experts -> 13107456 B <= 16 MiB. */
    CHECK(expert_catalog_plan_swap(&cat, "chart-qa-real", evict, &nevict, &after_bytes) == ECAT_OK);
    CHECK(nevict == 2u && evict[0] == 2u && evict[1] == 1u);
    CHECK(after_bytes == 13107456u);

    /* Big 24 MiB entry exceeds 16 MiB arena budget and fails closed on swap plan. */
    CHECK(expert_catalog_plan_swap(&cat, "big-wdown-24m", evict, &nevict, &after_bytes) == ECAT_ERR_BUDGET);

    Sb json_sb;
    sb_init(&json_sb);
    expert_catalog_json(&cat, &json_sb);
    CHECK(!json_sb.oom && json_sb.p != NULL);
    CHECK(strstr(json_sb.p, "\"chart-qa-real\"") != NULL);
    CHECK(strstr(json_sb.p, "\"arena_budget\":16777216") != NULL);
    sb_free(&json_sb);

    printf("expert_catalog_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
