// OpenAI-compatible HTTP API: bounded workers keep health available while a request waits for the model.
// The sockets are the console's sceNet calls, declared here as the OpenOrbis headers do not have them all.
// Nothing here runs until api_enable(1): no network library, no socket, no thread.
#include "api.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef API_HOST_TEST
#include "api_test_orbis.h"
#else
#include <orbis/Net.h>
#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>
#include "ui.h"
#endif

#include "api_audit.h"
#include "api_proto.h"
#include "api_transport.h"

#define API_ASSETS "/app0/assets"
#ifndef API_KEY_FILE
#define API_KEY_FILE "/data/garlic_api_key.txt"   // required before opening a listener
#endif
#define API_MAX_BODY (1 << 20)

// Socket constants that the SDK's headers do not name (the BSD values the console's libSceNet uses)
#define API_SOL_SOCKET 0xffff
#define API_SO_REUSEADDR 0x0004
#define API_SO_NBIO 0x1200
#define API_IPPROTO_TCP 6
#define API_IPPROTO_UDP 17
#define API_MSG_PEEK 0x0002   // BSD MSG_PEEK, also defined by the local SDK's sys/socket.h
#ifndef API_RECEIVE_US
#define API_RECEIVE_US UINT64_C(20000000)
#endif
#ifndef API_SEND_US
#define API_SEND_US UINT64_C(20000000)
#endif
#ifndef API_LISTENER_RETRY_US
#define API_LISTENER_RETRY_US UINT64_C(1000000)
#endif

// OpenOrbis names the symbol but omits its return type. libSceNet uses BSD errno values.
extern int* api_net_errno_loc(void) __asm__("sceNetErrnoLoc");

typedef struct {                // the BSD sockaddr_in: 16 bytes, the same size as OrbisNetSockaddr
    uint8_t len, family;
    uint16_t port;              // network byte order
    uint32_t addr;
    char zero[8];
} ApiSockaddrIn;
_Static_assert(sizeof(ApiSockaddrIn) == sizeof(OrbisNetSockaddr), "sockaddr size");

static OrbisPthreadMutex api_mu;
static ApiJob* queued;          // waiting for the main loop
static ApiJob* active;          // claimed by main thread; api_release_busy or api_done clears it
static int busy;                // a job is queued or active (waiting for final reply)
static char model_name[64] = "Garlic";
static char key[API_KEY_MAX + 1]; // immutable after successful setup
static OrbisPthread api_th;
static OrbisPthread worker_th[API_WORKERS];
static int ready, net_ready, mutex_ready, have_thread, worker_count;
static int on;                 // published atomically for the main-thread status label
static OrbisNetId listen_fd = -1;   // the listening socket (changes under api_mu)
static ApiPeers peers;
static ApiAudit api_audit;     // who asked (api_audit.h); guarded by api_mu
static uint64_t listener_retry_us;
static char address[32];        // api_address()

static int is_on(void) { return __atomic_load_n(&on, __ATOMIC_ACQUIRE); }
static void set_on(int value) { __atomic_store_n(&on,value,__ATOMIC_RELEASE); }
static uint64_t io_now(void* user) { (void)user; return sceKernelGetProcessTime(); }
static void io_pause(void* user, unsigned us) { (void)user; sceKernelUsleep(us); }
static int net_result(int result) {
    if(result>=0) return result;
    return api_socket_retryable(result,*api_net_errno_loc()) ? API_IO_AGAIN : -1;
}
static int nonblocking(int fd, char failure[128]) {
    int one=1, actual=0;
    OrbisNetSocklen_t size=sizeof(actual);
    int rc=sceNetSetsockopt(fd,API_SOL_SOCKET,API_SO_NBIO,&one,sizeof(one));
    if(rc) {
        snprintf(failure,128,"SO_NBIO set rc=0x%08x errno=%d",(unsigned)rc,*api_net_errno_loc());
        return -1;
    }
    rc=sceNetGetsockopt(fd,API_SOL_SOCKET,API_SO_NBIO,&actual,&size);
    if(rc || size!=sizeof(actual) || actual==0) {
        snprintf(failure,128,"SO_NBIO get rc=0x%08x errno=%d size=%u value=%d",
                 (unsigned)rc,rc ? *api_net_errno_loc() : 0,(unsigned)size,actual);
        return -1;
    }
    return 0;
}
static int io_recv(void* user, int fd, void* data, size_t size) {
    (void)user;
    return net_result(sceNetRecv(fd,data,size,0));
}
static int io_send(void* user, int fd, const void* data, size_t size) {
    (void)user;
    return net_result(sceNetSend(fd,data,size,0));
}
static const ApiIo send_io={NULL,NULL,io_send,io_now,io_pause,NULL};

