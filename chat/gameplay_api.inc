// ---- Gate-Guarded Gameplay Index (P3-02): CPU-only, under gidx_mu, fail-closed Exp D ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
#ifdef GARLIC_EXPERIMENTAL_GAMEPLAY
static OrbisPthreadMutex gidx_mu;
static GameplayIndex gidx_store;
static int gidx_ready;

static void gidx_config(void) {
    if (scePthreadMutexInit(&gidx_mu, NULL, "garlic_gidx")) return;
    if (gidx_init(&gidx_store, 0) == GIDX_OK) {
        gidx_ready = 1;
        say("gameplay_index: initialized (capacity=%u, ExpD_capture_gate=0)", (unsigned)GIDX_MAX_ENTRIES);
    }
}

void api_gidx_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!gidx_ready) {
        *http_status = 503;
        api_json_error(out, "Gameplay index unavailable.", "server_error", "gidx_unavailable");
        return;
    }
    scePthreadMutexLock(&gidx_mu);
    uint32_t cnt = gidx_store.count;
    int cap_ok = gidx_store.capture_route_verified;
    uint64_t nid = gidx_store.next_id;
    scePthreadMutexUnlock(&gidx_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"count\":");
    sb_int(out, (long long)cnt);
    sb_str(out, ",\"capacity\":");
    sb_int(out, (long long)GIDX_MAX_ENTRIES);
    sb_str(out, ",\"next_id\":");
    sb_int(out, (long long)nid);
    sb_str(out, ",\"capture_route_verified\":");
    sb_str(out, cap_ok ? "true" : "false");
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_gidx_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!gidx_ready) {
        *http_status = 503;
        api_json_error(out, "Gameplay index unavailable.", "server_error", "gidx_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Gameplay body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", principal[GIDX_MAX_PRINCIPAL] = "api", title_id[GIDX_MAX_TITLE] = "PSAI00001";
    char tag[GIDX_MAX_TAG] = "note", summary[GIDX_MAX_TEXT] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    int n_tit = json_get(pool, root, "title_id");
    if (n_tit >= 0) sofa_jstr(pool, n_tit, title_id, sizeof(title_id));
    int n_tag = json_get(pool, root, "tag");
    if (n_tag >= 0) sofa_jstr(pool, n_tag, tag, sizeof(tag));
    sofa_jstr(pool, json_get(pool, root, "summary"), summary, sizeof(summary));
    int n_priv = json_get(pool, root, "is_private");
    int n_sh = json_get(pool, root, "include_shared");
    int n_id = json_get(pool, root, "id");
    int n_ver = json_get(pool, root, "verified");
    int n_max = json_get(pool, root, "max_hits");
    int is_private = (n_priv >= 0 && pool[n_priv].type == J_BOOL) ? pool[n_priv].b : 1;
    int inc_shared = (n_sh >= 0 && pool[n_sh].type == J_BOOL) ? pool[n_sh].b : 0;
    uint64_t id = (n_id >= 0 && pool[n_id].type == J_NUM && pool[n_id].num > 0) ? (uint64_t)pool[n_id].num : 0u;
    int verified = (n_ver >= 0 && pool[n_ver].type == J_BOOL) ? pool[n_ver].b : 0;
    size_t max_hits = (n_max >= 0 && pool[n_max].type == J_NUM && pool[n_max].num > 0) ? (size_t)pool[n_max].num : 16u;
    if (max_hits > 16u) max_hits = 16u;
    free(pool);

    uint64_t ts = sofa_now_ms();
    int rc = GIDX_ERR_ARG;

    if (!strcmp(action, "record_offline") || !strcmp(action, "ingest_live")) {
        uint64_t out_id = 0u;
        scePthreadMutexLock(&gidx_mu);
        rc = !strcmp(action, "record_offline")
                 ? gidx_record_offline(&gidx_store, principal, title_id, tag, summary, ts, is_private, &out_id)
                 : gidx_ingest_live_capture(&gidx_store, principal, title_id, tag, summary, ts, is_private, &out_id);
        uint32_t cnt = gidx_store.count;
        scePthreadMutexUnlock(&gidx_mu);
        if (rc == GIDX_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":");
            sb_json_str(out, action, strlen(action));
            sb_str(out, ",\"id\":");
            sb_int(out, (long long)out_id);
            sb_str(out, ",\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "query")) {
        GidxEntry* hits = malloc(sizeof(GidxEntry) * 16u);
        if (!hits) { out->oom = 1; return; }
        GidxQuery q = {
            .principal = principal,
            .opt_title_id = (n_tit >= 0 && title_id[0]) ? title_id : NULL,
            .opt_tag = (n_tag >= 0 && tag[0]) ? tag : NULL,
            .opt_text = summary[0] ? summary : NULL,
            .from_ms = 0u,
            .to_ms = 0u,
            .include_shared = inc_shared,
            .max_hits = max_hits,
        };
        size_t n = 0u;
        scePthreadMutexLock(&gidx_mu);
        rc = gidx_query(&gidx_store, &q, hits, &n);
        scePthreadMutexUnlock(&gidx_mu);
        if (rc == GIDX_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"query\",\"count\":");
            sb_int(out, (long long)n);
            sb_str(out, ",\"hits\":[");
            for (size_t i = 0u; i < n; i++) {
                if (i > 0u) sb_str(out, ",");
                sb_str(out, "{\"id\":");
                sb_int(out, (long long)hits[i].id);
                sb_str(out, ",\"title_id\":");
                sb_json_str(out, hits[i].title_id, strlen(hits[i].title_id));
                sb_str(out, ",\"tag\":");
                sb_json_str(out, hits[i].tag, strlen(hits[i].tag));
                sb_str(out, ",\"summary\":");
                sb_json_str(out, hits[i].summary, strlen(hits[i].summary));
                sb_str(out, "}");
            }
            sb_str(out, "]}");
            free(hits);
            return;
        }
        free(hits);
    } else if (!strcmp(action, "delete")) {
        scePthreadMutexLock(&gidx_mu);
        rc = gidx_delete(&gidx_store, principal, id);
        uint32_t cnt = gidx_store.count;
        scePthreadMutexUnlock(&gidx_mu);
        if (rc == GIDX_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"delete\",\"id\":");
            sb_int(out, (long long)id);
            sb_str(out, ",\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "set_capture_verified")) {
        scePthreadMutexLock(&gidx_mu);
        rc = gidx_set_capture_verified(&gidx_store, verified);
        scePthreadMutexUnlock(&gidx_mu);
        if (rc == GIDX_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"set_capture_verified\",\"verified\":");
            sb_str(out, verified ? "true" : "false");
            sb_str(out, "}");
            return;
        }
    } else {
        *http_status = 400;
        api_json_error(out, "Unsupported gameplay index action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == GIDX_ERR_CAPTURE_GATE || rc == GIDX_ERR_AUTH) ? 403
                 : (rc == GIDX_ERR_NOT_FOUND) ? 404
                 : (rc == GIDX_ERR_FULL) ? 409 : 400;
    api_json_error(out, gidx_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "gidx_rejected");
}

#endif  // GARLIC_EXPERIMENTAL_GAMEPLAY
