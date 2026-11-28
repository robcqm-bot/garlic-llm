/* tests/moe_cache_test.c - Host tests for P3-01 MoE expert streaming cache. */
#include <stdio.h>
#include <string.h>

#include "moe_cache.h"

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static MoeCache g_moe;

static void test_init_and_lru_eviction(void)
{
    MoeConfig cfg;
    MoeStats st;
    int hit = 0;
    int s;

    for (s = 0; s >= -5; s--) {
        CHECK(strcmp(moe_status_str(s), "unknown-status") != 0);
    }
    CHECK(strcmp(moe_status_str(-99), "unknown-status") == 0);

    cfg.budget_bytes = 256u;
    cfg.prefetch_step_budget_bytes = 128u;
    cfg.max_slots = MOE_MAX_SLOTS + 1u;
    CHECK(moe_init(&g_moe, &cfg) == MOE_ERR_ARG);

    cfg.max_slots = 4u;
    CHECK(moe_init(&g_moe, &cfg) == MOE_OK);

    CHECK(moe_request_expert(&g_moe, 0u, 1u, 100u, 0, &hit) == MOE_OK && hit == 0);
    CHECK(moe_request_expert(&g_moe, 0u, 2u, 100u, 0, &hit) == MOE_OK && hit == 0);
    CHECK(moe_request_expert(&g_moe, 0u, 1u, 100u, 0, &hit) == MOE_OK && hit == 1);
    /* Expert 2 is now LRU; requesting 100B expert 3 must evict expert 2 */
    CHECK(moe_request_expert(&g_moe, 0u, 3u, 100u, 0, &hit) == MOE_OK && hit == 0);
    CHECK(moe_request_expert(&g_moe, 0u, 1u, 100u, 0, &hit) == MOE_OK && hit == 1);
    CHECK(moe_stats(&g_moe, &st) == MOE_OK);
    CHECK(st.hits == 2u && st.misses == 3u && st.evictions == 1u && st.used_bytes == 200u);
}

static void test_pin_protection_and_atomic_budget_fail(void)
{
    MoeConfig cfg = {200u, 100u, 2u};
    MoeStats st;
    int hit = 0;

    CHECK(moe_init(&g_moe, &cfg) == MOE_OK);
    CHECK(moe_request_expert(&g_moe, 1u, 0u, 100u, 1, &hit) == MOE_OK);
    CHECK(moe_request_expert(&g_moe, 1u, 1u, 100u, 1, &hit) == MOE_OK);
    CHECK(moe_request_expert(&g_moe, 1u, 2u, 100u, 0, &hit) == MOE_ERR_BUDGET);

    /* Pinned experts remain untouched and valid */
    CHECK(moe_request_expert(&g_moe, 1u, 0u, 100u, 0, &hit) == MOE_OK && hit == 1);
    CHECK(moe_request_expert(&g_moe, 1u, 1u, 100u, 0, &hit) == MOE_OK && hit == 1);

    /* Unpin restores evictability */
    CHECK(moe_unpin_expert(&g_moe, 1u, 0u) == MOE_OK);
    CHECK(moe_unpin_expert(&g_moe, 1u, 0u) == MOE_ERR_STATE);
    CHECK(moe_unpin_expert(&g_moe, 9u, 9u) == MOE_ERR_NOT_FOUND);
    CHECK(moe_request_expert(&g_moe, 1u, 2u, 100u, 0, &hit) == MOE_OK && hit == 0);
    CHECK(moe_stats(&g_moe, &st) == MOE_OK);
    CHECK(st.evictions == 1u && st.used_bytes == 200u);
}

static void test_prefetch_dedup_step_budget_and_hits(void)
{
    MoeConfig cfg = {300u, 100u, 4u};
    MoeStats st;
    uint32_t loaded = 0u;
    int hit = 0;

    CHECK(moe_init(&g_moe, &cfg) == MOE_OK);
    CHECK(moe_queue_prefetch(&g_moe, 2u, 1u, 64u) == MOE_OK);
    CHECK(moe_queue_prefetch(&g_moe, 2u, 1u, 64u) == MOE_OK); /* deduped */
    CHECK(moe_queue_prefetch(&g_moe, 2u, 2u, 64u) == MOE_OK);
    CHECK(moe_queue_prefetch(&g_moe, 2u, 3u, 64u) == MOE_OK);

    /* Step budget 100B loads only the first 64B expert (64+64=128 > 100) */
    CHECK(moe_prefetch_step(&g_moe, 4u, &loaded) == MOE_OK && loaded == 1u);
    CHECK(moe_prefetch_step(&g_moe, 4u, &loaded) == MOE_OK && loaded == 1u);
    CHECK(moe_prefetch_step(&g_moe, 4u, &loaded) == MOE_OK && loaded == 1u);

    CHECK(moe_request_expert(&g_moe, 2u, 1u, 64u, 0, &hit) == MOE_OK && hit == 1);
    /* Second hit on same expert does not double-count prefetches_hit */
    CHECK(moe_request_expert(&g_moe, 2u, 1u, 64u, 0, &hit) == MOE_OK && hit == 1);
    CHECK(moe_request_expert(&g_moe, 2u, 2u, 64u, 0, &hit) == MOE_OK && hit == 1);

    CHECK(moe_stats(&g_moe, &st) == MOE_OK);
    CHECK(st.prefetches_queued == 3u);
    CHECK(st.prefetches_issued == 3u);
    CHECK(st.prefetches_hit == 2u);
    CHECK(st.stall_count == 0u);
    CHECK(st.queued_prefetches == 0u);
}

int main(void)
{
    test_init_and_lru_eviction();
    test_pin_protection_and_atomic_budget_fail();
    test_prefetch_dedup_step_budget_and_hits();
    printf("moe_cache_test: %d checks, %d failed\n", g_checks, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
