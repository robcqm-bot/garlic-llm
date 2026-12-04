// Build: zig cc -std=c99 -I chat tests/api_transport_test.c chat/api_transport.c chat/api_proto.c -o build/api_transport_test
#include "api_transport.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int checks, fails;
#define CHECK(c) do { checks++; if(!(c)) { fails++; printf("FAIL line %d: %s\n",__LINE__,#c); } } while(0)
typedef struct {
    uint64_t now, delay;
    const char* data;
    size_t at, size, chunk;
    int cancelled, again, sent, stall_at_end;
} Fake;
static uint64_t clock_us(void* u) { return ((Fake*)u)->now; }
static void pause_io(void* u,unsigned us) { ((Fake*)u)->now+=us; }
static int cancelled(void* u) { return ((Fake*)u)->cancelled; }
static int receive(void* u,int fd,void* out,size_t size) {
    (void)fd; Fake* f=u;
    f->now+=f->delay;
    if(f->again) return API_IO_AGAIN;
    if(f->at==f->size) return f->stall_at_end?API_IO_AGAIN:0;
    size_t n=f->size-f->at;
    if(n>size) n=size;
    if(f->chunk && n>f->chunk) n=f->chunk;
    memcpy(out,f->data+f->at,n); f->at+=n;
    return (int)n;
}
static int send_bytes(void* u,int fd,const void* data,size_t size) {
    (void)fd; (void)data; Fake* f=u; f->now+=f->delay;
    if(f->again) return API_IO_AGAIN;
    size_t n=f->chunk && f->chunk<size ? f->chunk:size;
    f->sent+=(int)n;
    return (int)n;
}
static void transport(void) {
    CHECK(api_socket_retryable(-1,35));
    CHECK(api_socket_retryable(-1,4));
    CHECK(api_socket_retryable((int32_t)UINT32_C(0x80410123),9));
    CHECK(api_socket_retryable((int32_t)UINT32_C(0x80410104),9));
    CHECK(api_socket_retryable(-1,(int32_t)UINT32_C(0x80410123)));
    CHECK(!api_socket_retryable((int32_t)UINT32_C(0x80410109),35));
    CHECK(!api_socket_retryable(-1,9));
    CHECK(!api_socket_retryable(0,35));
    const char* health="GET /health HTTP/1.1\r\nHost: test\r\n\r\n";
    Fake f={0}; f.data=health; f.size=strlen(health);
    ApiIo io={&f,receive,send_bytes,clock_us,pause_io,cancelled};
    HttpRequest request; char* out=(char*)1; size_t length=999;
    CHECK(api_transport_read(&io,5,10000,4096,&out,&length,&request)==API_READ_OK);
    CHECK(length==strlen(health) && !strcmp(request.path,"/health")); free(out);
    f=(Fake){0}; f.data=health; f.size=strlen(health);
    CHECK(api_transport_read(&io,5,10000,f.size,&out,&length,&request)==API_READ_OK); free(out);
    f=(Fake){0}; f.again=1;
    CHECK(api_transport_read(&io,5,3000,4096,&out,&length,&request)==API_READ_TIMEOUT);
    CHECK(f.now==3000 && out==NULL && length==0);
    f=(Fake){0}; f.data=health; f.size=strlen(health); f.chunk=1; f.delay=1000;
    CHECK(api_transport_read(&io,5,5000,4096,&out,&length,&request)==API_READ_TIMEOUT);
    CHECK(f.at==5 && f.now==5000); // arriving bytes do not renew the deadline
    f=(Fake){0}; f.cancelled=1;
    CHECK(api_transport_read(&io,5,10000,4096,&out,&length,&request)==API_READ_CANCELLED);
    CHECK(f.at==0);
    f=(Fake){0}; f.data=health; f.size=strlen(health);
    CHECK(api_transport_read(&io,5,10000,8,&out,&length,&request)==API_READ_INVALID);
    CHECK(out==NULL && f.at==8);
    f=(Fake){0}; f.data="GET /health HTTP/1.1\r\n"; f.size=strlen(f.data);
    CHECK(api_transport_read(&io,5,10000,4096,&out,&length,&request)==API_READ_INVALID);
    f=(Fake){0}; f.data="POST /v1/chat/completions HTTP/1.1\r\nContent-Length: 2\r\n\r\n{";
    f.size=strlen(f.data); f.stall_at_end=1;
    CHECK(api_transport_read(&io,5,3000,4096,&out,&length,&request)==API_READ_TIMEOUT);
    CHECK(f.now==3000 && out==NULL);
    char* large=malloc(18000);
    const char* prefix="GET /health HTTP/1.1\r\nX: "; size_t prefix_len=strlen(prefix);
    memcpy(large,prefix,prefix_len); memset(large+prefix_len,'a',17000-prefix_len);
    memcpy(large+17000,"\r\n\r\n",4);
    f=(Fake){0}; f.data=large; f.size=17004;
    CHECK(api_transport_read(&io,5,10000,18000,&out,&length,&request)==API_READ_INVALID);
    free(large);
    f=(Fake){0}; f.data=health; f.size=strlen(health); f.delay=5000;
    CHECK(api_transport_read(&io,5,5000,4096,&out,&length,&request)==API_READ_TIMEOUT);
    // Exact 1x request buffer sizing when headers already carry Content-Length (>16 KiB body).
    char* exact=malloc(24000);
    const char* hdr="POST /v1/chat/completions HTTP/1.1\r\nContent-Length: 20000\r\n\r\n";
    size_t hlen=strlen(hdr);
    memcpy(exact,hdr,hlen); memset(exact+hlen,'x',20000);
    f=(Fake){0}; f.data=exact; f.size=hlen+20000; f.chunk=4096;
    CHECK(api_transport_read(&io,5,100000,65536,&out,&length,&request)==API_READ_OK);
    CHECK(length==hlen+20000 && request.content_length==20000);
    free(out); free(exact);
    f=(Fake){0}; f.delay=1000; f.chunk=1;
    CHECK(api_transport_send(&io,5,"hello world",11,5000)==-1);
    CHECK(f.now==5000 && f.sent==5);
    f=(Fake){0}; f.again=1;
    CHECK(api_transport_send(&io,5,"abc",3,3000)==-1 && f.now==3000);
    f=(Fake){0}; f.chunk=2;
    CHECK(api_transport_send(&io,5,"abcde",5,3000)==0 && f.sent==5);
    f=(Fake){0}; f.delay=1000;
    CHECK(api_transport_sse(&io,5,"{}",2,2000)==-1);
    CHECK(f.now==2000 && f.sent==8); // no renewed budget for the JSON or delimiter
    f=(Fake){0}; f.delay=500;
    CHECK(api_transport_sse(&io,5,"{}",2,2000)==0 && f.sent==10 && f.now==1500);
    f=(Fake){0}; f.again=1;
    CHECK(api_transport_sse(&io,5,"{}",2,3000)==-1 && f.now==3000 && !f.sent);
    CHECK(api_deadline(UINT64_MAX-1,10)==UINT64_MAX);
    CHECK(api_deadline(123,456)==579);
}
static void ownership(void) {
    ApiPeers p; ApiPeer old, pending;
    api_peers_init(&p);
    CHECK(api_peer_assign(&p,-1,0,0)==-1);
    CHECK(api_peer_assign(&p,9,100,0x0100007fu)==0 && api_peer_take(&p,0,&old));
    CHECK(old.ip==0x0100007fu); // the accepted address travels with the peer, for the audit
    CHECK(api_peer_serving(&p,0,old.ticket)); // model job owns fd9 across disable/re-enable
    CHECK(api_peer_assign(&p,10,200,2)==1 && api_peer_take(&p,1,&pending));
    CHECK(api_peer_assign(&p,11,300,3)==2); // health has an independent worker
    CHECK(api_peer_assign(&p,12,400,4)==-1); // bounded, never unbounded threads/sockets
    CHECK(api_peers_stop(&p)==2);
    CHECK(!api_peer_cancelled(&p,0,old.ticket));
    CHECK(api_peer_cancelled(&p,1,pending.ticket));
    CHECK(!api_peer_serving(&p,1,pending.ticket));
    CHECK(api_peer_finish(&p,1,pending.ticket)==10);
    CHECK(api_peer_assign(&p,10,500,5)==1); // same FD number, different ticket
    CHECK(api_peer_finish(&p,1,pending.ticket)==-1); // stale owner cannot close replacement
    CHECK(p.peer[1].fd==10 && p.peer[1].phase==API_PEER_PENDING);
    CHECK(api_peer_finish(&p,0,old.ticket)==9);
    CHECK(api_peer_finish(&p,0,old.ticket)==-1); // one close only
    CHECK(p.peer[0].phase==API_PEER_FREE);
}
int main(void) {
    transport(); ownership();
    printf("%d checks, %d failed\n",checks,fails);
    return fails!=0;
}
