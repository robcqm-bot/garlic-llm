// ---- Background Scheduler & Thermal Credits (P2-07): console-on only, under sched_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
static OrbisPthreadMutex sched_mu;
static BgSched bg_sched;
static int sched_ready;

static void sched_config(void) {
    if (scePthreadMutexInit(&sched_mu, NULL, "garlic_sched")) return;
    BgSchedConfig cfg = {
        .max_credits = 100u,
        .initial_credits = 50u,
        .normal_recharge_per_sec = 5u,
        .preventive_recharge_per_sec = 1u,
        .retry_backoff_ms = 5000u,
    };
    if (bg_sched_init(&bg_sched, &cfg, sofa_now_ms()) == BG_OK) {
        sched_ready = 1;
        say("bg_sched: initialized (max_credits=%u, initial=%u)",
            (unsigned)cfg.max_credits, (unsigned)cfg.initial_credits);
    }
}

void api_sched_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!sched_ready) {
        *http_status = 503;
        api_json_error(out, "Background scheduler unavailable.", "server_error", "scheduler_unavailable");
        return;
    }
    scePthreadMutexLock(&sched_mu);
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"credits\":");
    sb_int(out, (long long)bg_sched.credits);
    sb_str(out, ",\"max_credits\":");
    sb_int(out, (long long)bg_sched.cfg.max_credits);
    sb_str(out, ",\"running_job_id\":");
    sb_int(out, (long long)bg_sched.running_job_id);
    sb_str(out, ",\"stats\":{\"submitted\":");
    sb_int(out, (long long)bg_sched.stats.submitted);
    sb_str(out, ",\"dispatched\":");
    sb_int(out, (long long)bg_sched.stats.dispatched);
    sb_str(out, ",\"completed\":");
    sb_int(out, (long long)bg_sched.stats.completed);
    sb_str(out, ",\"failed\":");
    sb_int(out, (long long)bg_sched.stats.failed);
    sb_str(out, ",\"cancelled\":");
    sb_int(out, (long long)bg_sched.stats.cancelled);
    sb_str(out, ",\"deferred_busy\":");
    sb_int(out, (long long)bg_sched.stats.deferred_busy);
    sb_str(out, ",\"deferred_thermal\":");
    sb_int(out, (long long)bg_sched.stats.deferred_thermal);
    sb_str(out, ",\"deferred_credits\":");
    sb_int(out, (long long)bg_sched.stats.deferred_credits);
    sb_str(out, ",\"paused_protect\":");
    sb_int(out, (long long)bg_sched.stats.paused_protect);
    sb_str(out, "}}");
    scePthreadMutexUnlock(&sched_mu);
    if (!out->oom) *http_status = 200;
}

