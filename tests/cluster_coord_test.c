/* tests/cluster_coord_test.c - Host tests for P3-07 PS4 cluster layer planner. */
#include <stdio.h>
#include <string.h>

#include "cluster_coord.h"

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static ClusterCoord g_cc;

static void test_distributed_and_fallback_plans(void)
{
    ClusterPlan plan;
    int s;

    for (s = 0; s >= -6; s--) {
        CHECK(strcmp(cluster_status_str(s), "unknown-status") != 0);
    }
    CHECK(strcmp(cluster_status_str(-99), "unknown-status") == 0);

    CHECK(cluster_init(&g_cc, 5000u, 25u) == CLUSTER_OK);
    CHECK(cluster_register_node(&g_cc, "ps4_pro_local", CLUSTER_NODE_PS4_PRO, 4096u, 1, 1000u) == CLUSTER_OK);
    CHECK(cluster_register_node(&g_cc, "ps4_slim_peer", CLUSTER_NODE_PS4_SLIM, 2048u, 0, 1000u) == CLUSTER_OK);
    CHECK(cluster_register_node(&g_cc, "dup_local", CLUSTER_NODE_PS4_BASE, 2048u, 1, 1000u) == CLUSTER_ERR_EXISTS);

    /* Healthy peers within RTT/sync budget distribute layers by VRAM (4096 vs 2048 -> ~2:1) */
    CHECK(cluster_heartbeat(&g_cc, "ps4_slim_peer", 1500u, 4u, 2048u) == CLUSTER_OK);
    CHECK(cluster_plan_layers(&g_cc, 30u, 128u, 5u, 1600u, &plan) == CLUSTER_OK);
    CHECK(plan.mode == CLUSTER_MODE_DISTRIBUTED);
    CHECK(plan.node_count == 2u && plan.total_layers == 30u);
    CHECK(plan.nodes[0].layer_count + plan.nodes[1].layer_count == 30u);
    CHECK(plan.nodes[0].layer_count == 20u && plan.nodes[1].layer_count == 10u);
    CHECK(plan.nodes[0].end_layer == plan.nodes[1].start_layer);

    /* Excessive RTT overhead triggers safe local fallback */
    CHECK(cluster_heartbeat(&g_cc, "ps4_slim_peer", 1700u, 40u, 2048u) == CLUSTER_OK);
    CHECK(cluster_plan_layers(&g_cc, 30u, 128u, 5u, 1800u, &plan) == CLUSTER_OK);
    CHECK(plan.mode == CLUSTER_MODE_LOCAL_FALLBACK);
    CHECK(plan.node_count == 1u && plan.nodes[0].layer_count == 30u);

    /* If local node alone lacks VRAM while peer has excessive RTT -> CLUSTER_ERR_CAPACITY */
    CHECK(cluster_plan_layers(&g_cc, 40u, 128u, 5u, 1800u, &plan) == CLUSTER_ERR_CAPACITY);

    /* Recover low RTT -> distributed fits 40 layers across 6144 MiB (48 max layers) */
    CHECK(cluster_heartbeat(&g_cc, "ps4_slim_peer", 2000u, 3u, 2048u) == CLUSTER_OK);
    CHECK(cluster_plan_layers(&g_cc, 40u, 128u, 5u, 2100u, &plan) == CLUSTER_OK);
    CHECK(plan.mode == CLUSTER_MODE_DISTRIBUTED && plan.nodes[0].layer_count + plan.nodes[1].layer_count == 40u);

    /* Stale peer beyond 5000ms timeout falls back locally */
    CHECK(cluster_heartbeat(&g_cc, "ps4_pro_local", 9000u, 0u, 4096u) == CLUSTER_OK);
    CHECK(cluster_plan_layers(&g_cc, 24u, 128u, 5u, 9100u, &plan) == CLUSTER_OK);
    CHECK(plan.mode == CLUSTER_MODE_LOCAL_FALLBACK);
}

int main(void)
{
    test_distributed_and_fallback_plans();
    printf("cluster_coord_test: %d checks, %d failed\n", g_checks, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
