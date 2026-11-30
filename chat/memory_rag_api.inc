// ---- Isolated Persistent Memory & Hybrid RAG (P2-01/P2-02): CPU-only, under mem_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
#define MEMORY_GMDB_FILE "/data/garlic_memory.gmdb"
static OrbisPthreadMutex mem_mu;
static MemStore mem_store;
static int mem_ready;

static void mem_config(void) {
    if (scePthreadMutexInit(&mem_mu, NULL, "garlic_mem")) return;
    if (mem_store_init(&mem_store) != MEM_OK) return;
    size_t n = 0;
    uint8_t* blob = read_all(MEMORY_GMDB_FILE, &n);
    if (blob && n > 0) {
        if (mem_deserialize(&mem_store, blob, n) == MEM_OK) {
            say("memory_rag: loaded %u entries from %s (%zu bytes)",
                (unsigned)mem_store.active_count, MEMORY_GMDB_FILE, n);
        } else {
            mem_store_init(&mem_store);
            say("memory_rag: invalid %s; started clean fail-closed store", MEMORY_GMDB_FILE);
        }
    } else {
        say("memory_rag: initialized clean store (capacity=%u)", (unsigned)MEM_MAX_ENTRIES);
    }
    free(blob);
    mem_ready = 1;
}

static int mem_err_to_http(int rc) {
    if (rc == MEM_ERR_AUTH) return 403;
    if (rc == MEM_ERR_NOT_FOUND) return 404;
    if (rc == MEM_ERR_FULL) return 409;
    return 400;
}