void api_set_model(const char* name) {
    snprintf(model_name, sizeof(model_name), "%s", name);
}

const char* api_model(void) { return model_name; }

int api_send(int fd, const char* p, size_t n) {
    return api_transport_send(&send_io,fd,p,n,api_deadline(io_now(NULL),API_SEND_US));
}
int api_send_sse(int fd, const char* json, size_t n) {
    return api_transport_sse(&send_io,fd,json,n,api_deadline(io_now(NULL),API_SEND_US));
}

static void reply(int fd, int status, const char* reason, const char* ctype, const char* body, size_t n) {
    char head[512];
    int h = snprintf(head, sizeof(head),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                     "Access-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n",
                     status, reason, ctype, n);
    if (h < 0 || (size_t)h >= sizeof(head)) return;
    if (api_send(fd, head, h) == 0) api_send(fd, body, n);
}

// LoRA control replies share the allocation-free header path. Even their OOM body is static.
void api_reply_control(int fd, int ok, const Sb* body) {
    static const char oom[] = "{\"ok\":false,\"error\":\"out of memory\"}";
    int failed = body->oom || !body->p;
    if (failed) ok = 0;
    reply(fd, ok ? 200 : 409, ok ? "OK" : "Conflict", "application/json",
          failed ? oom : body->p, failed ? sizeof(oom)-1 : body->n);
}

// Keep an error's HTTP status even if its JSON builder cannot allocate. This
// path must neither allocate another Sb nor recursively count another refusal.
static void reply_oom(int fd, int status, const char* reason) {
    static const char body[] = "{\"error\":{\"message\":\"Out of memory.\",\"type\":\"server_error\",\"code\":\"out_of_memory\"}}";
    reply(fd, status, reason, "application/json", body, sizeof(body)-1);
}

static void reply_json_error(int fd, int status, const char* reason, const char* message, const char* type,
                             const char* code) {
    api_note_reject();   // (every refusal the API writes goes into the figures, not only the model's failures)
    Sb s;
    sb_init(&s);
    api_json_error(&s, message, type, code);
    if (s.oom || !s.p) reply_oom(fd, status, reason);
    else reply(fd, status, reason, "application/json", s.p, s.n);
    sb_free(&s);
}

// api_mu protects the queue claim and cancellation together. Workers alone free
// their jobs and close their sockets; the main loop must never see a cancelled job.
int api_client_gone(int fd) {
    char byte;
    int rc = net_result(sceNetRecv(fd, &byte, 1, API_MSG_PEEK));
    // EOF may just be shutdown(SHUT_WR): the client can still read its response.
    return rc < 0 && rc != API_IO_AGAIN;
}

static int cancel_queued_chat(ApiJob* job) {
    if (!job || queued != job || job->kind != 0 || !api_client_gone(job->fd)) return 0;
    queued = NULL;
    if (!active) busy = 0;
    __atomic_store_n(&job->done, 1, __ATOMIC_SEQ_CST);
    return 1;
}

ApiJob* api_take(void) {
    if (!ready) return NULL;   // (the API was never turned on)
    scePthreadMutexLock(&api_mu);
    ApiJob* j = queued;
    int cancelled = cancel_queued_chat(j);
    if (cancelled) j = NULL;
    queued = NULL;
    if (j) active = j;
    scePthreadMutexUnlock(&api_mu);
    if (cancelled) say("api: queued chat cancelled after connection error");
    return j;
}

void api_release_busy(ApiJob* job) {
    if (!job) return;
    scePthreadMutexLock(&api_mu);
    if (active == job) {
        active = NULL;
        if (!queued) busy = 0;
    }
    scePthreadMutexUnlock(&api_mu);
}

