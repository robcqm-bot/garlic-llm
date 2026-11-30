// ---- Sidecar IPC ingress (P2-04, PR-27): firewall-gated, pure CPU, fail-closed ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
#define SIDECAR_CLIENTS_FILE "/data/garlic_sidecar_clients.txt"
static OrbisPthreadMutex sidecar_mu;
static Sidecar sidecar;
static int sidecar_ready;

static void sidecar_audit(void* ctx, const char* json_line, size_t len) {
    (void)ctx;
    if (!json_line || !len) return;
    say("sidecar audit: %.*s", (int)(len > 256 ? 256 : len), json_line);
}

static int sidecar_dispatch(void* ctx, const char* principal, const char* app_id, SidecarOp op,
                            const char* safe_payload, size_t payload_len, uint32_t max_tokens,
                            char* out_body, size_t out_cap, size_t* out_len) {
    (void)ctx;
    (void)principal;
    (void)app_id;
    (void)safe_payload;
    (void)payload_len;
    (void)max_tokens;
    if (op == SCAR_OP_PING) {
        int n = snprintf(out_body, out_cap, "{\"ok\":true,\"op\":\"ping\",\"version\":%u}", SIDECAR_API_VERSION);
        if (n < 0 || (size_t)n >= out_cap) return -1;
        *out_len = (size_t)n;
        return 0;
    }
    if (op == SCAR_OP_CAPABILITIES) {
        int n = snprintf(out_body, out_cap,
                         "{\"ok\":true,\"op\":\"capabilities\",\"version\":%u,"
                         "\"ops\":[\"ping\",\"capabilities\",\"memory-query\"],\"gpu_queue_isolated\":true}",
                         SIDECAR_API_VERSION);
        if (n < 0 || (size_t)n >= out_cap) return -1;
        *out_len = (size_t)n;
        return 0;
    }
    if (op == SCAR_OP_MEMORY_QUERY) {
        uint64_t direct_b = 0, flex_b = 0;
        int d_rc = api_direct_total(NULL, &direct_b);
        int f_rc = api_flexible_available(NULL, &flex_b);
        int n = snprintf(out_body, out_cap,
                         "{\"ok\":true,\"op\":\"memory-query\",\"version\":%u,"
                         "\"direct_total_bytes\":%llu,\"flex_available_bytes\":%llu,"
                         "\"direct_ok\":%s,\"flex_ok\":%s}",
                         SIDECAR_API_VERSION,
                         (unsigned long long)(d_rc == 0 ? direct_b : 0ull),
                         (unsigned long long)(f_rc == 0 ? flex_b : 0ull),
                         d_rc == 0 ? "true" : "false", f_rc == 0 ? "true" : "false");
        if (n < 0 || (size_t)n >= out_cap) return -1;
        *out_len = (size_t)n;
        return 0;
    }
    return -1;
}

static void sidecar_parse_clients(Sidecar* sc, const char* txt, size_t n, int* out_added, int* out_rejected) {
    int added = 0, rejected = 0;
    size_t i = 0;
    while (i < n) {
        while (i < n && (txt[i] == '\r' || txt[i] == '\n' || txt[i] == ' ' || txt[i] == '\t')) i++;
        size_t start = i;
        while (i < n && txt[i] != '\r' && txt[i] != '\n') i++;
        size_t len = i - start;
        if (!len || txt[start] == '#') continue;
        char line[256];
        if (len >= sizeof(line)) { rejected++; continue; }
        memcpy(line, txt + start, len);
        line[len] = 0;
        char app_id[SIDECAR_MAX_APP_ID], principal[FW_MAX_TEXT], tok_buf[SIDECAR_MAX_TOKEN];
        unsigned ops_mask = 0, max_tok = 0, max_rpm = 0;
        if (sscanf(line, "%47s %95s %63s %x %u %u", app_id, principal, tok_buf, &ops_mask, &max_tok, &max_rpm) == 6 &&
            sidecar_register_client(sc, app_id, principal, tok_buf, ops_mask, max_tok, max_rpm) == SCAR_OK) {
            added++;
        } else {
            rejected++;
        }
        memset(tok_buf, 0, sizeof(tok_buf));
        memset(line, 0, sizeof(line));
    }
    if (out_added) *out_added = added;
    if (out_rejected) *out_rejected = rejected;
}