void api_memory_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!mem_ready) {
        *http_status = 503;
        api_json_error(out, "Memory RAG subsystem unavailable.", "server_error", "memory_unavailable");
        return;
    }
    scePthreadMutexLock(&mem_mu);
    uint32_t active = mem_store.active_count;
    uint64_t gen = mem_store.generation;
    size_t snap_bytes = mem_snapshot_size(&mem_store);
    scePthreadMutexUnlock(&mem_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"active_count\":");
    sb_int(out, (long long)active);
    sb_str(out, ",\"capacity\":");
    sb_int(out, (long long)MEM_MAX_ENTRIES);
    sb_str(out, ",\"generation\":");
    sb_int(out, (long long)gen);
    sb_str(out, ",\"snapshot_bytes\":");
    sb_int(out, (long long)snap_bytes);
    sb_str(out, ",\"persistence_file\":");
    sb_json_str(out, MEMORY_GMDB_FILE, strlen(MEMORY_GMDB_FILE));
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_memory_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!mem_ready) {
        *http_status = 503;
        api_json_error(out, "Memory RAG subsystem unavailable.", "server_error", "memory_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Memory body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", principal[MEM_MAX_PRINCIPAL] = "api";
    char key[MEM_MAX_KEY] = "", text[MEM_MAX_TEXT + 16] = "", query[MEM_MAX_TEXT] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    sofa_jstr(pool, json_get(pool, root, "key"), key, sizeof(key));
    sofa_jstr(pool, json_get(pool, root, "text"), text, sizeof(text));
    sofa_jstr(pool, json_get(pool, root, "query"), query, sizeof(query));
    int n_id = json_get(pool, root, "id");
    int n_priv = json_get(pool, root, "is_private");
    int n_shared = json_get(pool, root, "include_shared");
    int n_ttl = json_get(pool, root, "ttl_ms");
    int n_topk = json_get(pool, root, "top_k");
    int n_alpha = json_get(pool, root, "alpha");
    uint64_t id = (n_id >= 0 && pool[n_id].type == J_NUM && pool[n_id].num > 0) ? (uint64_t)pool[n_id].num : 0u;
    int is_private = (n_priv >= 0 && pool[n_priv].type == J_BOOL) ? pool[n_priv].b : 1;
    int include_shared = (n_shared >= 0 && pool[n_shared].type == J_BOOL) ? pool[n_shared].b : 0;
    uint64_t ttl_ms = (n_ttl >= 0 && pool[n_ttl].type == J_NUM && pool[n_ttl].num > 0) ? (uint64_t)pool[n_ttl].num : 0u;
    size_t top_k = (n_topk >= 0 && pool[n_topk].type == J_NUM && pool[n_topk].num > 0) ? (size_t)pool[n_topk].num : 5u;
    if (top_k > 16u) top_k = 16u;
    float alpha = (n_alpha >= 0 && pool[n_alpha].type == J_NUM && pool[n_alpha].num >= 0.0 && pool[n_alpha].num <= 1.0)
                ? (float)pool[n_alpha].num : 0.0f;
    free(pool);

    MemCaller caller;
    memset(&caller, 0, sizeof(caller));
    snprintf(caller.principal, sizeof(caller.principal), "%s", principal);
    caller.authenticated = principal[0] ? 1 : 0;
    uint64_t ts = sofa_now_ms();
    int rc = MEM_ERR_ARG;

    if (!strcmp(action, "put")) {
        MemPutReq req;
        memset(&req, 0, sizeof(req));
        req.key = key[0] ? key : NULL;
        req.text = text;
        req.text_len = strlen(text);
        req.is_private = is_private;
        req.ttl_ms = ttl_ms;
        uint64_t assigned = 0u;
        scePthreadMutexLock(&mem_mu);
        rc = mem_put(&mem_store, &caller, &req, ts, &assigned);
        uint32_t active = mem_store.active_count;
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"put\",\"id\":");
            sb_int(out, (long long)assigned);
            sb_str(out, ",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "get")) {
        MemEntry entry;
        memset(&entry, 0, sizeof(entry));
        scePthreadMutexLock(&mem_mu);
        rc = mem_get(&mem_store, &caller, id, ts, include_shared, &entry);
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"get\",\"entry\":{\"id\":");
            sb_int(out, (long long)entry.id);
            sb_str(out, ",\"owner\":");
            sb_json_str(out, entry.owner, strlen(entry.owner));
            sb_str(out, ",\"key\":");
            sb_json_str(out, entry.key, strlen(entry.key));
            sb_str(out, ",\"text\":");
            sb_json_str(out, entry.text, entry.text_len);
            sb_str(out, ",\"is_private\":");
            sb_str(out, entry.is_private ? "true" : "false");
            sb_str(out, ",\"updated_ms\":");
            sb_int(out, (long long)entry.updated_ms);
            sb_str(out, "}}");
            return;
        }
    } else if (!strcmp(action, "delete")) {
        scePthreadMutexLock(&mem_mu);
        rc = mem_delete(&mem_store, &caller, id, ts);
        uint32_t active = mem_store.active_count;
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"delete\",\"id\":");
            sb_int(out, (long long)id);
            sb_str(out, ",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "search")) {
        MemQuery q;
        memset(&q, 0, sizeof(q));
        q.text = query[0] ? query : (text[0] ? text : NULL);
        q.alpha = alpha;
        q.include_shared = include_shared;
        q.top_k = top_k;
        MemHit hits[16];
        size_t n = 0u;
        MemSearchStats stats;
        memset(&stats, 0, sizeof(stats));
        scePthreadMutexLock(&mem_mu);
        rc = mem_search(&mem_store, &caller, &q, ts, hits, 16u, &n, &stats);
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"search\",\"count\":");
            sb_int(out, (long long)n);
            sb_str(out, ",\"stats\":{\"candidates_scanned\":");
            sb_int(out, (long long)stats.candidates_scanned);
            sb_str(out, ",\"expired_skipped\":");
            sb_int(out, (long long)stats.expired_skipped);
            sb_str(out, ",\"isolated_skipped\":");
            sb_int(out, (long long)stats.isolated_skipped);
            sb_str(out, ",\"hits_returned\":");
            sb_int(out, (long long)stats.hits_returned);
            sb_str(out, "},\"hits\":[");
            for (size_t i = 0u; i < n; i++) {
                char sbuf[32], lbuf[32], dbuf[32];
                snprintf(sbuf, sizeof(sbuf), "%.4f", (double)hits[i].score);
                snprintf(lbuf, sizeof(lbuf), "%.4f", (double)hits[i].lexical_score);
                snprintf(dbuf, sizeof(dbuf), "%.4f", (double)hits[i].dense_score);
                if (i > 0u) sb_str(out, ",");
                sb_str(out, "{\"id\":");
                sb_int(out, (long long)hits[i].id);
                sb_str(out, ",\"owner\":");
                sb_json_str(out, hits[i].owner, strlen(hits[i].owner));
                sb_str(out, ",\"key\":");
                sb_json_str(out, hits[i].key, strlen(hits[i].key));
                sb_str(out, ",\"score\":");
                sb_str(out, sbuf);
                sb_str(out, ",\"lexical_score\":");
                sb_str(out, lbuf);
                sb_str(out, ",\"dense_score\":");
                sb_str(out, dbuf);
                sb_str(out, ",\"is_private\":");
                sb_str(out, hits[i].is_private ? "true" : "false");
                sb_str(out, "}");
            }
            sb_str(out, "]}");
            return;
        }
    } else if (!strcmp(action, "purge")) {
        uint32_t purged = 0u;
        scePthreadMutexLock(&mem_mu);
        rc = mem_purge_principal(&mem_store, &caller, ts, &purged);
        uint32_t active = mem_store.active_count;
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"purge\",\"purged\":");
            sb_int(out, (long long)purged);
            sb_str(out, ",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "gc")) {
        uint32_t reclaimed = 0u;
        scePthreadMutexLock(&mem_mu);
        rc = mem_gc_expired(&mem_store, ts, &reclaimed);
        uint32_t active = mem_store.active_count;
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"gc\",\"reclaimed\":");
            sb_int(out, (long long)reclaimed);
            sb_str(out, ",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "save")) {
        scePthreadMutexLock(&mem_mu);
        size_t cap = mem_snapshot_size(&mem_store);
        uint8_t* buf = cap ? malloc(cap) : NULL;
        size_t out_len = 0u;
        rc = buf ? mem_serialize(&mem_store, buf, cap, &out_len) : MEM_ERR_ARG;
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK && buf && out_len > 0u) {
            FILE* f = fopen(MEMORY_GMDB_FILE, "wb");
            size_t wrote = f ? fwrite(buf, 1u, out_len, f) : 0u;
            int cerr = f ? fclose(f) : -1;
            free(buf);
            if (wrote == out_len && cerr == 0) {
                *http_status = 200;
                sb_str(out, "{\"ok\":true,\"action\":\"save\",\"bytes\":");
                sb_int(out, (long long)out_len);
                sb_str(out, "}");
                return;
            }
            *http_status = 500;
            api_json_error(out, "Failed to write memory snapshot.", "server_error", "memory_save_failed");
            return;
        }
        free(buf);
    } else if (!strcmp(action, "reload")) {
        size_t n = 0u;
        uint8_t* blob = read_all(MEMORY_GMDB_FILE, &n);
        if (!blob || n == 0u) {
            free(blob);
            *http_status = 404;
            api_json_error(out, "No saved memory snapshot found.", "invalid_request_error", "memory_not_found");
            return;
        }
        MemStore* tmp = malloc(sizeof(MemStore));
        if (!tmp) { free(blob); out->oom = 1; return; }
        rc = mem_deserialize(tmp, blob, n);
        free(blob);
        if (rc == MEM_OK) {
            scePthreadMutexLock(&mem_mu);
            mem_store = *tmp;
            uint32_t active = mem_store.active_count;
            scePthreadMutexUnlock(&mem_mu);
            free(tmp);
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"reload\",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
        free(tmp);
    } else {
        *http_status = 400;
        api_json_error(out, "Unsupported memory action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = mem_err_to_http(rc);
    api_json_error(out, mem_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "memory_rejected");
}

