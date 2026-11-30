// ---- Multi-user Sofa Mode (P2-06): pad identity & session isolation under sofa_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
static OrbisPthreadMutex sofa_mu;
static SofaContext sofa_ctx;
static int sofa_ready;

static uint64_t sofa_now_ms(void) {
    return (uint64_t)(now() * 1000.0);
}

static void sofa_config(void) {
    if (scePthreadMutexInit(&sofa_mu, NULL, "garlic_sofa")) return;
    SofaConfig cfg = {
        .idle_lock_ms = 300000u,
        .private_audio_gate_passed = 0,   // Experiment D5 hardware gate remains closed by default
        .single_active_speaker = 1,
    };
    if (sofa_init(&sofa_ctx, &cfg, sofa_now_ms()) == SOFA_OK) {
        sofa_ready = 1;
        say("sofa_mode: initialized (pads=%u, D5_private_audio=%d)",
            (unsigned)SOFA_MAX_PADS, cfg.private_audio_gate_passed);
    }
}

void api_sofa_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!sofa_ready) {
        *http_status = 503;
        api_json_error(out, "Sofa mode subsystem unavailable.", "server_error", "sofa_unavailable");
        return;
    }
    scePthreadMutexLock(&sofa_mu);
    sofa_tick(&sofa_ctx, sofa_now_ms(), NULL);
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"active_pad\":");
    sb_int(out, sofa_ctx.active_pad);
    sb_str(out, ",\"private_audio_gate_passed\":");
    sb_str(out, sofa_ctx.cfg.private_audio_gate_passed ? "true" : "false");
    sb_str(out, ",\"generation\":");
    sb_int(out, (long long)sofa_ctx.generation);
    sb_str(out, ",\"pads\":[");
    int first = 1;
    for (uint8_t i = 0; i < SOFA_MAX_PADS; i++) {
        const SofaPadSlot* s = &sofa_ctx.pads[i];
        if (!s->bound) continue;
        if (!first) sb_str(out, ",");
        first = 0;
        sb_str(out, "{\"pad\":");
        sb_int(out, i);
        sb_str(out, ",\"principal\":");
        sb_json_str(out, s->principal, strlen(s->principal));
        sb_str(out, ",\"session_id\":");
        sb_json_str(out, s->session_id, strlen(s->session_id));
        sb_str(out, ",\"privacy\":");
        sb_json_str(out, s->privacy == SOFA_PRIVACY_PRIVATE ? "private" : "public",
                    s->privacy == SOFA_PRIVACY_PRIVATE ? 7 : 6);
        sb_str(out, ",\"locked\":");
        sb_str(out, s->locked ? "true" : "false");
        sb_str(out, ",\"allow_tools\":");
        sb_str(out, s->allow_tools ? "true" : "false");
        sb_str(out, ",\"allow_shared_memory\":");
        sb_str(out, s->allow_shared_memory ? "true" : "false");
        sb_str(out, "}");
    }
    sb_str(out, "]}");
    scePthreadMutexUnlock(&sofa_mu);
    if (!out->oom) *http_status = 200;
}

static void sofa_jstr(const JNode* pool, int node, char* dst, size_t cap) {
    if (!dst || !cap) return;
    dst[0] = 0;
    if (node < 0 || pool[node].type != J_STR) return;
    Sb s;
    sb_init(&s);
    json_str_sb(pool, node, &s);
    if (!s.oom && s.p && s.n > 0) {
        size_t k = s.n < cap - 1 ? s.n : cap - 1;
        memcpy(dst, s.p, k);
        dst[k] = 0;
    }
    sb_free(&s);
}

void api_sofa_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!sofa_ready) {
        *http_status = 503;
        api_json_error(out, "Sofa mode subsystem unavailable.", "server_error", "sofa_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Sofa body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[32] = "";
    char principal[SOFA_MAX_PRINCIPAL] = "";
    char owner[SOFA_MAX_PRINCIPAL] = "";
    char privacy_s[16] = "public";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "principal"), principal, sizeof(principal));
    sofa_jstr(pool, json_get(pool, root, "owner_principal"), owner, sizeof(owner));
    sofa_jstr(pool, json_get(pool, root, "privacy"), privacy_s, sizeof(privacy_s));
    int pnode = json_get(pool, root, "pad");
    int tnode = json_get(pool, root, "allow_tools");
    int snode = json_get(pool, root, "allow_shared_memory");
    int priv_res_node = json_get(pool, root, "is_private_resource");
    int pad_i = (pnode >= 0 && pool[pnode].type == J_NUM) ? (int)pool[pnode].num : -1;
    int allow_tools = (tnode >= 0 && pool[tnode].type == J_BOOL) ? pool[tnode].b : 1;
    int allow_shared = (snode >= 0 && pool[snode].type == J_BOOL) ? pool[snode].b : 0;
    int is_priv_res = (priv_res_node >= 0 && pool[priv_res_node].type == J_BOOL) ? pool[priv_res_node].b : 1;
    free(pool);

    if (!action[0] || pad_i < 0 || pad_i >= (int)SOFA_MAX_PADS) {
        *http_status = 400;
        api_json_error(out, "Missing or out-of-range 'action' or 'pad' (0..3).", "invalid_request_error", "invalid_body");
        return;
    }
    uint8_t pad = (uint8_t)pad_i;
    uint64_t ts = sofa_now_ms();
    int rc = SOFA_ERR_ARG;

    scePthreadMutexLock(&sofa_mu);
    sofa_tick(&sofa_ctx, ts, NULL);
    if (!strcmp(action, "bind")) {
        SofaPrivacy priv = !strcmp(privacy_s, "private") ? SOFA_PRIVACY_PRIVATE : SOFA_PRIVACY_PUBLIC;
        rc = sofa_bind_pad(&sofa_ctx, pad, principal, priv, allow_tools, allow_shared, ts);
    } else if (!strcmp(action, "unbind")) {
        rc = sofa_unbind_pad(&sofa_ctx, pad, ts);
    } else if (!strcmp(action, "focus")) {
        rc = sofa_focus_pad(&sofa_ctx, pad, ts, NULL);
    } else if (!strcmp(action, "unlock")) {
        rc = sofa_unlock_pad(&sofa_ctx, pad, principal, ts);
    } else if (!strcmp(action, "check_access")) {
        int allow = sofa_can_access_session(&sofa_ctx, pad, owner, is_priv_res);
        scePthreadMutexUnlock(&sofa_mu);
        *http_status = allow ? 200 : 403;
        sb_str(out, allow ? "{\"ok\":true,\"allowed\":true}" : "{\"ok\":false,\"allowed\":false}");
        return;
    } else if (!strcmp(action, "request_private_audio")) {
        rc = sofa_request_private_audio(&sofa_ctx, pad);
    } else {
        scePthreadMutexUnlock(&sofa_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported sofa action.", "invalid_request_error", "invalid_body");
        return;
    }
    int active = sofa_ctx.active_pad;
    scePthreadMutexUnlock(&sofa_mu);

    if (rc == SOFA_OK) {
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"action\":");
        sb_json_str(out, action, strlen(action));
        sb_str(out, ",\"pad\":");
        sb_int(out, pad);
        sb_str(out, ",\"active_pad\":");
        sb_int(out, active);
        sb_str(out, "}");
        return;
    }
    *http_status = (rc == SOFA_ERR_EXISTS) ? 409
                 : (rc == SOFA_ERR_AUTH || rc == SOFA_ERR_LOCKED || rc == SOFA_ERR_AUDIO_GATE) ? 403
                 : 400;
    api_json_error(out, sofa_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "sofa_rejected");
}

