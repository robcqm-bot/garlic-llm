/* game_gen.c - Portable P3-12 sandboxed real-time game content generator. */
#include "game_gen.h"

#include <string.h>

static int set_fail(GameGenResponse* out, GameGenStatus st, SidecarStatus sc_st)
{
    memset(out->body, 0, sizeof(out->body));
    out->body_len = 0u;
    out->status = st;
    out->sidecar_status = sc_st;
    return (int)st;
}

const char* ggen_status_str(int status)
{
    switch (status) {
        case GGEN_OK:                return "ok";
        case GGEN_ERR_ARG:           return "err-arg";
        case GGEN_ERR_QUOTA:         return "err-quota";
        case GGEN_ERR_AUDIT_BLOCKED: return "err-audit-blocked";
        case GGEN_ERR_SIDECAR:       return "err-sidecar";
        case GGEN_ERR_LATENCY:       return "err-latency";
        case GGEN_ERR_CLOCK:         return "err-clock";
        default:                     return "unknown-status";
    }
}

const char* ggen_kind_str(GameGenKind kind)
{
    switch ((int)kind) {
        case GGEN_NPC_DIALOG: return "ggen_npc_dialog";
        case GGEN_QUEST_HOOK: return "ggen_quest_hook";
        case GGEN_LORE_ENTRY: return "ggen_lore_entry";
        case GGEN_ITEM_DESC:  return "ggen_item_desc";
        default:              return "unknown-kind";
    }
}

int ggen_init(GameGen* g, Sidecar* sc, CpuAuditor* aud, const GameGenConfig* cfg)
{
    if (!g || !sc || !aud || !cfg) { return GGEN_ERR_ARG; }
    if (!sc->initialized || !aud->initialized) { return GGEN_ERR_ARG; }
    if (cfg->max_tokens_cap == 0u || cfg->max_latency_ms == 0u ||
        cfg->max_prompt_bytes == 0u || cfg->max_prompt_bytes >= AUD_MAX_TEXT) {
        return GGEN_ERR_ARG;
    }
    memset(g, 0, sizeof(*g));
    g->sc = sc;
    g->aud = aud;
    g->cfg = *cfg;
    g->initialized = 1;
    return GGEN_OK;
}

int ggen_generate(GameGen* g, const GameGenRequest* req, uint64_t now_ms,
                  uint64_t elapsed_after_ms, GameGenResponse* out)
{
    AudResult in_res;
    AudResult out_res;
    SidecarRequest sc_req;
    SidecarResponse sc_resp;
    const char* action;
    uint64_t dt;
    int rc;

    if (out) { memset(out, 0, sizeof(*out)); }
    if (!g || !g->initialized || !req || !out) { return GGEN_ERR_ARG; }
    if ((int)req->kind < (int)GGEN_NPC_DIALOG ||
        (int)req->kind > (int)GGEN_ITEM_DESC) {
        return set_fail(out, GGEN_ERR_ARG, SCAR_OK);
    }
    if (!req->app_id || !req->token || !req->principal || !req->json_context) {
        return set_fail(out, GGEN_ERR_ARG, SCAR_OK);
    }
    if (g->has_clock && (now_ms < g->last_ms || elapsed_after_ms < now_ms)) {
        return set_fail(out, GGEN_ERR_CLOCK, SCAR_OK);
    }
    if (!g->has_clock && elapsed_after_ms < now_ms) {
        return set_fail(out, GGEN_ERR_CLOCK, SCAR_OK);
    }
    if (req->max_tokens == 0u || req->max_tokens > g->cfg.max_tokens_cap) {
        return set_fail(out, GGEN_ERR_QUOTA, SCAR_OK);
    }
    if (req->context_len == 0u || req->context_len > g->cfg.max_prompt_bytes) {
        return set_fail(out, GGEN_ERR_QUOTA, SCAR_OK);
    }

    action = ggen_kind_str(req->kind);
    rc = aud_check_critical_sync(g->aud, req->principal, action,
                                 req->json_context, req->context_len, &in_res);
    out->in_verdict = (rc == AUD_OK) ? in_res.verdict : AUD_VERDICT_BLOCK;
    if (rc != AUD_OK || in_res.verdict != AUD_VERDICT_ALLOW) {
        g->has_clock = 1;
        g->last_ms = elapsed_after_ms;
        g->total_blocked++;
        return set_fail(out, GGEN_ERR_AUDIT_BLOCKED, SCAR_OK);
    }

    memset(&sc_req, 0, sizeof(sc_req));
    sc_req.api_version = SIDECAR_API_VERSION;
    sc_req.app_id = req->app_id;
    sc_req.token = req->token;
    sc_req.op = SCAR_OP_COMPLETION;
    sc_req.max_tokens = req->max_tokens;
    sc_req.payload = req->json_context;
    sc_req.payload_len = req->context_len;

    memset(&sc_resp, 0, sizeof(sc_resp));
    rc = sidecar_handle(g->sc, &sc_req, now_ms, &sc_resp);
    if (rc != SCAR_OK) {
        g->has_clock = 1;
        g->last_ms = elapsed_after_ms;
        g->total_sidecar_err++;
        return set_fail(out, GGEN_ERR_SIDECAR, sc_resp.status);
    }

    dt = elapsed_after_ms - now_ms;
    out->elapsed_ms = dt;
    if (dt > (uint64_t)g->cfg.max_latency_ms) {
        g->has_clock = 1;
        g->last_ms = elapsed_after_ms;
        g->total_latency_abort++;
        return set_fail(out, GGEN_ERR_LATENCY, sc_resp.status);
    }

    rc = aud_check_critical_sync(g->aud, req->principal, action,
                                 sc_resp.body, sc_resp.body_len, &out_res);
    out->out_verdict = (rc == AUD_OK) ? out_res.verdict : AUD_VERDICT_BLOCK;
    if (rc != AUD_OK || out_res.verdict != AUD_VERDICT_ALLOW) {
        g->has_clock = 1;
        g->last_ms = elapsed_after_ms;
        g->total_blocked++;
        return set_fail(out, GGEN_ERR_AUDIT_BLOCKED, sc_resp.status);
    }

    if (sc_resp.body_len >= sizeof(out->body)) {
        g->has_clock = 1;
        g->last_ms = elapsed_after_ms;
        return set_fail(out, GGEN_ERR_QUOTA, sc_resp.status);
    }

    memcpy(out->body, sc_resp.body, sc_resp.body_len);
    out->body[sc_resp.body_len] = '\0';
    out->body_len = sc_resp.body_len;
    out->status = GGEN_OK;
    out->sidecar_status = sc_resp.status;
    g->has_clock = 1;
    g->last_ms = elapsed_after_ms;
    g->total_ok++;
    return GGEN_OK;
}
