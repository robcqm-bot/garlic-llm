// ---- Heterogeneous PS4 LAN Cluster Planner (P3-07): CPU-only, under cluster_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
#ifdef GARLIC_EXPERIMENTAL_CLUSTER
static OrbisPthreadMutex cluster_mu;
static ClusterCoord cluster_coord;
static int cluster_ready;

static void cluster_config(void) {
    if (scePthreadMutexInit(&cluster_mu, NULL, "garlic_clu")) return;
    if (cluster_init(&cluster_coord, 10000u, 25u) != CLUSTER_OK) return;
    cluster_register_node(&cluster_coord, "ps4-local", CLUSTER_NODE_PS4_BASE, 4608u, 1, sofa_now_ms());
    cluster_ready = 1;
    say("cluster_coord: initialized (local node=ps4-local, vram=4608MiB)");
}

void api_cluster_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!cluster_ready) {
        *http_status = 503;
        api_json_error(out, "Cluster coordinator unavailable.", "server_error", "cluster_unavailable");
        return;
    }
    scePthreadMutexLock(&cluster_mu);
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"node_count\":");
    sb_int(out, (long long)cluster_coord.count);
    sb_str(out, ",\"heartbeat_timeout_ms\":");
    sb_int(out, (long long)cluster_coord.heartbeat_timeout_ms);
    sb_str(out, ",\"max_sync_overhead_ms\":");
    sb_int(out, (long long)cluster_coord.max_sync_overhead_ms);
    sb_str(out, ",\"nodes\":[");
    int first = 1;
    for (uint32_t i = 0u; i < CLUSTER_MAX_NODES; i++) {
        const ClusterNode* nd = &cluster_coord.nodes[i];
        if (!nd->active) continue;
        if (!first) sb_str(out, ",");
        first = 0;
        const char* rname = nd->role == CLUSTER_NODE_PS4_PRO ? "ps4_pro"
                          : nd->role == CLUSTER_NODE_PS4_SLIM ? "ps4_slim" : "ps4_base";
        sb_str(out, "{\"node_id\":");
        sb_json_str(out, nd->node_id, strlen(nd->node_id));
        sb_str(out, ",\"role\":");
        sb_json_str(out, rname, strlen(rname));
        sb_str(out, ",\"usable_vram_mb\":");
        sb_int(out, (long long)nd->usable_vram_mb);
        sb_str(out, ",\"rtt_ms\":");
        sb_int(out, (long long)nd->rtt_ms);
        sb_str(out, ",\"is_local\":");
        sb_str(out, nd->is_local ? "true" : "false");
        sb_str(out, "}");
    }
    sb_str(out, "]}");
    scePthreadMutexUnlock(&cluster_mu);
    if (!out->oom) *http_status = 200;
}

