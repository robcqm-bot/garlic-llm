/*
 * sidecar.h - IPC sidecar: clientes autenticados, quotas y despacho
 *              de operaciones hacia el nucleo GarlicLLM.
 *
 * C99 estricto, sin asignacion dinamica. Los limites son
 * macroconstantes para permitir buffers estaticos embebidos.
 */

#ifndef CHAT_SIDECAR_H
#define CHAT_SIDECAR_H

#include <stddef.h>
#include <stdint.h>

#include "firewall.h"
#include "api_proto.h"

#define SIDECAR_API_VERSION 1u
#define SIDECAR_MAX_CLIENTS 16u
#define SIDECAR_MAX_APP_ID 48u
#define SIDECAR_MAX_TOKEN 64u
#define SIDECAR_MAX_PAYLOAD 2048u
#define SIDECAR_MAX_REPLY 2048u

typedef enum SidecarStatus {
    SCAR_OK = 0,
    SCAR_ERR_ARG = -1,
    SCAR_ERR_AUTH = -2,
    SCAR_ERR_DENIED = -3,
    SCAR_ERR_EXISTS = -4,
    SCAR_ERR_FULL = -5,
    SCAR_ERR_QUOTA = -6,
    SCAR_ERR_RATE = -7,
    SCAR_ERR_VERSION = -8,
    SCAR_ERR_BOUNDS = -9,
    SCAR_ERR_REDACT_OVERFLOW = -10,
    SCAR_ERR_NOT_FOUND = -11
} SidecarStatus;

typedef enum SidecarOp {
    SCAR_OP_PING = 0,
    SCAR_OP_CAPABILITIES = 1,
    SCAR_OP_COMPLETION = 2,
    SCAR_OP_MEMORY_QUERY = 3,
    SCAR_OP_EVENT_EMIT = 4
} SidecarOp;

typedef struct SidecarClient {
    char app_id[SIDECAR_MAX_APP_ID];
    char principal[FW_MAX_TEXT];
    char token[SIDECAR_MAX_TOKEN];
    size_t token_len;
    uint32_t allowed_ops_mask;
    uint32_t max_tokens_per_req;
    uint32_t max_reqs_per_min;
    uint64_t window_start_ms;
    uint32_t reqs_in_window;
    uint64_t total_reqs;
    int active;
} SidecarClient;

typedef struct SidecarRequest {
    uint32_t api_version;
    const char* app_id;
    const char* token;
    SidecarOp op;
    uint32_t max_tokens;
    const char* payload;
    size_t payload_len;
} SidecarRequest;

typedef struct SidecarResponse {
    SidecarStatus status;
    uint32_t api_version;
    size_t body_len;
    char body[SIDECAR_MAX_REPLY];
} SidecarResponse;

typedef int (*SidecarDispatchFn)(void* ctx, const char* principal,
                                 const char* app_id, SidecarOp op,
                                 const char* safe_payload, size_t payload_len,
                                 uint32_t max_tokens, char* out_body,
                                 size_t out_cap, size_t* out_len);

typedef void (*SidecarAuditFn)(void* ctx, const char* json_line, size_t len);

typedef struct Sidecar {
    Fw* fw;
    SidecarDispatchFn dispatch_fn;
    void* dispatch_ctx;
    SidecarAuditFn audit_fn;
    void* audit_ctx;
    SidecarClient clients[SIDECAR_MAX_CLIENTS];
    uint32_t client_count;
    uint64_t last_ms;
    uint64_t total_ok;
    uint64_t total_denied;
    int initialized;
} Sidecar;

const char* sidecar_status_str(int status);
const char* sidecar_op_str(SidecarOp op);
int sidecar_init(Sidecar* sc, Fw* fw, SidecarDispatchFn dispatch_fn,
                 void* dispatch_ctx, SidecarAuditFn audit_fn, void* audit_ctx);
int sidecar_register_client(Sidecar* sc, const char* app_id,
                            const char* principal, const char* token,
                            uint32_t allowed_ops_mask,
                            uint32_t max_tokens_per_req,
                            uint32_t max_reqs_per_min);
int sidecar_revoke_client(Sidecar* sc, const char* app_id);
int sidecar_handle(Sidecar* sc, const SidecarRequest* req, uint64_t now_ms,
                   SidecarResponse* out);

#endif /* CHAT_SIDECAR_H */