void api_sched_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!sched_ready) {
        *http_status = 503;
        api_json_error(out, "Background scheduler unavailable.", "server_error", "scheduler_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Scheduler body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", name[BG_MAX_NAME] = "", prio_s[16] = "normal", therm_s[16] = "normal";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "name"), name, sizeof(name));
    sofa_jstr(pool, json_get(pool, root, "priority"), prio_s, sizeof(prio_s));
    sofa_jstr(pool, json_get(pool, root, "thermal_state"), therm_s, sizeof(therm_s));
    int n_id = json_get(pool, root, "job_id");
    int n_cost = json_get(pool, root, "credit_cost");
    int n_prev = json_get(pool, root, "allow_in_preventive");
    int n_ret = json_get(pool, root, "max_retries");
    int n_ok = json_get(pool, root, "ok");
    int n_awake = json_get(pool, root, "console_awake");
    int n_busy = json_get(pool, root, "foreground_busy");
    uint64_t job_id = (n_id >= 0 && pool[n_id].type == J_NUM && pool[n_id].num >= 0) ? (uint64_t)pool[n_id].num : 0u;
    uint32_t cost = (n_cost >= 0 && pool[n_cost].type == J_NUM && pool[n_cost].num >= 0) ? (uint32_t)pool[n_cost].num : 10u;
    int allow_prev = (n_prev >= 0 && pool[n_prev].type == J_BOOL) ? pool[n_prev].b : 0;
    uint32_t max_ret = (n_ret >= 0 && pool[n_ret].type == J_NUM && pool[n_ret].num >= 0) ? (uint32_t)pool[n_ret].num : 1u;
    int job_ok = (n_ok >= 0 && pool[n_ok].type == J_BOOL) ? pool[n_ok].b : 1;
    int console_awake = (n_awake >= 0 && pool[n_awake].type == J_BOOL) ? pool[n_awake].b : 1;
    int fg_busy = (n_busy >= 0 && pool[n_busy].type == J_BOOL) ? pool[n_busy].b : api_busy;
    free(pool);

    uint64_t ts = sofa_now_ms();
    int rc = BG_ERR_ARG;
    scePthreadMutexLock(&sched_mu);
    if (!strcmp(action, "submit")) {
        BgPriority prio = !strcmp(prio_s, "high") ? BG_PRIO_HIGH
                        : !strcmp(prio_s, "low")  ? BG_PRIO_LOW : BG_PRIO_NORMAL;
        BgJobSpec spec = {
            .name = name,
            .priority = prio,
            .credit_cost = cost,
            .allow_in_preventive = allow_prev,
            .max_retries = max_ret,
            .not_before_ms = ts,
        };
        uint64_t assigned = 0;
        rc = bg_sched_submit(&bg_sched, &spec, ts, &assigned);
        uint32_t cred = bg_sched.credits;
        scePthreadMutexUnlock(&sched_mu);
        if (rc == BG_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"submit\",\"job_id\":");
            sb_int(out, (long long)assigned);
            sb_str(out, ",\"credits\":");
            sb_int(out, (long long)cred);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "tick")) {
        ThermalState th = !strcmp(therm_s, "protect")    ? THERMAL_STATE_PROTECT
                        : !strcmp(therm_s, "preventive") ? THERMAL_STATE_PREVENTIVE : THERMAL_STATE_NORMAL;
        BgTickInput in = {
            .now_ms = ts,
            .console_awake = console_awake,
            .foreground_busy = fg_busy,
            .thermal_state = th,
        };
        BgTickResult res;
        memset(&res, 0, sizeof(res));
        rc = bg_sched_tick(&bg_sched, &in, &res);
        scePthreadMutexUnlock(&sched_mu);
        if (rc == BG_OK) {
            const char* dec = bg_decision_str(res.decision);
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"tick\",\"decision\":");
            sb_json_str(out, dec, strlen(dec));
            sb_str(out, ",\"job_id\":");
            sb_int(out, (long long)res.job_id);
            sb_str(out, ",\"credits_after\":");
            sb_int(out, (long long)res.credits_after);
            sb_str(out, ",\"should_yield_running\":");
            sb_str(out, res.should_yield_running ? "true" : "false");
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "complete")) {
        rc = bg_sched_complete(&bg_sched, job_id, job_ok, ts);
        uint32_t cred = bg_sched.credits;
        scePthreadMutexUnlock(&sched_mu);
        if (rc == BG_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"complete\",\"job_id\":");
            sb_int(out, (long long)job_id);
            sb_str(out, ",\"credits\":");
            sb_int(out, (long long)cred);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "cancel")) {
        rc = bg_sched_cancel(&bg_sched, job_id, ts);
        uint32_t cred = bg_sched.credits;
        scePthreadMutexUnlock(&sched_mu);
        if (rc == BG_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"cancel\",\"job_id\":");
            sb_int(out, (long long)job_id);
            sb_str(out, ",\"credits\":");
            sb_int(out, (long long)cred);
            sb_str(out, "}");
            return;
        }
    } else {
        scePthreadMutexUnlock(&sched_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported scheduler action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == BG_ERR_NOT_FOUND) ? 404
                 : (rc == BG_ERR_EXISTS || rc == BG_ERR_FULL || rc == BG_ERR_STATE) ? 409 : 400;
    api_json_error(out, bg_status_str(rc), "invalid_request_error", "scheduler_rejected");
}