void api_cluster_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!cluster_ready) {
        *http_status = 503;
        api_json_error(out, "Cluster coordinator unavailable.", "server_error", "cluster_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Cluster body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", node_id[CLUSTER_MAX_NODE_ID] = "", role_s[16] = "ps4_base";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "node_id"), node_id, sizeof(node_id));
    sofa_jstr(pool, json_get(pool, root, "role"), role_s, sizeof(role_s));
    int n_vram = json_get(pool, root, "usable_vram_mb");
    int n_loc = json_get(pool, root, "is_local");
    int n_rtt = json_get(pool, root, "rtt_ms");
    int n_tlay = json_get(pool, root, "total_layers");
    int n_lvram = json_get(pool, root, "layer_vram_mb");
    int n_hop = json_get(pool, root, "per_hop_sync_ms");
    uint32_t vram_mb = (n_vram >= 0 && pool[n_vram].type == J_NUM && pool[n_vram].num > 0) ? (uint32_t)pool[n_vram].num : 4608u;
    int is_local = (n_loc >= 0 && pool[n_loc].type == J_BOOL) ? pool[n_loc].b : 0;
    uint32_t rtt_ms = (n_rtt >= 0 && pool[n_rtt].type == J_NUM && pool[n_rtt].num >= 0) ? (uint32_t)pool[n_rtt].num : 1u;
    uint32_t tlay = (n_tlay >= 0 && pool[n_tlay].type == J_NUM && pool[n_tlay].num > 0) ? (uint32_t)pool[n_tlay].num : 32u;
    uint32_t lvram = (n_lvram >= 0 && pool[n_lvram].type == J_NUM && pool[n_lvram].num > 0) ? (uint32_t)pool[n_lvram].num : 120u;
    uint32_t hop_ms = (n_hop >= 0 && pool[n_hop].type == J_NUM && pool[n_hop].num >= 0) ? (uint32_t)pool[n_hop].num : 2u;
    free(pool);

    uint64_t ts = sofa_now_ms();
    int rc = CLUSTER_ERR_ARG;

    scePthreadMutexLock(&cluster_mu);
    if (!strcmp(action, "register")) {
        ClusterRole role = !strcmp(role_s, "ps4_pro") ? CLUSTER_NODE_PS4_PRO
                         : !strcmp(role_s, "ps4_slim") ? CLUSTER_NODE_PS4_SLIM : CLUSTER_NODE_PS4_BASE;
        rc = cluster_register_node(&cluster_coord, node_id, role, vram_mb, is_local, ts);
        uint32_t cnt = cluster_coord.count;
        scePthreadMutexUnlock(&cluster_mu);
        if (rc == CLUSTER_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"register\",\"node_count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "heartbeat")) {
        rc = cluster_heartbeat(&cluster_coord, node_id, ts, rtt_ms, vram_mb);
        scePthreadMutexUnlock(&cluster_mu);
        if (rc == CLUSTER_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"heartbeat\"}");
            return;
        }
    } else if (!strcmp(action, "plan")) {
        ClusterPlan plan;
        memset(&plan, 0, sizeof(plan));
        rc = cluster_plan_layers(&cluster_coord, tlay, lvram, hop_ms, ts, &plan);
        scePthreadMutexUnlock(&cluster_mu);
        if (rc == CLUSTER_OK) {
            const char* mname = (plan.mode == CLUSTER_MODE_DISTRIBUTED) ? "distributed" : "local_fallback";
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"plan\",\"mode\":");
            sb_json_str(out, mname, strlen(mname));
            sb_str(out, ",\"node_count\":");
            sb_int(out, (long long)plan.node_count);
            sb_str(out, ",\"total_layers\":");
            sb_int(out, (long long)plan.total_layers);
            sb_str(out, ",\"estimated_sync_ms\":");
            sb_int(out, (long long)plan.estimated_sync_ms);
            sb_str(out, ",\"assignments\":[");
            for (uint32_t i = 0u; i < plan.node_count && i < CLUSTER_MAX_NODES; i++) {
                if (i > 0u) sb_str(out, ",");
                sb_str(out, "{\"node_id\":");
                sb_json_str(out, plan.nodes[i].node_id, strlen(plan.nodes[i].node_id));
                sb_str(out, ",\"start_layer\":");
                sb_int(out, (long long)plan.nodes[i].start_layer);
                sb_str(out, ",\"end_layer\":");
                sb_int(out, (long long)plan.nodes[i].end_layer);
                sb_str(out, ",\"layer_count\":");
                sb_int(out, (long long)plan.nodes[i].layer_count);
                sb_str(out, "}");
            }
            sb_str(out, "]}");
            return;
        }
    } else {
        scePthreadMutexUnlock(&cluster_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported cluster action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == CLUSTER_ERR_NOT_FOUND) ? 404
                 : (rc == CLUSTER_ERR_EXISTS || rc == CLUSTER_ERR_FULL || rc == CLUSTER_ERR_CAPACITY) ? 409 : 400;
    api_json_error(out, cluster_status_str(rc), "invalid_request_error", "cluster_rejected");
}

#endif  // GARLIC_EXPERIMENTAL_CLUSTER
