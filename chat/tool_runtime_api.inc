// ---- Firewall-Gated Tool Runtime (P2-03): CPU-only, under tool_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
static OrbisPthreadMutex tool_mu;
static ToolRuntime tool_rt;
static int tool_ready;

static void tool_audit_cb(void* ctx, const char* json_line, size_t len) {
    (void)ctx;
    if (json_line && len > 0) say("tool_audit: %.*s", (int)(len < 240u ? len : 240u), json_line);
}

static int tool_echo_fn(void* ctx, const char* principal, const char* target, const char* args_json,
                        char* out_buf, size_t out_cap, size_t* out_len) {
    (void)ctx; (void)principal; (void)target;
    if (!out_buf || !out_cap || !out_len) return -1;
    const char* src = args_json ? args_json : "{}";
    size_t n = strlen(src);
    if (n >= out_cap) n = out_cap - 1u;
    memcpy(out_buf, src, n);
    out_buf[n] = 0;
    *out_len = n;
    return 0;
}

static int tool_console_info_fn(void* ctx, const char* principal, const char* target, const char* args_json,
                                char* out_buf, size_t out_cap, size_t* out_len) {
    (void)ctx; (void)principal; (void)target; (void)args_json;
    if (!out_buf || !out_cap || !out_len) return -1;
    int n = snprintf(out_buf, out_cap, "{\"model\":\"%s\",\"busy\":%s}", MODEL_NAME, api_busy ? "true" : "false");
    if (n < 0 || (size_t)n >= out_cap) return -1;
    *out_len = (size_t)n;
    return 0;
}

static int tool_lora_status_fn(void* ctx, const char* principal, const char* target, const char* args_json,
                               char* out_buf, size_t out_cap, size_t* out_len) {
    (void)ctx; (void)principal; (void)target; (void)args_json;
    if (!out_buf || !out_cap || !out_len) return -1;
    Sb sb;
    sb_init(&sb);
    LORA_LOCK();
    const char* active = lora_reg.active ? lora_reg.active->manifest.name : NULL;
    uint64_t used = lora_reg.used;
    uint64_t budget = lora_reg.budget;
    sb_str(&sb, "{\"active\":");
    if (active) sb_json_str(&sb, active, strlen(active));
    else sb_str(&sb, "null");
    sb_str(&sb, ",\"used_bytes\":");
    sb_int(&sb, (long long)used);
    sb_str(&sb, ",\"budget_bytes\":");
    sb_int(&sb, (long long)budget);
    sb_str(&sb, "}");
    LORA_UNLOCK();
    if (sb.oom || !sb.p) { sb_free(&sb); return -1; }
    size_t k = sb.n < out_cap ? sb.n : out_cap - 1u;
    memcpy(out_buf, sb.p, k);
    out_buf[k] = 0;
    *out_len = k;
    sb_free(&sb);
    return 0;
}

static int tool_thermal_status_fn(void* ctx, const char* principal, const char* target, const char* args_json,
                                  char* out_buf, size_t out_cap, size_t* out_len) {
    (void)ctx; (void)principal; (void)target; (void)args_json;
    if (!out_buf || !out_cap || !out_len) return -1;
    if (!thermal_ready) {
        int n = snprintf(out_buf, out_cap, "{\"ok\":false,\"error\":\"thermal_unavailable\"}");
        if (n < 0 || (size_t)n >= out_cap) return -1;
        *out_len = (size_t)n;
        return 0;
    }
    scePthreadMutexLock(&thermal_mu);
    const char* sname = thermal_state_str(thermal_gov.state);
    int has_ok = thermal_sensor.has_ok;
    uint64_t samples = thermal_sensor.samples;
    int stopped = thermal_sensor.stopped;
    int32_t last_mc = thermal_sensor.last_mc;
    scePthreadMutexUnlock(&thermal_mu);
    int n = snprintf(out_buf, out_cap,
                     "{\"ok\":true,\"state\":\"%s\",\"source\":\"%s\",\"last_temp_mc\":%d,\"samples\":%llu,\"stopped\":%s}",
                     sname, has_ok ? "sensor" : "manual", (int)last_mc,
                     (unsigned long long)samples, stopped ? "true" : "false");
    if (n < 0 || (size_t)n >= out_cap) return -1;
    *out_len = (size_t)n;
    return 0;
}

