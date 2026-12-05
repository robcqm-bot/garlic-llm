// Build: use tests/run.py (links transport, protocol, memory and telemetry; ws2_32 on Windows).
// Exercises api.c itself through real loopback sockets and concurrent persistent workers.
#define _POSIX_C_SOURCE 200809L
#define API_HOST_TEST 1
#ifndef API_KEY_FILE
#define API_KEY_FILE "build/api-server-key-test.txt"
#endif
#define API_PORT 0
#define API_RECEIVE_US UINT64_C(600000)
#define API_SEND_US UINT64_C(150000)
#define API_LISTENER_RETRY_US UINT64_C(30000)
#include "api_test_orbis.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#endif
#include "api.h"
#include "api_memory.h"
#ifdef _WIN32
typedef SOCKET Socket;
#define BAD_SOCKET INVALID_SOCKET
#define close_socket closesocket
#else
typedef int Socket;
#define BAD_SOCKET (-1)
#define close_socket close
#endif
static Socket sockets[64];
static OrbisPthreadMutex net_mu;
static int network_ready, fail_nbio, bad_nbio_readback, fail_accept, rejected, messages, bound_port, bind_generation;
static int send_calls;
static int nonblock_state[64];
static _Thread_local int network_error;
static _Thread_local int fatal_peek;
static int checks, fails;
static int soak_sdk, soak_sdk_calls;
#define CHECK(c) do { checks++; if(!(c)) { fails++; printf("FAIL line %d: %s\n",__LINE__,#c); } } while(0)
int scePthreadMutexInit(OrbisPthreadMutex* m,void* attr,const char* name) {
    (void)attr; (void)name;
#ifdef _WIN32
    InitializeCriticalSection(m); return 0;
#else
    return pthread_mutex_init(m,NULL);
#endif
}
int scePthreadMutexLock(OrbisPthreadMutex* m) {
#ifdef _WIN32
    EnterCriticalSection(m); return 0;
#else
    return pthread_mutex_lock(m);
#endif
}
int scePthreadMutexUnlock(OrbisPthreadMutex* m) {
#ifdef _WIN32
    LeaveCriticalSection(m); return 0;
#else
    return pthread_mutex_unlock(m);
#endif
}
int scePthreadAttrInit(OrbisPthreadAttr* a) { a->stack=0; return 0; }
int scePthreadAttrSetstacksize(OrbisPthreadAttr* a,size_t n) { a->stack=n; return 0; }
int scePthreadAttrDestroy(OrbisPthreadAttr* a) { (void)a; return 0; }
#ifdef _WIN32
typedef struct { void*(*fn)(void*); void* arg; } ThreadStart;
static unsigned __stdcall start_thread(void* data) {
    ThreadStart start=*(ThreadStart*)data; free(data); start.fn(start.arg); return 0;
}
#endif
int scePthreadCreate(OrbisPthread* t,OrbisPthreadAttr* a,void*(*fn)(void*),void* arg,const char* name) {
    (void)name;
#ifdef _WIN32
    ThreadStart* start=malloc(sizeof(*start)); if(!start) return -1;
    start->fn=fn; start->arg=arg;
    *t=(HANDLE)_beginthreadex(NULL,a?(unsigned)a->stack:0,start_thread,start,0,NULL);
    if(!*t) { free(start); return -1; } return 0;
#else
    pthread_attr_t attr; pthread_attr_init(&attr);
    if(a && a->stack) pthread_attr_setstacksize(&attr,a->stack);
    int rc=pthread_create(t,&attr,fn,arg); pthread_attr_destroy(&attr); return rc;
#endif
}
uint64_t sceKernelGetProcessTime(void) {
#ifdef _WIN32
    return GetTickCount64()*1000;
#else
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000+(uint64_t)t.tv_nsec/1000;
#endif
}
void sceKernelUsleep(unsigned us) {
#ifdef _WIN32
    Sleep((us+999)/1000);
#else
    struct timespec t={us/1000000,(long)(us%1000000)*1000}; nanosleep(&t,NULL);
#endif
}
static int result(int n) {
    if(n>=0) return n;
#ifdef _WIN32
    int error=WSAGetLastError(); network_error=error==WSAEWOULDBLOCK?35:error;
#else
    network_error=errno==EAGAIN || errno==EWOULDBLOCK?35:errno;
#endif
    return -1;
}
int* sceNetErrnoLoc(void) { return &network_error; }
int sceSysmoduleLoadModuleInternal(int module) { (void)module; return 0; }
int sceNetInit(void) {
    if(network_ready) return 0;
#ifdef _WIN32
    WSADATA data; if(WSAStartup(MAKEWORD(2,2),&data)) return -1;
#endif
    scePthreadMutexInit(&net_mu,NULL,"test sockets");
    for(unsigned i=0;i<64;i++) sockets[i]=BAD_SOCKET;
    network_ready=1; return 0;
}
static int adopt(Socket socket_fd) {
    if(socket_fd==BAD_SOCKET) return result(-1);
    scePthreadMutexLock(&net_mu);
    for(int i=3;i<64;i++) if(sockets[i]==BAD_SOCKET) {
        sockets[i]=socket_fd; nonblock_state[i]=0; scePthreadMutexUnlock(&net_mu); return i;
    }
    scePthreadMutexUnlock(&net_mu); close_socket(socket_fd); return -1;
}
static Socket native(int fd) {
    scePthreadMutexLock(&net_mu);
    Socket out=fd>=0 && fd<64?sockets[fd]:BAD_SOCKET;
    scePthreadMutexUnlock(&net_mu); return out;
}
int sceNetSocket(const char* name,int domain,int type,int protocol) {
    (void)name; (void)domain; (void)protocol;
    return adopt(socket(AF_INET,type==1?SOCK_STREAM:SOCK_DGRAM,0));
}
int sceNetSetsockopt(int fd,int level,int option,const void* value,OrbisNetSocklen_t size) {
    (void)level; (void)size;
    if(option==0x1200) {
        if(__atomic_exchange_n(&fail_nbio,0,__ATOMIC_SEQ_CST)) return -1;
#ifdef _WIN32
        u_long on=(u_long)*(const int*)value; int rc=result(ioctlsocket(native(fd),FIONBIO,&on));
#else
        int flags=fcntl(native(fd),F_GETFL,0);
        int rc=result(fcntl(native(fd),F_SETFL,flags|O_NONBLOCK));
#endif
        if(!rc) __atomic_store_n(&nonblock_state[fd],1,__ATOMIC_SEQ_CST);
        return rc;
    }
    if(option==4) return result(setsockopt(native(fd),SOL_SOCKET,SO_REUSEADDR,(const char*)value,sizeof(int)));
    return -1;
}
int sceNetGetsockopt(int fd,int level,int option,void* value,OrbisNetSocklen_t* size) {
    (void)level;
    if(option!=0x1200 || *size!=sizeof(int)) return -1;
    *(int*)value=__atomic_exchange_n(&bad_nbio_readback,0,__ATOMIC_SEQ_CST)?0:
                 __atomic_load_n(&nonblock_state[fd],__ATOMIC_SEQ_CST);
    return 0;
}
static void native_address(const OrbisNetSockaddr* input,struct sockaddr_in* out) {
    memset(out,0,sizeof(*out)); out->sin_family=AF_INET;
    memcpy(&out->sin_port,(const char*)input+2,2);
    out->sin_addr.s_addr=htonl(INADDR_LOOPBACK); // the host facade never exposes a LAN listener
}
int sceNetBind(int fd,const OrbisNetSockaddr* input,OrbisNetSocklen_t size) {
    (void)size; struct sockaddr_in a; native_address(input,&a);
    int rc=bind(native(fd),(const struct sockaddr*)&a,sizeof(a));
    if(!rc) {
#ifdef _WIN32
        int n=sizeof(a);
#else
        socklen_t n=sizeof(a);
#endif
        getsockname(native(fd),(struct sockaddr*)&a,&n);
        __atomic_store_n(&bound_port,ntohs(a.sin_port),__ATOMIC_SEQ_CST);
        __atomic_add_fetch(&bind_generation,1,__ATOMIC_SEQ_CST);
    }
    return result(rc);
}
int sceNetListen(int fd,int backlog) { return result(listen(native(fd),backlog)); }
int sceNetAccept(int fd,OrbisNetSockaddr* peer,OrbisNetSocklen_t* size) {
    (void)peer; (void)size;
    int injected=__atomic_exchange_n(&fail_accept,0,__ATOMIC_SEQ_CST);
    if(injected==1) { network_error=9; return -1; }
    if(injected==2) { network_error=35; return (int32_t)UINT32_C(0x80410109); } // stale errno must not mask a fatal code
    if(injected==3) { network_error=9; return (int32_t)UINT32_C(0x80410123); }
    return adopt(accept(native(fd),NULL,NULL));
}
int sceNetRecv(int fd,void* data,size_t n,int flags) {
    if(flags==0x0002 && fatal_peek) {
        int injected=fatal_peek; fatal_peek=0;
        network_error=injected==1 ? 54 : 35;
        return injected==1 ? -1 : (int32_t)UINT32_C(0x80410109);
    }
    return result((int)recv(native(fd),data,(int)n,flags));
}
int sceNetSend(int fd,const void* data,size_t n,int flags) {
    __atomic_add_fetch(&send_calls,1,__ATOMIC_SEQ_CST);
#ifdef MSG_NOSIGNAL
    flags|=MSG_NOSIGNAL;
#endif
    return result((int)send(native(fd),data,(int)n,flags));
}
int sceNetSocketClose(int fd) {
    scePthreadMutexLock(&net_mu);
    Socket s=fd>=0 && fd<64?sockets[fd]:BAD_SOCKET;
    if(s!=BAD_SOCKET) sockets[fd]=BAD_SOCKET;
    scePthreadMutexUnlock(&net_mu);
    return s==BAD_SOCKET?-1:close_socket(s);
}
int sceNetConnect(int fd,const OrbisNetSockaddr* input,OrbisNetSocklen_t size) {
    (void)fd; (void)input; (void)size; return -1; // no non-loopback traffic from the address-display probe
}
int sceNetGetsockname(int fd,OrbisNetSockaddr* out,OrbisNetSocklen_t* size) { (void)fd;(void)out;(void)size;return -1; }
uint16_t sceNetHtons(uint16_t value) { return htons(value); }
uint8_t* read_all(const char* path,size_t* size) {
    (void)path; (void)size; return NULL;
}
void say(const char* format,...) { (void)format; __atomic_add_fetch(&messages,1,__ATOMIC_SEQ_CST); }
static Telemetry stats_fixture;
static OrbisPthreadMutex stats_mu;
static void stats_lock(void* user) { (void)user; scePthreadMutexLock(&stats_mu); }
static void stats_unlock(void* user) { (void)user; scePthreadMutexUnlock(&stats_mu); }
static int32_t memory_direct(void* user,uint64_t* bytes) {
    int mode=*(int*)user; *bytes=mode==4 ? 0 : UINT64_C(6)<<30;
    return mode==2 || mode==6 ? -17 : 0;
}
static int32_t memory_flex(void* user,uint64_t* bytes) {
    int mode=*(int*)user;
    *bytes=mode==3 ? 0 : mode==5 ? UINT64_MAX : UINT64_C(64)<<20;
    return mode==1 || mode==6 ? -23 : 0;
}
void api_stats_json(Sb* out) {
    int mode=__atomic_load_n(&soak_sdk,__ATOMIC_SEQ_CST) ?
             __atomic_fetch_add(&soak_sdk_calls,1,__ATOMIC_SEQ_CST)%7 : 0;
    const ApiMemoryIo io={&mode,memory_direct,memory_flex};
    api_memory_stats_json(out,&stats_fixture,&io);
}
void api_lora_json(Sb* out) { sb_str(out,"{\"active\":null}"); }
void api_note_reject(void) { __atomic_add_fetch(&rejected,1,__ATOMIC_SEQ_CST); }
static int sidecar_policy_mode = 0; /* 0: fail-closed 403, 1: allow 200, 2: trigger OOM */
void api_sidecar_handle(const char* body, size_t body_len, Sb* out, int* http_status) {
    int mode = __atomic_load_n(&sidecar_policy_mode, __ATOMIC_SEQ_CST);
    if (mode == 2) { out->oom = 1; *http_status = 200; return; }
    JNode nodes[64];
    int root = json_parse(body ? body : "", body_len, nodes, 64);
    if (root < 0 || nodes[root].type != J_OBJ || json_get(nodes, root, "app_id") < 0 || json_get(nodes, root, "op") < 0) {
        *http_status = 400;
        api_json_error(out, "Invalid sidecar payload.", "invalid_request_error", "invalid_body");
        return;
    }
    if (mode == 0) {
        *http_status = 403;
        api_json_error(out, "Sidecar access denied by fail-closed policy.", "permission_error", "sidecar_denied");
        return;
    }
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"op\":\"ping\",\"version\":1}");
}
static int sidecar_reload_mode = 0; /* 0: ok 200, 1: invalid 400, 2: OOM */
void api_sidecar_reload(Sb* out, int* http_status) {
    int mode = __atomic_load_n(&sidecar_reload_mode, __ATOMIC_SEQ_CST);
    if (mode == 2) { out->oom = 1; *http_status = 200; return; }
    if (mode == 1) {
        *http_status = 400;
        api_json_error(out, "Invalid /data/garlic_firewall.txt; previous policy preserved.",
                       "invalid_request_error", "invalid_firewall_policy");
        return;
    }
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"fw_rules\":2,\"fw_redact\":1,\"clients\":1,\"rejected\":0}");
}
static int experts_oom_mode = 0; /* 0: normal, 1: GET OOM, 2: route OOM */
void api_sofa_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"active_pad\":-1,\"pads\":[]}");
}
void api_sofa_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_sched_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"credits\":50}");
}
void api_sched_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_auditor_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"pending\":0}");
}
void api_auditor_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"verdict\":\"allow\"}");
}
void api_memory_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"active_count\":0}");
}
void api_memory_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_worm_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"count\":0,\"sealed\":false}");
}
void api_worm_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_thermal_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"state\":\"normal\"}");
}
void api_thermal_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"state\":\"normal\"}");
}
void api_tools_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"tools\":[]}");
}
void api_tools_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_ds4_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"light_state\":\"idle_public\"}");
}
void api_ds4_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_router_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"count\":0}");
}
void api_router_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_tt_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"active_count\":0}");
}
void api_tt_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_duplex_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"state\":\"idle\"}");
}
void api_duplex_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_moe_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"resident_slots\":0}");
}
void api_moe_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_cluster_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"node_count\":1}");
}
void api_cluster_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_ggen_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"total_ok\":0}");
}
void api_ggen_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_gidx_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"count\":0}");
}
void api_gidx_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true}");
}
void api_rag_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"doc_count\":0}");
}
void api_rag_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"hits\":[]}");
}
void api_kvcache_status(Sb* out, int* http_status) {
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"block_count\":0}");
}
void api_kvcache_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    (void)body; (void)body_len;
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"action\":\"probe\"}");
}
void api_experts_json(Sb* out) {
    if (__atomic_load_n(&experts_oom_mode, __ATOMIC_SEQ_CST) == 1) { out->oom = 1; return; }
    sb_str(out, "{\"catalog\":{\"arena_budget\":16777216,\"count\":1,\"experts\":[{\"name\":\"qwen35-9b-terse\"}]},\"quant_budget\":{\"fits_budget\":true}}");
}
void api_experts_route(const char* body, size_t body_len, Sb* out, int* http_status) {
    if (__atomic_load_n(&experts_oom_mode, __ATOMIC_SEQ_CST) == 2) { out->oom = 1; *http_status = 200; return; }
    JNode nodes[32];
    int root = json_parse(body ? body : "", body_len, nodes, 32);
    if (root < 0 || nodes[root].type != J_OBJ) {
        *http_status = 400;
        api_json_error(out, "Route body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    int d = json_get(nodes, root, "domain");
    if (d >= 0 && nodes[d].type == J_STR && nodes[d].slen == 4 && memcmp(nodes[d].s, "none", 4) == 0) {
        *http_status = 404;
        api_json_error(out, "No matching expert satisfies routing constraints.", "invalid_request_error", "expert_not_found");
        return;
    }
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"selected\":\"qwen35-9b-terse\",\"evict\":[]}");
}
static int experts_reload_mode = 0; /* 0: ok 200, 1: invalid 400, 2: OOM */
void api_experts_reload(Sb* out, int* http_status) {
    int mode = __atomic_load_n(&experts_reload_mode, __ATOMIC_SEQ_CST);
    if (mode == 2) { out->oom = 1; *http_status = 200; return; }
    if (mode == 1) {
        *http_status = 400;
        api_json_error(out, "Invalid JSON in /data/garlic_experts.json; previous catalog preserved.",
                       "invalid_request_error", "invalid_experts_catalog");
        return;
    }
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"source\":\"/data/garlic_experts.json\",\"file_present\":true,\"loaded\":1,\"rejected\":0,\"catalog\":{\"count\":1}}");
}
#ifdef far
#undef far
#endif
static int response_oom, response_oom_hits;
static int pool_oom, pool_oom_hits;
static int request_oom, request_oom_hits;
static int fail_request(int kind) {
    int expected=kind;
    if(!__atomic_compare_exchange_n(&request_oom,&expected,0,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST)) return 0;
    __atomic_add_fetch(&request_oom_hits,1,__ATOMIC_SEQ_CST); return 1;
}
static void* server_malloc(size_t n) {
    if (n==sizeof(JNode)*API_MAX_NODES && __atomic_exchange_n(&pool_oom,0,__ATOMIC_SEQ_CST)) {
        __atomic_add_fetch(&pool_oom_hits,1,__ATOMIC_SEQ_CST);
        return NULL;
    }
    if(n!=sizeof(JNode)*API_MAX_NODES && fail_request(1)) return NULL;
    return malloc(n);
}
static void* server_calloc(size_t n,size_t size) { return fail_request(2) ? NULL : calloc(n,size); }
static void name_decoder(const JNode* pool,int node,Sb* out) {
    json_str_sb(pool,node,out);
    if(fail_request(3)) out->oom=1;
    if(fail_request(6)) { sb_free(out); out->oom=1; }
}
static void stats_builder(Sb* out) { api_stats_json(out); if(fail_request(4)) out->oom=1; }
static void lora_builder(Sb* out) { api_lora_json(out); if(fail_request(5)) { sb_free(out); out->oom=1; } }
static void inject_response_oom(Sb* out,int null_buffer) {
    __atomic_add_fetch(&response_oom_hits,1,__ATOMIC_SEQ_CST);
    if(null_buffer) sb_free(out);
    else if(out->p) { out->n=1; out->p[1]=0; }
    out->oom=1;
}
static void error_builder_oom(Sb* out,const char* message,const char* type,const char* code) {
    api_json_error(out,message,type,code);
    int mode=__atomic_load_n(&response_oom,__ATOMIC_SEQ_CST);
    if(mode==1 || mode==2 || mode>=5) inject_response_oom(out,!(mode&1));
}
static void models_builder_oom(Sb* out,const char* model,long long created) {
    api_json_models(out,model,created);
    int mode=__atomic_load_n(&response_oom,__ATOMIC_SEQ_CST);
    if(mode>=3) inject_response_oom(out,!(mode&1));
}
#define api_json_error error_builder_oom
#define api_json_models models_builder_oom
#define malloc server_malloc
#define calloc server_calloc
#define json_str_sb name_decoder
#define api_stats_json stats_builder
#define api_lora_json lora_builder
#include "../chat/api.c"
#undef calloc
#undef json_str_sb
#undef api_stats_json
#undef api_lora_json
#undef malloc
#undef api_json_error
#undef api_json_models

