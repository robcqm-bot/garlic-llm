#include "api_audit.h"
#include <stdio.h>
#include <string.h>

static void copy_cut(char* dst, size_t cap, const char* src) {
    size_t n = src ? strlen(src) : 0;
    if (n >= cap) n = cap - 1;
    if (n) memcpy(dst, src, n);
    dst[n] = 0;
}

void api_audit_add(ApiAudit* a, uint64_t t_us, uint32_t ip, int status, const char* method, const char* path,
                   const char* ua) {
    ApiAuditEntry* e = &a->e[a->next];
    e->t_us = t_us;
    e->ip = ip;
    e->status = (uint16_t)(status < 0 || status > 0xffff ? 0 : status);
    copy_cut(e->method, sizeof(e->method), method);
    copy_cut(e->path, sizeof(e->path), path);
    copy_cut(e->ua, sizeof(e->ua), ua);
    a->next = (a->next + 1) % API_AUDIT_RING;
    if (a->count < API_AUDIT_RING) a->count++;
    a->total++;
    if (status == 401) a->unauthorized++;
}

void api_audit_json(const ApiAudit* a, Sb* out) {
    char b[112];
    snprintf(b, sizeof(b), "\"requests_seen\":%llu,\"unauthorized_seen\":%llu,\"recent_requests\":[",
             (unsigned long long)a->total, (unsigned long long)a->unauthorized);
    sb_str(out, b);
    for (unsigned i = 0; i < a->count; i++) {
        const ApiAuditEntry* e = &a->e[(a->next + API_AUDIT_RING - 1 - i) % API_AUDIT_RING];
        unsigned char ip[4];
        memcpy(ip, &e->ip, 4);   // the first byte received is the first octet, whatever the host's endianness
        char head[96];
        snprintf(head, sizeof(head), "%s{\"t_s\":%llu.%03llu,\"ip\":\"%u.%u.%u.%u\",\"status\":%u,\"method\":",
                 i ? "," : "", (unsigned long long)(e->t_us / 1000000), (unsigned long long)(e->t_us / 1000 % 1000),
                 ip[0], ip[1], ip[2], ip[3], (unsigned)e->status);
        sb_str(out, head);
        sb_json_str(out, e->method, strlen(e->method));
        sb_str(out, ",\"path\":");
        sb_json_str(out, e->path, strlen(e->path));
        sb_str(out, ",\"ua\":");
        sb_json_str(out, e->ua, strlen(e->ua));
        sb_str(out, "}");
    }
    sb_str(out, "]");
}
