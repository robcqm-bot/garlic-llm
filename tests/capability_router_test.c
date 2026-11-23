/* tests/capability_router_test.c - Host tests for Garlic Adaptive Runtime router (PR-23). */
#include <stdio.h>
#include <string.h>

#include "capability_router.h"

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static CapabilityRouter g_rt;

static void test_census_rejections_and_three_experts(void)
{
    CapRuntimeProfile rt;
    CapExpertSpec e;
    CapRouteReq req;
    CapRouteDecision dec;
    int s;

    for (s = 0; s >= -7; s--) {
        CHECK(strcmp(cap_status_str(s), "unknown-status") != 0);
    }
    CHECK(strcmp(cap_status_str(-99), "unknown-status") == 0);
    for (s = 0; s <= 3; s++) {
        CHECK(strcmp(cap_route_kind_str((CapRouteKind)s), "unknown-route") != 0);
    }

    memset(&rt, 0, sizeof(rt));
    strcpy(rt.base_arch, "PMQ5");
    rt.arena_budget_bytes = 16u << 20; /* 9B production arena = 16 MiB */
    rt.supported_mod_mask = CAP_MOD_WGU | CAP_MOD_WDOWN | CAP_MOD_WO;
    CHECK(cap_router_init(&g_rt, &rt) == CAP_OK);

    /* Reject wrong base arch (e.g. Qwen3.8-27B or 4B mismatch) */
    memset(&e, 0, sizeof(e));
    strcpy(e.name, "clef_wrong_base");
    strcpy(e.domain, "ocr");
    strcpy(e.base_arch, "PMDL");
    e.bin_bytes = 8u << 20;
    e.arena_bytes = 8u << 20;
    e.rank = 16u;
    e.target_mod_mask = CAP_MOD_WO;
    e.enabled = 1;
    CHECK(cap_register_expert(&g_rt, &e) == CAP_ERR_BASE_MISMATCH);

    /* Reject unsupported in_proj_* / regex module (PEFT census failure mode) */
    strcpy(e.base_arch, "PMQ5");
    strcpy(e.name, "inproj_unsupported");
    e.has_unsupported_modules = 1;
    CHECK(cap_register_expert(&g_rt, &e) == CAP_ERR_UNSUPPORTED);
    e.has_unsupported_modules = 0;

    /* Reject over-arena size (e.g. 88 MB plan vs 16 MiB arena) */
    strcpy(e.name, "over_arena");
    e.bin_bytes = 20u << 20;
    e.arena_bytes = 88u << 20;
    CHECK(cap_register_expert(&g_rt, &e) == CAP_ERR_ARENA_BUDGET);

    /* Register three compatible specialists within 16 MiB arena */
    strcpy(e.name, "chart_qa");
    strcpy(e.domain, "chart");
    e.bin_bytes = 13107360u;
    e.arena_bytes = 13107456u;
    e.priority = 10u;
    CHECK(cap_register_expert(&g_rt, &e) == CAP_OK);

    strcpy(e.name, "py_helper");
    strcpy(e.domain, "code");
    e.priority = 20u;
    CHECK(cap_register_expert(&g_rt, &e) == CAP_OK);

    strcpy(e.name, "es_voice");
    strcpy(e.domain, "voice");
    e.priority = 15u;
    CHECK(cap_register_expert(&g_rt, &e) == CAP_OK);

    /* Route separation: LoRA vs RAG vs Tool Advisory vs Base fallback */
    memset(&req, 0, sizeof(req));
    req.domain = "chart";
    CHECK(cap_route(&g_rt, &req, &dec) == CAP_OK);
    CHECK(dec.kind == ROUTE_LORA_EXPERT && strcmp(dec.expert_name, "chart_qa") == 0);

    req.suggests_tool_call = 1;
    CHECK(cap_route(&g_rt, &req, &dec) == CAP_OK);
    CHECK(dec.kind == ROUTE_TOOL_ADVISORY && dec.requires_firewall_gate == 1);

    req.suggests_tool_call = 0;
    req.needs_memory_rag = 1;
    CHECK(cap_route(&g_rt, &req, &dec) == CAP_OK);
    CHECK(dec.kind == ROUTE_HYBRID_RAG && dec.requires_rag_lookup == 1);

    req.needs_memory_rag = 0;
    req.domain = "math_unknown";
    CHECK(cap_route(&g_rt, &req, &dec) == CAP_OK);
    CHECK(dec.kind == ROUTE_BASE && dec.fell_back_to_base == 1);

    /* Disabling specialist triggers base fallback */
    CHECK(cap_set_expert_enabled(&g_rt, "chart_qa", 0) == CAP_OK);
    req.domain = "chart";
    CHECK(cap_route(&g_rt, &req, &dec) == CAP_OK && dec.kind == ROUTE_BASE);
    CHECK(g_rt.rejected_registrations == 3u);
}

int main(void)
{
    test_census_rejections_and_three_experts();
    printf("capability_router_test: %d checks, %d failed\n", g_checks, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
