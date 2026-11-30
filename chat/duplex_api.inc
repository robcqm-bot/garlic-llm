// ---- Duplex Voice Controller (P2-10): CPU-only, under duplex_mu, fail-closed D5 gate ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
#ifdef GARLIC_EXPERIMENTAL_DUPLEX
static OrbisPthreadMutex duplex_mu;
static DuplexController duplex_ctl;
static int duplex_ready;

static void duplex_config(void) {
    if (scePthreadMutexInit(&duplex_mu, NULL, "garlic_dup")) return;
    DuplexConfig cfg;
    duplex_default_config(&cfg);
    cfg.audio_route_verified = 0; /* Exp D5 hardware audio route gate: fail-closed until verified */
    if (duplex_init(&duplex_ctl, &cfg) == DUPLEX_OK) {
        duplex_ready = 1;
        say("duplex_voice: initialized (D5_audio_gate=%d)", cfg.audio_route_verified);
    }
}

void api_duplex_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!duplex_ready) {
        *http_status = 503;
        api_json_error(out, "Duplex voice controller unavailable.", "server_error", "duplex_unavailable");
        return;
    }
    scePthreadMutexLock(&duplex_mu);
    const char* st_s = duplex_state_str(duplex_ctl.state);
    int verified = duplex_ctl.cfg.audio_route_verified;
    uint64_t turns = duplex_ctl.total_turns;
    uint64_t barges = duplex_ctl.total_barge_ins;
    uint64_t aborts = duplex_ctl.total_budget_aborts;
    uint64_t false_t = duplex_ctl.total_false_triggers;
    scePthreadMutexUnlock(&duplex_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"state\":");
    sb_json_str(out, st_s, strlen(st_s));
    sb_str(out, ",\"audio_route_verified\":");
    sb_str(out, verified ? "true" : "false");
    sb_str(out, ",\"total_turns\":");
    sb_int(out, (long long)turns);
    sb_str(out, ",\"total_barge_ins\":");
    sb_int(out, (long long)barges);
    sb_str(out, ",\"total_budget_aborts\":");
    sb_int(out, (long long)aborts);
    sb_str(out, ",\"total_false_triggers\":");
    sb_int(out, (long long)false_t);
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_duplex_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!duplex_ready) {
        *http_status = 503;
        api_json_error(out, "Duplex voice controller unavailable.", "server_error", "duplex_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Duplex body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_ver = json_get(pool, root, "verified");
    int n_mic = json_get(pool, root, "mic_db");
    int n_aec = json_get(pool, root, "aec_residual_db");
    int n_tts = json_get(pool, root, "tts_active");
    int verified = (n_ver >= 0 && pool[n_ver].type == J_BOOL) ? pool[n_ver].b : 0;
    float mic_db = (n_mic >= 0 && pool[n_mic].type == J_NUM) ? (float)pool[n_mic].num : -60.0f;
    float aec_db = (n_aec >= 0 && pool[n_aec].type == J_NUM) ? (float)pool[n_aec].num : -60.0f;
    int tts_active = (n_tts >= 0 && pool[n_tts].type == J_BOOL) ? pool[n_tts].b : 0;
    free(pool);

    uint64_t ts = sofa_now_ms();
    DuplexStepOut step;
    memset(&step, 0, sizeof(step));
    int rc = DUPLEX_ERR_ARG;

    scePthreadMutexLock(&duplex_mu);
    if (!strcmp(action, "step")) {
        DuplexFrame f = { .now_ms = ts, .mic_db = mic_db, .aec_residual_db = aec_db, .tts_active = tts_active };
        rc = duplex_step(&duplex_ctl, &f, &step);
    } else if (!strcmp(action, "asr_ready")) {
        rc = duplex_notify_asr_ready(&duplex_ctl, ts, &step);
    } else if (!strcmp(action, "tts_begin")) {
        rc = duplex_notify_tts_begin(&duplex_ctl, ts, &step);
    } else if (!strcmp(action, "tts_end")) {
        rc = duplex_notify_tts_end(&duplex_ctl, ts, &step);
    } else if (!strcmp(action, "reset")) {
        rc = duplex_reset(&duplex_ctl);
        step.state = duplex_ctl.state;
    } else if (!strcmp(action, "set_audio_verified")) {
        rc = duplex_set_audio_verified(&duplex_ctl, verified);
        step.state = duplex_ctl.state;
    } else {
        scePthreadMutexUnlock(&duplex_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported duplex action.", "invalid_request_error", "invalid_body");
        return;
    }
    scePthreadMutexUnlock(&duplex_mu);

    if (rc == DUPLEX_OK) {
        const char* st_s = duplex_state_str(step.state);
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"action\":");
        sb_json_str(out, action, strlen(action));
        sb_str(out, ",\"state\":");
        sb_json_str(out, st_s, strlen(st_s));
        sb_str(out, ",\"actions_mask\":");
        sb_int(out, (long long)step.actions);
        sb_str(out, ",\"turn_elapsed_ms\":");
        sb_int(out, (long long)step.turn_elapsed_ms);
        sb_str(out, ",\"barge_in_triggered\":");
        sb_str(out, step.barge_in_triggered ? "true" : "false");
        sb_str(out, "}");
        return;
    }
    *http_status = (rc == DUPLEX_ERR_AUDIO_GATE) ? 403
                 : (rc == DUPLEX_ERR_STATE || rc == DUPLEX_ERR_BUDGET) ? 409 : 400;
    api_json_error(out, duplex_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "duplex_rejected");
}

#endif  // GARLIC_EXPERIMENTAL_DUPLEX