void api_done(ApiJob* job) {
    scePthreadMutexLock(&api_mu);
    if (active == job) {
        active = NULL;
        if (!queued) busy = 0;
    }
    scePthreadMutexUnlock(&api_mu);
    __atomic_store_n(&job->done, 1, __ATOMIC_SEQ_CST);   // (release: the reply is already on the wire)
}

// the key check is api_proto.c's api_auth_ok (tested in the host, constant-time: P0-02); this file only holds it

static void serve_chat(int fd, HttpRequest* req) {
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) {
        api_note_reject();
        reply_oom(fd, 500, "Internal Server Error");
        return;
    }
    ChatRequest cr;
    const char* err = NULL;
    if (api_chat_parse(req->body, req->body_len, pool, API_MAX_NODES, &cr, &err)) {
        free(pool);
        reply_json_error(fd, 400, "Bad Request", err ? err : "Out of memory.", "invalid_request_error", "invalid_body");
        return;
    }
    free(pool);
    ApiJob* job = calloc(1, sizeof(ApiJob));
    char* body = malloc(req->body_len + 1);
    if (!job || !body) {
        free(job);
        free(body);
        api_note_reject();
        reply_oom(fd, 500, "Internal Server Error");
        return;
    }
    memcpy(body, req->body, req->body_len);
    body[req->body_len] = 0;
    job->fd = fd;
    job->body = body;
    job->body_len = req->body_len;
    scePthreadMutexLock(&api_mu);
    int full = busy;
    if (!full) {
        busy = 1;
        queued = job;
    }
    scePthreadMutexUnlock(&api_mu);
    if (full) {
        free(body);
        free(job);
        reply_json_error(fd, 503, "Service Unavailable", "The model is busy with another request.", "server_error",
                         "busy");
        return;
    }
    say("api: chat request, %zu bytes, %s", req->body_len, cr.stream ? "streamed" : "whole reply");
    // await main-thread completion or queued cancellation; this worker owns the
    // allocation and its outer loop closes fd only after this function returns.
    while (!__atomic_load_n(&job->done, __ATOMIC_SEQ_CST)) {
        scePthreadMutexLock(&api_mu);
        int cancelled = cancel_queued_chat(job);
        scePthreadMutexUnlock(&api_mu);
        if (cancelled) say("api: queued chat cancelled after connection error");
        else sceKernelUsleep(50000);
    }
    free(job->body);
    free(job);
}

// /v1/lora/activate | /v1/lora/deactivate (PR-04): control jobs on the same queue as the chat, so the main loop
// runs them between generations and the frontier semantics hold without a lock of their own. The body of an
// activate is {"name": "..."}; a deactivate needs none.
static void serve_lora(int fd, HttpRequest* req, int kind) {
    char name[64] = "";
    if (kind == 1) {
        JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
        if (!pool) {
            api_note_reject();
            reply_oom(fd, 500, "Internal Server Error");
            return;
        }
        int root = json_parse(req->body, req->body_len, pool, API_MAX_NODES);
        int ok = root >= 0 && pool[root].type == J_OBJ && json_get(pool, root, "name") >= 0 &&
                 pool[json_get(pool, root, "name")].type == J_STR;
        if (ok) {
            Sb n;
            sb_init(&n);
            json_str_sb(pool, json_get(pool, root, "name"), &n);
            if (n.oom) {
                sb_free(&n); free(pool); api_note_reject();
                reply_oom(fd, 500, "Internal Server Error");
                return;
            }
            ok = n.n > 0 && n.n < (int)sizeof(name);
            if (ok) {
                memcpy(name, n.p, n.n);
                name[n.n] = 0;
            }
            sb_free(&n);
        }
        free(pool);
        if (!ok) {
            reply_json_error(fd, 400, "Bad Request", "The body must be an object with a name.",
                             "invalid_request_error", "invalid_body");
            return;
        }
    }
    ApiJob* job = calloc(1, sizeof(ApiJob));
    if (!job) {
        api_note_reject();
        reply_oom(fd, 500, "Internal Server Error");
        return;
    }
    job->fd = fd;
    job->kind = kind;
    snprintf(job->lora_name, sizeof(job->lora_name), "%s", name);
    scePthreadMutexLock(&api_mu);
    int full = busy;
    if (!full) {
        busy = 1;
        queued = job;
    }
    scePthreadMutexUnlock(&api_mu);
    if (full) {
        free(job);
        reply_json_error(fd, 503, "Service Unavailable", "The model is busy with another request.", "server_error",
                         "busy");
        return;
    }
    if (kind == 1) say("api: lora activate %s", name);
    else say("api: lora deactivate");
    while (!__atomic_load_n(&job->done, __ATOMIC_SEQ_CST)) sceKernelUsleep(5000);
    free(job);
}

