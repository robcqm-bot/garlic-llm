#include "api_transport.h"
#include <stdlib.h>
#include <string.h>

int api_socket_retryable(int result, int net_errno) {
    if(result>=0) return 0;
    uint32_t code=(uint32_t)(result==-1 ? net_errno : result);
    return code==35 || code==4 || code==UINT32_C(0x80410123) || code==UINT32_C(0x80410104);
}

void api_peers_init(ApiPeers* peers) {
    memset(peers, 0, sizeof(*peers));
    for (unsigned i=0; i<API_WORKERS; i++) peers->peer[i].fd=-1;
}
int api_peer_assign(ApiPeers* peers, int fd, uint64_t now_us, uint32_t ip) {
    if(fd<0) return -1;
    for(unsigned i=0; i<API_WORKERS; i++) if(peers->peer[i].phase==API_PEER_FREE) {
        ApiPeer* p=&peers->peer[i];
        // Tickets are not reused, even if the kernel reuses a descriptor number.
        if(peers->next_ticket==UINT64_MAX) return -1;
        p->fd=fd; p->ticket=++peers->next_ticket; p->accepted_us=now_us; p->ip=ip;
        p->cancelled=0; p->phase=API_PEER_PENDING;
        return (int)i;
    }
    return -1;
}
int api_peer_take(ApiPeers* peers, unsigned slot, ApiPeer* out) {
    if(slot>=API_WORKERS || peers->peer[slot].phase!=API_PEER_PENDING) return 0;
    peers->peer[slot].phase=API_PEER_READING;
    *out=peers->peer[slot];
    return 1;
}
int api_peer_cancelled(const ApiPeers* peers, unsigned slot, uint64_t ticket) {
    return slot>=API_WORKERS || peers->peer[slot].ticket!=ticket ||
           peers->peer[slot].phase==API_PEER_FREE || peers->peer[slot].cancelled;
}
int api_peer_serving(ApiPeers* peers, unsigned slot, uint64_t ticket) {
    if(api_peer_cancelled(peers,slot,ticket) || peers->peer[slot].phase!=API_PEER_READING) return 0;
    peers->peer[slot].phase=API_PEER_SERVING;
    return 1;
}
unsigned api_peers_stop(ApiPeers* peers) {
    unsigned count=0;
    for(unsigned i=0; i<API_WORKERS; i++) {
        ApiPeer* p=&peers->peer[i];
        if(p->phase==API_PEER_PENDING || p->phase==API_PEER_READING) { p->cancelled=1; count++; }
    }
    return count;
}
int api_peer_finish(ApiPeers* peers, unsigned slot, uint64_t ticket) {
    if(slot>=API_WORKERS || peers->peer[slot].ticket!=ticket || peers->peer[slot].phase==API_PEER_FREE) return -1;
    int fd=peers->peer[slot].fd;
    peers->peer[slot].fd=-1; peers->peer[slot].phase=API_PEER_FREE;
    return fd;
}
uint64_t api_deadline(uint64_t start_us, uint64_t budget_us) {
    return budget_us>UINT64_MAX-start_us ? UINT64_MAX : start_us+budget_us;
}
int api_transport_read(const ApiIo* io, int fd, uint64_t deadline_us, size_t max_bytes,
                       char** buffer, size_t* length, HttpRequest* request) {
    size_t cap=max_bytes<16384 ? max_bytes : 16384, len=0;
    *buffer=NULL; *length=0;
    if(!cap) return API_READ_INVALID;
    memset(request, 0, sizeof(*request));
    char* data=malloc(cap);
    if(!data) return API_READ_INVALID;
    int result=API_READ_INVALID;
    for(;;) {
        if(io->cancelled && io->cancelled(io->user)) { result=API_READ_CANCELLED; break; }
        if(io->now_us(io->user)>=deadline_us) { result=API_READ_TIMEOUT; break; }
        if(len==cap) {
            if(cap==max_bytes) break;
            size_t next=cap>max_bytes/2 ? max_bytes : cap*2;
            if(request->head_len>0 && request->content_length>=0 &&
               (size_t)request->content_length<=max_bytes-request->head_len) {
                size_t whole=request->head_len+(size_t)request->content_length;
                if(whole>cap && whole<next) next=whole;
            }
            char* grown=realloc(data,next);
            if(!grown) break;
            data=grown; cap=next;
        }
        int n=io->recv(io->user,fd,data+len,cap-len);
        if(n==API_IO_AGAIN) { io->pause(io->user,1000); continue; }
        if(n<=0 || (size_t)n>cap-len) break;
        len+=(size_t)n;
        if(io->now_us(io->user)>=deadline_us) { result=API_READ_TIMEOUT; break; }
        int parsed=api_http_parse(data,len,request);
        if(parsed<0 || request->head_len>16384) break;
        if(parsed==1) { *buffer=data; *length=len; return API_READ_OK; }
    }
    free(data);
    return result;
}
int api_transport_send(const ApiIo* io, int fd, const char* data, size_t size, uint64_t deadline_us) {
    while(size) {
        if(io->now_us(io->user)>=deadline_us) return -1;
        int n=io->send(io->user,fd,data,size);
        if(io->now_us(io->user)>=deadline_us) return -1;
        if(n==API_IO_AGAIN) { io->pause(io->user,1000); continue; }
        if(n<=0 || (size_t)n>size) return -1;
        data+=n; size-=(size_t)n;
    }
    return 0;
}

int api_transport_sse(const ApiIo* io, int fd, const char* json, size_t size, uint64_t deadline_us) {
    if (api_transport_send(io,fd,"data: ",6,deadline_us) ||
        api_transport_send(io,fd,json,size,deadline_us)) return -1;
    return api_transport_send(io,fd,"\n\n",2,deadline_us);
}
