// ---- DualShock 4 Semantic Feedback (P1-05): Orbis pad sink with virtual fallback ----
// Included in main.c (same translation unit: shares g_pad, globals, mutexes and helpers).
static OrbisPthreadMutex ds4_mu;
static Ds4Feedback ds4_fb;
static int ds4_ready;

static int ds4_orbis_rumble(void* ctx, uint8_t s, uint8_t l) {
    (void)ctx;
    if (g_pad < 0) return 0;
    OrbisPadVibeParam v = { .lgMotor = l, .smMotor = s };
    return scePadSetVibration(g_pad, &v) == 0 ? 0 : -1;
}

static int ds4_orbis_lightbar(void* ctx, uint8_t r, uint8_t g, uint8_t b) {
    (void)ctx;
    if (g_pad < 0) return 0;
    OrbisPadColor c = { .r = r, .g = g, .b = b, .a = 255u };
    return scePadSetLightBar(g_pad, &c) == 0 ? 0 : -1;
}

static void ds4_config(void) {
    if (scePthreadMutexInit(&ds4_mu, NULL, "garlic_ds4")) return;
    Ds4DeviceOps dev = { .ctx = NULL, .set_rumble = ds4_orbis_rumble, .set_lightbar = ds4_orbis_lightbar };
    Ds4FeedbackConfig cfg = { .rumble_enabled = 1, .lightbar_enabled = 1, .max_motor = 128u, .pulse_ms = 250u };
    if (ds4_fb_init(&ds4_fb, &dev, &cfg, 0) == DS4_OK) {
        ds4_ready = 1;
        say("ds4_feedback: initialized (Orbis pad sink with virtual fallback)");
    }
}

static void ds4_append_state_locked(Sb* out) {
    static const char* const act_names[4] = { "off", "low", "medium", "high" };
    const char* lstate = ds4_light_state_str(ds4_fb.light_state);
    const char* lev = ds4_event_str(ds4_fb.last_event);
    const char* act = (ds4_fb.activity >= 0 && ds4_fb.activity <= 3) ? act_names[ds4_fb.activity] : "unknown";
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"hardware_driver\":");
    sb_json_str(out, g_pad >= 0 ? "orbis_pad" : "virtual_no_pad",
                (size_t)(g_pad >= 0 ? 9 : 14));
    sb_str(out, ",\"light_state\":");
    sb_json_str(out, lstate, strlen(lstate));
    sb_str(out, ",\"rgb\":{\"r\":");
    sb_int(out, ds4_fb.current_rgb.r);
    sb_str(out, ",\"g\":");
    sb_int(out, ds4_fb.current_rgb.g);
    sb_str(out, ",\"b\":");
    sb_int(out, ds4_fb.current_rgb.b);
    sb_str(out, "},\"rumble\":{\"small\":");
    sb_int(out, ds4_fb.current_rumble.small_motor);
    sb_str(out, ",\"large\":");
    sb_int(out, ds4_fb.current_rumble.large_motor);
    sb_str(out, "},\"activity\":");
    sb_json_str(out, act, strlen(act));
    sb_str(out, ",\"last_event\":");
    sb_json_str(out, lev, strlen(lev));
    sb_str(out, ",\"is_private_session\":");
    sb_str(out, ds4_fb.is_private_session ? "true" : "false");
    sb_str(out, ",\"pending_confirm\":");
    sb_str(out, ds4_fb.pending_confirm ? "true" : "false");
    sb_str(out, ",\"error_active\":");
    sb_str(out, ds4_fb.error_active ? "true" : "false");
    sb_str(out, ",\"rumble_active\":");
    sb_str(out, ds4_fb.rumble_active ? "true" : "false");
    sb_str(out, ",\"event_count\":");
    sb_int(out, (long long)ds4_fb.event_count);
    sb_str(out, "}");
}

void api_ds4_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!ds4_ready) {
        *http_status = 503;
        api_json_error(out, "DS4 feedback subsystem unavailable.", "server_error", "ds4_unavailable");
        return;
    }
    scePthreadMutexLock(&ds4_mu);
    ds4_append_state_locked(out);
    scePthreadMutexUnlock(&ds4_mu);
    if (!out->oom) *http_status = 200;
}

void api_ds4_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!ds4_ready) {
        *http_status = 503;
        api_json_error(out, "DS4 feedback subsystem unavailable.", "server_error", "ds4_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "DS4 body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", ev_s[24] = "", lvl_s[16] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "event"), ev_s, sizeof(ev_s));
    sofa_jstr(pool, json_get(pool, root, "level"), lvl_s, sizeof(lvl_s));
    int n_priv = json_get(pool, root, "is_private");
    int is_priv = (n_priv >= 0 && pool[n_priv].type == J_BOOL) ? pool[n_priv].b : 0;
    free(pool);

    uint64_t ts = sofa_now_ms();
    int rc = DS4_ERR_ARG;

    scePthreadMutexLock(&ds4_mu);
    if (!strcmp(action, "emit")) {
        Ds4Event ev = !strcmp(ev_s, "idle") ? DS4_EV_IDLE
                    : !strcmp(ev_s, "gen_start") ? DS4_EV_GEN_START
                    : !strcmp(ev_s, "tool_run") ? DS4_EV_TOOL_RUN
                    : !strcmp(ev_s, "confirm_req") ? DS4_EV_CONFIRM_REQ
                    : !strcmp(ev_s, "error") ? DS4_EV_ERROR
                    : !strcmp(ev_s, "gen_done") ? DS4_EV_GEN_DONE : (Ds4Event)99;
        if ((int)ev <= (int)DS4_EV_GEN_DONE) rc = ds4_fb_emit(&ds4_fb, ev, ts);
    } else if (!strcmp(action, "activity")) {
        Ds4ActivityLevel lvl = !strcmp(lvl_s, "off") ? DS4_ACT_OFF
                             : !strcmp(lvl_s, "low") ? DS4_ACT_LOW
                             : !strcmp(lvl_s, "medium") ? DS4_ACT_MEDIUM
                             : !strcmp(lvl_s, "high") ? DS4_ACT_HIGH : (Ds4ActivityLevel)99;
        if ((int)lvl <= (int)DS4_ACT_HIGH) rc = ds4_fb_set_activity(&ds4_fb, lvl, ts);
    } else if (!strcmp(action, "privacy")) {
        rc = ds4_fb_set_privacy(&ds4_fb, is_priv, ts);
    } else if (!strcmp(action, "clear_error")) {
        rc = ds4_fb_clear_error(&ds4_fb, ts);
    } else if (!strcmp(action, "tick")) {
        rc = ds4_fb_tick(&ds4_fb, ts);
    } else if (!strcmp(action, "silence")) {
        rc = ds4_fb_silence(&ds4_fb, ts);
    } else {
        scePthreadMutexUnlock(&ds4_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported DS4 action.", "invalid_request_error", "invalid_body");
        return;
    }

    if (rc == DS4_OK) {
        ds4_append_state_locked(out);
        scePthreadMutexUnlock(&ds4_mu);
        if (!out->oom) *http_status = 200;
        return;
    }
    scePthreadMutexUnlock(&ds4_mu);
    *http_status = (rc == DS4_ERR_STATE) ? 409 : 400;
    api_json_error(out, rc == DS4_ERR_STATE ? "Invalid DS4 state transition." : "Invalid DS4 arguments.",
                   "invalid_request_error", "ds4_rejected");
}

