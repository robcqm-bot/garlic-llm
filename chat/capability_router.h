/*
 * capability_router.h - Portable Garlic Adaptive Runtime capability & LoRA router (PR-23).
 *
 * Strict C99, zero dynamic allocation. Separates base inference, validated LoRA
 * experts (bounded by runtime arch + arena + supported fused modules per PEFT census),
 * hybrid RAG, and tool advisories (never granting execution permission on its own).
 */

#ifndef CHAT_CAPABILITY_ROUTER_H
#define CHAT_CAPABILITY_ROUTER_H

#include <stddef.h>
#include <stdint.h>

#define CAP_MAX_EXPERTS      16u
#define CAP_MAX_NAME         48u
#define CAP_MAX_DOMAIN       32u
#define CAP_LORA_MAX_BIN     (64u << 20)
#define CAP_LORA_MAX_RANK    64u

/* Supported fused delta target classes matching chat/lora.h:48. */
#define CAP_MOD_WGU   (1u << 0)
#define CAP_MOD_WDOWN (1u << 1)
#define CAP_MOD_WO    (1u << 2)
#define CAP_MOD_WOUT  (1u << 3)
#define CAP_MOD_WQKV  (1u << 4)
#define CAP_MOD_WIN   (1u << 5)
#define CAP_MOD_VALID_MASK 0x3Fu

typedef enum CapStatus {
    CAP_OK = 0,
    CAP_ERR_ARG = -1,
    CAP_ERR_FULL = -2,
    CAP_ERR_EXISTS = -3,
    CAP_ERR_NOT_FOUND = -4,
    CAP_ERR_BASE_MISMATCH = -5,
    CAP_ERR_ARENA_BUDGET = -6,
    CAP_ERR_UNSUPPORTED = -7
} CapStatus;

typedef enum CapRouteKind {
    ROUTE_BASE = 0,
    ROUTE_LORA_EXPERT = 1,
    ROUTE_HYBRID_RAG = 2,
    ROUTE_TOOL_ADVISORY = 3
} CapRouteKind;

typedef struct CapRuntimeProfile {
    char base_arch[16];            /* e.g. "PMQ5" or "PMDL" */
    uint64_t arena_budget_bytes;   /* 16 MiB (9B) or 64 MiB (4B) */
    uint32_t supported_mod_mask;   /* modules present in loaded engine */
} CapRuntimeProfile;

typedef struct CapExpertSpec {
    char name[CAP_MAX_NAME];
    char domain[CAP_MAX_DOMAIN];
    char base_arch[16];
    uint64_t bin_bytes;
    uint64_t arena_bytes;
    uint32_t rank;
    uint32_t target_mod_mask;
    int has_unsupported_modules;   /* split in_proj_*, regex, etc. */
    uint32_t priority;
    int enabled;
} CapExpertSpec;

typedef struct CapRouteReq {
    const char* domain;
    int needs_memory_rag;
    int suggests_tool_call;
    uint64_t max_latency_ms;
} CapRouteReq;

typedef struct CapRouteDecision {
    CapRouteKind kind;
    char expert_name[CAP_MAX_NAME];
    int requires_firewall_gate;
    int requires_rag_lookup;
    int fell_back_to_base;
} CapRouteDecision;

typedef struct CapabilityRouter {
    CapRuntimeProfile runtime;
    CapExpertSpec experts[CAP_MAX_EXPERTS];
    uint32_t count;
    uint64_t routed_base;
    uint64_t routed_lora;
    uint64_t routed_rag;
    uint64_t routed_tool;
    uint64_t rejected_registrations;
    int initialized;
} CapabilityRouter;

const char* cap_status_str(int status);
const char* cap_route_kind_str(CapRouteKind kind);
int cap_router_init(CapabilityRouter* r, const CapRuntimeProfile* rt);
int cap_register_expert(CapabilityRouter* r, const CapExpertSpec* spec);
int cap_set_expert_enabled(CapabilityRouter* r, const char* name, int enabled);
int cap_route(CapabilityRouter* r, const CapRouteReq* req, CapRouteDecision* out);

#endif /* CHAT_CAPABILITY_ROUTER_H */
