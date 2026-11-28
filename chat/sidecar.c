// sidecar.c - IPC sidecar (P2-04): clientes autenticados por app_id + token
// (comparacion en tiempo constante), permisos por operacion, gate del firewall
// semantico con linea de auditoria JSONL, cuota de tokens por peticion, tasa
// por ventana deslizante de 60 s, y redaccion fail-closed de entrada y salida.
// C99 estricto, sin asignacion dinamica; limites macroconstantes embebidos.
#include "sidecar.h"

#include <stdio.h>
#include <string.h>

// ---- cadenas de estado y operacion ---------------------------------------------------------------------------

const char* sidecar_status_str(int status) {
    switch (status) {
        case SCAR_OK:                  return "ok";
        case SCAR_ERR_ARG:             return "err-arg";
        case SCAR_ERR_AUTH:            return "err-auth";
        case SCAR_ERR_DENIED:          return "err-denied";
        case SCAR_ERR_EXISTS:          return "err-exists";
        case SCAR_ERR_FULL:            return "err-full";
        case SCAR_ERR_QUOTA:           return "err-quota";
        case SCAR_ERR_RATE:            return "err-rate";
        case SCAR_ERR_VERSION:         return "err-version";
        case SCAR_ERR_BOUNDS:          return "err-bounds";
        case SCAR_ERR_REDACT_OVERFLOW: return "err-redact-overflow";
        case SCAR_ERR_NOT_FOUND:       return "err-not-found";
        default:                       return "unknown-status";
    }
}

const char* sidecar_op_str(SidecarOp op) {
    switch ((int)op) {
        case SCAR_OP_PING:          return "ping";
        case SCAR_OP_CAPABILITIES:  return "capabilities";
        case SCAR_OP_COMPLETION:    return "completion";
        case SCAR_OP_MEMORY_QUERY:  return "memory-query";
        case SCAR_OP_EVENT_EMIT:    return "event-emit";
        default:                    return "unknown-op";
    }
}

// ---- helpers internos ----------------------------------------------------------------------------------------

// Identificador: no NULL, no vacio, longitud < max_buf, solo [a-zA-Z0-9._:@-].
// '*' '/' '\\' y espacios quedan fuera del conjunto; ".." se rechaza aparte.
static int valid_ident(const char* s, size_t max_buf) {
    size_t n = 0;
    if (s == NULL) return 0;
    while (s[n] != '\0') {
        char c = s[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == ':' || c == '@' || c == '-'))
            return 0;
        n++;
        if (n >= max_buf) return 0;   // la longitud debe quedar < max_buf
    }
    if (n == 0) return 0;
    for (size_t i = 1; i < n; i++)
        if (s[i] == '.' && s[i - 1] == '.') return 0;
    return 1;
}

// Token: 16..SIDECAR_MAX_TOKEN-1 bytes, todos ASCII imprimibles sin espacios (0x21..0x7E).
static int valid_token(const char* s) {
    size_t n = 0;
    if (s == NULL) return 0;
    while (s[n] != '\0') {
        unsigned char c = (unsigned char)s[n];
        if (c < 0x21u || c > 0x7Eu) return 0;
        n++;
        if (n >= SIDECAR_MAX_TOKEN) return 0;
    }
    return n >= 16u;
}

// Comparacion del token en tiempo constante: el tamano fijo SIDECAR_MAX_TOKEN
// (64 bytes) se copia a dos buffers locales terminados en cero y se compara
// completo con un unico XOR acumulado (contenido + longitudes); ninguna salida
// temprana durante la comparacion.
static int ct_token_eq(const char* stored, size_t stored_len, const char* req_tok) {
    char a[SIDECAR_MAX_TOKEN];
    char b[SIDECAR_MAX_TOKEN];
    size_t req_len = 0;
    unsigned diff = 0u;
    memset(a, 0, sizeof(a));
    memset(b, 0, sizeof(b));
    if (stored == NULL) stored_len = 0;
    if (stored_len >= SIDECAR_MAX_TOKEN) stored_len = SIDECAR_MAX_TOKEN - 1u;
    if (stored != NULL && stored_len > 0) memcpy(a, stored, stored_len);
    if (req_tok != NULL) {
        int found_nul = 0;
        for (size_t i = 0; i < SIDECAR_MAX_TOKEN; i++) {
            if (req_tok[i] == '\0') { found_nul = 1; req_len = i; break; }
        }
        if (!found_nul) req_len = SIDECAR_MAX_TOKEN;   // sin NUL en 64 bytes: no puede matchear
        memcpy(b, req_tok, req_len < SIDECAR_MAX_TOKEN - 1u ? req_len : SIDECAR_MAX_TOKEN - 1u);
    }
    diff |= (unsigned)(stored_len ^ req_len);
    for (size_t i = 0; i < SIDECAR_MAX_TOKEN; i++)
        diff |= (unsigned)(unsigned char)a[i] ^ (unsigned)(unsigned char)b[i];
    return diff == 0u;
}

