/*
 * cluster_coord.h - Portable P3-07 heterogeneous PS4 + PS4 Pro cluster planner.
 *
 * Strict C99, zero dynamic allocation. Evaluates live heartbeats and measured RTT
 * overhead before distributing model layers by usable VRAM; automatically falls
 * back to single-node local execution whenever sync overhead or peer health fails.
 */

#ifndef CHAT_CLUSTER_COORD_H
#define CHAT_CLUSTER_COORD_H

#include <stddef.h>
#include <stdint.h>

#define CLUSTER_MAX_NODES   4u
#define CLUSTER_MAX_NODE_ID 32u

typedef enum ClusterStatus {
    CLUSTER_OK = 0,
    CLUSTER_ERR_ARG = -1,
    CLUSTER_ERR_FULL = -2,
    CLUSTER_ERR_EXISTS = -3,
    CLUSTER_ERR_NOT_FOUND = -4,
    CLUSTER_ERR_CAPACITY = -5,
    CLUSTER_ERR_CLOCK = -6
} ClusterStatus;

typedef enum ClusterRole {
    CLUSTER_NODE_PS4_BASE = 0,
    CLUSTER_NODE_PS4_SLIM = 1,
    CLUSTER_NODE_PS4_PRO = 2
} ClusterRole;

typedef enum ClusterPlanMode {
    CLUSTER_MODE_LOCAL_FALLBACK = 0,
    CLUSTER_MODE_DISTRIBUTED = 1
} ClusterPlanMode;

typedef struct ClusterNode {
    char node_id[CLUSTER_MAX_NODE_ID];
    ClusterRole role;
    uint32_t usable_vram_mb;
    uint32_t rtt_ms;
    uint64_t last_seen_ms;
    int is_local;
    int active;
} ClusterNode;

typedef struct ClusterAssignment {
    char node_id[CLUSTER_MAX_NODE_ID];
    uint32_t start_layer;
    uint32_t end_layer;
    uint32_t layer_count;
} ClusterAssignment;

typedef struct ClusterPlan {
    ClusterPlanMode mode;
    uint32_t node_count;
    uint32_t total_layers;
    uint32_t estimated_sync_ms;
    ClusterAssignment nodes[CLUSTER_MAX_NODES];
} ClusterPlan;

typedef struct ClusterCoord {
    ClusterNode nodes[CLUSTER_MAX_NODES];
    uint32_t count;
    uint64_t heartbeat_timeout_ms;
    uint32_t max_sync_overhead_ms;
    int has_clock;
    uint64_t last_ms;
    int initialized;
} ClusterCoord;

const char* cluster_status_str(int status);
int cluster_init(ClusterCoord* c, uint64_t heartbeat_timeout_ms,
                 uint32_t max_sync_overhead_ms);
int cluster_register_node(ClusterCoord* c, const char* node_id, ClusterRole role,
                          uint32_t usable_vram_mb, int is_local, uint64_t now_ms);
int cluster_heartbeat(ClusterCoord* c, const char* node_id, uint64_t now_ms,
                      uint32_t rtt_ms, uint32_t usable_vram_mb);
int cluster_plan_layers(const ClusterCoord* c, uint32_t total_layers,
                        uint32_t layer_vram_mb, uint32_t per_hop_sync_ms,
                        uint64_t now_ms, ClusterPlan* out);

#endif /* CHAT_CLUSTER_COORD_H */