static int tool_rag_query_fn(void* ctx, const char* principal, const char* target, const char* args_json,
                             char* out_buf, size_t out_cap, size_t* out_len) {
    (void)ctx; (void)principal; (void)target;
    if (!out_buf || !out_cap || !out_len) return -1;
    if (!drag_mu_ready) return -1;
    char query[256] = "";
    size_t max_hits = 3u;
    JNode pool[64];
    int root = json_parse(args_json ? args_json : "{}", strlen(args_json ? args_json : "{}"), pool, 64);
    if (root >= 0 && pool[root].type == J_OBJ) {
        sofa_jstr(pool, json_get(pool, root, "query"), query, sizeof(query));
        int nh = json_get(pool, root, "max_hits");
        if (nh >= 0 && pool[nh].type == J_NUM && pool[nh].num >= 1.0) {
            max_hits = (size_t)pool[nh].num;
            if (max_hits > 4u) max_hits = 4u;
        }
    }
    if (!query[0]) return -1;
    DragHit* hits = calloc(4u, sizeof(DragHit));
    if (!hits) return -1;
    size_t n = 0u;
    scePthreadMutexLock(&drag_mu);
    int rc = drag_query(&g_disk_rag, query, NULL, hits, max_hits, &n);
    scePthreadMutexUnlock(&drag_mu);
    if (rc != DRAG_OK) { free(hits); return -1; }
    Sb sb;
    sb_init(&sb);
    sb_str(&sb, "{\"count\":");
    sb_int(&sb, (long long)n);
    sb_str(&sb, ",\"hits\":[");
    for (size_t i = 0u; i < n; i++) {
        if (i > 0u) sb_str(&sb, ",");
        sb_str(&sb, "{\"id\":");
        sb_json_str(&sb, hits[i].id, strlen(hits[i].id));
        sb_str(&sb, ",\"title\":");
        sb_json_str(&sb, hits[i].title, strlen(hits[i].title));
        sb_str(&sb, ",\"text\":");
        size_t tlen = strlen(hits[i].text);
        if (tlen > 240u) tlen = 240u;
        sb_json_str(&sb, hits[i].text, tlen);
        sb_str(&sb, "}");
    }
    sb_str(&sb, "]}");
    free(hits);
    if (sb.oom || !sb.p) { sb_free(&sb); return -1; }
    size_t k = sb.n < out_cap ? sb.n : out_cap - 1u;
    memcpy(out_buf, sb.p, k);
    out_buf[k] = 0;
    *out_len = k;
    sb_free(&sb);
    return 0;
}

static int tool_memory_query_fn(void* ctx, const char* principal, const char* target, const char* args_json,
                                char* out_buf, size_t out_cap, size_t* out_len) {
    (void)ctx; (void)target;
    if (!out_buf || !out_cap || !out_len) return -1;
    if (!mem_ready) return -1;
    char query[256] = "";
    size_t limit = 3u;
    JNode pool[64];
    int root = json_parse(args_json ? args_json : "{}", strlen(args_json ? args_json : "{}"), pool, 64);
    if (root >= 0 && pool[root].type == J_OBJ) {
        sofa_jstr(pool, json_get(pool, root, "query"), query, sizeof(query));
        int nl = json_get(pool, root, "limit");
        if (nl >= 0 && pool[nl].type == J_NUM && pool[nl].num >= 1.0) {
            limit = (size_t)pool[nl].num;
            if (limit > 4u) limit = 4u;
        }
    }
    if (!query[0]) return -1;
    MemCaller caller;
    memset(&caller, 0, sizeof(caller));
    snprintf(caller.principal, sizeof(caller.principal), "%s", principal && principal[0] ? principal : "api");
    caller.authenticated = 1;
    MemQuery q;
    memset(&q, 0, sizeof(q));
    q.text = query;
    q.top_k = limit;
    MemHit hits[4];
    size_t n = 0u;
    MemSearchStats stats;
    memset(&stats, 0, sizeof(stats));
    scePthreadMutexLock(&mem_mu);
    int rc = mem_search(&mem_store, &caller, &q, sofa_now_ms(), hits, 4u, &n, &stats);
    scePthreadMutexUnlock(&mem_mu);
    if (rc != MEM_OK) return -1;
    Sb sb;
    sb_init(&sb);
    sb_str(&sb, "{\"count\":");
    sb_int(&sb, (long long)n);
    sb_str(&sb, ",\"hits\":[");
    for (size_t i = 0u; i < n; i++) {
        if (i > 0u) sb_str(&sb, ",");
        sb_str(&sb, "{\"key\":");
        sb_json_str(&sb, hits[i].key, strlen(hits[i].key));
        sb_str(&sb, ",\"owner\":");
        sb_json_str(&sb, hits[i].owner, strlen(hits[i].owner));
        sb_str(&sb, "}");
    }
    sb_str(&sb, "]}");
    if (sb.oom || !sb.p) { sb_free(&sb); return -1; }
    size_t k = sb.n < out_cap ? sb.n : out_cap - 1u;
    memcpy(out_buf, sb.p, k);
    out_buf[k] = 0;
    *out_len = k;
    sb_free(&sb);
    return 0;
}

static void tool_config(void) {
    if (scePthreadMutexInit(&tool_mu, NULL, "garlic_tool")) return;
    if (tool_rt_init(&tool_rt, &firewall, tool_audit_cb, NULL) != TOOL_OK) return;
    ToolSpec specs[] = {
        { .name = "echo", .handler = tool_echo_fn, .ctx = NULL, .requires_confirm = 0, .max_calls = 100u },
        { .name = "console_info", .handler = tool_console_info_fn, .ctx = NULL, .requires_confirm = 1, .max_calls = 100u },
        { .name = "lora_status", .handler = tool_lora_status_fn, .ctx = NULL, .requires_confirm = 0, .max_calls = 100u },
        { .name = "thermal_status", .handler = tool_thermal_status_fn, .ctx = NULL, .requires_confirm = 0, .max_calls = 100u },
        { .name = "rag_query", .handler = tool_rag_query_fn, .ctx = NULL, .requires_confirm = 0, .max_calls = 100u },
        { .name = "memory_query", .handler = tool_memory_query_fn, .ctx = NULL, .requires_confirm = 0, .max_calls = 100u },
    };
    for (size_t i = 0u; i < sizeof(specs) / sizeof(specs[0]); i++) tool_rt_register(&tool_rt, &specs[i]);
    tool_ready = 1;
    say("tool_runtime: initialized (echo, console_info, lora_status, thermal_status, rag_query, memory_query)");
}