static int set_fail(SidecarResponse* out, SidecarStatus err) {
    out->status = err;
    out->api_version = SIDECAR_API_VERSION;
    out->body_len = 0;
    memset(out->body, 0, sizeof(out->body));
    return (int)err;
}

// ---- ciclo de vida -------------------------------------------------------------------------------------------

int sidecar_init(Sidecar* sc, Fw* fw, SidecarDispatchFn dispatch_fn,
                 void* dispatch_ctx, SidecarAuditFn audit_fn, void* audit_ctx) {
    if (sc == NULL || fw == NULL) return SCAR_ERR_ARG;
    memset(sc, 0, sizeof(*sc));
    sc->fw = fw;
    sc->dispatch_fn = dispatch_fn;
    sc->dispatch_ctx = dispatch_ctx;
    sc->audit_fn = audit_fn;
    sc->audit_ctx = audit_ctx;
    sc->initialized = 1;
    return SCAR_OK;
}

int sidecar_register_client(Sidecar* sc, const char* app_id, const char* principal,
                            const char* token, uint32_t allowed_ops_mask,
                            uint32_t max_tokens_per_req, uint32_t max_reqs_per_min) {
    SidecarClient* slot = NULL;
    size_t app_len, principal_len, token_len;
    if (sc == NULL || !sc->initialized) return SCAR_ERR_ARG;
    if (!valid_ident(app_id, SIDECAR_MAX_APP_ID)) return SCAR_ERR_ARG;
    if (!valid_ident(principal, FW_MAX_TEXT)) return SCAR_ERR_ARG;
    if (!valid_token(token)) return SCAR_ERR_ARG;
    if (max_reqs_per_min == 0u) return SCAR_ERR_ARG;
    app_len = strlen(app_id);
    principal_len = strlen(principal);
    token_len = strlen(token);
    for (uint32_t i = 0; i < SIDECAR_MAX_CLIENTS; i++) {
        const SidecarClient* c = &sc->clients[i];
        if (c->active && strcmp(c->app_id, app_id) == 0) return SCAR_ERR_EXISTS;
        if (!c->active && slot == NULL) slot = &sc->clients[i];
    }
    if (slot == NULL) return SCAR_ERR_FULL;
    memset(slot, 0, sizeof(*slot));
    memcpy(slot->app_id, app_id, app_len);
    memcpy(slot->principal, principal, principal_len);
    memcpy(slot->token, token, token_len);
    slot->token_len = token_len;
    slot->allowed_ops_mask = allowed_ops_mask;
    slot->max_tokens_per_req = max_tokens_per_req;
    slot->max_reqs_per_min = max_reqs_per_min;
    slot->active = 1;
    sc->client_count++;
    return SCAR_OK;
}

int sidecar_revoke_client(Sidecar* sc, const char* app_id) {
    if (sc == NULL || !sc->initialized) return SCAR_ERR_ARG;
    if (!valid_ident(app_id, SIDECAR_MAX_APP_ID)) return SCAR_ERR_ARG;
    for (uint32_t i = 0; i < SIDECAR_MAX_CLIENTS; i++) {
        SidecarClient* c = &sc->clients[i];
        if (c->active && strcmp(c->app_id, app_id) == 0) {
            memset(c, 0, sizeof(*c));   // el token queda en ceros reales
            sc->client_count--;
            return SCAR_OK;
        }
    }
    return SCAR_ERR_NOT_FOUND;
}

// ---- despacho autenticado ------------------------------------------------------------------------------------

