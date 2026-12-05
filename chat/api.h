// OpenAI-compatible HTTP API on the console (port API_PORT, on the LAN). Bounded workers read independent
// requests and queue one chat job at a time; the main loop (api_run.inc) runs it on the model between turns
// and writes the reply to the socket. Protocol and JSON: api_proto.h.
// The API is off until api_enable turns it on (L3 on the chat screen, main.c): nothing listens before that.
#ifndef CHAT_API_H
#define CHAT_API_H

#include <stddef.h>

#include "api_proto.h"   // Sb (api_stats_json writes the figures with it)

#ifndef API_PORT
#define API_PORT 8080
#endif

typedef struct ApiJob {
    int fd;                     // the connection: the main thread writes the whole reply to it
    int kind;                   // 0: chat (the model answers it); 1: /v1/lora/activate; 2: /v1/lora/deactivate
    char lora_name[64];         // kind 1: the adapter's name ("/v1/lora" control jobs, PR-04)
    char* body;                 // the request's JSON (validated by the server thread)
    size_t body_len;
    volatile int done;          // 1 after main-thread completion or cancellation while still queued; accessed only
                                // through seq-cst atomics (api.c): the plain spin was a formal data race
    struct ApiJob* next;
} ApiJob;

// Turns the API on (the server listens on API_PORT; the network library is loaded the first time) or off (it stops
// listening and cancels incomplete reception; requests already admitted to routing may finish).
// Returns 0, or -1 if it could not be turned on (logged). Call from the main thread only.
int api_enable(int on);
// Main thread only. Shared network initialization for the optional local PS service client.
int api_network_init(void);
int api_enabled(void);
// Where the API listens while it is on: "<console-ip>:8080", or ":8080" if the console's address is not known.
const char* api_address(void);
// Main thread: claim the waiting job, or NULL (including a queued chat cancelled
// on a connection error). Once taken, release busy ownership before writing final
// reply bytes (when no GPU fault left eng.gpu_pending set) and call api_done(job)
// once all socket writes finish so workers can close fd. EOF alone is preserved:
// a client may close its sending half and still read.
ApiJob* api_take(void);
void api_release_busy(ApiJob* job);
void api_done(ApiJob* job);
// Writes all n bytes to fd. Returns 0, or -1 if the client went away.
int api_send(int fd, const char* p, size_t n);
// A complete JSON event, framed without allocation under one send deadline.
int api_send_sse(int fd, const char* json, size_t n);
// LoRA control status/body with a stack header and a static fallback for incomplete JSON.
void api_reply_control(int fd, int ok, const Sb* body);
// Nonblocking connection probe by the current socket owner. Fatal errors return
// 1; EOF/half-close, buffered data and retryable errors return 0. Latch a positive
// result for this job: reading a socket error can clear it. Never frees/closes.
int api_client_gone(int fd);
// The model's name as the API reports it. Set it before the first api_enable; it is immutable afterwards.
void api_set_model(const char* name);
const char* api_model(void);
// GET /v1/stats: session figures and fresh SDK memory-pool readings (api_memory.h).
// as one JSON object. Only session metrics use the telemetry mutex; SDK pool
// queries are sequential outside it and are not an atomic cross-pool snapshot.
void api_stats_json(Sb* out);
// GET /v1/lora: the adapter registry's state (the staged adapters, which one is active, the refcounts) as one
// JSON object. main.c protects this snapshot with lora_mu, including during a generation (PR-04).
void api_lora_json(Sb* out);
// A request was refused before the model saw it (bad request, wrong key, busy, engine error): the figures count
// it as api_rejected. main.c provides it; api.c calls it from its error replies.
void api_note_reject(void);
// POST /v1/sidecar{,/reload}: authenticated CPU-only IPC handler and policy hot-reload gated by semantic firewall.
// Decoupled from sidecar.h so host API audit bundles compile without extra headers.
void api_sidecar_handle(const char* body, size_t body_len, Sb* out, int* http_status);
void api_sidecar_reload(Sb* out, int* http_status);
// GET /v1/experts and POST /v1/experts/{route,reload}: CPU-only catalog & swap-planner handlers isolated from GPU queue.
void api_experts_json(Sb* out);
void api_experts_route(const char* body, size_t body_len, Sb* out, int* http_status);
void api_experts_reload(Sb* out, int* http_status);
// GET /v1/sofa and POST /v1/sofa: P2-06 multi-user pad identity & session isolation (CPU-only).
void api_sofa_status(Sb* out, int* http_status);
void api_sofa_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET /v1/scheduler and POST /v1/scheduler: P2-07 console-on background scheduler & thermal credits (CPU-only).
void api_sched_status(Sb* out, int* http_status);
void api_sched_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET /v1/auditor and POST /v1/auditor: P2-09 asymmetric CPU auditor (CPU-only).
void api_auditor_status(Sb* out, int* http_status);
void api_auditor_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET /v1/memory and POST /v1/memory: P2-01/P2-02 isolated persistent memory & hybrid RAG (CPU-only).
void api_memory_status(Sb* out, int* http_status);
void api_memory_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/audit/worm: P3-03 hash-chained HMAC-SHA256 WORM audit archive (CPU-only).
void api_worm_status(Sb* out, int* http_status);
void api_worm_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/thermal: P1-04 hysteresis thermal governor (CPU-only).
void api_thermal_status(Sb* out, int* http_status);
void api_thermal_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/tools: P2-03 firewall-gated deterministic tool runtime (CPU-only).
void api_tools_status(Sb* out, int* http_status);
void api_tools_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/ds4: P1-05 DualShock 4 semantic feedback state machine (CPU-only, virtual sink pending Exp C).
void api_ds4_status(Sb* out, int* http_status);
void api_ds4_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/router: P2-05 adaptive capability & LoRA router (CPU-only).
void api_router_status(Sb* out, int* http_status);
void api_router_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/time-travel: P2-08 KV snapshot & rollback store over KvReg (CPU-only).
void api_tt_status(Sb* out, int* http_status);
void api_tt_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/voice/duplex: P2-10 duplex voice turn & barge-in controller (CPU-only, D5 gate).
void api_duplex_status(Sb* out, int* http_status);
void api_duplex_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/moe: P3-01 MoE streaming expert cache & prefetch planner (CPU-only).
void api_moe_status(Sb* out, int* http_status);
void api_moe_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/cluster: P3-07 heterogeneous PS4 LAN cluster planner (CPU-only).
void api_cluster_status(Sb* out, int* http_status);
void api_cluster_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/game-gen: P3-12 sandboxed real-time game content generator (CPU-only, audited + sidecar).
void api_ggen_status(Sb* out, int* http_status);
void api_ggen_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/gameplay: P3-02 gate-guarded gameplay index (CPU-only, Exp D capture gate).
void api_gidx_status(Sb* out, int* http_status);
void api_gidx_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/rag: Native PS4 disk-backed verified BM25 RAG pack (/data/rag or /app0/assets/rag).
void api_rag_status(Sb* out, int* http_status);
void api_rag_action(const char* body, size_t body_len, Sb* out, int* http_status);
// GET/POST /v1/kvcache: P1-03 hierarchical KV cache registry & transfer geometry probe (CPU-only).
void api_kvcache_status(Sb* out, int* http_status);
void api_kvcache_action(const char* body, size_t body_len, Sb* out, int* http_status);

#endif