typedef struct { unsigned slot; uint64_t ticket; } WorkerContext;
static int io_cancelled(void* user) {
    const WorkerContext* context=user;
    scePthreadMutexLock(&api_mu);
    int cancelled=api_peer_cancelled(&peers,context->slot,context->ticket);
    scePthreadMutexUnlock(&api_mu);
    return cancelled;
}
// One audit entry per request, under api_mu. status 0 = authorized and dispatched: the route's own status is not
// captured (the routes reply from their own branches). Only refusals and failed reads also go to the log.
static void audit_note(const ApiPeer* peer, int status, const char* method, const char* path, const char* ua) {
    scePthreadMutexLock(&api_mu);
    api_audit_add(&api_audit, io_now(NULL), peer->ip, status, method, path, ua);
    scePthreadMutexUnlock(&api_mu);
    if (status == 401 || status == 400 || status == 408) {
        unsigned char a[4];
        memcpy(a, &peer->ip, 4);
        say("api: %s %s from %u.%u.%u.%u ua=\"%s\" -> %d", method, path, a[0], a[1], a[2], a[3], ua, status);
    }
}
static void handle(int fd, const ApiPeer* peer, WorkerContext* context) {
    char* buf = NULL;
    size_t len = 0;
    HttpRequest req;
    ApiIo io={context,io_recv,NULL,io_now,io_pause,io_cancelled};
    int r=api_transport_read(&io,fd,api_deadline(peer->accepted_us,API_RECEIVE_US),
                             API_MAX_BODY+16384,&buf,&len,&req);
    if(r==API_READ_CANCELLED) return;
    if(r==API_READ_TIMEOUT) {
        say("api: receive deadline expired");
        audit_note(peer, 408, "", "", "");
        reply_json_error(fd,408,"Request Timeout","The request exceeded its receive deadline.","invalid_request_error","request_timeout");
        return;
    }
    if (r != API_READ_OK) {   // malformed, too big, or cut off before the end
        audit_note(peer, 400, "", "", "");
        reply_json_error(fd, 400, "Bad Request", "Malformed or incomplete request.", "invalid_request_error", NULL);
        return;
    }
    scePthreadMutexLock(&api_mu);
    int serving=api_peer_serving(&peers,context->slot,context->ticket);
    scePthreadMutexUnlock(&api_mu);
    if(!serving) { free(buf); return; }
    audit_note(peer, !strcmp(req.method, "OPTIONS") ? 204 : !api_auth_ok(&req, key) ? 401 : 0,
               req.method, req.path, req.user_agent);
    if (!strcmp(req.method, "OPTIONS")) {
        const char* h = "HTTP/1.1 204 No Content\r\nAccess-Control-Allow-Origin: *\r\n"
                        "Access-Control-Allow-Headers: Authorization, Content-Type\r\n"
                        "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        api_send(fd, h, strlen(h));
    } else if (!api_auth_ok(&req, key)) {
        reply_json_error(fd, 401, "Unauthorized", "Missing or wrong API key.", "invalid_request_error",
                         "invalid_api_key");
    } else if (!strcmp(req.method, "GET") && (!strcmp(req.path, "/v1/models") || !strcmp(req.path, "/models"))) {
        Sb s;
        sb_init(&s);
        api_json_models(&s, model_name, 0);
        if (s.oom || !s.p) {
            api_note_reject();
            reply_oom(fd, 500, "Internal Server Error");
        } else reply(fd, 200, "OK", "application/json", s.p, s.n);
        sb_free(&s);
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/health")) {
        // snapshot only API work; interactive UI activity is outside this queue.
        scePthreadMutexLock(&api_mu);
        const char* state = (!busy && !active) ? "idle" : queued ? "queued" : "running";
        scePthreadMutexUnlock(&api_mu);
        char body[80];
        int n = snprintf(body, sizeof(body), "{\"status\":\"ok\",\"api_job_state\":\"%s\"}", state);
        reply(fd, 200, "OK", "application/json", body, (size_t)n);
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/stats")) {
        Sb s;
        sb_init(&s);
        api_stats_json(&s);
        if (s.p && !s.oom && s.n) {   // api_stats_json closes its object: extend it with the audit figures
            s.p[--s.n] = 0;
            sb_str(&s, ",");
            scePthreadMutexLock(&api_mu);
            api_audit_json(&api_audit, &s);
            scePthreadMutexUnlock(&api_mu);
            sb_str(&s, "}");
        }
        if (s.p && !s.oom) reply(fd, 200, "OK", "application/json", s.p, s.n);
        else { api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/lora")) {
        Sb s;
        sb_init(&s);
        api_lora_json(&s);
        if (s.p && !s.oom) reply(fd, 200, "OK", "application/json", s.p, s.n);
        else { api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/lora/activate")) {
        serve_lora(fd, &req, 1);
        free(buf);
        return;
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/lora/deactivate")) {
        serve_lora(fd, &req, 2);
        free(buf);
        return;
    } else if (!strcmp(req.method, "POST") &&
               (!strcmp(req.path, "/v1/sidecar") || !strcmp(req.path, "/v1/sidecar/reload"))) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        if (!strcmp(req.path, "/v1/sidecar"))
            api_sidecar_handle(req.body ? req.body : "", req.body_len, &s, &http_status);
        else
            api_sidecar_reload(&s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 401 ? "Unauthorized"
                           : http_status == 403 ? "Forbidden"
                           : http_status == 413 ? "Payload Too Large"
                           : http_status == 426 ? "Upgrade Required"
                           : http_status == 429 ? "Too Many Requests"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else {
            if (http_status == 200) api_note_reject();
            reply_oom(fd, 500, "Internal Server Error");
        }
        sb_free(&s);
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/experts")) {
        Sb s;
        sb_init(&s);
        api_experts_json(&s);
        if (s.p && !s.oom) reply(fd, 200, "OK", "application/json", s.p, s.n);
        else { api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") &&
               (!strcmp(req.path, "/v1/experts/route") || !strcmp(req.path, "/v1/experts/reload"))) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        if (!strcmp(req.path, "/v1/experts/route"))
            api_experts_route(req.body ? req.body : "", req.body_len, &s, &http_status);
        else
            api_experts_reload(&s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 404 ? "Not Found"
                           : http_status == 409 ? "Conflict"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else {
            if (http_status == 200) api_note_reject();
            reply_oom(fd, 500, "Internal Server Error");
        }
        sb_free(&s);
#ifdef GARLIC_EXPERIMENTAL_SOFA
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/sofa")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_sofa_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/sofa")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_sofa_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 403 ? "Forbidden"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
#endif  // GARLIC_EXPERIMENTAL_SOFA
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/scheduler")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_sched_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/scheduler")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_sched_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 404 ? "Not Found"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/auditor")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_auditor_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/auditor")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_auditor_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 403 ? "Forbidden"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/memory")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_memory_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/memory")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_memory_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 403 ? "Forbidden"
                           : http_status == 404 ? "Not Found"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
#ifdef GARLIC_EXPERIMENTAL_WORM
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/audit/worm")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_worm_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/audit/worm")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_worm_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 403 ? "Forbidden"
                           : http_status == 404 ? "Not Found"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
