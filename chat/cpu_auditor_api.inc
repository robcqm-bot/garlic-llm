// ---- Asymmetric CPU Auditor (P2-09): CPU-only, under aud_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
static OrbisPthreadMutex aud_mu;
static CpuAuditor cpu_aud;
static int aud_ready;

static uint64_t aud_clock_us(void* ctx) {
    (void)ctx;
    double t = now();
    return t > 0.0 ? (uint64_t)(t * 1000000.0) : 0u;
}

static void aud_config(void) {
    if (scePthreadMutexInit(&aud_mu, NULL, "garlic_aud")) return;
    AudConfig cfg = {
        .require_valid_json_for_critical = 1,
        .max_json_depth = 8u,
        .block_injection_markers = 1,
        .drop_oldest_on_async_full = 0,
    };
    if (aud_init(&cpu_aud, &cfg, &firewall, aud_clock_us, NULL) == AUD_OK) {
        aud_ready = 1;
        say("cpu_auditor: initialized (max_depth=%u, fail_closed_queue=1)", (unsigned)cfg.max_json_depth);
    }
}

void api_auditor_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!aud_ready) {
        *http_status = 503;
        api_json_error(out, "CPU auditor subsystem unavailable.", "server_error", "auditor_unavailable");
        return;
    }
    AudStats st;
    memset(&st, 0, sizeof(st));
    scePthreadMutexLock(&aud_mu);
    uint32_t pending = aud_pending_count(&cpu_aud);
    uint32_t rules = cpu_aud.nrules;
    aud_get_stats(&cpu_aud, &st);
    int req_json = cpu_aud.cfg.require_valid_json_for_critical;
    uint32_t max_depth = cpu_aud.cfg.max_json_depth;
    int blk_inj = cpu_aud.cfg.block_injection_markers;
    int drop_old = cpu_aud.cfg.drop_oldest_on_async_full;
    scePthreadMutexUnlock(&aud_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"pending\":");
    sb_int(out, (long long)pending);
    sb_str(out, ",\"rules\":");
    sb_int(out, (long long)rules);
    sb_str(out, ",\"require_valid_json_for_critical\":");
    sb_str(out, req_json ? "true" : "false");
    sb_str(out, ",\"max_json_depth\":");
    sb_int(out, (long long)max_depth);
    sb_str(out, ",\"block_injection_markers\":");
    sb_str(out, blk_inj ? "true" : "false");
    sb_str(out, ",\"drop_oldest_on_async_full\":");
    sb_str(out, drop_old ? "true" : "false");
    sb_str(out, ",\"stats\":{\"sync_checks\":");
    sb_int(out, (long long)st.sync_checks);
    sb_str(out, ",\"sync_allowed\":");
    sb_int(out, (long long)st.sync_allowed);
    sb_str(out, ",\"sync_blocked\":");
    sb_int(out, (long long)st.sync_blocked);
    sb_str(out, ",\"async_enqueued\":");
    sb_int(out, (long long)st.async_enqueued);
    sb_str(out, ",\"async_dropped\":");
    sb_int(out, (long long)st.async_dropped);
    sb_str(out, ",\"async_processed\":");
    sb_int(out, (long long)st.async_processed);
    sb_str(out, ",\"async_flagged\":");
    sb_int(out, (long long)st.async_flagged);
    sb_str(out, ",\"async_blocked\":");
    sb_int(out, (long long)st.async_blocked);
    sb_str(out, ",\"budget_stops\":");
    sb_int(out, (long long)st.budget_stops);
    sb_str(out, ",\"p95_cpu_us\":");
    sb_int(out, (long long)st.p95_cpu_us);
    sb_str(out, ",\"max_cpu_us\":");
    sb_int(out, (long long)st.max_cpu_us);
    sb_str(out, "}}");
    if (!out->oom) *http_status = 200;
}