static void sidecar_config(void) {
    if (scePthreadMutexInit(&sidecar_mu, NULL, "garlic_sidecar")) return;
    if (sidecar_init(&sidecar, &firewall, sidecar_dispatch, NULL, sidecar_audit, NULL) != SCAR_OK) return;
    sidecar_ready = 1;
    size_t n = 0;
    char* txt = (char*)read_all(SIDECAR_CLIENTS_FILE, &n);
    if (!txt || !n) {
        free(txt);
        say("sidecar: no %s (fail-closed 403 default)", SIDECAR_CLIENTS_FILE);
        return;
    }
    int added = 0, rejected = 0;
    sidecar_parse_clients(&sidecar, txt, n, &added, &rejected);
    memset(txt, 0, n);
    free(txt);
    say("sidecar: initialized with %d registered clients (%d rejected)", added, rejected);
}

static int sidecar_parse_op(const char* name, SidecarOp* op) {
    if (!strcmp(name, "ping")) { *op = SCAR_OP_PING; return 0; }
    if (!strcmp(name, "capabilities")) { *op = SCAR_OP_CAPABILITIES; return 0; }
    if (!strcmp(name, "memory-query")) { *op = SCAR_OP_MEMORY_QUERY; return 0; }
    if (!strcmp(name, "completion")) { *op = SCAR_OP_COMPLETION; return 0; }
    if (!strcmp(name, "event-emit")) { *op = SCAR_OP_EVENT_EMIT; return 0; }
    return -1;
}

static void sb_scrub_free(Sb* sb) {
    if (sb && sb->p && sb->n) memset(sb->p, 0, sb->n);
    if (sb) sb_free(sb);
}

static void sidecar_free_staging(Fw* fw, Sidecar* sc) {
    free(fw);
    if (sc) {
        memset(sc, 0, sizeof(*sc));
        free(sc);
    }
}

void api_sidecar_handle(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!sidecar_ready) {
        *http_status = 403;
        api_json_error(out, "Sidecar subsystem disabled (fail-closed).", "permission_error", "sidecar_denied");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) {
        out->oom = 1;
        return;
    }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Sidecar body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    int v_node = json_get(pool, root, "api_version");
    int app_node = json_get(pool, root, "app_id");
    int op_node = json_get(pool, root, "op");
    if (v_node < 0 || pool[v_node].type != J_NUM || app_node < 0 || pool[app_node].type != J_STR ||
        op_node < 0 || pool[op_node].type != J_STR) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Missing api_version, app_id, or op.", "invalid_request_error", "invalid_body");
        return;
    }
    Sb app_sb, op_sb, tok_sb, pay_sb;
    sb_init(&app_sb); sb_init(&op_sb); sb_init(&tok_sb); sb_init(&pay_sb);
    json_str_sb(pool, app_node, &app_sb);
    json_str_sb(pool, op_node, &op_sb);
    int tok_node = json_get(pool, root, "token");
    if (tok_node >= 0 && pool[tok_node].type == J_STR) json_str_sb(pool, tok_node, &tok_sb);
    int pay_node = json_get(pool, root, "payload");
    if (pay_node >= 0 && pool[pay_node].type == J_STR) json_str_sb(pool, pay_node, &pay_sb);
    int max_node = json_get(pool, root, "max_tokens");
    double max_val = (max_node >= 0 && pool[max_node].type == J_NUM) ? pool[max_node].num : 0.0;
    double ver_val = pool[v_node].num;
    free(pool);

    if (app_sb.oom || op_sb.oom || tok_sb.oom || pay_sb.oom) {
        sb_free(&app_sb); sb_free(&op_sb); sb_scrub_free(&tok_sb); sb_free(&pay_sb);
        out->oom = 1;
        return;
    }
    SidecarOp op = SCAR_OP_PING;
    if (!op_sb.p || sidecar_parse_op(op_sb.p, &op) || max_val < 0.0 || max_val > 1e6 || ver_val < 0.0) {
        sb_free(&app_sb); sb_free(&op_sb); sb_scrub_free(&tok_sb); sb_free(&pay_sb);
        *http_status = 400;
        api_json_error(out, "Unsupported sidecar op or numeric field.", "invalid_request_error", "invalid_body");
        return;
    }
    SidecarRequest req;
    req.api_version = (uint32_t)ver_val;
    req.app_id = app_sb.p ? app_sb.p : "";
    req.token = tok_sb.p ? tok_sb.p : "";
    req.op = op;
    req.max_tokens = (uint32_t)max_val;
    req.payload = pay_sb.p ? pay_sb.p : "";
    req.payload_len = pay_sb.n;

    SidecarResponse resp;
    scePthreadMutexLock(&sidecar_mu);
    int rc = (!firewall.loaded || firewall.nrules == 0 || sidecar.client_count == 0)
                 ? SCAR_ERR_DENIED
                 : sidecar_handle(&sidecar, &req, sceKernelGetProcessTime() / 1000u, &resp);
    scePthreadMutexUnlock(&sidecar_mu);

    sb_free(&app_sb); sb_free(&op_sb); sb_scrub_free(&tok_sb); sb_free(&pay_sb);
    if (rc == SCAR_OK) {
        *http_status = 200;
        sb_add(out, resp.body, resp.body_len);
    } else if (rc == SCAR_ERR_AUTH) {
        *http_status = 401;
        api_json_error(out, "Invalid sidecar app credentials.", "invalid_request_error", "sidecar_auth");
    } else if (rc == SCAR_ERR_DENIED) {
        *http_status = 403;
        api_json_error(out, "Sidecar access denied by fail-closed policy.", "permission_error", "sidecar_denied");
    } else if (rc == SCAR_ERR_QUOTA || rc == SCAR_ERR_BOUNDS) {
        *http_status = 413;
        api_json_error(out, "Sidecar quota or payload limit exceeded.", "invalid_request_error", "sidecar_quota");
    } else if (rc == SCAR_ERR_VERSION) {
        *http_status = 426;
        api_json_error(out, "Unsupported sidecar API version.", "invalid_request_error", "sidecar_version");
    } else if (rc == SCAR_ERR_RATE) {
        *http_status = 429;
        api_json_error(out, "Sidecar rate limit exceeded.", "rate_limit_error", "sidecar_rate");
    } else {
        *http_status = 400;
        api_json_error(out, "Sidecar request rejected.", "invalid_request_error", sidecar_status_str(rc));
    }
}