#endif  // GARLIC_EXPERIMENTAL_WORM
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/thermal")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_thermal_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/thermal")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_thermal_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/tools")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_tools_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/tools")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_tools_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 403 ? "Forbidden"
                           : http_status == 404 ? "Not Found"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/ds4")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_ds4_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/ds4")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_ds4_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/router")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_router_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/router")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_router_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 404 ? "Not Found"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
#ifdef GARLIC_EXPERIMENTAL_TIME_TRAVEL
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/time-travel")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_tt_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/time-travel")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_tt_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 403 ? "Forbidden"
                           : http_status == 404 ? "Not Found"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
#endif  // GARLIC_EXPERIMENTAL_TIME_TRAVEL
#ifdef GARLIC_EXPERIMENTAL_DUPLEX
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/voice/duplex")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_duplex_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/voice/duplex")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_duplex_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 403 ? "Forbidden"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
#endif  // GARLIC_EXPERIMENTAL_DUPLEX
#ifdef GARLIC_EXPERIMENTAL_MOE
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/moe")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_moe_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/moe")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_moe_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 404 ? "Not Found"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
#endif  // GARLIC_EXPERIMENTAL_MOE
#ifdef GARLIC_EXPERIMENTAL_CLUSTER
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/cluster")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_cluster_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/cluster")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_cluster_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 404 ? "Not Found"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
#endif  // GARLIC_EXPERIMENTAL_CLUSTER
#ifdef GARLIC_EXPERIMENTAL_GAME_GEN
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/game-gen")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_ggen_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/game-gen")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_ggen_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 403 ? "Forbidden"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
#endif  // GARLIC_EXPERIMENTAL_GAME_GEN
#ifdef GARLIC_EXPERIMENTAL_GAMEPLAY
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/gameplay")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_gidx_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/gameplay")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_gidx_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 403 ? "Forbidden"
                           : http_status == 404 ? "Not Found"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
