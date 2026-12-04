// Who asked: a small ring of the latest API requests (time, client address, status, method, path, User-Agent), so a
// request nobody can explain can be attributed. Pure C, no console calls: host-tested (tests/api_audit_test.c).
// No locking here: the caller serialises every call (api.c uses api_mu).
#ifndef CHAT_API_AUDIT_H
#define CHAT_API_AUDIT_H
#include <stdint.h>
#include "api_proto.h"

#define API_AUDIT_RING 64
typedef struct {
    uint64_t t_us;              // the caller's clock, microseconds
    uint32_t ip;                // IPv4, network byte order as accepted
    uint16_t status;            // HTTP status; 0 = authorized and dispatched, the route's own status not captured
    char method[8];
    char path[64];              // cut to fit: this is attribution, not routing
    char ua[64];
} ApiAuditEntry;
typedef struct {
    ApiAuditEntry e[API_AUDIT_RING];
    unsigned next, count;       // next slot to write; entries held (at most API_AUDIT_RING)
    uint64_t total, unauthorized;   // every request seen / those answered 401 (the ring forgets, these do not)
} ApiAudit;

// Zeroed storage is a valid empty audit. Strings are cut to fit (NULL is ""); status 401 counts as unauthorized.
void api_audit_add(ApiAudit* a, uint64_t t_us, uint32_t ip, int status, const char* method, const char* path,
                   const char* ua);
// Appends `"requests_seen":N,"unauthorized_seen":M,"recent_requests":[...]` (no braces), newest first.
void api_audit_json(const ApiAudit* a, Sb* out);
#endif