void api_sidecar_reload(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!sidecar_ready) {
        *http_status = 503;
        api_json_error(out, "Sidecar subsystem unavailable.", "server_error", "sidecar_unavailable");
        return;
    }
    Fw* next_fw = calloc(1, sizeof(*next_fw));
    Sidecar* next_sc = calloc(1, sizeof(*next_sc));
    if (!next_fw || !next_sc) {
        sidecar_free_staging(next_fw, next_sc);
        out->oom = 1;
        return;
    }
    fw_set_clock(next_fw, now);
    size_t fw_n = 0;
    char* fw_txt = (char*)read_all(FW_FILE, &fw_n);
    int fw_rc = (!fw_txt || !fw_n) ? fw_load(next_fw, "", 0) : fw_load(next_fw, fw_txt, fw_n);
    free(fw_txt);
    if (fw_rc != 0) {
        sidecar_free_staging(next_fw, next_sc);
        *http_status = 400;
        api_json_error(out, "Invalid /data/garlic_firewall.txt; previous policy preserved.",
                       "invalid_request_error", "invalid_firewall_policy");
        return;
    }
    if (sidecar_init(next_sc, &firewall, sidecar_dispatch, NULL, sidecar_audit, NULL) != SCAR_OK) {
        sidecar_free_staging(next_fw, next_sc);
        api_json_error(out, "Sidecar init failed.", "server_error", "sidecar_init_failed");
        return;
    }
    int added = 0, rejected = 0;
    size_t sc_n = 0;
    char* sc_txt = (char*)read_all(SIDECAR_CLIENTS_FILE, &sc_n);
    if (sc_txt && sc_n) sidecar_parse_clients(next_sc, sc_txt, sc_n, &added, &rejected);
    if (sc_txt && sc_n) memset(sc_txt, 0, sc_n);
    free(sc_txt);
    scePthreadMutexLock(&sidecar_mu);
    firewall = *next_fw;
    sidecar = *next_sc;
    sidecar.fw = &firewall;
    sidecar_ready = 1;
    int rules = firewall.nrules, redact = firewall.nredact;
    scePthreadMutexUnlock(&sidecar_mu);
    sidecar_free_staging(next_fw, next_sc);
    char buf[160];
    snprintf(buf, sizeof(buf),
             "{\"ok\":true,\"fw_rules\":%d,\"fw_redact\":%d,\"clients\":%d,\"rejected\":%d}",
             rules, redact, added, rejected);
    sb_str(out, buf);
    *http_status = 200;
}

