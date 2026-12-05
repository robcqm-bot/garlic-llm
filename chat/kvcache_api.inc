// ---- Unified Hierarchical KV Cache (P1-03): CPU-only under kv_mu, zero VRAM allocation ----
// Included in main.c (same translation unit: shares eng, api_busy, api_live_len and helpers).
static int api_live_len;
static OrbisPthreadMutex kv_mu;
static KvReg kv_reg;
static int kv_ready;

static int kv_lease_acquire(void* ctx) {
    (void)ctx;
    return scePthreadMutexLock(&kv_mu) == 0 ? 0 : -1;
}

static void kv_lease_release(void* ctx) {
    (void)ctx;
    scePthreadMutexUnlock(&kv_mu);
}

static int kv_lease_gpu_pending(void* ctx) {
    (void)ctx;
    return eng.gpu_pending ? 1 : 0;
}

static void kv_config(void) {
    if (scePthreadMutexInit(&kv_mu, NULL, "garlic_kv")) return;
    KvRegLeaseOps lease = {
        .ctx = NULL,
        .acquire = kv_lease_acquire,
        .release = kv_lease_release,
        .gpu_pending = kv_lease_gpu_pending,
    };
    if (kv_reg_init(&kv_reg, 16u * 1024u * 1024u, &lease, NULL) != KV_REG_OK) return;
    kv_ready = 1;
    say("kvcache: registry initialized (16 MiB logical budget, engine transfer view bound)");
}

void api_kvcache_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!kv_ready) {
        *http_status = 503;
        api_json_error(out, "KV cache registry unavailable.", "server_error", "kvcache_unavailable");
        return;
    }
    scePthreadMutexLock(&kv_mu);
    uint64_t budget = kv_reg.budget_bytes;
    uint64_t used = kv_reg.used_bytes;
    uint64_t tick = kv_reg.tick;
    int blocks = 0, lends = 0;
    for (uint32_t i = 0u; i < KV_REG_MAX_BLOCKS; i++) {
        if (kv_reg.blocks[i].in_use) blocks++;
    }
    for (uint32_t i = 0u; i < KV_REG_MAX_LEND_RANGES; i++) {
        if (kv_reg.lends[i].in_use && kv_reg.lends[i].active_lent) lends++;
    }
    scePthreadMutexUnlock(&kv_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"budget_bytes\":");
    sb_int(out, (long long)budget);
    sb_str(out, ",\"used_bytes\":");
    sb_int(out, (long long)used);
    sb_str(out, ",\"tick\":");
    sb_int(out, (long long)tick);
    sb_str(out, ",\"block_count\":");
    sb_int(out, (long long)blocks);
    sb_str(out, ",\"lend_count\":");
    sb_int(out, (long long)lends);
    sb_str(out, ",\"gpu_pending\":");
    sb_str(out, eng.gpu_pending ? "true" : "false");
    sb_str(out, ",\"n_layers\":");
    sb_int(out, (long long)eng.n_layers);
    sb_str(out, ",\"ctx_limit\":");
    sb_int(out, (long long)eng.ctx_limit);
    sb_str(out, ",\"tq\":");
    sb_str(out, eng.tq ? "true" : "false");
    sb_str(out, ",\"live_prefix_len\":");
    sb_int(out, (long long)api_live_len);
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_kvcache_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!kv_ready) {
        *http_status = 503;
        api_json_error(out, "KV cache registry unavailable.", "server_error", "kvcache_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "KV cache body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "probe";
    int n_act = json_get(pool, root, "action");
    if (n_act >= 0) sofa_jstr(pool, n_act, action, sizeof(action));
    int n_val = json_get(pool, root, "valid_len");
    uint32_t valid_len = (n_val >= 0 && pool[n_val].type == J_NUM && pool[n_val].num >= 0.0)
                       ? (uint32_t)pool[n_val].num : 1u;
    free(pool);

    if (!strcmp(action, "probe")) {
        if (api_busy || eng.gpu_pending) {
            *http_status = 409;
            api_json_error(out, "Engine busy or GPU pending.", "invalid_request_error", "kvcache_busy");
            return;
        }
        if (valid_len > eng.ctx_limit) valid_len = eng.ctx_limit;
        int full_layers = 0, recurrent_layers = 0;
        uint64_t total_bytes = 0;
        for (int layer = 0; layer < eng.n_layers; layer++) {
            KvTransferView view;
            int rc = engine_kv_transfer_view(&eng, (uint32_t)layer, 0u, valid_len, 0u, &view);
            if (rc != KV_BLOCK_OK) {
                *http_status = 409;
                api_json_error(out, kv_block_status_str(rc), "invalid_request_error", "kv_view_failed");
                return;
            }
            uint64_t layer_bytes = 0;
            if (kv_block_expected_body_len(&view.layout, view.layer_kind, valid_len, &layer_bytes, NULL) == KV_BLOCK_OK) {
                total_bytes += layer_bytes;
            }
            if (view.layer_kind == KV_LAYER_FULL) full_layers++;
            else recurrent_layers++;
        }
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"action\":\"probe\",\"valid_len\":");
        sb_int(out, (long long)valid_len);
        sb_str(out, ",\"full_layers\":");
        sb_int(out, (long long)full_layers);
        sb_str(out, ",\"recurrent_layers\":");
        sb_int(out, (long long)recurrent_layers);
        sb_str(out, ",\"total_expected_bytes\":");
        sb_int(out, (long long)total_bytes);
        sb_str(out, "}");
        return;
    }

    if (!strcmp(action, "evict_all")) {
        int evicted = 0;
        scePthreadMutexLock(&kv_mu);
        for (uint32_t i = 0u; i < KV_REG_MAX_BLOCKS; i++) {
            if (!kv_reg.blocks[i].in_use) continue;
            if (kv_reg.blocks[i].live_pins == 0u && kv_reg.blocks[i].durable_refs == 0u) {
                if (kv_reg.used_bytes >= kv_reg.blocks[i].bytes) kv_reg.used_bytes -= kv_reg.blocks[i].bytes;
                kv_reg.blocks[i].in_use = 0;
                evicted++;
            }
        }
        uint64_t used = kv_reg.used_bytes;
        scePthreadMutexUnlock(&kv_mu);
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"action\":\"evict_all\",\"evicted\":");
        sb_int(out, (long long)evicted);
        sb_str(out, ",\"used_bytes\":");
        sb_int(out, (long long)used);
        sb_str(out, "}");
        return;
    }

    *http_status = 400;
    api_json_error(out, "Unsupported KV cache action.", "invalid_request_error", "invalid_body");
}
