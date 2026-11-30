// ---- Time Travel KV Snapshots & Rollback (P2-08): CPU-only, under tt_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
#ifdef GARLIC_EXPERIMENTAL_TIME_TRAVEL
static OrbisPthreadMutex tt_mu;
static KvReg tt_kv_reg;
static TtStore tt_store;
static int tt_ready;

static int tt_lease_acquire(void* ctx) { (void)ctx; return 0; }
static void tt_lease_release(void* ctx) { (void)ctx; }
static int tt_lease_gpu_pending(void* ctx) { (void)ctx; return 0; }
static void tt_free_cb(void* ctx, const char* id, uint64_t bytes) { (void)ctx; (void)id; (void)bytes; }

static void tt_current_version(TtModelVersion* v) {
    memset(v, 0, sizeof(*v));
    snprintf(v->model_id, sizeof(v->model_id), "%s", MODEL_NAME);
    snprintf(v->tokenizer_id, sizeof(v->tokenizer_id), "qwen35-bpe");
    snprintf(v->arch, sizeof(v->arch), "PMQ5");
    v->weights_crc32 = 1u;
    v->quant_mode = 4u;
}

static void tt_config(void) {
    if (scePthreadMutexInit(&tt_mu, NULL, "garlic_tt")) return;
    KvRegLeaseOps lease = { .ctx = NULL, .acquire = tt_lease_acquire, .release = tt_lease_release, .gpu_pending = tt_lease_gpu_pending };
    KvRegFreeOps free_ops = { .ctx = NULL, .on_free = tt_free_cb };
    if (kv_reg_init(&tt_kv_reg, 4u << 20, &lease, &free_ops) != KV_REG_OK) return;
    if (tt_init(&tt_store, &tt_kv_reg) == TT_OK) {
        tt_ready = 1;
        say("time_travel: initialized (capacity=%u)", (unsigned)TT_MAX_SNAPSHOTS);
    }
}