#endif  // GARLIC_EXPERIMENTAL_GAMEPLAY
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/rag")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_rag_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/rag")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_rag_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 403 ? "Forbidden"
                           : http_status == 404 ? "Not Found"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "GET") && !strcmp(req.path, "/v1/kvcache")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_kvcache_status(&s, &http_status);
        const char* reason = http_status == 200 ? "OK" : http_status == 503 ? "Service Unavailable" : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/kvcache")) {
        Sb s;
        sb_init(&s);
        int http_status = 500;
        api_kvcache_action(req.body ? req.body : "", req.body_len, &s, &http_status);
        const char* reason = http_status == 200 ? "OK"
                           : http_status == 400 ? "Bad Request"
                           : http_status == 409 ? "Conflict"
                           : http_status == 503 ? "Service Unavailable"
                                                : "Internal Server Error";
        if (http_status != 200) api_note_reject();
        if (s.p && !s.oom) reply(fd, http_status, reason, "application/json", s.p, s.n);
        else { if (http_status == 200) api_note_reject(); reply_oom(fd, 500, "Internal Server Error"); }
        sb_free(&s);
    } else if (!strcmp(req.method, "GET") && (!strcmp(req.path, "/openapi.json") || !strcmp(req.path, "/"))) {
        size_t n = 0;
        uint8_t* spec = read_all(API_ASSETS "/openapi.json", &n);
        if (spec) reply(fd, 200, "OK", "application/json", (const char*)spec, n);
        else reply_json_error(fd, 404, "Not Found", "The API description is missing.", "invalid_request_error", NULL);
        free(spec);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/v1/chat/completions")) {
        serve_chat(fd, &req);
        free(buf);
        return;   // (serve_chat keeps the connection until the main loop has written the reply)
    } else {
        reply_json_error(fd, 404, "Not Found", "No such endpoint.", "invalid_request_error", NULL);
    }
    free(buf);
}