void api_auditor_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!aud_ready) {
        *http_status = 503;
        api_json_error(out, "CPU auditor subsystem unavailable.", "server_error", "auditor_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Auditor body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", principal[AUD_MAX_PRINCIPAL] = "api", target[AUD_MAX_ACTION] = "exec";
    char payload[AUD_MAX_TEXT + 16] = "", pattern[AUD_MAX_PATTERN + 4] = "", verdict_s[16] = "block";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    int n_targ = json_get(pool, root, "target_action");
    if (n_targ < 0) n_targ = json_get(pool, root, "tool_action");
    if (n_targ >= 0) sofa_jstr(pool, n_targ, target, sizeof(target));
    else if (!strcmp(action, "enqueue")) snprintf(target, sizeof(target), "content");
    sofa_jstr(pool, json_get(pool, root, "payload"), payload, sizeof(payload));
    sofa_jstr(pool, json_get(pool, root, "pattern"), pattern, sizeof(pattern));
    int n_verd = json_get(pool, root, "verdict");
    if (n_verd >= 0) sofa_jstr(pool, n_verd, verdict_s, sizeof(verdict_s));
    int n_bud = json_get(pool, root, "budget_us");
    int n_max = json_get(pool, root, "max_items");
    uint32_t budget_us = (n_bud >= 0 && pool[n_bud].type == J_NUM && pool[n_bud].num > 0) ? (uint32_t)pool[n_bud].num : 5000u;
    uint32_t max_items = (n_max >= 0 && pool[n_max].type == J_NUM && pool[n_max].num > 0) ? (uint32_t)pool[n_max].num : 16u;
    if (max_items > 16u) max_items = 16u;
    free(pool);

    int rc = AUD_ERR_ARG;
    scePthreadMutexLock(&aud_mu);
    if (!strcmp(action, "check_critical")) {
        AudResult res;
        rc = aud_check_critical_sync(&cpu_aud, principal, target, payload, strlen(payload), &res);
        scePthreadMutexUnlock(&aud_mu);
        if (rc == AUD_OK) {
            const char* vs = aud_verdict_str(res.verdict);
            *http_status = (res.verdict == AUD_VERDICT_ALLOW) ? 200 : 403;
            sb_str(out, res.verdict == AUD_VERDICT_ALLOW
                            ? "{\"ok\":true,\"action\":\"check_critical\",\"verdict\":"
                            : "{\"ok\":false,\"action\":\"check_critical\",\"verdict\":");
            sb_json_str(out, vs, strlen(vs));
            sb_str(out, ",\"seq\":");
            sb_int(out, (long long)res.seq);
            sb_str(out, ",\"reason\":");
            sb_json_str(out, res.reason, strlen(res.reason));
            sb_str(out, ",\"duration_us\":");
            sb_int(out, (long long)res.duration_us);
            sb_str(out, ",\"redacted\":");
            sb_str(out, res.redaction_triggered ? "true" : "false");
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "enqueue")) {
        uint64_t seq = 0u;
        rc = aud_enqueue_content_async(&cpu_aud, principal, target, payload, strlen(payload), sofa_now_ms(), &seq);
        uint32_t pending = aud_pending_count(&cpu_aud);
        scePthreadMutexUnlock(&aud_mu);
        if (rc == AUD_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"enqueue\",\"seq\":");
            sb_int(out, (long long)seq);
            sb_str(out, ",\"pending\":");
            sb_int(out, (long long)pending);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "drain")) {
        AudResult results[16];
        size_t n = 0u;
        rc = aud_drain_async(&cpu_aud, budget_us, max_items, results, 16u, &n);
        uint32_t pending = aud_pending_count(&cpu_aud);
        scePthreadMutexUnlock(&aud_mu);
        if (rc == AUD_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"drain\",\"drained\":");
            sb_int(out, (long long)n);
            sb_str(out, ",\"pending\":");
            sb_int(out, (long long)pending);
            sb_str(out, ",\"results\":[");
            for (size_t i = 0u; i < n; i++) {
                const char* vs = aud_verdict_str(results[i].verdict);
                if (i > 0u) sb_str(out, ",");
                sb_str(out, "{\"seq\":");
                sb_int(out, (long long)results[i].seq);
                sb_str(out, ",\"verdict\":");
                sb_json_str(out, vs, strlen(vs));
                sb_str(out, ",\"reason\":");
                sb_json_str(out, results[i].reason, strlen(results[i].reason));
                sb_str(out, ",\"duration_us\":");
                sb_int(out, (long long)results[i].duration_us);
                sb_str(out, ",\"redacted\":");
                sb_str(out, results[i].redaction_triggered ? "true" : "false");
                sb_str(out, "}");
            }
            sb_str(out, "]}");
            return;
        }
    } else if (!strcmp(action, "add_pattern")) {
        AudVerdict v = (!strcmp(verdict_s, "flag") || !strcmp(verdict_s, "alert")) ? AUD_VERDICT_FLAG
                     : (!strcmp(verdict_s, "block") || !strcmp(verdict_s, "deny")) ? AUD_VERDICT_BLOCK
                     : (AudVerdict)99;
        rc = (v == AUD_VERDICT_FLAG || v == AUD_VERDICT_BLOCK)
                 ? aud_add_pattern(&cpu_aud, pattern, v)
                 : AUD_ERR_ARG;
        uint32_t rules = cpu_aud.nrules;
        scePthreadMutexUnlock(&aud_mu);
        if (rc == AUD_OK) {
            const char* vs = aud_verdict_str(v);
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"add_pattern\",\"verdict\":");
            sb_json_str(out, vs, strlen(vs));
            sb_str(out, ",\"rules\":");
            sb_int(out, (long long)rules);
            sb_str(out, "}");
            return;
        }
    } else {
        scePthreadMutexUnlock(&aud_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported auditor action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == AUD_ERR_QUEUE_FULL) ? 409 : 400;
    api_json_error(out, aud_status_str(rc), "invalid_request_error", "auditor_rejected");
}