void api_tt_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!tt_ready) {
        *http_status = 503;
        api_json_error(out, "Time travel subsystem unavailable.", "server_error", "tt_unavailable");
        return;
    }
    scePthreadMutexLock(&tt_mu);
    uint32_t active = tt_store.active_count;
    uint64_t next_id = tt_store.next_id;
    uint64_t kv_used = tt_kv_reg.used_bytes;
    scePthreadMutexUnlock(&tt_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"active_count\":");
    sb_int(out, (long long)active);
    sb_str(out, ",\"capacity\":");
    sb_int(out, (long long)TT_MAX_SNAPSHOTS);
    sb_str(out, ",\"next_id\":");
    sb_int(out, (long long)next_id);
    sb_str(out, ",\"kv_used_bytes\":");
    sb_int(out, (long long)kv_used);
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_tt_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!tt_ready) {
        *http_status = 503;
        api_json_error(out, "Time travel subsystem unavailable.", "server_error", "tt_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Time travel body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", principal[KV_REG_MAX_PRINCIPAL] = "api", session[KV_REG_MAX_SESSION] = "s0";
    char label[TT_MAX_LABEL] = "snap", block_id[KV_REG_MAX_ID] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    int n_sess = json_get(pool, root, "session");
    if (n_sess >= 0) sofa_jstr(pool, n_sess, session, sizeof(session));
    int n_lbl = json_get(pool, root, "label");
    if (n_lbl >= 0) sofa_jstr(pool, n_lbl, label, sizeof(label));
    sofa_jstr(pool, json_get(pool, root, "block_id"), block_id, sizeof(block_id));
    int n_sid = json_get(pool, root, "snap_id");
    int n_pid = json_get(pool, root, "parent_id");
    int n_ppos = json_get(pool, root, "prompt_pos");
    int n_refuse = json_get(pool, root, "refuse_if_parent");
    uint64_t snap_id = (n_sid >= 0 && pool[n_sid].type == J_NUM && pool[n_sid].num > 0) ? (uint64_t)pool[n_sid].num : 0u;
    uint64_t parent_id = (n_pid >= 0 && pool[n_pid].type == J_NUM && pool[n_pid].num > 0) ? (uint64_t)pool[n_pid].num : 0u;
    uint32_t prompt_pos = (n_ppos >= 0 && pool[n_ppos].type == J_NUM && pool[n_ppos].num >= 0) ? (uint32_t)pool[n_ppos].num : 4u;
    int refuse_parent = (n_refuse >= 0 && pool[n_refuse].type == J_BOOL) ? pool[n_refuse].b : 1;
    free(pool);

    KvRegCaller caller;
    memset(&caller, 0, sizeof(caller));
    snprintf(caller.principal, sizeof(caller.principal), "%s", principal);
    snprintf(caller.session, sizeof(caller.session), "%s", session);
    caller.authenticated = principal[0] ? 1 : 0;

    TtModelVersion cur_ver;
    tt_current_version(&cur_ver);
    uint64_t ts = sofa_now_ms();
    char err_msg[128] = "";
    int rc = TT_ERR_ARG;

    if (!strcmp(action, "create")) {
        char bid_buf[KV_REG_MAX_ID];
        if (!block_id[0]) snprintf(bid_buf, sizeof(bid_buf), "blk_%llu", (unsigned long long)ts);
        else snprintf(bid_buf, sizeof(bid_buf), "%s", block_id);
        uint8_t dummy_pay[64];
        uint8_t id_sha[SHA256_DIGEST];
        uint8_t pre_sha[SHA256_DIGEST];
        memset(dummy_pay, 0x42, sizeof(dummy_pay));
        sha256(bid_buf, strlen(bid_buf), id_sha);
        memset(pre_sha, 0x22, sizeof(pre_sha));
        KvRegBlockIn bin = {
            .block_id = bid_buf,
            .identity_sha = id_sha,
            .prefix_id_sha = pre_sha,
            .layer = 0u,
            .pos_first = 0u,
            .pos_last = 3u,
            .valid_len = 4u,
            .bytes_per_pos = 16u,
            .bytes = 64u,
            .is_private = 1u,
            .payload = dummy_pay,
            .payload_len = 64u,
        };
        TtSamplerState samp;
        memset(&samp, 0, sizeof(samp));
        samp.rng_seed = ts;
        samp.temperature = 0.7f;
        samp.top_p = 0.9f;
        samp.top_k = 40u;
        samp.prompt_pos = prompt_pos;
        const char* blks[1] = { bid_buf };
        TtCreateReq req = {
            .parent_id = parent_id,
            .label = label,
            .version = &cur_ver,
            .sampler = &samp,
            .recurrent_state_sha = id_sha,
            .block_ids = blks,
            .block_count = 1u,
        };
        uint64_t out_id = 0u;
        scePthreadMutexLock(&tt_mu);
        int ins_rc = kv_reg_insert(&tt_kv_reg, &caller, &bin, err_msg);
        if (ins_rc == KV_REG_OK || ins_rc == KV_REG_ERR_EXISTS) {
            rc = tt_create_snapshot(&tt_store, &caller, &req, ts, &out_id, err_msg);
        } else {
            rc = TT_ERR_KV;
        }
        uint32_t active = tt_store.active_count;
        scePthreadMutexUnlock(&tt_mu);
        if (rc == TT_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"create\",\"snap_id\":");
            sb_int(out, (long long)out_id);
            sb_str(out, ",\"block_id\":");
            sb_json_str(out, bid_buf, strlen(bid_buf));
            sb_str(out, ",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "list")) {
        uint64_t ids[TT_MAX_SNAPSHOTS];
        size_t n = 0u;
        scePthreadMutexLock(&tt_mu);
        rc = tt_list_principal(&tt_store, &caller, ids, TT_MAX_SNAPSHOTS, &n);
        scePthreadMutexUnlock(&tt_mu);
        if (rc == TT_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"list\",\"ids\":[");
            for (size_t i = 0u; i < n; i++) {
                if (i > 0u) sb_str(out, ",");
                sb_int(out, (long long)ids[i]);
            }
            sb_str(out, "]}");
            return;
        }
    } else if (!strcmp(action, "restore")) {
        TtSnapshot* snap = malloc(sizeof(TtSnapshot));
        if (!snap) { out->oom = 1; return; }
        scePthreadMutexLock(&tt_mu);
        rc = tt_restore_snapshot(&tt_store, &caller, snap_id, &cur_ver, snap, err_msg);
        scePthreadMutexUnlock(&tt_mu);
        if (rc == TT_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"restore\",\"id\":");
            sb_int(out, (long long)snap->id);
            sb_str(out, ",\"parent_id\":");
            sb_int(out, (long long)snap->parent_id);
            sb_str(out, ",\"label\":");
            sb_json_str(out, snap->label, strlen(snap->label));
            sb_str(out, ",\"block_count\":");
            sb_int(out, (long long)snap->block_count);
            sb_str(out, ",\"prompt_pos\":");
            sb_int(out, (long long)snap->sampler.prompt_pos);
            sb_str(out, "}");
            free(snap);
            return;
        }
        free(snap);
    } else if (!strcmp(action, "delete")) {
        scePthreadMutexLock(&tt_mu);
        rc = tt_delete_snapshot(&tt_store, &caller, snap_id, refuse_parent, ts, err_msg);
        uint32_t active = tt_store.active_count;
        scePthreadMutexUnlock(&tt_mu);
        if (rc == TT_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"delete\",\"snap_id\":");
            sb_int(out, (long long)snap_id);
            sb_str(out, ",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
    } else {
        *http_status = 400;
        api_json_error(out, "Unsupported time travel action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == TT_ERR_AUTH) ? 403
                 : (rc == TT_ERR_NOT_FOUND) ? 404
                 : (rc == TT_ERR_FULL || rc == TT_ERR_HAS_CHILDREN || rc == TT_ERR_INCOMPAT) ? 409 : 400;
    api_json_error(out, err_msg[0] ? err_msg : tt_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "tt_rejected");
}

#endif  // GARLIC_EXPERIMENTAL_TIME_TRAVEL