// Nonblocking accept and listener close run under one mutex. No delayed Abort can target a reused descriptor.
static OrbisNetId api_listen(char failure[128]);
static void* api_main(void* arg) {
    (void)arg;
    for (;;) {
        int client_failed=0, accept_failed=0, accept_error=0, recovered=0;
        char listen_failure[128]="", client_failure[128]="";
        scePthreadMutexLock(&api_mu);
        if(is_on() && listen_fd<0 && io_now(NULL)>=listener_retry_us) {
            listen_fd=api_listen(listen_failure);
            listener_retry_us=api_deadline(io_now(NULL),API_LISTENER_RETRY_US);
            recovered=listen_fd>=0;
        }
        if(is_on() && listen_fd>=0) {
            int free_slot=0;
            for(unsigned i=0;i<API_WORKERS;i++) free_slot|=peers.peer[i].phase==API_PEER_FREE;
            if(free_slot) {
                ApiSockaddrIn peer;
                OrbisNetSocklen_t plen=sizeof(peer);
                int fd=sceNetAccept(listen_fd,(OrbisNetSockaddr*)&peer,&plen);
                if(fd>=0) {
                    // Accepted sockets need their own checked mode; inheritance varies between stacks.
                    if(nonblocking(fd,client_failure) ||
                       api_peer_assign(&peers,fd,io_now(NULL),peer.addr)<0) {
                        sceNetSocketClose(fd);
                        client_failed=1;
                    }
                } else {
                    int error=*api_net_errno_loc();
                    if(!api_socket_retryable(fd,error)) {
                        accept_failed=1;
                        accept_error=fd==-1?error:fd;
                        sceNetSocketClose(listen_fd); listen_fd=-1;
                        listener_retry_us=api_deadline(io_now(NULL),API_LISTENER_RETRY_US);
                    }
                }
            }
        }
        scePthreadMutexUnlock(&api_mu);
        if(*listen_failure) say("api: listener retry failed on port %d: %s",API_PORT,listen_failure);
        if(client_failed) say("api: client closed: %s",*client_failure ? client_failure : "no worker slot");
        if(accept_failed) say("api: accept failed (0x%08x); listener retired for bounded retry",(unsigned)accept_error);
        if(recovered) say("api: listener recovered; existing job sockets retained");
        sceKernelUsleep(is_on() ? 5000 : 100000);
    }
    return NULL;
}

static void* api_worker(void* arg) {
    unsigned slot=(unsigned)(uintptr_t)arg;
    for(;;) {
        ApiPeer peer;
        scePthreadMutexLock(&api_mu);
        int taken=api_peer_take(&peers,slot,&peer);
        scePthreadMutexUnlock(&api_mu);
        if(!taken) { sceKernelUsleep(is_on() ? 5000 : 100000); continue; }
        WorkerContext context={slot,peer.ticket};
        handle(peer.fd,&peer,&context);
        // This worker alone closes its socket, and only after any ApiJob writer published done.
        scePthreadMutexLock(&api_mu);
        int fd=api_peer_finish(&peers,slot,peer.ticket);
        if(fd>=0) sceNetSocketClose(fd);
        scePthreadMutexUnlock(&api_mu);
    }
    return NULL;
}

// The network library (as the SDK's net_http sample starts it), the mutex and the required key: once, the first
// time the API is turned on.
int api_network_init(void) {
    if(!net_ready) {
        int r=sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET);
        if(r<0) { say("api: network module 0x%08X; the API stays off",r); return -1; }
        r=sceNetInit();
        if(r<0) { say("api: sceNetInit 0x%08X; the API stays off",r); return -1; }
        net_ready=1;
    }
    return 0;
}

static int api_setup(void) {
    if (ready) return 0;
    if(api_network_init()) return -1;
    if(!mutex_ready) {
        if(scePthreadMutexInit(&api_mu,NULL,"garlic_api")) { say("api: mutex setup failed"); return -1; }
        api_peers_init(&peers);
        mutex_ready=1;
    }
    // bounded read, including the extra byte that distinguishes an oversized file.
    unsigned char data[1025];
    FILE* file = fopen(API_KEY_FILE, "rb");
    int valid = 0;
    if (file) {
        size_t n = fread(data, 1, sizeof(data), file);
        int read_failed = ferror(file);
        int close_failed = fclose(file);
        if (!read_failed && !close_failed) valid = api_key_parse(data, n, key);
    }
    if (!valid) {
        key[0] = 0;
        say("api: missing or invalid " API_KEY_FILE "; the API stays off (fix the file and re-enable)");
        return -1;
    }
    ready = 1;
    return 0;
}

// Leave logging to the caller after releasing api_mu: say() can wait on disk I/O.
static OrbisNetId api_listen(char failure[128]) {
    OrbisNetId s = sceNetSocket("garlic_api", ORBIS_NET_AF_INET, ORBIS_NET_SOCK_STREAM, API_IPPROTO_TCP);
    if (s < 0) {
        snprintf(failure,128,"socket creation failed rc=0x%08x",(unsigned)s);
        return -1;
    }
    int one = 1;
    // Reuse is a convenience; bind is what determines whether the port is available.
    sceNetSetsockopt(s,API_SOL_SOCKET,API_SO_REUSEADDR,&one,sizeof(one));
    if(nonblocking(s,failure)) {
        sceNetSocketClose(s);
        return -1;
    }
    ApiSockaddrIn a;
    memset(&a, 0, sizeof(a));
    a.len = sizeof(a);
    a.family = ORBIS_NET_AF_INET;
    a.port = sceNetHtons(API_PORT);
    a.addr = 0;   // any address
    if (sceNetBind(s, (const OrbisNetSockaddr*)&a, sizeof(a)) || sceNetListen(s, 4)) {
        snprintf(failure,128,"bind/listen failed");
        sceNetSocketClose(s);
        return -1;
    }
    return s;
}

