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

static void tool_config(void) {
    if (scePthreadMutexInit(&tool_mu, NULL, "garlic_tool")) return;
    if (tool_rt_init(&tool_rt, &firewall, tool_audit_cb, NULL) != TOOL_OK) return;
    ToolSpec s_echo = { .name = "echo", .handler = tool_echo_fn, .ctx = NULL, .requires_confirm = 0, .max_calls = 100u };
    ToolSpec s_info = { .name = "console_info", .handler = tool_console_info_fn, .ctx = NULL, .requires_confirm = 1, .max_calls = 100u };
    tool_rt_register(&tool_rt, &s_echo);
    tool_rt_register(&tool_rt, &s_info);
    tool_ready = 1;
    say("tool_runtime: initialized (echo, console_info)");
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
    char principal[FW_MAX_TEXT] = "api", tname[TOOL_MAX_NAME] = "", target[TOOL_MAX_TARGET] = "*";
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

