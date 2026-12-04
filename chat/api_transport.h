// bounded transport and connection ownership; all pool calls need the owner's mutex.
#ifndef CHAT_API_TRANSPORT_H
#define CHAT_API_TRANSPORT_H
#include <stddef.h>
#include <stdint.h>
#include "api_proto.h"

#define API_WORKERS 3
#define API_IO_AGAIN (-2)
typedef enum { API_PEER_FREE, API_PEER_PENDING, API_PEER_READING, API_PEER_SERVING } ApiPeerPhase;
typedef struct {
    int fd, cancelled;
    uint32_t ip;                // the client's IPv4 address, network byte order as accepted (audit only)
    uint64_t ticket, accepted_us;
    ApiPeerPhase phase;
} ApiPeer;
typedef struct { ApiPeer peer[API_WORKERS]; uint64_t next_ticket; } ApiPeers;
void api_peers_init(ApiPeers* peers);
int api_peer_assign(ApiPeers* peers, int fd, uint64_t now_us, uint32_t ip);
int api_peer_take(ApiPeers* peers, unsigned slot, ApiPeer* out);
int api_peer_cancelled(const ApiPeers* peers, unsigned slot, uint64_t ticket);
int api_peer_serving(ApiPeers* peers, unsigned slot, uint64_t ticket);
unsigned api_peers_stop(ApiPeers* peers);
// The caller closes the returned descriptor while still holding the pool mutex.
int api_peer_finish(ApiPeers* peers, unsigned slot, uint64_t ticket);

typedef struct {
    void* user;
    // Nonblocking callbacks: positive bytes, 0 EOF, API_IO_AGAIN retry, -1 fatal.
    int (*recv)(void*, int, void*, size_t);
    int (*send)(void*, int, const void*, size_t);
    uint64_t (*now_us)(void*);
    void (*pause)(void*, unsigned);
    int (*cancelled)(void*); // optional, only during reception
} ApiIo;
enum { API_READ_INVALID=-1, API_READ_CANCELLED=-2, API_READ_TIMEOUT=-3, API_READ_OK=1 };
// The deadline is absolute, measured from accept, and is never extended by progress.
int api_transport_read(const ApiIo* io, int fd, uint64_t deadline_us, size_t max_bytes,
                       char** buffer, size_t* length, HttpRequest* request);
int api_transport_send(const ApiIo* io, int fd, const char* data, size_t size, uint64_t deadline_us);
// SSE fragments share one absolute deadline; framing never allocates.
int api_transport_sse(const ApiIo* io, int fd, const char* json, size_t size, uint64_t deadline_us);
uint64_t api_deadline(uint64_t start_us, uint64_t budget_us);
// libSceNet may return -1 + BSD errno or an encoded SCE status. Never use stale errno for the latter.
int api_socket_retryable(int result, int net_errno);
#endif
