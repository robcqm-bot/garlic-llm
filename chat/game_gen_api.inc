// ---- Sandboxed Real-Time Game Content Generator (P3-12): CPU-only, under ggen_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
#ifdef GARLIC_EXPERIMENTAL_GAME_GEN
static OrbisPthreadMutex ggen_mu;
static GameGen game_gen;
static int ggen_ready;

static void ggen_config(void) {
    if (scePthreadMutexInit(&ggen_mu, NULL, "garlic_ggen")) return;
    GameGenConfig cfg = {
        .max_tokens_cap = 128u,
        .max_latency_ms = 2500u,
        .max_prompt_bytes = 384u,
    };
    if (ggen_init(&game_gen, &sidecar, &cpu_aud, &cfg) == GGEN_OK) {
        ggen_ready = 1;
        say("game_gen: initialized (cap=%u tok, max_lat=%u ms)",
            (unsigned)cfg.max_tokens_cap, (unsigned)cfg.max_latency_ms);
    }
}

void api_ggen_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!ggen_ready) {
        *http_status = 503;
        api_json_error(out, "GameGen subsystem unavailable.", "server_error", "ggen_unavailable");
        return;
    }
    scePthreadMutexLock(&ggen_mu);
    uint64_t ok = game_gen.total_ok, blk = game_gen.total_blocked;
    uint64_t lat = game_gen.total_latency_abort, serr = game_gen.total_sidecar_err;
    uint32_t mtok = game_gen.cfg.max_tokens_cap, mlat = game_gen.cfg.max_latency_ms;
    scePthreadMutexUnlock(&ggen_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"total_ok\":");
    sb_int(out, (long long)ok);
    sb_str(out, ",\"total_blocked\":");
    sb_int(out, (long long)blk);
    sb_str(out, ",\"total_latency_abort\":");
    sb_int(out, (long long)lat);
    sb_str(out, ",\"total_sidecar_err\":");
    sb_int(out, (long long)serr);
    sb_str(out, ",\"max_tokens_cap\":");
    sb_int(out, (long long)mtok);
    sb_str(out, ",\"max_latency_ms\":");
    sb_int(out, (long long)mlat);
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_ggen_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!ggen_ready) {
        *http_status = 503;
        api_json_error(out, "GameGen subsystem unavailable.", "server_error", "ggen_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "GameGen body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "generate", app_id[64] = "", token[64] = "", principal[64] = "api";
    char kind_s[24] = "npc_dialog", ctx[AUD_MAX_TEXT] = "";
    int n_act = json_get(pool, root, "action");
    if (n_act >= 0) sofa_jstr(pool, n_act, action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "app_id"), app_id, sizeof(app_id));
    sofa_jstr(pool, json_get(pool, root, "token"), token, sizeof(token));
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    int n_kind = json_get(pool, root, "kind");
    if (n_kind >= 0) sofa_jstr(pool, n_kind, kind_s, sizeof(kind_s));
    sofa_jstr(pool, json_get(pool, root, "json_context"), ctx, sizeof(ctx));
    int n_mtok = json_get(pool, root, "max_tokens");
    int n_el = json_get(pool, root, "elapsed_after_ms");
    uint32_t max_tok = (n_mtok >= 0 && pool[n_mtok].type == J_NUM && pool[n_mtok].num > 0) ? (uint32_t)pool[n_mtok].num : 64u;
    uint64_t extra_ms = (n_el >= 0 && pool[n_el].type == J_NUM && pool[n_el].num >= 0) ? (uint64_t)pool[n_el].num : 10u;
    free(pool);

    if (strcmp(action, "generate") != 0) {
        *http_status = 400;
        api_json_error(out, "Unsupported game-gen action (expected 'generate').", "invalid_request_error", "invalid_body");
        return;
    }
    GameGenKind kind = !strcmp(kind_s, "quest_hook") ? GGEN_QUEST_HOOK
                     : !strcmp(kind_s, "lore_entry") ? GGEN_LORE_ENTRY
                     : !strcmp(kind_s, "item_desc")  ? GGEN_ITEM_DESC
                     : !strcmp(kind_s, "npc_dialog") ? GGEN_NPC_DIALOG : (GameGenKind)99;
    if ((int)kind > (int)GGEN_ITEM_DESC) {
        *http_status = 400;
        api_json_error(out, "Unsupported GameGen kind.", "invalid_request_error", "invalid_body");
        return;
    }

    GameGenResponse* resp = malloc(sizeof(GameGenResponse));
    if (!resp) { out->oom = 1; return; }
    memset(resp, 0, sizeof(*resp));
    uint64_t ts = sofa_now_ms();
    GameGenRequest req = {
        .app_id = app_id,
        .token = token,
        .principal = principal,
        .kind = kind,
        .max_tokens = max_tok,
        .json_context = ctx,
        .context_len = strlen(ctx),
    };
    scePthreadMutexLock(&ggen_mu);
    scePthreadMutexLock(&aud_mu);
    scePthreadMutexLock(&sidecar_mu);
    int rc = ggen_generate(&game_gen, &req, ts, ts + extra_ms, resp);
    scePthreadMutexUnlock(&sidecar_mu);
    scePthreadMutexUnlock(&aud_mu);
    scePthreadMutexUnlock(&ggen_mu);

    if (rc == GGEN_OK) {
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"kind\":");
        sb_json_str(out, kind_s, strlen(kind_s));
        sb_str(out, ",\"elapsed_ms\":");
        sb_int(out, (long long)resp->elapsed_ms);
        sb_str(out, ",\"body\":");
        sb_json_str(out, resp->body, resp->body_len);
        sb_str(out, "}");
        free(resp);
        return;
    }
    free(resp);
    *http_status = (rc == GGEN_ERR_AUDIT_BLOCKED || rc == GGEN_ERR_SIDECAR) ? 403
                 : (rc == GGEN_ERR_QUOTA || rc == GGEN_ERR_LATENCY) ? 409 : 400;
    api_json_error(out, ggen_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "ggen_rejected");
}

#endif  // GARLIC_EXPERIMENTAL_GAME_GEN
