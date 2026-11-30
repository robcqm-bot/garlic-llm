// ---- WORM Hash-Chained Audit Archive (P3-03): CPU-only, under worm_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
#ifdef GARLIC_EXPERIMENTAL_WORM
#define WORM_ARCHIVE_FILE "/data/garlic_worm.gwrm"
static OrbisPthreadMutex worm_mu;
static WormArchive worm_arch;
static int worm_ready;

static void worm_hex(const uint8_t d[SHA256_DIGEST], char out[65]) {
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < SHA256_DIGEST; i++) {
        out[i * 2] = hx[(d[i] >> 4) & 0xF];
        out[i * 2 + 1] = hx[d[i] & 0xF];
    }
    out[64] = 0;
}

static void worm_config(void) {
    if (scePthreadMutexInit(&worm_mu, NULL, "garlic_worm")) return;
    if (worm_init(&worm_arch) == WORM_OK) {
        worm_ready = 1;
        say("worm_archive: initialized (capacity=%u)", (unsigned)WORM_MAX_ENTRIES);
    }
}

void api_worm_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!worm_ready) {
        *http_status = 503;
        api_json_error(out, "WORM archive subsystem unavailable.", "server_error", "worm_unavailable");
        return;
    }
    char head_hex[65];
    scePthreadMutexLock(&worm_mu);
    uint32_t count = worm_arch.count;
    int sealed = worm_arch.sealed;
    worm_hex(worm_arch.chain_head, head_hex);
    scePthreadMutexUnlock(&worm_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"count\":");
    sb_int(out, (long long)count);
    sb_str(out, ",\"capacity\":");
    sb_int(out, (long long)WORM_MAX_ENTRIES);
    sb_str(out, ",\"sealed\":");
    sb_str(out, sealed ? "true" : "false");
    sb_str(out, ",\"chain_head\":");
    sb_json_str(out, head_hex, 64u);
    sb_str(out, ",\"persistence_file\":");
    sb_json_str(out, WORM_ARCHIVE_FILE, strlen(WORM_ARCHIVE_FILE));
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_worm_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!worm_ready) {
        *http_status = 503;
        api_json_error(out, "WORM archive subsystem unavailable.", "server_error", "worm_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "WORM body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", principal[WORM_MAX_PRINCIPAL] = "api", kind[WORM_MAX_KIND] = "event";
    char payload[WORM_MAX_PAYLOAD + 16] = "", hkey[WORM_KEY_MAX + 16] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    int n_kind = json_get(pool, root, "kind");
    if (n_kind >= 0) sofa_jstr(pool, n_kind, kind, sizeof(kind));
    sofa_jstr(pool, json_get(pool, root, "payload"), payload, sizeof(payload));
    sofa_jstr(pool, json_get(pool, root, "hmac_key"), hkey, sizeof(hkey));
    free(pool);

    size_t hkey_len = strlen(hkey);
    uint64_t ts = sofa_now_ms();
    int rc = WORM_ERR_ARG;
    char head_hex[65] = "";

    if (!strcmp(action, "append")) {
        scePthreadMutexLock(&worm_mu);
        rc = worm_append(&worm_arch, ts, principal, kind, payload, strlen(payload),
                         (const uint8_t*)hkey, hkey_len);
        uint32_t cnt = worm_arch.count;
        worm_hex(worm_arch.chain_head, head_hex);
        scePthreadMutexUnlock(&worm_mu);
        memset(hkey, 0, sizeof(hkey));
        if (rc == WORM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"append\",\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, ",\"chain_head\":");
            sb_json_str(out, head_hex, 64u);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "seal")) {
        scePthreadMutexLock(&worm_mu);
        rc = worm_seal(&worm_arch, (const uint8_t*)hkey, hkey_len);
        uint32_t cnt = worm_arch.count;
        worm_hex(worm_arch.seal_mac, head_hex);
        scePthreadMutexUnlock(&worm_mu);
        memset(hkey, 0, sizeof(hkey));
        if (rc == WORM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"seal\",\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, ",\"seal_mac\":");
            sb_json_str(out, head_hex, 64u);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "verify")) {
        scePthreadMutexLock(&worm_mu);
        rc = worm_verify(&worm_arch, (const uint8_t*)hkey, hkey_len);
        uint32_t cnt = worm_arch.count;
        int sealed = worm_arch.sealed;
        scePthreadMutexUnlock(&worm_mu);
        memset(hkey, 0, sizeof(hkey));
        if (rc == WORM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"verify\",\"valid\":true,\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, ",\"sealed\":");
            sb_str(out, sealed ? "true" : "false");
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "save")) {
        memset(hkey, 0, sizeof(hkey));
        uint8_t* buf = malloc(WORM_MAX_BLOB);
        if (!buf) { out->oom = 1; return; }
        size_t out_len = 0u;
        scePthreadMutexLock(&worm_mu);
        rc = worm_serialize(&worm_arch, buf, WORM_MAX_BLOB, &out_len);
        scePthreadMutexUnlock(&worm_mu);
        if (rc == WORM_OK && out_len > 0u) {
            FILE* f = fopen(WORM_ARCHIVE_FILE, "wb");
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
            api_json_error(out, "Failed to write WORM archive.", "server_error", "worm_save_failed");
            return;
        }
        free(buf);
    } else if (!strcmp(action, "reload")) {
        size_t n = 0u;
        uint8_t* blob = read_all(WORM_ARCHIVE_FILE, &n);
        if (!blob || n == 0u) {
            free(blob);
            memset(hkey, 0, sizeof(hkey));
            *http_status = 404;
            api_json_error(out, "No saved WORM archive found.", "invalid_request_error", "worm_not_found");
            return;
        }
        WormArchive* tmp = malloc(sizeof(WormArchive));
        if (!tmp) { free(blob); memset(hkey, 0, sizeof(hkey)); out->oom = 1; return; }
        rc = worm_deserialize(tmp, blob, n, (const uint8_t*)hkey, hkey_len);
        free(blob);
        memset(hkey, 0, sizeof(hkey));
        if (rc == WORM_OK) {
            scePthreadMutexLock(&worm_mu);
            worm_arch = *tmp;
            uint32_t cnt = worm_arch.count;
            int sealed = worm_arch.sealed;
            scePthreadMutexUnlock(&worm_mu);
            free(tmp);
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"reload\",\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, ",\"sealed\":");
            sb_str(out, sealed ? "true" : "false");
            sb_str(out, "}");
            return;
        }
        free(tmp);
    } else if (!strcmp(action, "reset")) {
        memset(hkey, 0, sizeof(hkey));
        scePthreadMutexLock(&worm_mu);
        rc = worm_init(&worm_arch);
        scePthreadMutexUnlock(&worm_mu);
        if (rc == WORM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"reset\"}");
            return;
        }
    } else {
        memset(hkey, 0, sizeof(hkey));
        *http_status = 400;
        api_json_error(out, "Unsupported WORM action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == WORM_ERR_SEALED || rc == WORM_ERR_AUTH || rc == WORM_ERR_CORRUPT) ? 403
                 : (rc == WORM_ERR_FULL) ? 409 : 400;
    api_json_error(out, worm_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "worm_rejected");
}

#endif  // GARLIC_EXPERIMENTAL_WORM
