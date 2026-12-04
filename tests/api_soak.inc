// Included by the host server facade: real loopback HTTP, simulated SDK/model.
// Client threads never use CHECK (its counters belong to the main test thread).
typedef struct {
    int stop, done[3], requests, failures, sdk_errors, invalid_values, zeros;
    int clients, peak_fds, restarts, recoveries, chats, resets, completed;
    uint64_t elapsed_us, max_response_us;
} SoakState;
static SoakState soak;
static int soak_ids[3]={0,1,2};
static int soak_load(const int* p) { return __atomic_load_n(p,__ATOMIC_SEQ_CST); }
static void soak_inc(int* p) { __atomic_add_fetch(p,1,__ATOMIC_SEQ_CST); }
static int soak_fds(void) {
    int n=0; scePthreadMutexLock(&net_mu);
    for(int i=3;i<64;i++) n+=sockets[i]!=BAD_SOCKET;
    scePthreadMutexUnlock(&net_mu);
    if(n>soak.peak_fds) soak.peak_fds=n;
    return n;
}
static int soak_string(const JNode* p,int obj,const char* key,const char* expected) {
    int n=json_get(p,obj,key);
    return n>=0 && p[n].type==J_STR && p[n].slen==strlen(expected) && !memcmp(p[n].s,expected,p[n].slen);
}
static int soak_number(const JNode* p,int obj,const char* key,double expected) {
    int n=json_get(p,obj,key); return n>=0 && p[n].type==J_NUM && p[n].num==expected;
}
static int soak_pool(const JNode* p,int memory,const char* field,int flexible) {
    int obj=json_get(p,memory,field), bytes=json_get(p,obj,"bytes"), code=json_get(p,obj,"error_code");
    if(bytes<0 || code<0 || p[code].type!=J_NUM) return 0;
    if(!soak_string(p,obj,"source",flexible ? "sceKernelAvailableFlexibleMemorySize" : "sceKernelGetDirectMemorySize")) return 0;
    if(soak_string(p,obj,"status","ok")) {
        if(p[bytes].type!=J_NUM || p[code].num!=0) return 0;
        if(flexible && p[bytes].num==0) { soak_inc(&soak.zeros); return 1; }
        return p[bytes].num==(double)(flexible ? UINT64_C(64)<<20 : UINT64_C(6)<<30);
    }
    if(p[bytes].type!=J_NULL) return 0;
    if(soak_string(p,obj,"status","error") && p[code].num==(flexible ? -23 : -17)) {
        soak_inc(&soak.sdk_errors); return 1;
    }
    if(soak_string(p,obj,"status","invalid_value") && p[code].num==0) {
        soak_inc(&soak.invalid_values); return 1;
    }
    return 0;
}
static int soak_validate(char* wire,int expected,int stats,int healthy) {
    int status=0; if(sscanf(wire,"HTTP/1.1 %d",&status)!=1 || status!=expected) return 0;
    char* body=strstr(wire,"\r\n\r\n"), *length=strstr(wire,"Content-Length: ");
    if(!body || !length || length>body) return 0;
    body+=4; char* end;
    unsigned long n=strtoul(length+16,&end,10);
    if(strncmp(end,"\r\n",2) || n!=strlen(body)) return 0;
    JNode p[640]; int root=json_parse(body,n,p,640);   // 640: /v1/stats also lists the audit ring (64 requests x 7 nodes) if(root<0 || p[root].type!=J_OBJ) return 0;
    if(!stats) {
        int item=json_get(p,root,expected==200 ? "simulated" : "error");
        return item>=0 && (expected==200 ? p[item].type==J_BOOL && p[item].b : p[item].type==J_OBJ);
    }
    int memory=json_get(p,root,"memory"), metrics=json_get(p,root,"metrics");
    int ts=json_get(p,root,"ts");
    int counter=json_get(p,metrics,"fixture_count"), sample=json_get(p,metrics,"fixture_seconds");
    if(!soak_number(p,counter,"count",7) || !soak_number(p,sample,"count",2) ||
       !soak_number(p,sample,"mean",3) || !soak_number(p,sample,"min",2) ||
       !soak_number(p,sample,"max",4) || !soak_number(p,sample,"p50",2) || !soak_number(p,sample,"p95",4)) return 0;
    if(healthy && (!soak_string(p,json_get(p,memory,"direct_pool_total"),"status","ok") ||
                  !soak_string(p,json_get(p,memory,"flexible_pool_available"),"status","ok"))) return 0;
    return metrics>=0 && p[metrics].type==J_OBJ && ts>=0 && p[ts].type==J_NUM &&
           soak_pool(p,memory,"direct_pool_total",0) && soak_pool(p,memory,"flexible_pool_available",1);
}
static void soak_negative_controls(void) {
    Sb body, wire; sb_init(&body); sb_init(&wire); api_stats_json(&body);
    char header[128]; snprintf(header,sizeof(header),"HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n",body.n);
    sb_str(&wire,header); sb_add(&wire,body.p,body.n);
    CHECK(soak_validate(wire.p,200,1,1));
    char* count=strstr(wire.p,"\"fixture_count\":{\"count\":7"); CHECK(count!=NULL);
    if(count) {
        count+=strlen("\"fixture_count\":{\"count\":"); *count='8';
        CHECK(!soak_validate(wire.p,200,1,1)); *count='7';
    }
    char* bytes=strstr(wire.p,"\"bytes\":6442450944"); CHECK(bytes!=NULL);
    if(bytes) { bytes+=8; *bytes='5'; CHECK(!soak_validate(wire.p,200,1,1)); *bytes='6'; }
    wire.p[wire.n-1]=0; CHECK(!soak_validate(wire.p,200,1,1));
    sb_free(&body); sb_free(&wire);
}
static int soak_request(int id,int sequence) {
    Socket c=connect_client(); if(c==BAD_SOCKET) return 0;
    soak_inc(&soak.clients);
    // One client also mixes auth and parser refusals with normal stats traffic.
    int kind=id==2 ? sequence%5 : 0;
    const char* request=kind==1 ? "GET /v1/stats HTTP/1.1\r\n\r\n" :
                        kind==2 ? "GET /v1/stats HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nTransfer-Encoding: chunked\r\n\r\n" :
                                  "GET /v1/stats HTTP/1.1\r\nAuthorization: Bearer unit-key\r\n\r\n";
    uint64_t start=sceKernelGetProcessTime();
    int sent=send(c,request,(int)strlen(request),0);
    char wire[16384]; response(c,wire,sizeof(wire)); close_socket(c);   // stats also lists the audit ring
    __atomic_sub_fetch(&soak.clients,1,__ATOMIC_SEQ_CST);
    uint64_t elapsed=sceKernelGetProcessTime()-start;
    uint64_t previous=__atomic_load_n(&soak.max_response_us,__ATOMIC_SEQ_CST);
    while(elapsed>previous && !__atomic_compare_exchange_n(&soak.max_response_us,&previous,elapsed,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST)) {}
    int expected=kind==1 ? 401 : kind==2 ? 400 : 200;
    return sent==(int)strlen(request) && soak_validate(wire,expected,expected==200,!soak_load(&soak_sdk));
}
static void* soak_client(void* user) {
    int id=*(int*)user, sequence=0;
    while(!soak_load(&soak.stop)) {
        if(!soak_request(id,sequence++)) soak_inc(&soak.failures);
        soak_inc(&soak.requests);
        sceKernelUsleep(1000);
    }
    __atomic_store_n(&soak.done[id],1,__ATOMIC_SEQ_CST);
    return NULL;
}
static int soak_chat_checkpoint(void) {
    const char* prompt="{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"max_tokens\":1}";
    char request[512];
    snprintf(request,sizeof(request),"POST /v1/chat/completions HTTP/1.1\r\nAuthorization: Bearer unit-key\r\nContent-Length: %zu\r\n\r\n%s",strlen(prompt),prompt);
    Socket c=connect_client(); if(c==BAD_SOCKET) return 0;
    transmit(c,request);
    if(!wait_queued()) { close_socket(c); return 0; }
    if(shutdown(c,1)) { close_socket(c); return 0; }
    ApiJob* job=api_take(); if(!job) { close_socket(c); return 0; }
    const char* body="{\"simulated\":true}";
    reply(job->fd,200,"OK","application/json",body,strlen(body)); api_done(job);
    char out[1024]; response(c,out,sizeof(out)); close_socket(c);
    if(!soak_validate(out,200,0,0) || !wait_empty()) return 0;
    soak.chats++;
    c=connect_client(); if(c==BAD_SOCKET) return 0;
    transmit(c,request);
    if(!wait_queued()) { close_socket(c); return 0; }
    reset_client(c);
    if(!wait_empty()) return 0;
    job=api_take(); if(job) { api_done(job); return 0; }
    soak.resets++;
    return 1;
}
static int run_soak(unsigned seconds) {
    memset(&soak,0,sizeof(soak));
    uint64_t start=sceKernelGetProcessTime(), end=start+(uint64_t)seconds*1000000;
    __atomic_store_n(&soak_sdk_calls,0,__ATOMIC_SEQ_CST);
    while(sceKernelGetProcessTime()<end) {
        uint64_t epoch=sceKernelGetProcessTime()+UINT64_C(10000000);
        if(epoch>end) epoch=end;
        OrbisPthread threads[3]; int created=0;
        __atomic_store_n(&soak.stop,0,__ATOMIC_SEQ_CST);
        __atomic_store_n(&soak_sdk,1,__ATOMIC_SEQ_CST);
        for(int i=0;i<3;i++) __atomic_store_n(&soak.done[i],0,__ATOMIC_SEQ_CST);
        for(int i=0;i<3;i++) {
            if(scePthreadCreate(&threads[i],NULL,soak_client,&soak_ids[i],"soak_client")) { soak_inc(&soak.failures); break; }
            created++;
        }
        while(created==3 && sceKernelGetProcessTime()<epoch) { soak_fds(); sceKernelUsleep(5000); }
        __atomic_store_n(&soak.stop,1,__ATOMIC_SEQ_CST);
        uint64_t drain=sceKernelGetProcessTime()+UINT64_C(4000000);
        int done;
        do {
            done=0; for(int i=0;i<created;i++) done+=soak_load(&soak.done[i]);
            if(done<created) sceKernelUsleep(1000);
        } while(done<created && sceKernelGetProcessTime()<drain);
        if(done<created) return 0; // process supervisor will terminate any stuck host fixture
        for(int i=0;i<created;i++) join_thread(threads[i]);
        __atomic_store_n(&soak_sdk,0,__ATOMIC_SEQ_CST);
        if(created!=3 || !wait_empty() || soak_fds()!=1 || worker_count!=API_WORKERS || soak_load(&soak.clients)) return 0;
        if(!soak_chat_checkpoint()) return 0;
        if(api_enable(0) || soak_fds()!=0 || api_enable(1) || worker_count!=API_WORKERS) return 0;
        soak.restarts++;
        if(!soak_request(0,0) || !wait_empty()) return 0;
        soak.recoveries++;
        printf("soak: %.1fs / %us, %d requests, %d unexpected failures, %d restarts\n",
               (sceKernelGetProcessTime()-start)/1e6,seconds,soak_load(&soak.requests),soak_load(&soak.failures),soak.restarts);
        fflush(stdout);
    }
    soak.elapsed_us=sceKernelGetProcessTime()-start;
    soak.completed=1;
    return !soak_load(&soak.failures) && soak_load(&soak.requests)>0 && soak_load(&soak.sdk_errors)>0 &&
           soak_load(&soak.invalid_values)>0 && soak_load(&soak.zeros)>0 && !soak_load(&soak.clients) &&
           soak.peak_fds<=API_WORKERS+1;
}
static int write_soak_report(const char* path,int final_fds,int failures) {
    FILE* f=fopen(path,"wb"); if(!f) return 0;
    int rc=fprintf(f,"{\"complete\":%s,\"passed\":%s,\"evidence\":\"host loopback simulation; no GPU or console\","
        "\"elapsed_seconds\":%.6f,\"requests\":%d,\"unexpected_failures\":%d,\"sdk_error_readings\":%d,"
        "\"invalid_readings\":%d,\"zero_readings\":%d,\"restarts\":%d,\"recoveries\":%d,\"mock_chats\":%d,"
        "\"queued_resets\":%d,\"sampled_peak_server_fds\":%d,\"final_server_fds\":%d,\"open_clients\":%d,"
        "\"workers\":%d,\"max_response_seconds\":%.6f}\n",
        soak.completed ? "true" : "false",failures ? "false" : "true",soak.elapsed_us/1e6,soak_load(&soak.requests),soak_load(&soak.failures),
        soak_load(&soak.sdk_errors),soak_load(&soak.invalid_values),soak_load(&soak.zeros),soak.restarts,soak.recoveries,
        soak.chats,soak.resets,soak.peak_fds,final_fds,soak_load(&soak.clients),worker_count,
        __atomic_load_n(&soak.max_response_us,__ATOMIC_SEQ_CST)/1e6);
    int close_rc=fclose(f); return rc>0 && !close_rc;
}