void api_tools_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!tool_ready) {
        *http_status = 503;
        api_json_error(out, "Tool runtime unavailable.", "server_error", "tools_unavailable");
        return;
    }
    scePthreadMutexLock(&tool_mu);
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"total_allowed\":");
    sb_int(out, (long long)tool_rt.total_allowed);
    sb_str(out, ",\"total_denied\":");
    sb_int(out, (long long)tool_rt.total_denied);
    sb_str(out, ",\"total_executed\":");
    sb_int(out, (long long)tool_rt.total_executed);
    sb_str(out, ",\"tools\":[");
    int first = 1;
    for (uint32_t i = 0u; i < TOOL_MAX_TOOLS; i++) {
        const ToolEntry* e = &tool_rt.tools[i];
        if (!e->in_use) continue;
        if (!first) sb_str(out, ",");
        first = 0;
        sb_str(out, "{\"name\":");
        sb_json_str(out, e->name, strlen(e->name));
        sb_str(out, ",\"requires_confirm\":");
        sb_str(out, e->requires_confirm ? "true" : "false");
        sb_str(out, ",\"max_calls\":");
        sb_int(out, (long long)e->max_calls);
        sb_str(out, ",\"calls_used\":");
        sb_int(out, (long long)e->calls_used);
        sb_str(out, "}");
    }
    sb_str(out, "]}");
    scePthreadMutexUnlock(&tool_mu);
    if (!out->oom) *http_status = 200;
}

void api_tools_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!tool_ready) {
        *http_status = 503;
        api_json_error(out, "Tool runtime unavailable.", "server_error", "tools_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Tools body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char principal[FW_MAX_TEXT] = "api", tname[TOOL_MAX_NAME] = "", target[TOOL_MAX_TARGET] = "local";
    char* args_buf = malloc(TOOL_MAX_ARGS + 16u);
    char* out_buf = malloc(TOOL_MAX_OUTPUT);
    if (!args_buf || !out_buf) {
        free(args_buf); free(out_buf); free(pool);
        out->oom = 1;
        return;
    }
    snprintf(args_buf, TOOL_MAX_ARGS + 16u, "{}");
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    int n_name = json_get(pool, root, "tool_name");
    if (n_name < 0) n_name = json_get(pool, root, "tool");
    if (n_name >= 0) sofa_jstr(pool, n_name, tname, sizeof(tname));
    int n_targ = json_get(pool, root, "target");
    if (n_targ >= 0) sofa_jstr(pool, n_targ, target, sizeof(target));
    int n_args = json_get(pool, root, "args_json");
    if (n_args < 0) n_args = json_get(pool, root, "args");
    if (n_args >= 0) sofa_jstr(pool, n_args, args_buf, TOOL_MAX_ARGS + 16u);
    int n_conf = json_get(pool, root, "confirm_granted");
    int confirm = (n_conf >= 0 && pool[n_conf].type == J_BOOL) ? pool[n_conf].b : 0;
    free(pool);

    ToolCaller caller;
    memset(&caller, 0, sizeof(caller));
    snprintf(caller.principal, sizeof(caller.principal), "%s", principal);
    caller.authenticated = principal[0] ? 1 : 0;

    ToolCallReq req = {
        .tool_name = tname,
        .target = target,
        .args_json = args_buf,
        .args_len = strlen(args_buf),
        .confirm_granted = confirm,
    };
    ToolCallResult res;
    memset(&res, 0, sizeof(res));
    memset(out_buf, 0, TOOL_MAX_OUTPUT);

    scePthreadMutexLock(&tool_mu);
    int rc = tool_rt_invoke(&tool_rt, &caller, &req, out_buf, TOOL_MAX_OUTPUT, &res);
    scePthreadMutexUnlock(&tool_mu);
    free(args_buf);

    if (rc == TOOL_OK) {
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"tool\":");
        sb_json_str(out, tname, strlen(tname));
        sb_str(out, ",\"output\":");
        sb_json_str(out, out_buf, res.out_len);
        sb_str(out, "}");
        free(out_buf);
        return;
    }
    free(out_buf);
    *http_status = (rc == TOOL_ERR_AUTH || rc == TOOL_ERR_DENIED) ? 403
                 : (rc == TOOL_ERR_NOT_FOUND) ? 404
                 : (rc == TOOL_ERR_CONFIRM_REQUIRED || rc == TOOL_ERR_QUOTA) ? 409 : 400;
    api_json_error(out, tool_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "tool_rejected");
}