static Socket connect_client(void) {
    Socket c=socket(AF_INET,SOCK_STREAM,0);
    struct sockaddr_in a; memset(&a,0,sizeof(a)); a.sin_family=AF_INET;
    a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    a.sin_port=htons((uint16_t)__atomic_load_n(&bound_port,__ATOMIC_SEQ_CST));
    if(connect(c,(const struct sockaddr*)&a,sizeof(a))) { close_socket(c); return BAD_SOCKET; }
#ifdef _WIN32
    DWORD timeout=2000; setsockopt(c,SOL_SOCKET,SO_RCVTIMEO,(const char*)&timeout,sizeof(timeout));
#else
    struct timeval timeout={2,0}; setsockopt(c,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
#endif
    return c;
}
static void transmit(Socket c,const char* request) { CHECK(send(c,request,(int)strlen(request),0)==(int)strlen(request)); }
static void response(Socket c,char* out,size_t cap) {
    size_t n=0;
    while(n+1<cap) {
        int got=(int)recv(c,out+n,(int)(cap-n-1),0);
        if(got<=0) break;
        n+=(size_t)got;
    }
    out[n]=0;
}
static int health_state(const char* state) {
    Socket c=connect_client(); if(c==BAD_SOCKET) return 0;
    const char* request="GET /health HTTP/1.1\r\nAuthorization: Bearer unit-key\r\n\r\n";
    send(c,request,(int)strlen(request),0);
    char out[512]; response(c,out,sizeof(out)); close_socket(c);
    char expected[80]; snprintf(expected,sizeof(expected),"\"api_job_state\":\"%s\"",state ? state : "");
    return strstr(out,"200 OK") && strstr(out,"\"status\":\"ok\"") && (!state || strstr(out,expected));
}
static int health(void) { return health_state(NULL); }
static int receiving(void) {
    int count=0; scePthreadMutexLock(&api_mu);
    for(unsigned i=0;i<API_WORKERS;i++) count+=peers.peer[i].phase==API_PEER_READING;
    scePthreadMutexUnlock(&api_mu); return count;
}
static int wait_readers(int count) {
    uint64_t end=sceKernelGetProcessTime()+1000000;
    while(receiving()<count && sceKernelGetProcessTime()<end) sceKernelUsleep(1000);
    return receiving()>=count;
}
static int wait_queued(void) {
    uint64_t end=sceKernelGetProcessTime()+1000000;
    while(sceKernelGetProcessTime()<end) {
        scePthreadMutexLock(&api_mu); int has=queued!=NULL; scePthreadMutexUnlock(&api_mu);
        if(has) return 1;
        sceKernelUsleep(1000);
    }
    return 0;
}
static int wait_empty(void) {
    uint64_t end=sceKernelGetProcessTime()+2000000;
    while(sceKernelGetProcessTime()<end) {
        int active=0; scePthreadMutexLock(&api_mu);
        for(unsigned i=0;i<API_WORKERS;i++) active+=peers.peer[i].phase!=API_PEER_FREE;
        scePthreadMutexUnlock(&api_mu);
        if(!active) return 1;
        sceKernelUsleep(1000);
    }
    return 0;
}
typedef struct { Socket socket; int stop; } Drip;
static void* drip(void* user) {
    Drip* d=user;
    while(!__atomic_load_n(&d->stop,__ATOMIC_SEQ_CST)) {
        if(send(d->socket,"x",1,0)!=1) break;
        sceKernelUsleep(40000);
    }
    return NULL;
}
static void join_thread(OrbisPthread thread) {
#ifdef _WIN32
    CHECK(WaitForSingleObject(thread,1000)==WAIT_OBJECT_0); CloseHandle(thread);
#else
    CHECK(!pthread_join(thread,NULL));
#endif
}
static void reset_client(Socket socket_fd) {
    struct linger reset={1,0};
    CHECK(!setsockopt(socket_fd,SOL_SOCKET,SO_LINGER,(const char*)&reset,sizeof(reset)));
    close_socket(socket_fd);
}
#include "api_soak.inc"
static void check_http_oom(const char* request,int expected,int first,int last) {
    for(int mode=first;mode<=last;mode++) {
        int prior=__atomic_load_n(&rejected,__ATOMIC_SEQ_CST);
        __atomic_store_n(&response_oom_hits,0,__ATOMIC_SEQ_CST);
        __atomic_store_n(&response_oom,mode,__ATOMIC_SEQ_CST);
        Socket c=connect_client(); CHECK(c!=BAD_SOCKET);
        transmit(c,request); char out[2048]; response(c,out,sizeof(out)); close_socket(c);
        __atomic_store_n(&response_oom,0,__ATOMIC_SEQ_CST);
        CHECK(soak_validate(out,expected,0,0));
        CHECK(strstr(out,"out_of_memory")!=NULL);
        CHECK(strstr(out,"unit-key")==NULL);
        CHECK(__atomic_load_n(&response_oom_hits,__ATOMIC_SEQ_CST)==1);
        CHECK(__atomic_load_n(&rejected,__ATOMIC_SEQ_CST)==prior+1);
    }
}
static void check_models_recovery(const char* path) {
    char request[256],out[2048];
    snprintf(request,sizeof(request),"GET %s HTTP/1.1\r\nAuthorization: Bearer unit-key\r\n\r\n",path);
    Socket c=connect_client(); CHECK(c!=BAD_SOCKET);
    transmit(c,request); response(c,out,sizeof(out)); close_socket(c);
    CHECK(strstr(out,"200 OK")!=NULL && strstr(out,"out_of_memory")==NULL);
    const char* body=strstr(out,"\r\n\r\n"); CHECK(body!=NULL);
    if(body) {
        JNode nodes[128]; int root=json_parse(body+4,strlen(body+4),nodes,128);
        CHECK(root>=0 && json_get(nodes,root,"data")>=0);
    }
}
static void check_pool_oom(void) {
    const char* paths[]={"/v1/chat/completions","/v1/lora/activate"};
    const char* bodies[]={"{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}","{\"name\":\"valid-adapter\"}"};
    for(int i=0;i<2;i++) {
        char request[512],out[1024];
        snprintf(request,sizeof(request),"POST %s HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: %zu\r\n\r\n%s",
                 paths[i],strlen(bodies[i]),bodies[i]);
        int prior=__atomic_load_n(&rejected,__ATOMIC_SEQ_CST);
        __atomic_store_n(&pool_oom_hits,0,__ATOMIC_SEQ_CST);
        __atomic_store_n(&pool_oom,1,__ATOMIC_SEQ_CST);
        Socket c=connect_client(); CHECK(c!=BAD_SOCKET);
        transmit(c,request); response(c,out,sizeof(out)); close_socket(c);
        CHECK(soak_validate(out,500,0,0));
        CHECK(strstr(out,"out_of_memory")!=NULL);
        CHECK(__atomic_load_n(&pool_oom_hits,__ATOMIC_SEQ_CST)==1);
        CHECK(__atomic_load_n(&rejected,__ATOMIC_SEQ_CST)==prior+1);
        CHECK(health_state("idle"));
    }
    // A healthy allocation with an invalid body is still a 400, not a server fault.
    Socket c=connect_client(); char out[1024]; CHECK(c!=BAD_SOCKET);
    transmit(c,"POST /v1/chat/completions HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: 2\r\n\r\n{}");
    response(c,out,sizeof(out)); close_socket(c);
    CHECK(soak_validate(out,400,0,0) && strstr(out,"invalid_body")!=NULL);
}
static void check_control_replies(void) {
    const char* bodies[]={"{\"ok\":true,\"active\":null}","{\"ok\":true,\"active\":\"adapter-with-a-long-name\"}",
                          "{\"ok\":false,\"error\":\"bad adapter\"}"};
    for(int stage=0;stage<5;stage++) {
        Socket c=connect_client(); CHECK(c!=BAD_SOCKET);
        transmit(c,"POST /v1/lora/deactivate HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: 0\r\n\r\n");
        CHECK(wait_queued()); ApiJob* job=api_take(); CHECK(job && job->kind==2);
        if(!job) { close_socket(c); return; }
        Sb body; sb_init(&body); sb_str(&body,bodies[stage<3 ? stage : 0]);
        if(stage==3) body.oom=1;
        if(stage==4) { sb_free(&body); body.oom=1; }
        api_reply_control(job->fd,stage!=2,&body); sb_free(&body); api_done(job);
        char out[1024]; response(c,out,sizeof(out)); close_socket(c);
        int expected=stage<2 ? 200 : 409,status=0;
        CHECK(sscanf(out,"HTTP/1.1 %d",&status)==1 && status==expected);
        char* text=strstr(out,"\r\n\r\n"),*length=strstr(out,"Content-Length: ");
        CHECK(text && length);
        if(text && length) {
            text+=4; CHECK(strtoul(length+16,NULL,10)==strlen(text));
            JNode nodes[64]; int root=json_parse(text,strlen(text),nodes,64); CHECK(root>=0 && nodes[root].type==J_OBJ);
            if(root>=0) { int ok=json_get(nodes,root,"ok"); CHECK(ok>=0 && nodes[ok].type==J_BOOL && nodes[ok].b==(stage<2)); }
            if(stage>=3) CHECK(strstr(text,"out of memory")!=NULL);
        }
    }
}
static void check_remaining_oom_paths(void) {
    for(int stage=1;stage<=6;stage++) {
        const char* path=stage==1 ? "/v1/chat/completions" : stage==2 ? "/v1/lora/deactivate" :
                         stage==4 ? "/v1/stats" : stage==5 ? "/v1/lora" : "/v1/lora/activate";
        const char* body=stage==1 ? "{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}" : "{\"name\":\"adapter\"}";
        char request[512],out[2048];
        snprintf(request,sizeof(request),"%s %s HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: %zu\r\n\r\n%s",
                 stage==4 || stage==5 ? "GET" : "POST",path,strlen(body),body);
        __atomic_store_n(&request_oom_hits,0,__ATOMIC_SEQ_CST);
        __atomic_store_n(&request_oom,stage,__ATOMIC_SEQ_CST);
        int prior=__atomic_load_n(&rejected,__ATOMIC_SEQ_CST);
        Socket c=connect_client(); CHECK(c!=BAD_SOCKET); transmit(c,request); response(c,out,sizeof(out)); close_socket(c);
        CHECK(soak_validate(out,500,0,0) && strstr(out,"out_of_memory")!=NULL);
        CHECK(__atomic_load_n(&request_oom_hits,__ATOMIC_SEQ_CST)==1);
        CHECK(__atomic_load_n(&rejected,__ATOMIC_SEQ_CST)==prior+1);
        CHECK(health_state("idle"));
    }
}
static void check_post_reply_busy_release(void) {
    const char* deact="POST /v1/lora/deactivate HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: 0\r\n\r\n";
    const char* chat_body="{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"max_tokens\":1}";
    char chat_req[512];
    snprintf(chat_req,sizeof(chat_req),
             "POST /v1/chat/completions HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: %zu\r\n\r\n%s",
             strlen(chat_body),chat_body);
    Socket c1=connect_client(); CHECK(c1!=BAD_SOCKET);
    transmit(c1,deact); CHECK(wait_queued());
    ApiJob* job1=api_take(); CHECK(job1 && job1->kind==2);
    if(!job1) { close_socket(c1); return; }
    CHECK(health_state("running"));

    /* Release busy before sending reply bytes; next sequential request must queue cleanly without 503 busy. */
    api_release_busy(job1);
    CHECK(health_state("idle"));

    Socket c2=connect_client(); CHECK(c2!=BAD_SOCKET);
    transmit(c2,chat_req); CHECK(wait_queued());
    CHECK(health_state("queued"));

    /* A third concurrent request still receives 503 busy while job2 is queued. */
    Socket c3=connect_client(); CHECK(c3!=BAD_SOCKET);
    transmit(c3,deact);
    char out[1024]; response(c3,out,sizeof(out)); close_socket(c3);
    CHECK(strstr(out,"503 Service Unavailable")!=NULL);

    /* Finish job1 response and api_done(job1) after job2 already queued; must NOT clobber job2. */
    Sb body1; sb_init(&body1); sb_str(&body1,"{\"ok\":true,\"active\":null}");
    api_reply_control(job1->fd,1,&body1); sb_free(&body1);
    api_done(job1);
    CHECK(health_state("queued"));
    response(c1,out,sizeof(out)); close_socket(c1);
    CHECK(strstr(out,"200 OK")!=NULL && strstr(out,"\"ok\":true")!=NULL);

    ApiJob* job2=api_take(); CHECK(job2 && job2->kind==0);
    if(!job2) { close_socket(c2); return; }
    CHECK(health_state("running"));
    const char* complete="HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}";
    CHECK(!api_send(job2->fd,complete,strlen(complete)));
    api_release_busy(job2);
    CHECK(health_state("idle"));
    api_done(job2);
    response(c2,out,sizeof(out)); close_socket(c2);
    CHECK(strstr(out,"200 OK")!=NULL);
    CHECK(wait_empty()); CHECK(health_state("idle"));
}
static void check_sidecar_routes(void) {
    const char* valid_body = "{\"api_version\":1,\"app_id\":\"hud-mod\",\"op\":\"ping\",\"max_tokens\":0,\"payload\":\"\"}";
    const char* bad_body = "{\"bad\":1}";
    char req[512], out[1024];

    /* 1. Unauthenticated -> 401 */
    Socket c = connect_client(); CHECK(c != BAD_SOCKET);
    snprintf(req, sizeof(req), "POST /v1/sidecar HTTP/1.1\r\nContent-Length: %zu\r\n\r\n%s", strlen(valid_body), valid_body);
    transmit(c, req); response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "401 Unauthorized") != NULL);

    /* 2. Authenticated but fail-closed policy (mode 0) -> 403 */
    __atomic_store_n(&sidecar_policy_mode, 0, __ATOMIC_SEQ_CST);
    int prior_rej = __atomic_load_n(&rejected, __ATOMIC_SEQ_CST);
    c = connect_client(); CHECK(c != BAD_SOCKET);
    snprintf(req, sizeof(req), "POST /v1/sidecar HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: %zu\r\n\r\n%s", strlen(valid_body), valid_body);
    transmit(c, req); response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "403 Forbidden") != NULL && strstr(out, "sidecar_denied") != NULL);
    CHECK(__atomic_load_n(&rejected, __ATOMIC_SEQ_CST) == prior_rej + 1);

    /* 3. Bad JSON -> 400 */
    c = connect_client(); CHECK(c != BAD_SOCKET);
    snprintf(req, sizeof(req), "POST /v1/sidecar HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: %zu\r\n\r\n%s", strlen(bad_body), bad_body);
    transmit(c, req); response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "400 Bad Request") != NULL && strstr(out, "invalid_body") != NULL);

    /* 4. Policy allows (mode 1) -> 200 even while a chat job is queued, without blocking chat queue! */
    __atomic_store_n(&sidecar_policy_mode, 1, __ATOMIC_SEQ_CST);
    const char* chat_body = "{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"max_tokens\":1}";
    char chat_req[512];
    snprintf(chat_req, sizeof(chat_req), "POST /v1/chat/completions HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: %zu\r\n\r\n%s", strlen(chat_body), chat_body);
    Socket c_chat = connect_client(); CHECK(c_chat != BAD_SOCKET);
    transmit(c_chat, chat_req); CHECK(wait_queued());

    c = connect_client(); CHECK(c != BAD_SOCKET);
    snprintf(req, sizeof(req), "POST /v1/sidecar HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: %zu\r\n\r\n%s", strlen(valid_body), valid_body);
    transmit(c, req); response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "200 OK") != NULL && strstr(out, "\"op\":\"ping\"") != NULL);
    CHECK(health_state("queued"));

    ApiJob* job = api_take(); CHECK(job && job->kind == 0);
    if (job) {
        const char* complete = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}";
        CHECK(!api_send(job->fd, complete, strlen(complete)));
        api_done(job);
    }
    response(c_chat, out, sizeof(out)); close_socket(c_chat);
    CHECK(strstr(out, "200 OK") != NULL);

    /* 5. OOM inside sidecar handler -> clean 500 JSON fallback + rejection count */
    __atomic_store_n(&sidecar_policy_mode, 2, __ATOMIC_SEQ_CST);
    prior_rej = __atomic_load_n(&rejected, __ATOMIC_SEQ_CST);
    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, req); response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "500 Internal Server Error") != NULL && strstr(out, "out_of_memory") != NULL);
    CHECK(__atomic_load_n(&rejected, __ATOMIC_SEQ_CST) == prior_rej + 1);
    __atomic_store_n(&sidecar_policy_mode, 0, __ATOMIC_SEQ_CST);

    /* 6. Sidecar reload endpoint: 401 unauth, 200 ok, 400 invalid policy, concurrent 200 while queued, 500 OOM */
    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "POST /v1/sidecar/reload HTTP/1.1\r\nContent-Length: 0\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "401 Unauthorized") != NULL);

    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "POST /v1/sidecar/reload HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: 0\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "200 OK") != NULL && strstr(out, "\"fw_rules\":2") != NULL && strstr(out, "\"clients\":1") != NULL);

    __atomic_store_n(&sidecar_reload_mode, 1, __ATOMIC_SEQ_CST);
    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "POST /v1/sidecar/reload HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: 0\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "400 Bad Request") != NULL && strstr(out, "invalid_firewall_policy") != NULL);
    __atomic_store_n(&sidecar_reload_mode, 0, __ATOMIC_SEQ_CST);

    Socket c_sc_chat = connect_client(); CHECK(c_sc_chat != BAD_SOCKET);
    transmit(c_sc_chat, chat_req); CHECK(wait_queued());
    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "POST /v1/sidecar/reload HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: 0\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "200 OK") != NULL && strstr(out, "\"ok\":true") != NULL);
    CHECK(health_state("queued"));
    ApiJob* scjob = api_take(); CHECK(scjob && scjob->kind == 0);
    if (scjob) {
        const char* complete = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}";
        CHECK(!api_send(scjob->fd, complete, strlen(complete)));
        api_done(scjob);
    }
    response(c_sc_chat, out, sizeof(out)); close_socket(c_sc_chat);
    CHECK(strstr(out, "200 OK") != NULL);

    __atomic_store_n(&sidecar_reload_mode, 2, __ATOMIC_SEQ_CST);
    prior_rej = __atomic_load_n(&rejected, __ATOMIC_SEQ_CST);
    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "POST /v1/sidecar/reload HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: 0\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "500 Internal Server Error") != NULL && strstr(out, "out_of_memory") != NULL);
    CHECK(__atomic_load_n(&rejected, __ATOMIC_SEQ_CST) == prior_rej + 1);
    __atomic_store_n(&sidecar_reload_mode, 0, __ATOMIC_SEQ_CST);
    CHECK(wait_empty()); CHECK(health_state("idle"));
}
static void check_experts_routes(void) {
    char req[512], out[1024];

    /* 1. Unauthenticated -> 401 */
    Socket c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "GET /v1/experts HTTP/1.1\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "401 Unauthorized") != NULL);

    /* 2. Authenticated GET /v1/experts -> 200 */
    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "GET /v1/experts HTTP/1.1\r\nAuthorization: Bearer unit-key\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "200 OK") != NULL && strstr(out, "\"qwen35-9b-terse\"") != NULL);

    /* 3. Bad JSON on POST /v1/experts/route -> 400 */
    c = connect_client(); CHECK(c != BAD_SOCKET);
    snprintf(req, sizeof(req), "POST /v1/experts/route HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: 3\r\n\r\nbad");
    transmit(c, req); response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "400 Bad Request") != NULL && strstr(out, "invalid_body") != NULL);

    /* 4. No matching expert -> 404 */
    const char* miss_body = "{\"domain\":\"none\"}";
    c = connect_client(); CHECK(c != BAD_SOCKET);
    snprintf(req, sizeof(req), "POST /v1/experts/route HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: %zu\r\n\r\n%s", strlen(miss_body), miss_body);
    transmit(c, req); response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "404 Not Found") != NULL && strstr(out, "expert_not_found") != NULL);

    /* 5. Route succeeds immediately on CPU even while a chat job is queued */
    const char* chat_body = "{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"max_tokens\":1}";
    char chat_req[512];
    snprintf(chat_req, sizeof(chat_req), "POST /v1/chat/completions HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: %zu\r\n\r\n%s", strlen(chat_body), chat_body);
    Socket c_chat = connect_client(); CHECK(c_chat != BAD_SOCKET);
    transmit(c_chat, chat_req); CHECK(wait_queued());

    const char* hit_body = "{\"domain\":\"general\"}";
    c = connect_client(); CHECK(c != BAD_SOCKET);
    snprintf(req, sizeof(req), "POST /v1/experts/route HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: %zu\r\n\r\n%s", strlen(hit_body), hit_body);
    transmit(c, req); response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "200 OK") != NULL && strstr(out, "\"selected\":\"qwen35-9b-terse\"") != NULL);
    CHECK(health_state("queued"));

    ApiJob* job = api_take(); CHECK(job && job->kind == 0);
    if (job) {
        const char* complete = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}";
        CHECK(!api_send(job->fd, complete, strlen(complete)));
        api_done(job);
    }
    response(c_chat, out, sizeof(out)); close_socket(c_chat);
    CHECK(strstr(out, "200 OK") != NULL);

    /* 6. Reload endpoint: 401 unauth, 200 ok, 400 invalid JSON, 500 OOM, and concurrent non-blocking while queued */
    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "POST /v1/experts/reload HTTP/1.1\r\nContent-Length: 0\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "401 Unauthorized") != NULL);

    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "POST /v1/experts/reload HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: 0\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "200 OK") != NULL && strstr(out, "\"loaded\":1") != NULL);

    __atomic_store_n(&experts_reload_mode, 1, __ATOMIC_SEQ_CST);
    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "POST /v1/experts/reload HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: 0\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "400 Bad Request") != NULL && strstr(out, "invalid_experts_catalog") != NULL);
    __atomic_store_n(&experts_reload_mode, 0, __ATOMIC_SEQ_CST);

    Socket c_reload_chat = connect_client(); CHECK(c_reload_chat != BAD_SOCKET);
    transmit(c_reload_chat, chat_req); CHECK(wait_queued());
    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "POST /v1/experts/reload HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: 0\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "200 OK") != NULL && strstr(out, "\"ok\":true") != NULL);
    CHECK(health_state("queued"));
    ApiJob* rjob = api_take(); CHECK(rjob && rjob->kind == 0);
    if (rjob) {
        const char* complete = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}";
        CHECK(!api_send(rjob->fd, complete, strlen(complete)));
        api_done(rjob);
    }
    response(c_reload_chat, out, sizeof(out)); close_socket(c_reload_chat);
    CHECK(strstr(out, "200 OK") != NULL);

    /* 7. OOM fallback -> 500 */
    __atomic_store_n(&experts_oom_mode, 1, __ATOMIC_SEQ_CST);
    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "GET /v1/experts HTTP/1.1\r\nAuthorization: Bearer unit-key\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "500 Internal Server Error") != NULL && strstr(out, "out_of_memory") != NULL);
    __atomic_store_n(&experts_oom_mode, 2, __ATOMIC_SEQ_CST);
    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, req); response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "500 Internal Server Error") != NULL && strstr(out, "out_of_memory") != NULL);
    __atomic_store_n(&experts_oom_mode, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&experts_reload_mode, 2, __ATOMIC_SEQ_CST);
    c = connect_client(); CHECK(c != BAD_SOCKET);
    transmit(c, "POST /v1/experts/reload HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: 0\r\n\r\n");
    response(c, out, sizeof(out)); close_socket(c);
    CHECK(strstr(out, "500 Internal Server Error") != NULL && strstr(out, "out_of_memory") != NULL);
    __atomic_store_n(&experts_reload_mode, 0, __ATOMIC_SEQ_CST);
    CHECK(wait_empty()); CHECK(health_state("idle"));
}
int main(int argc,char** argv) {
    unsigned soak_seconds=2;
    const char* soak_report=NULL;
    for(int i=1;i<argc;i++) {
        if(!strcmp(argv[i],"--soak-seconds") && i+1<argc) {
            char* end; unsigned long n=strtoul(argv[++i],&end,10);
            if(*end || n<1 || n>1800) return 2;
            soak_seconds=(unsigned)n;
        } else if(!strcmp(argv[i],"--soak-report") && i+1<argc) soak_report=argv[++i];
        else return 2;
    }
    telemetry_init(&stats_fixture);
    scePthreadMutexInit(&stats_mu,NULL,"fixture_stats");
    telemetry_set_lock(&stats_fixture,stats_lock,stats_unlock,NULL);
    telemetry_add(&stats_fixture,"fixture_count",7);
    telemetry_record(&stats_fixture,"fixture_seconds",2);
    telemetry_record(&stats_fixture,"fixture_seconds",4);
#ifndef _WIN32
    signal(SIGPIPE,SIG_IGN);
#endif
    remove(API_KEY_FILE);
    CHECK(api_enable(1)<0); CHECK(!api_enabled() && worker_count==0 && listen_fd<0);
    const char* invalid_keys[]={"", " \r\n", "ab cd", "ab\tcd", "ab\0cd"};
    const size_t invalid_sizes[]={0, 3, 5, 5, 5};
    for(unsigned i=0;i<sizeof(invalid_sizes)/sizeof(invalid_sizes[0]);i++) {
        FILE* f=fopen(API_KEY_FILE,"wb"); CHECK(f!=NULL); if(!f) return 1;
        CHECK(fwrite(invalid_keys[i],1,invalid_sizes[i],f)==invalid_sizes[i]); CHECK(!fclose(f));
        CHECK(api_enable(1)<0); CHECK(!api_enabled() && worker_count==0 && listen_fd<0);
    }
    FILE* f=fopen(API_KEY_FILE,"wb"); CHECK(f!=NULL); if(!f) return 1;
    for(int i=0;i<1025;i++) fputc('k',f);
    CHECK(!fclose(f)); CHECK(api_enable(1)<0); CHECK(!api_enabled() && worker_count==0 && listen_fd<0);
    f=fopen(API_KEY_FILE,"wb"); CHECK(f!=NULL); if(!f) return 1;
    CHECK(fwrite("unit-key\r\n",1,10,f)==10); CHECK(!fclose(f));
    CHECK(!api_enable(1)); CHECK(worker_count==3); CHECK(health_state("idle"));
    CHECK(!remove(API_KEY_FILE)); // a successfully loaded key stays immutable until process restart
    check_http_oom("GET /v1/models HTTP/1.1\r\n\r\n",401,1,2);
    check_http_oom("GET /absent HTTP/1.1\r\nAuthorization: Bearer unit-key\r\n\r\n",404,1,2);
    check_http_oom("GET /v1/models HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n",400,1,2);
    check_http_oom("GET /v1/models HTTP/1.1\r\nAuthorization: Bearer unit-key\r\n\r\n",500,3,6);
    check_http_oom("GET /models HTTP/1.1\r\nAuthorization: Bearer unit-key\r\n\r\n",500,3,6);
    check_models_recovery("/v1/models"); check_models_recovery("/models");
    check_pool_oom(); check_control_replies(); check_remaining_oom_paths();
    check_post_reply_busy_release();
    check_sidecar_routes();
    check_experts_routes();
    char long_reason[600]; memset(long_reason,'x',sizeof(long_reason)-1); long_reason[sizeof(long_reason)-1]=0;
    int sends=__atomic_load_n(&send_calls,__ATOMIC_SEQ_CST);
    reply(-1,200,long_reason,"application/json","{}",2);
    CHECK(__atomic_load_n(&send_calls,__ATOMIC_SEQ_CST)==sends);
    Socket stats=connect_client(); CHECK(stats!=BAD_SOCKET);
    transmit(stats,"GET /v1/stats HTTP/1.1\r\nAuthorization: Bearer unit-key\r\n\r\n");
    char memory_reply[2048]; response(stats,memory_reply,sizeof(memory_reply)); close_socket(stats);
    CHECK(strstr(memory_reply,"200 OK")!=NULL);
    CHECK(strstr(memory_reply,"\"direct_pool_total\"")!=NULL && strstr(memory_reply,"\"bytes\":6442450944")!=NULL);
    CHECK(strstr(memory_reply,"\"flexible_pool_available\"")!=NULL && strstr(memory_reply,"\"bytes\":67108864")!=NULL);
    const char* protected_paths[]={"/v1/models","/openapi.json","/v1/stats"};
    for(unsigned i=0;i<sizeof(protected_paths)/sizeof(protected_paths[0]);i++) {
        Socket unauthorized=connect_client(); CHECK(unauthorized!=BAD_SOCKET);
        char req[512], denied[1024];
        snprintf(req,sizeof(req),"GET %s HTTP/1.1\r\n\r\n",protected_paths[i]);
        transmit(unauthorized,req); response(unauthorized,denied,sizeof(denied));
        CHECK(strstr(denied,"401 Unauthorized")!=NULL); close_socket(unauthorized);
    }
    Socket incomplete=connect_client(); CHECK(incomplete!=BAD_SOCKET);
    transmit(incomplete,"GET /health HTTP/1.1\r\nHost: incomplete\r\n"); CHECK(wait_readers(1));
    Socket chat=connect_client(); CHECK(chat!=BAD_SOCKET);
    const char* body="{\"messages\":[{\"role\":\"user\",\"content\":\"test\"}],\"max_tokens\":1}";
    char request[1024]; snprintf(request,sizeof(request),"POST /v1/chat/completions HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: %zu\r\n\r\n%s",strlen(body),body);
    transmit(chat,request); CHECK(wait_queued());
    check_http_oom(request,503,1,2);
    CHECK(health_state("queued")); // queued behind a UI: the model has not even taken its job yet
    Socket second=connect_client(); CHECK(second!=BAD_SOCKET); transmit(second,request);
    char out[1024]; response(second,out,sizeof(out)); CHECK(strstr(out,"503 Service Unavailable")!=NULL);
    close_socket(second); CHECK(wait_queued()); // a concurrent request cannot replace the first job
    ApiJob* job=api_take(); CHECK(job!=NULL);
    if(!job) return 1;
    CHECK(!__atomic_load_n(&job->done,__ATOMIC_SEQ_CST)); CHECK(health_state("running"));
    int old_listener=listen_fd;
    CHECK(!api_enable(0)); CHECK(!api_enabled());
    CHECK(!api_enable(1)); CHECK(listen_fd==old_listener); // deliberately reuse the descriptor number
    CHECK(health_state("running")); // old receive is cancelled, old job still owns its socket
    const char* complete="HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}";
    CHECK(!api_send(job->fd,complete,strlen(complete)));
    api_done(job); job=NULL;
    response(chat,out,sizeof(out)); CHECK(strstr(out,"200 OK")!=NULL);
    close_socket(chat); close_socket(incomplete); CHECK(wait_empty());
    CHECK(health_state("idle"));
    Socket abandoned=connect_client(); CHECK(abandoned!=BAD_SOCKET);
    transmit(abandoned,request); CHECK(wait_queued()); reset_client(abandoned);
    CHECK(wait_empty());
    job=api_take(); CHECK(job==NULL);
    if(job) api_done(job); // leave the old implementation recoverable for the regression reproduction
    CHECK(wait_empty());
    // repeat real resets and descriptor reuse: no job reaches the main loop.
    for(int i=0;i<8;i++) {
        abandoned=connect_client(); CHECK(abandoned!=BAD_SOCKET);
        transmit(abandoned,request); CHECK(wait_queued()); reset_client(abandoned);
        CHECK(wait_empty()); CHECK(api_take()==NULL);
    }
    // the main-thread claim also probes under the queue lock (worker cannot win this injection).
    for(int mode=1;mode<=2;mode++) {
        Socket claim=connect_client(); CHECK(claim!=BAD_SOCKET);
        transmit(claim,request); CHECK(wait_queued());
        fatal_peek=mode;
        CHECK(api_take()==NULL); CHECK(fatal_peek==0); CHECK(wait_empty());
        response(claim,out,sizeof(out)); CHECK(!out[0]); close_socket(claim);
    }
    // EOF alone is not abandonment: clients may finish sending and keep reading.
    Socket half=connect_client(); CHECK(half!=BAD_SOCKET);
    transmit(half,request); CHECK(wait_queued()); CHECK(!shutdown(half,1));
    sceKernelUsleep(120000); CHECK(wait_queued());
    job=api_take(); CHECK(job!=NULL); if(!job) return 1;
    CHECK(!api_client_gone(job->fd));
    CHECK(!api_send(job->fd,complete,strlen(complete))); api_done(job);
    response(half,out,sizeof(out)); CHECK(strstr(out,"200 OK")!=NULL);
    close_socket(half); CHECK(wait_empty());
    // once taken, only api_done releases the job, even if the connection resets.
    Socket running=connect_client(); CHECK(running!=BAD_SOCKET);
    transmit(running,request); CHECK(wait_queued());
    job=api_take(); CHECK(job!=NULL); if(!job) return 1;
    reset_client(running); sceKernelUsleep(120000);
    CHECK(!__atomic_load_n(&job->done,__ATOMIC_SEQ_CST));
    scePthreadMutexLock(&api_mu); CHECK(busy && queued==NULL); scePthreadMutexUnlock(&api_mu);
    CHECK(native(job->fd)!=BAD_SOCKET);
    CHECK(api_take()==NULL);
    CHECK(api_client_gone(job->fd));
    CHECK(api_send(job->fd,complete,strlen(complete))<0);
    api_done(job); CHECK(wait_empty());
    Socket slow=connect_client(); CHECK(slow!=BAD_SOCKET);
    transmit(slow,"GET /health HTTP/1.1\r\nX: "); CHECK(wait_readers(1));
    Drip d={slow,0}; OrbisPthread thread;
    CHECK(!scePthreadCreate(&thread,NULL,drip,&d,"drip"));
    uint64_t start=sceKernelGetProcessTime();
    response(slow,out,sizeof(out));
    __atomic_store_n(&d.stop,1,__ATOMIC_SEQ_CST); join_thread(thread);
    CHECK(strstr(out,"408 Request Timeout")!=NULL);
    CHECK(sceKernelGetProcessTime()-start<1500000); // bytes do not renew the 600ms absolute deadline
    close_socket(slow); CHECK(wait_empty()); CHECK(health());
    Socket full[API_WORKERS];
    for(unsigned i=0;i<API_WORKERS;i++) {
        full[i]=connect_client(); CHECK(full[i]!=BAD_SOCKET); transmit(full[i],"G");
    }
    CHECK(wait_readers(API_WORKERS)); start=sceKernelGetProcessTime();
    CHECK(health()); // saturation releases slots at the absolute deadline, not after each new byte
    CHECK(sceKernelGetProcessTime()-start<1500000);
    for(unsigned i=0;i<API_WORKERS;i++) { response(full[i],out,sizeof(out)); close_socket(full[i]); }
    CHECK(wait_empty());
    int generation=__atomic_load_n(&bind_generation,__ATOMIC_SEQ_CST);
    __atomic_store_n(&fail_accept,1,__ATOMIC_SEQ_CST);
    uint64_t recovered_before=sceKernelGetProcessTime()+1500000;
    while(__atomic_load_n(&bind_generation,__ATOMIC_SEQ_CST)==generation && sceKernelGetProcessTime()<recovered_before)
        sceKernelUsleep(1000);
    CHECK(__atomic_load_n(&bind_generation,__ATOMIC_SEQ_CST)>generation); CHECK(health());
    generation=__atomic_load_n(&bind_generation,__ATOMIC_SEQ_CST);
    __atomic_store_n(&fail_accept,2,__ATOMIC_SEQ_CST);
    recovered_before=sceKernelGetProcessTime()+1500000;
    while(__atomic_load_n(&bind_generation,__ATOMIC_SEQ_CST)==generation && sceKernelGetProcessTime()<recovered_before)
        sceKernelUsleep(1000);
    CHECK(__atomic_load_n(&bind_generation,__ATOMIC_SEQ_CST)>generation); CHECK(health());
    generation=__atomic_load_n(&bind_generation,__ATOMIC_SEQ_CST);
    __atomic_store_n(&fail_accept,3,__ATOMIC_SEQ_CST);
    CHECK(health()); CHECK(__atomic_load_n(&bind_generation,__ATOMIC_SEQ_CST)==generation);
    CHECK(!api_enable(0)); CHECK(wait_empty());
    __atomic_store_n(&fail_nbio,1,__ATOMIC_SEQ_CST);
    CHECK(api_enable(1)==-1 && !api_enabled() && listen_fd==-1);
    __atomic_store_n(&bad_nbio_readback,1,__ATOMIC_SEQ_CST);
    CHECK(api_enable(1)==-1 && !api_enabled() && listen_fd==-1);
    CHECK(!api_enable(1)); CHECK(health());
    __atomic_store_n(&fail_nbio,1,__ATOMIC_SEQ_CST);
    Socket rejected_client=connect_client(); CHECK(rejected_client!=BAD_SOCKET);
    response(rejected_client,out,sizeof(out)); CHECK(out[0]==0); close_socket(rejected_client);
    CHECK(health()); CHECK(wait_empty());
    soak_negative_controls();
    CHECK(run_soak(soak_seconds));
    CHECK(!api_enable(0));
    int open=0; scePthreadMutexLock(&net_mu);
    for(int i=3;i<64;i++) open+=sockets[i]!=BAD_SOCKET;
    scePthreadMutexUnlock(&net_mu);
    CHECK(open==0); CHECK(messages>0 && rejected>0);
    if(soak_report) CHECK(write_soak_report(soak_report,open,fails));
    printf("%d checks, %d failed\n",checks,fails);
    return fails!=0;
}
