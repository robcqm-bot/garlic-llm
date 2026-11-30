// ---- Adaptive Capability & LoRA Router (P2-05): CPU-only, under router_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
static OrbisPthreadMutex router_mu;
static CapabilityRouter cap_router;
static int router_ready;

static void router_config(void) {
    if (scePthreadMutexInit(&router_mu, NULL, "garlic_rtr")) return;
    CapRuntimeProfile rt;
    memset(&rt, 0, sizeof(rt));
    snprintf(rt.base_arch, sizeof(rt.base_arch), "PMQ5");
    rt.arena_budget_bytes = (16u << 20);
    rt.supported_mod_mask = CAP_MOD_VALID_MASK;
    if (cap_router_init(&cap_router, &rt) == CAP_OK) {
        router_ready = 1;
        say("capability_router: initialized (arch=%s, arena=16MiB)", rt.base_arch);
    }
}

void api_router_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!router_ready) {
        *http_status = 503;
        api_json_error(out, "Capability router unavailable.", "server_error", "router_unavailable");
        return;
    }
    scePthreadMutexLock(&router_mu);
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"base_arch\":");
    sb_json_str(out, cap_router.runtime.base_arch, strlen(cap_router.runtime.base_arch));
    sb_str(out, ",\"arena_budget_bytes\":");
    sb_int(out, (long long)cap_router.runtime.arena_budget_bytes);
    sb_str(out, ",\"count\":");
    sb_int(out, (long long)cap_router.count);
    sb_str(out, ",\"routed_base\":");
    sb_int(out, (long long)cap_router.routed_base);
    sb_str(out, ",\"routed_lora\":");
    sb_int(out, (long long)cap_router.routed_lora);
    sb_str(out, ",\"routed_rag\":");
    sb_int(out, (long long)cap_router.routed_rag);
    sb_str(out, ",\"routed_tool\":");
    sb_int(out, (long long)cap_router.routed_tool);
    sb_str(out, ",\"rejected_registrations\":");
    sb_int(out, (long long)cap_router.rejected_registrations);
    sb_str(out, "}");
    scePthreadMutexUnlock(&router_mu);
    if (!out->oom) *http_status = 200;
}

