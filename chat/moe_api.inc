// ---- MoE Streaming Expert Cache & Lookahead Prefetch (P3-01): CPU-only, under moe_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
#ifdef GARLIC_EXPERIMENTAL_MOE
static OrbisPthreadMutex moe_mu;
static MoeCache moe_cache;
static int moe_ready;

static void moe_config(void) {
    if (scePthreadMutexInit(&moe_mu, NULL, "garlic_moe")) return;
    MoeConfig cfg = {
        .budget_bytes = (32u << 20),
        .prefetch_step_budget_bytes = (8u << 20),
        .max_slots = 32u,
    };
    if (moe_init(&moe_cache, &cfg) == MOE_OK) {
        moe_ready = 1;
        say("moe_cache: initialized (budget=32MiB, step=8MiB, max_slots=32)");
    }
}

void api_moe_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!moe_ready) {
        *http_status = 503;
        api_json_error(out, "MoE cache subsystem unavailable.", "server_error", "moe_unavailable");
        return;
    }
    MoeStats st;
    memset(&st, 0, sizeof(st));
    scePthreadMutexLock(&moe_mu);
    moe_stats(&moe_cache, &st);
    uint64_t bud = moe_cache.cfg.budget_bytes;
    scePthreadMutexUnlock(&moe_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"budget_bytes\":");
    sb_int(out, (long long)bud);
    sb_str(out, ",\"used_bytes\":");
    sb_int(out, (long long)st.used_bytes);
    sb_str(out, ",\"resident_slots\":");
    sb_int(out, (long long)st.resident_slots);
    sb_str(out, ",\"queued_prefetches\":");
    sb_int(out, (long long)st.queued_prefetches);
    sb_str(out, ",\"hits\":");
    sb_int(out, (long long)st.hits);
    sb_str(out, ",\"misses\":");
    sb_int(out, (long long)st.misses);
    sb_str(out, ",\"evictions\":");
    sb_int(out, (long long)st.evictions);
    sb_str(out, ",\"prefetches_hit\":");
    sb_int(out, (long long)st.prefetches_hit);
    sb_str(out, ",\"stall_count\":");
    sb_int(out, (long long)st.stall_count);
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_moe_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!moe_ready) {
        *http_status = 503;
        api_json_error(out, "MoE cache subsystem unavailable.", "server_error", "moe_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "MoE body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_lay = json_get(pool, root, "layer_id");
    int n_exp = json_get(pool, root, "expert_id");
    int n_byt = json_get(pool, root, "bytes");
    int n_pin = json_get(pool, root, "pin");
    int n_max = json_get(pool, root, "max_items");
    uint32_t layer_id = (n_lay >= 0 && pool[n_lay].type == J_NUM && pool[n_lay].num >= 0) ? (uint32_t)pool[n_lay].num : 0u;
    uint32_t expert_id = (n_exp >= 0 && pool[n_exp].type == J_NUM && pool[n_exp].num >= 0) ? (uint32_t)pool[n_exp].num : 0u;
    uint64_t bytes = (n_byt >= 0 && pool[n_byt].type == J_NUM && pool[n_byt].num > 0) ? (uint64_t)pool[n_byt].num : (1u << 20);
    int pin = (n_pin >= 0 && pool[n_pin].type == J_BOOL) ? pool[n_pin].b : 0;
    uint32_t max_items = (n_max >= 0 && pool[n_max].type == J_NUM && pool[n_max].num > 0) ? (uint32_t)pool[n_max].num : 4u;
    free(pool);

    int rc = MOE_ERR_ARG;
    scePthreadMutexLock(&moe_mu);
    if (!strcmp(action, "request")) {
        int hit = 0;
        rc = moe_request_expert(&moe_cache, layer_id, expert_id, bytes, pin, &hit);
        uint32_t slots = moe_cache.resident_slots;
        uint64_t used = moe_cache.used_bytes;
        scePthreadMutexUnlock(&moe_mu);
        if (rc == MOE_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"request\",\"hit\":");
            sb_str(out, hit ? "true" : "false");
            sb_str(out, ",\"resident_slots\":");
            sb_int(out, (long long)slots);
            sb_str(out, ",\"used_bytes\":");
            sb_int(out, (long long)used);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "unpin")) {
        rc = moe_unpin_expert(&moe_cache, layer_id, expert_id);
        scePthreadMutexUnlock(&moe_mu);
        if (rc == MOE_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"unpin\"}");
            return;
        }
    } else if (!strcmp(action, "queue_prefetch")) {
        rc = moe_queue_prefetch(&moe_cache, layer_id, expert_id, bytes);
        uint32_t qcnt = moe_cache.q_count;
        scePthreadMutexUnlock(&moe_mu);
        if (rc == MOE_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"queue_prefetch\",\"queued\":");
            sb_int(out, (long long)qcnt);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "prefetch_step")) {
        uint32_t loaded = 0u;
        rc = moe_prefetch_step(&moe_cache, max_items, &loaded);
        uint32_t qcnt = moe_cache.q_count;
        scePthreadMutexUnlock(&moe_mu);
        if (rc == MOE_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"prefetch_step\",\"loaded\":");
            sb_int(out, (long long)loaded);
            sb_str(out, ",\"queued\":");
            sb_int(out, (long long)qcnt);
            sb_str(out, "}");
            return;
        }
    } else {
        scePthreadMutexUnlock(&moe_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported MoE action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == MOE_ERR_NOT_FOUND) ? 404
                 : (rc == MOE_ERR_BUDGET || rc == MOE_ERR_FULL || rc == MOE_ERR_STATE) ? 409 : 400;
    api_json_error(out, moe_status_str(rc), "invalid_request_error", "moe_rejected");
}

#endif  // GARLIC_EXPERIMENTAL_MOE