int sidecar_handle(Sidecar* sc, const SidecarRequest* req, uint64_t now_ms,
                   SidecarResponse* out) {
    SidecarClient* client = NULL;
    char safe_in[SIDECAR_MAX_PAYLOAD];
    size_t safe_len;
    int dropped_in = 0;
    size_t raw_len = 0;
    int dropped_out = 0;
    size_t final_len;

    if (out != NULL) (void)set_fail(out, SCAR_ERR_ARG);
    if (sc == NULL || !sc->initialized || req == NULL || out == NULL ||
        now_ms < sc->last_ms)
        return SCAR_ERR_ARG;

    if (req->api_version != SIDECAR_API_VERSION) return set_fail(out, SCAR_ERR_VERSION);
    if ((int)req->op < (int)SCAR_OP_PING || (int)req->op > (int)SCAR_OP_EVENT_EMIT)
        return set_fail(out, SCAR_ERR_ARG);
    if (req->payload_len >= SIDECAR_MAX_PAYLOAD) return set_fail(out, SCAR_ERR_BOUNDS);
    if (req->payload_len > 0) {
        if (req->payload == NULL) return set_fail(out, SCAR_ERR_ARG);
        for (size_t i = 0; i < req->payload_len; i++)
            if (req->payload[i] == '\0') return set_fail(out, SCAR_ERR_ARG);
    }

    // Autenticacion: app_id exacto + token en tiempo constante, sobre todos los slots.
    if (req->app_id != NULL && req->app_id[0] != '\0' && req->token != NULL) {
        for (uint32_t i = 0; i < SIDECAR_MAX_CLIENTS; i++) {
            SidecarClient* c = &sc->clients[i];
            if (!c->active) continue;
            if (strcmp(c->app_id, req->app_id) != 0) continue;
            if (ct_token_eq(c->token, c->token_len, req->token)) { client = c; break; }
        }
    }
    if (client == NULL) {
        sc->total_denied++;
        sc->last_ms = now_ms;
        return set_fail(out, SCAR_ERR_AUTH);
    }

    // Permisos por operacion.
    if ((client->allowed_ops_mask & (1u << (uint32_t)req->op)) == 0u) {
        sc->total_denied++;
        sc->last_ms = now_ms;
        return set_fail(out, SCAR_ERR_DENIED);
    }

    // Gate del firewall semantico + auditoria de la decision (allow o deny).
    {
        FwDecision d = fw_check(sc->fw, client->principal, "sidecar", client->app_id);
        if (sc->audit_fn != NULL) {
            Sb audit_sb;
            sb_init(&audit_sb);
            fw_decision_json(&audit_sb, sc->fw, &d, client->principal, "sidecar",
                             client->app_id);
            if (!audit_sb.oom && audit_sb.p != NULL)
                sc->audit_fn(sc->audit_ctx, audit_sb.p, audit_sb.n);
            sb_free(&audit_sb);
        }
        if (!d.allow) {
            sc->total_denied++;
            sc->last_ms = now_ms;
            return set_fail(out, SCAR_ERR_DENIED);
        }
    }

    // Cuota de tokens por peticion.
    if (req->max_tokens > client->max_tokens_per_req) {
        sc->total_denied++;
        sc->last_ms = now_ms;
        return set_fail(out, SCAR_ERR_QUOTA);
    }

    // Ventana deslizante de 60 s.
    if (client->total_reqs == 0u || now_ms - client->window_start_ms >= 60000u) {
        client->window_start_ms = now_ms;
        client->reqs_in_window = 0u;
    }
    if (client->reqs_in_window >= client->max_reqs_per_min) {
        sc->total_denied++;
        sc->last_ms = now_ms;
        return set_fail(out, SCAR_ERR_RATE);
    }

    // Redaccion de entrada fail-closed: los patrones que no cupieron son rechazo.
    if (req->payload_len > 0) memcpy(safe_in, req->payload, req->payload_len);
    safe_in[req->payload_len] = '\0';
    safe_len = fw_redact_ex(sc->fw, safe_in, req->payload_len, sizeof(safe_in), &dropped_in);
    if (dropped_in != 0) {
        memset(safe_in, 0, sizeof(safe_in));
        sc->total_denied++;
        sc->last_ms = now_ms;
        return set_fail(out, SCAR_ERR_REDACT_OVERFLOW);
    }

    client->reqs_in_window++;
    client->total_reqs++;

    // Despacho.
    if (sc->dispatch_fn != NULL) {
        if (sc->dispatch_fn(sc->dispatch_ctx, client->principal, client->app_id, req->op,
                            safe_in, safe_len, req->max_tokens, out->body, sizeof(out->body),
                            &raw_len) != 0) {
            sc->total_denied++;
            sc->last_ms = now_ms;
            return set_fail(out, SCAR_ERR_DENIED);
        }
    } else if (req->op == SCAR_OP_PING) {
        static const char ping_json[] = "{\"ok\":true,\"op\":\"ping\",\"version\":1}";
        memcpy(out->body, ping_json, sizeof(ping_json) - 1u);
        raw_len = sizeof(ping_json) - 1u;
    } else if (req->op == SCAR_OP_CAPABILITIES) {
        raw_len = (size_t)snprintf(out->body, sizeof(out->body),
                                   "{\"ok\":true,\"op\":\"capabilities\",\"version\":1,"
                                   "\"ops_mask\":%u,\"max_tokens\":%u,\"max_rpm\":%u}",
                                   (unsigned)client->allowed_ops_mask,
                                   (unsigned)client->max_tokens_per_req,
                                   (unsigned)client->max_reqs_per_min);
    } else {
        sc->total_denied++;
        sc->last_ms = now_ms;
        return set_fail(out, SCAR_ERR_ARG);
    }

    if (raw_len >= sizeof(out->body)) return set_fail(out, SCAR_ERR_BOUNDS);
    out->body[raw_len] = '\0';
    final_len = fw_redact_ex(sc->fw, out->body, raw_len, sizeof(out->body), &dropped_out);
    if (dropped_out != 0) {
        memset(out->body, 0, sizeof(out->body));
        sc->total_denied++;
        sc->last_ms = now_ms;
        return set_fail(out, SCAR_ERR_REDACT_OVERFLOW);
    }

    out->status = SCAR_OK;
    out->api_version = SIDECAR_API_VERSION;
    out->body_len = final_len;
    sc->total_ok++;
    sc->last_ms = now_ms;
    return SCAR_OK;
}
