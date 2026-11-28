// Host SDK-memory facade: no console, allocation probes or external calls.
// Build: zig cc -std=c99 -I chat tests/api_memory_test.c chat/api_memory.c chat/telemetry.c chat/api_proto.c
#include "api_memory.h"
#include <stdio.h>
#include <string.h>

static int checks, fails, locked, lock_calls;
#define CHECK(c) do { checks++; if(!(c)) { fails++; printf("FAIL line %d: %s\n",__LINE__,#c); } } while(0)
typedef struct { uint64_t direct, flex; int32_t direct_rc, flex_rc; int calls; } Fixture;
static int32_t direct(void* user, uint64_t* bytes) {
    Fixture* f=user; CHECK(!locked); f->calls++; *bytes=f->direct; return f->direct_rc;
}
static int32_t flexible(void* user, uint64_t* bytes) {
    Fixture* f=user; CHECK(!locked); f->calls++; *bytes=f->flex; return f->flex_rc;
}
static void lock(void* user) { (void)user; CHECK(!locked); locked=1; lock_calls++; }
static void unlock(void* user) { (void)user; CHECK(locked); locked=0; }
static void check_pool(const JNode* nodes,int memory,const char* name,const char* status,
                       uint64_t bytes,int32_t rc,int available) {
    int obj=json_get(nodes,memory,name); CHECK(obj>=0);
    int s=json_get(nodes,obj,"status"), b=json_get(nodes,obj,"bytes"), e=json_get(nodes,obj,"error_code");
    CHECK(s>=0 && nodes[s].type==J_STR && nodes[s].slen==strlen(status) && !memcmp(nodes[s].s,status,strlen(status)));
    CHECK(b>=0 && (strcmp(status,"ok") ? nodes[b].type==J_NULL : nodes[b].type==J_NUM && nodes[b].num==(double)bytes));
    CHECK(e>=0 && (available ? nodes[e].type==J_NUM && nodes[e].num==rc : nodes[e].type==J_NULL));
}
int main(void) {
    Telemetry t; telemetry_init(&t);
    telemetry_add(&t,"api_prefill_attempts",2);
    telemetry_set_lock(&t,lock,unlock,NULL);
    Fixture f={UINT64_C(6)<<30, UINT64_C(128)<<20, 0, 0, 0};
    ApiMemoryIo io={&f,direct,flexible};
    for(int mode=0;mode<6;mode++) {
        if(mode==1) { f.direct_rc=-17; f.flex_rc=(int32_t)UINT32_C(0x80020001); }
        if(mode==2) { f.direct_rc=f.flex_rc=0; f.direct=0; f.flex=0; }
        if(mode==3) { f.direct=UINT64_MAX; f.flex=UINT64_MAX; }
        if(mode==5) { f.direct_rc=-9; f.flex_rc=0; f.flex=UINT64_C(64)<<20; }
        Sb out; sb_init(&out);
        api_memory_stats_json(&out,&t,mode==4 ? NULL : &io);
        JNode nodes[128]; int root=json_parse(out.p,out.n,nodes,128); CHECK(root>=0);
        int memory=json_get(nodes,root,"memory"); CHECK(memory>=0);
        CHECK(json_get(nodes,root,"ts")>=0);
        int metrics=json_get(nodes,root,"metrics");
        int prior=json_get(nodes,metrics,"api_prefill_attempts");
        int count=json_get(nodes,prior,"count"); CHECK(count>=0 && nodes[count].num==2);
        CHECK(json_get(nodes,metrics,"memory")==-1);
        const char* d=mode==0 ? "ok" : mode==1 || mode==5 ? "error" : mode==4 ? "unavailable" : "invalid_value";
        const char* flex=mode==0 || mode==2 || mode==5 ? "ok" : d;
        check_pool(nodes,memory,"direct_pool_total",d,f.direct,f.direct_rc,mode!=4);
        check_pool(nodes,memory,"flexible_pool_available",flex,f.flex,f.flex_rc,mode!=4);
        CHECK(strstr(out.p,"sceKernelGetDirectMemorySize")!=NULL);
        CHECK(strstr(out.p,"sceKernelAvailableFlexibleMemorySize")!=NULL);
        CHECK(!out.oom && out.p[out.n]==0);
        sb_free(&out);
    }
    CHECK(f.calls==10 && lock_calls==6 && !locked);
    CHECK(t.n==1); // memory snapshots do not consume session metric slots
    printf("%d checks, %d failed\n",checks,fails);
    return fails!=0;
}