// The console's address on the network, for the screen: the one the system would send from to reach another
// network. Connecting a UDP socket only makes the system choose that address; nothing is sent. Without a network
// the address stays ":8080".
static void find_address(void) {
    snprintf(address, sizeof(address), ":%d", API_PORT);
    OrbisNetId s = sceNetSocket("garlic_api_addr", ORBIS_NET_AF_INET, ORBIS_NET_SOCK_DGRAM, API_IPPROTO_UDP);
    if (s < 0) return;
    static const uint8_t far[4] = {192, 0, 2, 1};   // (an address reserved for documentation: never a real host)
    ApiSockaddrIn a;
    memset(&a, 0, sizeof(a));
    a.len = sizeof(a);
    a.family = ORBIS_NET_AF_INET;
    a.port = sceNetHtons(9);
    memcpy(&a.addr, far, 4);
    OrbisNetSocklen_t len = sizeof(a);
    if (sceNetConnect(s, (const OrbisNetSockaddr*)&a, sizeof(a)) == 0 &&
        sceNetGetsockname(s, (OrbisNetSockaddr*)&a, &len) == 0 && a.addr) {
        const uint8_t* b = (const uint8_t*)&a.addr;   // (network byte order: the bytes as they are written)
        snprintf(address, sizeof(address), "%u.%u.%u.%u:%d", b[0], b[1], b[2], b[3], API_PORT);
    }
    sceNetSocketClose(s);
}

int api_enabled(void) { return is_on(); }

const char* api_address(void) { return address; }

int api_enable(int want) {
    if (!want) {
        if(!mutex_ready) return 0;
        scePthreadMutexLock(&api_mu);
        set_on(0);
        listener_retry_us=0;
        unsigned cancelled=api_peers_stop(&peers);
        if(listen_fd>=0) { sceNetSocketClose(listen_fd); listen_fd=-1; }
        scePthreadMutexUnlock(&api_mu);
        say("api: off; %u receiving connections cancelled (queued/running jobs retain their sockets)",cancelled);
        return 0;
    }
    if(is_on()) return 0;
    if (api_setup()) return -1;
    if(worker_count<API_WORKERS || !have_thread) {
        OrbisPthreadAttr attr;
        if(scePthreadAttrInit(&attr)) { say("api: thread attribute setup failed"); return -1; }
        if(scePthreadAttrSetstacksize(&attr,256<<10)) {
            scePthreadAttrDestroy(&attr); say("api: worker stack setup failed"); return -1;
        }
        while(worker_count<API_WORKERS) {
            if(scePthreadCreate(&worker_th[worker_count],&attr,api_worker,(void*)(uintptr_t)worker_count,"garlic_http")) {
                scePthreadAttrDestroy(&attr); say("api: worker creation failed; the API stays off"); return -1;
            }
            worker_count++;
        }
        if(!have_thread && scePthreadCreate(&api_th,&attr,api_main,NULL,"garlic_api")) {
            scePthreadAttrDestroy(&attr); say("api: acceptor creation failed; the API stays off");
            return -1;
        }
        have_thread = 1;
        scePthreadAttrDestroy(&attr);
    }
    char listen_failure[128]="";
    scePthreadMutexLock(&api_mu);
    int l=api_listen(listen_failure);
    if(l>=0) { listen_fd=l; set_on(1); }
    scePthreadMutexUnlock(&api_mu);
    if(l<0) {
        say("api: the API stays off on port %d: %s",API_PORT,listen_failure);
        return -1;
    }
    find_address();
    say("api: OpenAI-compatible API on %s (API key required); %d bounded workers, 20s receive/send deadlines",address,API_WORKERS);
    return 0;
}
