// ---- Native PS4 Disk-Backed Verified BM25 RAG (lastbook.grag): pure CPU, under drag_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
static OrbisPthreadMutex drag_mu;
static DiskRag g_disk_rag;
static int drag_mu_ready;

static int drag_path_allowed(const char* p) {
    if (!p || !p[0] || strstr(p, "..") != NULL) return 0;
    return strncmp(p, "/data/rag/", 10) == 0 || strncmp(p, "/app0/assets/rag/", 17) == 0;
}

static void drag_config(void) {
    if (scePthreadMutexInit(&drag_mu, NULL, "garlic_drag")) return;
    drag_mu_ready = 1;
    drag_init_struct(&g_disk_rag);
    const char* candidates[2] = {"/data/rag/lastbook.grag", ASSETS "/rag/lastbook.grag"};
    for (int i = 0; i < 2; i++) {
        if (drag_open(&g_disk_rag, candidates[i]) == DRAG_OK) {
            say("disk_rag: loaded %u docs from %s (sha256 %.16s...)",
                (unsigned)g_disk_rag.doc_count, g_disk_rag.path, g_disk_rag.sha256_hex);
            return;
        }
    }
    say("disk_rag: no verified pack loaded at boot");
}

void api_rag_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!drag_mu_ready) {
        *http_status = 503;
        api_json_error(out, "Disk RAG subsystem unavailable.", "server_error", "rag_unavailable");
        return;
    }
    scePthreadMutexLock(&drag_mu);
    int init = g_disk_rag.initialized;
    uint32_t docs = g_disk_rag.doc_count;
    uint64_t bytes = g_disk_rag.total_bytes;
    char path[256], sha[65];
    snprintf(path, sizeof(path), "%s", g_disk_rag.path);
    snprintf(sha, sizeof(sha), "%s", g_disk_rag.sha256_hex);
    scePthreadMutexUnlock(&drag_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":");
    sb_str(out, init ? "true" : "false");
    sb_str(out, ",\"doc_count\":");
    sb_int(out, (long long)docs);
    sb_str(out, ",\"total_bytes\":");
    sb_int(out, (long long)bytes);
    sb_str(out, ",\"path\":");
    sb_json_str(out, path, strlen(path));
    sb_str(out, ",\"sha256\":");
    sb_json_str(out, sha, strlen(sha));
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_rag_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!drag_mu_ready) {
        *http_status = 503;
        api_json_error(out, "Disk RAG subsystem unavailable.", "server_error", "rag_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "RAG body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "query", query[512] = "", topic[DRAG_MAX_TOPIC] = "", path[256] = "";
    int n_act = json_get(pool, root, "action");
    if (n_act >= 0) sofa_jstr(pool, n_act, action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "query"), query, sizeof(query));
    int n_top = json_get(pool, root, "topic");
    if (n_top >= 0) sofa_jstr(pool, n_top, topic, sizeof(topic));
    sofa_jstr(pool, json_get(pool, root, "path"), path, sizeof(path));
    int n_max = json_get(pool, root, "max_hits");
    size_t max_hits = (n_max >= 0 && pool[n_max].type == J_NUM && pool[n_max].num > 0) ? (size_t)pool[n_max].num : 3u;
    if (max_hits > 8u) max_hits = 8u;
    free(pool);

    if (!strcmp(action, "query")) {
        if (!query[0]) {
            *http_status = 400;
            api_json_error(out, "RAG query must not be empty.", "invalid_request_error", "invalid_body");
            return;
        }
        DragHit* hits = calloc(8u, sizeof(DragHit));
        if (!hits) { out->oom = 1; return; }
        size_t n = 0u;
        scePthreadMutexLock(&drag_mu);
        int rc = drag_query(&g_disk_rag, query, (n_top >= 0 && topic[0]) ? topic : NULL, hits, max_hits, &n);
        scePthreadMutexUnlock(&drag_mu);
        if (rc != DRAG_OK) {
            free(hits);
            *http_status = (rc == DRAG_ERR_NOT_OPEN) ? 503 : 400;
            api_json_error(out, drag_status_str(rc),
                           *http_status == 503 ? "server_error" : "invalid_request_error",
                           "rag_rejected");
            return;
        }
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"action\":\"query\",\"count\":");
        sb_int(out, (long long)n);
        sb_str(out, ",\"hits\":[");
        for (size_t i = 0u; i < n; i++) {
            if (i > 0u) sb_str(out, ",");
            sb_str(out, "{\"id\":");
            sb_json_str(out, hits[i].id, strlen(hits[i].id));
            sb_str(out, ",\"topic\":");
            sb_json_str(out, hits[i].topic, strlen(hits[i].topic));
            sb_str(out, ",\"title\":");
            sb_json_str(out, hits[i].title, strlen(hits[i].title));
            sb_str(out, ",\"score_x1000\":");
            sb_int(out, (long long)hits[i].score_x1000);
            sb_str(out, ",\"text\":");
            sb_json_str(out, hits[i].text, strlen(hits[i].text));
            sb_str(out, "}");
        }
        sb_str(out, "]}");
        free(hits);
        return;
    } else if (!strcmp(action, "reload")) {
        const char* target = path[0] ? path : ASSETS "/rag/lastbook.grag";
        if (!drag_path_allowed(target)) {
            *http_status = 403;
            api_json_error(out, "RAG pack path outside allowed directories.", "permission_error", "rag_path_forbidden");
            return;
        }
        DiskRag next_dr;
        drag_init_struct(&next_dr);
        int rc = drag_open(&next_dr, target);
        if (rc != DRAG_OK) {
            *http_status = (rc == DRAG_ERR_IO) ? 404 : 400;
            api_json_error(out, drag_status_str(rc), "invalid_request_error", "rag_reload_failed");
            return;
        }
        scePthreadMutexLock(&drag_mu);
        drag_close(&g_disk_rag);
        g_disk_rag = next_dr;
        uint32_t docs = g_disk_rag.doc_count;
        char rpath[256], sha[65];
        snprintf(rpath, sizeof(rpath), "%s", g_disk_rag.path);
        snprintf(sha, sizeof(sha), "%s", g_disk_rag.sha256_hex);
        scePthreadMutexUnlock(&drag_mu);
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"action\":\"reload\",\"doc_count\":");
        sb_int(out, (long long)docs);
        sb_str(out, ",\"path\":");
        sb_json_str(out, rpath, strlen(rpath));
        sb_str(out, ",\"sha256\":");
        sb_json_str(out, sha, strlen(sha));
        sb_str(out, "}");
        return;
    }
    *http_status = 400;
    api_json_error(out, "Unsupported RAG action (expected 'query' or 'reload').", "invalid_request_error", "invalid_body");
}

// the registry mutates only on the main loop; lora_mu keeps the server thread's GET /v1/lora out of the mutating
// sections (api_run.inc below). The host test has no threads at all, so it gets no-ops.
#define LORA_LOCK() scePthreadMutexLock(&lora_mu)
#define LORA_UNLOCK() scePthreadMutexUnlock(&lora_mu)