void api_router_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!router_ready) {
        *http_status = 503;
        api_json_error(out, "Capability router unavailable.", "server_error", "router_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Router body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", name[CAP_MAX_NAME] = "", domain[CAP_MAX_DOMAIN] = "", arch[16] = "PMQ5";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "name"), name, sizeof(name));
    sofa_jstr(pool, json_get(pool, root, "domain"), domain, sizeof(domain));
    int n_arch = json_get(pool, root, "base_arch");
    if (n_arch >= 0) sofa_jstr(pool, n_arch, arch, sizeof(arch));
    int n_bin = json_get(pool, root, "bin_bytes");
    int n_ar = json_get(pool, root, "arena_bytes");
    int n_rank = json_get(pool, root, "rank");
    int n_mask = json_get(pool, root, "target_mod_mask");
    int n_unsup = json_get(pool, root, "has_unsupported_modules");
    int n_prio = json_get(pool, root, "priority");
    int n_en = json_get(pool, root, "enabled");
    int n_rag = json_get(pool, root, "needs_memory_rag");
    int n_tool = json_get(pool, root, "suggests_tool_call");
    int n_lat = json_get(pool, root, "max_latency_ms");

    uint64_t bin_b = (n_bin >= 0 && pool[n_bin].type == J_NUM && pool[n_bin].num > 0) ? (uint64_t)pool[n_bin].num : 1048576u;
    uint64_t ar_b = (n_ar >= 0 && pool[n_ar].type == J_NUM && pool[n_ar].num > 0) ? (uint64_t)pool[n_ar].num : 1048576u;
    uint32_t rank = (n_rank >= 0 && pool[n_rank].type == J_NUM && pool[n_rank].num > 0) ? (uint32_t)pool[n_rank].num : 8u;
    uint32_t mask = (n_mask >= 0 && pool[n_mask].type == J_NUM && pool[n_mask].num > 0) ? (uint32_t)pool[n_mask].num : CAP_MOD_WQKV;
    int unsup = (n_unsup >= 0 && pool[n_unsup].type == J_BOOL) ? pool[n_unsup].b : 0;
    uint32_t prio = (n_prio >= 0 && pool[n_prio].type == J_NUM && pool[n_prio].num >= 0) ? (uint32_t)pool[n_prio].num : 10u;
    int enabled = (n_en >= 0 && pool[n_en].type == J_BOOL) ? pool[n_en].b : 1;
    int needs_rag = (n_rag >= 0 && pool[n_rag].type == J_BOOL) ? pool[n_rag].b : 0;
    int suggests_tool = (n_tool >= 0 && pool[n_tool].type == J_BOOL) ? pool[n_tool].b : 0;
    uint64_t max_lat = (n_lat >= 0 && pool[n_lat].type == J_NUM && pool[n_lat].num > 0) ? (uint64_t)pool[n_lat].num : 0u;
    free(pool);

    int rc = CAP_ERR_ARG;
    scePthreadMutexLock(&router_mu);
    if (!strcmp(action, "register")) {
        CapExpertSpec spec;
        memset(&spec, 0, sizeof(spec));
        snprintf(spec.name, sizeof(spec.name), "%s", name);
        snprintf(spec.domain, sizeof(spec.domain), "%s", domain);
        snprintf(spec.base_arch, sizeof(spec.base_arch), "%s", arch);
        spec.bin_bytes = bin_b;
        spec.arena_bytes = ar_b;
        spec.rank = rank;
        spec.target_mod_mask = mask;
        spec.has_unsupported_modules = unsup;
        spec.priority = prio;
        spec.enabled = enabled;
        rc = cap_register_expert(&cap_router, &spec);
        uint32_t cnt = cap_router.count;
        scePthreadMutexUnlock(&router_mu);
        if (rc == CAP_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"register\",\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "set_enabled")) {
        rc = cap_set_expert_enabled(&cap_router, name, enabled);
        scePthreadMutexUnlock(&router_mu);
        if (rc == CAP_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"set_enabled\",\"enabled\":");
            sb_str(out, enabled ? "true" : "false");
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "route")) {
        CapRouteReq req = {
            .domain = domain[0] ? domain : NULL,
            .needs_memory_rag = needs_rag,
            .suggests_tool_call = suggests_tool,
            .max_latency_ms = max_lat,
        };
        CapRouteDecision dec;
        memset(&dec, 0, sizeof(dec));
        rc = cap_route(&cap_router, &req, &dec);
        scePthreadMutexUnlock(&router_mu);
        if (rc == CAP_OK) {
            const char* ks = cap_route_kind_str(dec.kind);
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"route\",\"kind\":");
            sb_json_str(out, ks, strlen(ks));
            sb_str(out, ",\"expert_name\":");
            sb_json_str(out, dec.expert_name, strlen(dec.expert_name));
            sb_str(out, ",\"requires_firewall_gate\":");
            sb_str(out, dec.requires_firewall_gate ? "true" : "false");
            sb_str(out, ",\"requires_rag_lookup\":");
            sb_str(out, dec.requires_rag_lookup ? "true" : "false");
            sb_str(out, ",\"fell_back_to_base\":");
            sb_str(out, dec.fell_back_to_base ? "true" : "false");
            sb_str(out, "}");
            return;
        }
    } else {
        scePthreadMutexUnlock(&router_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported router action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == CAP_ERR_NOT_FOUND) ? 404
                 : (rc == CAP_ERR_EXISTS || rc == CAP_ERR_FULL || rc == CAP_ERR_BASE_MISMATCH ||
                    rc == CAP_ERR_ARENA_BUDGET || rc == CAP_ERR_UNSUPPORTED) ? 409 : 400;
    api_json_error(out, cap_status_str(rc), "invalid_request_error", "router_rejected");
}

