// Host tests for chat/api_audit.c (the ring of who asked the API).
// Build and run: gcc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -I chat tests/api_audit_test.c chat/api_audit.c chat/api_proto.c -o build/api_audit_test && build/api_audit_test
#include <stdio.h>
#include <string.h>

#include "api_audit.h"

static int fails, checks;
#define CHECK(c)                                                              \
    do {                                                                      \
        checks++;                                                             \
        if (!(c)) {                                                           \
            fails++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);               \
        }                                                                     \
    } while (0)

static const unsigned char LAN[4] = {192, 168, 1, 7};
static uint32_t lan_ip(void) { uint32_t v; memcpy(&v, LAN, 4); return v; }

static void empty_and_order(void) {
    static ApiAudit a;   // zeroed storage is a valid empty audit
    Sb s; sb_init(&s);
    api_audit_json(&a, &s);
    CHECK(s.p && !strcmp(s.p, "\"requests_seen\":0,\"unauthorized_seen\":0,\"recent_requests\":[]"));
    sb_free(&s);
    api_audit_add(&a, 1234567, lan_ip(), 401, "GET", "/v1/stats", "curl/8");
    api_audit_add(&a, 2000000, lan_ip(), 0, "POST", "/v1/chat/completions", "python-requests/2");
    sb_init(&s);
    api_audit_json(&a, &s);
    CHECK(s.p && !strcmp(s.p,
        "\"requests_seen\":2,\"unauthorized_seen\":1,\"recent_requests\":["
        "{\"t_s\":2.000,\"ip\":\"192.168.1.7\",\"status\":0,\"method\":\"POST\",\"path\":\"/v1/chat/completions\",\"ua\":\"python-requests/2\"},"
        "{\"t_s\":1.234,\"ip\":\"192.168.1.7\",\"status\":401,\"method\":\"GET\",\"path\":\"/v1/stats\",\"ua\":\"curl/8\"}]"));
    sb_free(&s);
}

static void ring_wraps(void) {
    static ApiAudit a;
    char path[16];
    for (int i = 0; i < API_AUDIT_RING + 6; i++) {
        snprintf(path, sizeof(path), "/p%d", i);
        api_audit_add(&a, (uint64_t)i * 1000, lan_ip(), i % 10 == 0 ? 401 : 200, "GET", path, "");
    }
    CHECK(a.count == API_AUDIT_RING && a.total == API_AUDIT_RING + 6);
    CHECK(a.unauthorized == 7);   // i = 0,10,...,60: the ring forgot the oldest entries, the counters did not
    Sb s; sb_init(&s);
    api_audit_json(&a, &s);
    CHECK(s.p && strstr(s.p, "\"recent_requests\":[{\"t_s\":0.069,\"ip\":\"192.168.1.7\",\"status\":200,\"method\":\"GET\",\"path\":\"/p69\""));
    CHECK(strstr(s.p, "\"path\":\"/p6\"") && !strstr(s.p, "\"path\":\"/p5\""));   // oldest kept is p6
    int entries = 0;
    for (const char* q = s.p; (q = strstr(q, "\"t_s\"")); q++) entries++;
    CHECK(entries == API_AUDIT_RING);
    sb_free(&s);
}

static void truncation_and_escaping(void) {
    static ApiAudit a;
    char longp[200], longua[200];
    memset(longp, 'p', sizeof(longp) - 1); longp[sizeof(longp) - 1] = 0;
    memset(longua, 'u', sizeof(longua) - 1); longua[sizeof(longua) - 1] = 0;
    api_audit_add(&a, 5, 0, 200, "OPTIONSXXXXXX", longp, longua);
    CHECK(strlen(a.e[0].method) == sizeof(a.e[0].method) - 1);
    CHECK(strlen(a.e[0].path) == sizeof(a.e[0].path) - 1 && strlen(a.e[0].ua) == sizeof(a.e[0].ua) - 1);
    api_audit_add(&a, 6, 0, 400, NULL, NULL, NULL);   // a read failure: nothing is known of the request
    CHECK(!a.e[1].method[0] && !a.e[1].path[0] && !a.e[1].ua[0]);
    api_audit_add(&a, 7, lan_ip(), 200, "GET", "/x", "ev\"il\\ua\"}],\"x\":[");
    Sb s; sb_init(&s);
    api_audit_json(&a, &s);
    CHECK(s.p && strstr(s.p, "\"ua\":\"ev\\\"il\\\\ua\\\"}],\\\"x\\\":[\"}"));
    CHECK(strstr(s.p, "\"ip\":\"0.0.0.0\""));
    sb_free(&s);
    CHECK(a.total == 3 && a.unauthorized == 0);
}

int main(void) {
    empty_and_order();
    ring_wraps();
    truncation_and_escaping();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
