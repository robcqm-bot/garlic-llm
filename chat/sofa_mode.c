/*
 * sofa_mode.c - Portable C99 multi-user pad identity, privacy switching and
 * session isolation for P2-06 (PR-14). Zero dynamic allocation.
 */
#include "sofa_mode.h"

#include <stdio.h>
#include <string.h>

const char* sofa_status_str(int status)
{
    switch (status) {
    case SOFA_OK:             return "ok";
    case SOFA_ERR_ARG:        return "err_arg";
    case SOFA_ERR_AUTH:       return "err_auth";
    case SOFA_ERR_NOT_BOUND:  return "err_not_bound";
    case SOFA_ERR_EXISTS:     return "err_exists";
    case SOFA_ERR_LOCKED:     return "err_locked";
    case SOFA_ERR_AUDIO_GATE: return "err_audio_gate";
    default:                  return "err_unknown_status";
    }
}

static int valid_principal(const char* s)
{
    size_t len = 0u;
    if (s == NULL) {
        return 0;
    }
    while (len < SOFA_MAX_PRINCIPAL && s[len] != '\0') {
        len++;
    }
    if (len == 0u || len >= SOFA_MAX_PRINCIPAL) {
        return 0;
    }
    for (size_t i = 0u; i < len; i++) {
        char c = s[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                 c == ':' || c == '@' || c == '-';
        if (!ok) {
            return 0;
        }
        if (c == '.' && i > 0u && s[i - 1u] == '.') {
            return 0;
        }
    }
    return 1;
}

int sofa_init(SofaContext* ctx, const SofaConfig* cfg, uint64_t now_ms)
{
    if (ctx == NULL || cfg == NULL) {
        return SOFA_ERR_ARG;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->cfg.idle_lock_ms = cfg->idle_lock_ms;
    ctx->cfg.private_audio_gate_passed = (cfg->private_audio_gate_passed != 0);
    ctx->cfg.single_active_speaker = (cfg->single_active_speaker != 0);
    ctx->active_pad = -1;
    ctx->last_ms = now_ms;
    ctx->initialized = 1;
    return SOFA_OK;
}

int sofa_bind_pad(SofaContext* ctx, uint8_t pad_index, const char* principal,
                  SofaPrivacy privacy, int allow_tools, int allow_shared_memory,
                  uint64_t now_ms)
{
    SofaPadSlot* slot;
    size_t plen;

    if (ctx == NULL || !ctx->initialized || pad_index >= SOFA_MAX_PADS ||
        now_ms < ctx->last_ms ||
        (privacy != SOFA_PRIVACY_PUBLIC && privacy != SOFA_PRIVACY_PRIVATE)) {
        return SOFA_ERR_ARG;
    }
    if (!valid_principal(principal)) {
        return SOFA_ERR_AUTH;
    }
    if (ctx->pads[pad_index].bound) {
        return SOFA_ERR_EXISTS;
    }
    for (uint8_t i = 0u; i < SOFA_MAX_PADS; i++) {
        if (ctx->pads[i].bound && strcmp(ctx->pads[i].principal, principal) == 0) {
            return SOFA_ERR_EXISTS;
        }
    }

    slot = &ctx->pads[pad_index];
    memset(slot, 0, sizeof(*slot));
    plen = strlen(principal);
    memcpy(slot->principal, principal, plen);
    slot->principal[plen] = '\0';
    ctx->generation++;
    snprintf(slot->session_id, sizeof(slot->session_id), "%.40s:pad%u:%llu",
             slot->principal, (unsigned)pad_index,
             (unsigned long long)ctx->generation);
    slot->privacy = privacy;
    slot->allow_tools = (allow_tools != 0);
    slot->allow_shared_memory = (allow_shared_memory != 0);
    slot->bound_ms = now_ms;
    slot->last_active_ms = now_ms;
    slot->locked = 0;
    slot->bound = 1;
    ctx->last_ms = now_ms;
    if (ctx->active_pad < 0) {
        ctx->active_pad = (int)pad_index;
    }
    return SOFA_OK;
}

int sofa_unbind_pad(SofaContext* ctx, uint8_t pad_index, uint64_t now_ms)
{
    if (ctx == NULL || !ctx->initialized || pad_index >= SOFA_MAX_PADS ||
        now_ms < ctx->last_ms) {
        return SOFA_ERR_ARG;
    }
    if (!ctx->pads[pad_index].bound) {
        return SOFA_ERR_NOT_BOUND;
    }
    memset(&ctx->pads[pad_index], 0, sizeof(ctx->pads[pad_index]));
    if (ctx->active_pad == (int)pad_index) {
        ctx->active_pad = -1; /* Never silently fall back to another user */
    }
    ctx->generation++;
    ctx->last_ms = now_ms;
    return SOFA_OK;
}

int sofa_focus_pad(SofaContext* ctx, uint8_t pad_index, uint64_t now_ms,
                   Ds4Feedback* opt_fb)
{
    SofaPadSlot* slot;
    if (ctx == NULL || !ctx->initialized || pad_index >= SOFA_MAX_PADS ||
        now_ms < ctx->last_ms) {
        return SOFA_ERR_ARG;
    }
    slot = &ctx->pads[pad_index];
    if (!slot->bound) {
        return SOFA_ERR_NOT_BOUND;
    }
    if (slot->locked) {
        return SOFA_ERR_LOCKED;
    }
    if (opt_fb != NULL) {
        int priv = (slot->privacy == SOFA_PRIVACY_PRIVATE) ? 1 : 0;
        if (ds4_fb_set_privacy(opt_fb, priv, now_ms) != DS4_OK) {
            return SOFA_ERR_ARG;
        }
    }
    slot->last_active_ms = now_ms;
    ctx->last_ms = now_ms;
    ctx->active_pad = (int)pad_index;
    return SOFA_OK;
}

int sofa_unlock_pad(SofaContext* ctx, uint8_t pad_index, const char* principal,
                    uint64_t now_ms)
{
    SofaPadSlot* slot;
    if (ctx == NULL || !ctx->initialized || pad_index >= SOFA_MAX_PADS ||
        now_ms < ctx->last_ms) {
        return SOFA_ERR_ARG;
    }
    slot = &ctx->pads[pad_index];
    if (!slot->bound) {
        return SOFA_ERR_NOT_BOUND;
    }
    if (!valid_principal(principal) || strcmp(slot->principal, principal) != 0) {
        return SOFA_ERR_AUTH;
    }
    slot->locked = 0;
    slot->last_active_ms = now_ms;
    ctx->last_ms = now_ms;
    return SOFA_OK;
}

int sofa_tick(SofaContext* ctx, uint64_t now_ms, uint32_t* out_newly_locked)
{
    uint32_t locked_count = 0u;
    if (out_newly_locked != NULL) {
        *out_newly_locked = 0u;
    }
    if (ctx == NULL || !ctx->initialized || now_ms < ctx->last_ms) {
        return SOFA_ERR_ARG;
    }
    if (ctx->cfg.idle_lock_ms > 0u) {
        for (uint8_t i = 0u; i < SOFA_MAX_PADS; i++) {
            SofaPadSlot* slot = &ctx->pads[i];
            if (!slot->bound || slot->locked) {
                continue;
            }
            if (now_ms >= slot->last_active_ms &&
                (now_ms - slot->last_active_ms) >= ctx->cfg.idle_lock_ms) {
                slot->locked = 1;
                locked_count++;
                if (ctx->active_pad == (int)i) {
                    ctx->active_pad = -1;
                }
            }
        }
    }
    ctx->last_ms = now_ms;
    if (out_newly_locked != NULL) {
        *out_newly_locked = locked_count;
    }
    return SOFA_OK;
}

int sofa_active_identity(const SofaContext* ctx, uint8_t* out_pad,
                         char out_principal[SOFA_MAX_PRINCIPAL],
                         char out_session[SOFA_MAX_SESSION_ID],
                         SofaPrivacy* out_privacy, int* out_allow_tools,
                         int* out_allow_shared)
{
    const SofaPadSlot* slot;

    /* Clear outputs up front so failures never leak stale bytes. */
    if (out_pad != NULL) *out_pad = 0u;
    if (out_principal != NULL) memset(out_principal, 0, SOFA_MAX_PRINCIPAL);
    if (out_session != NULL) memset(out_session, 0, SOFA_MAX_SESSION_ID);
    if (out_privacy != NULL) *out_privacy = SOFA_PRIVACY_PUBLIC;
    if (out_allow_tools != NULL) *out_allow_tools = 0;
    if (out_allow_shared != NULL) *out_allow_shared = 0;

    if (ctx == NULL || !ctx->initialized) {
        return SOFA_ERR_ARG;
    }
    if (ctx->active_pad < 0 || ctx->active_pad >= (int)SOFA_MAX_PADS) {
        return SOFA_ERR_NOT_BOUND;
    }
    slot = &ctx->pads[ctx->active_pad];
    if (!slot->bound) {
        return SOFA_ERR_NOT_BOUND;
    }
    if (slot->locked) {
        return SOFA_ERR_LOCKED;
    }
    if (out_pad != NULL) *out_pad = (uint8_t)ctx->active_pad;
    if (out_principal != NULL) memcpy(out_principal, slot->principal, SOFA_MAX_PRINCIPAL);
    if (out_session != NULL) memcpy(out_session, slot->session_id, SOFA_MAX_SESSION_ID);
    if (out_privacy != NULL) *out_privacy = slot->privacy;
    if (out_allow_tools != NULL) *out_allow_tools = slot->allow_tools;
    if (out_allow_shared != NULL) *out_allow_shared = slot->allow_shared_memory;
    return SOFA_OK;
}

int sofa_can_access_session(const SofaContext* ctx, uint8_t pad_index,
                            const char* owner_principal,
                            int is_private_resource)
{
    const SofaPadSlot* slot;
    if (ctx == NULL || !ctx->initialized || pad_index >= SOFA_MAX_PADS ||
        !valid_principal(owner_principal)) {
        return 0;
    }
    slot = &ctx->pads[pad_index];
    if (!slot->bound || slot->locked) {
        return 0;
    }
    if (strcmp(slot->principal, owner_principal) == 0) {
        return 1;
    }
    return (is_private_resource == 0 && slot->allow_shared_memory != 0) ? 1 : 0;
}

int sofa_request_private_audio(const SofaContext* ctx, uint8_t pad_index)
{
    const SofaPadSlot* slot;
    if (ctx == NULL || !ctx->initialized || pad_index >= SOFA_MAX_PADS) {
        return SOFA_ERR_ARG;
    }
    slot = &ctx->pads[pad_index];
    if (!slot->bound) {
        return SOFA_ERR_NOT_BOUND;
    }
    if (slot->locked) {
        return SOFA_ERR_LOCKED;
    }
    if (ctx->cfg.private_audio_gate_passed == 0) {
        return SOFA_ERR_AUDIO_GATE;
    }
    return SOFA_OK;
}
