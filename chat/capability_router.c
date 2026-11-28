/* capability_router.c - Portable Garlic Adaptive Runtime capability & LoRA router. */
#include "capability_router.h"

#include <string.h>

static int valid_ident(const char* s, size_t max_buf)
{
    size_t n = 0u;
    if (!s) { return 0; }
    while (s[n] != '\0') {
        char c = s[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) {
            return 0;
        }
        n++;
        if (n >= max_buf) { return 0; }
    }
    return n > 0u;
}

const char* cap_status_str(int status)
{
    switch (status) {
        case CAP_OK:                return "ok";
        case CAP_ERR_ARG:           return "err-arg";
        case CAP_ERR_FULL:          return "err-full";
        case CAP_ERR_EXISTS:        return "err-exists";
        case CAP_ERR_NOT_FOUND:     return "err-not-found";
        case CAP_ERR_BASE_MISMATCH: return "err-base-mismatch";
        case CAP_ERR_ARENA_BUDGET:  return "err-arena-budget";
        case CAP_ERR_UNSUPPORTED:   return "err-unsupported";
        default:                    return "unknown-status";
    }
}

const char* cap_route_kind_str(CapRouteKind kind)
{
    switch ((int)kind) {
        case ROUTE_BASE:          return "base";
        case ROUTE_LORA_EXPERT:   return "lora-expert";
        case ROUTE_HYBRID_RAG:    return "hybrid-rag";
        case ROUTE_TOOL_ADVISORY: return "tool-advisory";
        default:                  return "unknown-route";
    }
}

int cap_router_init(CapabilityRouter* r, const CapRuntimeProfile* rt)
{
    if (!r || !rt) { return CAP_ERR_ARG; }
    if (!valid_ident(rt->base_arch, sizeof(rt->base_arch)) ||
        rt->arena_budget_bytes == 0u ||
        (rt->supported_mod_mask & CAP_MOD_VALID_MASK) == 0u) {
        return CAP_ERR_ARG;
    }
    memset(r, 0, sizeof(*r));
    r->runtime = *rt;
    r->runtime.supported_mod_mask &= CAP_MOD_VALID_MASK;
    r->initialized = 1;
    return CAP_OK;
}

int cap_register_expert(CapabilityRouter* r, const CapExpertSpec* spec)
{
    if (!r || !r->initialized || !spec) { return CAP_ERR_ARG; }
    if (!valid_ident(spec->name, CAP_MAX_NAME) ||
        !valid_ident(spec->domain, CAP_MAX_DOMAIN) ||
        !valid_ident(spec->base_arch, sizeof(spec->base_arch))) {
        return CAP_ERR_ARG;
    }
    if (strcmp(spec->base_arch, r->runtime.base_arch) != 0) {
        r->rejected_registrations++;
        return CAP_ERR_BASE_MISMATCH;
    }
    if (spec->has_unsupported_modules || spec->rank == 0u ||
        spec->rank > CAP_LORA_MAX_RANK || spec->target_mod_mask == 0u ||
        (spec->target_mod_mask & ~r->runtime.supported_mod_mask) != 0u) {
        r->rejected_registrations++;
        return CAP_ERR_UNSUPPORTED;
    }
    if (spec->bin_bytes == 0u || spec->bin_bytes > (uint64_t)CAP_LORA_MAX_BIN ||
        spec->arena_bytes == 0u ||
        spec->arena_bytes > r->runtime.arena_budget_bytes) {
        r->rejected_registrations++;
        return CAP_ERR_ARENA_BUDGET;
    }
    for (uint32_t i = 0u; i < r->count; i++) {
        if (strcmp(r->experts[i].name, spec->name) == 0) {
            return CAP_ERR_EXISTS;
        }
    }
    if (r->count >= CAP_MAX_EXPERTS) { return CAP_ERR_FULL; }
    r->experts[r->count] = *spec;
    r->experts[r->count].enabled = spec->enabled ? 1 : 0;
    r->count++;
    return CAP_OK;
}

int cap_set_expert_enabled(CapabilityRouter* r, const char* name, int enabled)
{
    if (!r || !r->initialized || !valid_ident(name, CAP_MAX_NAME)) {
        return CAP_ERR_ARG;
    }
    for (uint32_t i = 0u; i < r->count; i++) {
        if (strcmp(r->experts[i].name, name) == 0) {
            r->experts[i].enabled = enabled ? 1 : 0;
            return CAP_OK;
        }
    }
    return CAP_ERR_NOT_FOUND;
}

int cap_route(CapabilityRouter* r, const CapRouteReq* req, CapRouteDecision* out)
{
    const CapExpertSpec* best = NULL;

    if (out) { memset(out, 0, sizeof(*out)); }
    if (!r || !r->initialized || !req || !out) { return CAP_ERR_ARG; }

    /* Rule: Tool calls remain advisory until external semantic Firewall authorizes execution. */
    if (req->suggests_tool_call) {
        out->kind = ROUTE_TOOL_ADVISORY;
        out->requires_firewall_gate = 1;
        out->requires_rag_lookup = req->needs_memory_rag ? 1 : 0;
        r->routed_tool++;
        return CAP_OK;
    }

    if (req->needs_memory_rag) {
        out->kind = ROUTE_HYBRID_RAG;
        out->requires_rag_lookup = 1;
        r->routed_rag++;
        return CAP_OK;
    }

    if (req->domain && req->domain[0] != '\0') {
        for (uint32_t i = 0u; i < r->count; i++) {
            const CapExpertSpec* e = &r->experts[i];
            if (!e->enabled) { continue; }
            if (strcmp(e->domain, req->domain) != 0) { continue; }
            if (!best || e->priority > best->priority) { best = e; }
        }
    }

    if (best) {
        out->kind = ROUTE_LORA_EXPERT;
        memcpy(out->expert_name, best->name, strlen(best->name) + 1u);
        r->routed_lora++;
        return CAP_OK;
    }

    out->kind = ROUTE_BASE;
    out->fell_back_to_base = (req->domain && req->domain[0] != '\0') ? 1 : 0;
    r->routed_base++;
    return CAP_OK;
}
