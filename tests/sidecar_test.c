/* tests/sidecar_test.c -- Parte 1 (2026-11-23): strings de status/op, register/revoke,
 * auth/version/ops/firewall. C99 estricto, sin malloc; Sidecar/Fw nunca en stack. */
#include <stdio.h>
#include <string.h>

#include "sidecar.h"

static int g_checks = 0, g_failed = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* Globales de archivo: NUNCA Sidecar ni Fw en stack. */
static Sidecar g_sc;
static Fw g_fw;
static char g_audit_last[512];
static int g_audit_n;
static int g_disp_calls;                      /* se usa en Parte 2 */
static char g_disp_in[SIDECAR_MAX_PAYLOAD];   /* se usa en Parte 2 */

static int is_zero(const void* p, size_t n)
{
    const unsigned char* b = (const unsigned char*)p;
    size_t i;
    for (i = 0; i < n; i++) {
        if (b[i] != 0u) { return 0; }
    }
    return 1;
}

static void mock_audit(void* ctx, const char* line, size_t len)
{
    size_t n = (len < sizeof(g_audit_last) - 1u) ? len : sizeof(g_audit_last) - 1u;
    (void)ctx;
    CHECK(len > 0u && line[len - 1u] == '\n');
    memcpy(g_audit_last, line, n);
    g_audit_last[n] = '\0';
    g_audit_n++;
}

static SidecarRequest make_req(const char* app, const char* tok, SidecarOp op, uint32_t ver, const char* payload, size_t plen)
{
    SidecarRequest r;
    memset(&r, 0, sizeof(r));
    r.api_version = ver;
    r.app_id = app;
    r.token = tok;
    r.op = op;
    r.payload = payload;
    r.payload_len = plen;
    return r;
}

static void test_strings_register_and_revoke(void)
{
    int s, i;
    SidecarResponse out;
    SidecarRequest req;

    for (s = 0; s >= -11; s--) { CHECK(strcmp(sidecar_status_str(s), "unknown-status") != 0); }
    CHECK(strcmp(sidecar_status_str(-99), "unknown-status") == 0);
    for (i = 0; i <= 4; i++) { CHECK(strcmp(sidecar_op_str((SidecarOp)i), "unknown-op") != 0); }
    CHECK(strcmp(sidecar_op_str((SidecarOp)99), "unknown-op") == 0);

    CHECK(sidecar_init(NULL, &g_fw, NULL, NULL, NULL, NULL) == SCAR_ERR_ARG);
    CHECK(sidecar_init(&g_sc, NULL, NULL, NULL, NULL, NULL) == SCAR_ERR_ARG);
    memset(&g_fw, 0, sizeof(g_fw));
    CHECK(sidecar_init(&g_sc, &g_fw, NULL, NULL, mock_audit, NULL) == SCAR_OK);

    CHECK(sidecar_register_client(&g_sc, "a*b", "p", "tok_secret_123456", 1u << SCAR_OP_PING, 64u, 10u) == SCAR_ERR_ARG);
    CHECK(sidecar_register_client(&g_sc, "a..b", "p", "tok_secret_123456", 1u << SCAR_OP_PING, 64u, 10u) == SCAR_ERR_ARG);
    CHECK(sidecar_register_client(&g_sc, "appx", "p", "short", 1u << SCAR_OP_PING, 64u, 10u) == SCAR_ERR_ARG);
    CHECK(sidecar_register_client(&g_sc, "appx", "p", "tok_secret_123456", 1u << SCAR_OP_PING, 64u, 0u) == SCAR_ERR_ARG);

    for (i = 0; i < (int)SIDECAR_MAX_CLIENTS; i++) {
        char app[SIDECAR_MAX_APP_ID];
        snprintf(app, sizeof(app), "app%d", i);
        CHECK(sidecar_register_client(&g_sc, app, "p", "tok_secret_123456", 1u << SCAR_OP_PING, 64u, 10u) == SCAR_OK);
    }
    CHECK(sidecar_register_client(&g_sc, "app0", "p", "tok_secret_123456", 1u << SCAR_OP_PING, 64u, 10u) == SCAR_ERR_EXISTS);
    CHECK(sidecar_register_client(&g_sc, "app16", "p", "tok_secret_123456", 1u << SCAR_OP_PING, 64u, 10u) == SCAR_ERR_FULL);

    CHECK(sidecar_revoke_client(&g_sc, "app0") == SCAR_OK);
    CHECK(is_zero(g_sc.clients[0].token, SIDECAR_MAX_TOKEN));
    CHECK(sidecar_revoke_client(&g_sc, "app0") == SCAR_ERR_NOT_FOUND);

    req = make_req("app0", "tok_secret_123456", SCAR_OP_PING, SIDECAR_API_VERSION, NULL, 0u);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 1000u, &out) == SCAR_ERR_AUTH);
    CHECK(is_zero(out.body, sizeof(out.body)));
}

static void test_auth_version_ops_and_firewall(void)
{
    SidecarResponse out;
    SidecarRequest req;
    int audit_before;
    const char* pol = "allow alice sidecar mod_a\ndeny bob sidecar *\n";

    memset(&g_fw, 0, sizeof(g_fw));
    CHECK(sidecar_init(&g_sc, &g_fw, NULL, NULL, mock_audit, NULL) == SCAR_OK);
    CHECK(sidecar_register_client(&g_sc, "mod_a", "alice", "tok_alice_12345678", (1u << SCAR_OP_PING) | (1u << SCAR_OP_CAPABILITIES), 64u, 10u) == SCAR_OK);
    CHECK(sidecar_register_client(&g_sc, "mod_b", "bob", "tok_bob_1234567890", (1u << SCAR_OP_PING) | (1u << SCAR_OP_CAPABILITIES) | (1u << SCAR_OP_COMPLETION), 64u, 10u) == SCAR_OK);

    req = make_req("mod_a", "tok_alice_12345678", SCAR_OP_PING, 2u, NULL, 0u);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 2000u, &out) == SCAR_ERR_VERSION);
    CHECK(is_zero(out.body, sizeof(out.body)));

    req = make_req("nope", "tok_alice_12345678", SCAR_OP_PING, SIDECAR_API_VERSION, NULL, 0u);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 2000u, &out) == SCAR_ERR_AUTH);
    CHECK(is_zero(out.body, sizeof(out.body)));

    req = make_req("mod_a", "tok_wrong_12345678", SCAR_OP_PING, SIDECAR_API_VERSION, NULL, 0u);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 2000u, &out) == SCAR_ERR_AUTH);
    CHECK(is_zero(out.body, sizeof(out.body)));

    audit_before = g_audit_n;
    req = make_req("mod_a", "tok_alice_12345678", SCAR_OP_COMPLETION, SIDECAR_API_VERSION, "hi", 2u);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 2000u, &out) == SCAR_ERR_DENIED);
    CHECK(g_audit_n == audit_before);
    CHECK(is_zero(out.body, sizeof(out.body)));

    req = make_req("mod_a", "tok_alice_12345678", SCAR_OP_PING, SIDECAR_API_VERSION, NULL, 0u);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 2000u, &out) == SCAR_ERR_DENIED);
    CHECK(g_audit_n == audit_before + 1);
    CHECK(strstr(g_audit_last, "\"allow\":0") != NULL);
    CHECK(is_zero(out.body, sizeof(out.body)));

    CHECK(fw_load(&g_fw, pol, strlen(pol)) == 0);

    req = make_req("mod_b", "tok_bob_1234567890", SCAR_OP_PING, SIDECAR_API_VERSION, NULL, 0u);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 2000u, &out) == SCAR_ERR_DENIED);
    CHECK(strstr(g_audit_last, "\"allow\":0") != NULL);

    req = make_req("mod_a", "tok_alice_12345678", SCAR_OP_PING, SIDECAR_API_VERSION, NULL, 0u);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 2000u, &out) == SCAR_OK);
    CHECK(strstr(g_audit_last, "\"allow\":1") != NULL);
    CHECK(strstr(out.body, "\"ok\":true") != NULL);

    req = make_req("mod_a", "tok_alice_12345678", SCAR_OP_CAPABILITIES, SIDECAR_API_VERSION, NULL, 0u);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 2000u, &out) == SCAR_OK);
    CHECK(strstr(out.body, "\"ok\":true") != NULL);

    CHECK(sidecar_register_client(&g_sc, "mod_a2", "alice", "tok_a2_1234567890", 1u << SCAR_OP_COMPLETION, 64u, 10u) == SCAR_OK);
    CHECK(fw_load(&g_fw, "allow alice sidecar mod_a2\n", strlen("allow alice sidecar mod_a2\n")) == 0);
    req = make_req("mod_a2", "tok_a2_1234567890", SCAR_OP_COMPLETION, SIDECAR_API_VERSION, "hi", 2u);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 2000u, &out) == SCAR_ERR_ARG);
}

static int g_disp_rc = 0;
static const char* g_disp_reply = "{\"res\":\"ok\"}";
static size_t g_disp_reply_len = 0;
static int g_disp_fill_x = 0;

static int mock_dispatch(void* ctx, const char* principal, const char* app_id,
                         SidecarOp op, const char* safe_payload, size_t payload_len,
                         uint32_t max_tokens, char* out_body, size_t out_cap, size_t* out_len)
{
    size_t n, len;
    (void)ctx; (void)principal; (void)app_id; (void)op; (void)max_tokens;
    n = (payload_len < sizeof(g_disp_in) - 1u) ? payload_len : sizeof(g_disp_in) - 1u;
    memcpy(g_disp_in, safe_payload, n);
    g_disp_in[n] = '\0';
    g_disp_calls++;
    if (g_disp_rc != 0) { return g_disp_rc; }
    if (g_disp_fill_x > 0) {
        if ((size_t)g_disp_fill_x <= out_cap) { memset(out_body, 'X', (size_t)g_disp_fill_x); }
        *out_len = (size_t)g_disp_fill_x;
        return 0;
    }
    len = (g_disp_reply_len > 0u) ? g_disp_reply_len : strlen(g_disp_reply);
    if (len < out_cap) { memcpy(out_body, g_disp_reply, len); }
    *out_len = len;
    return 0;
}

static void test_quota_rate_and_clock(void)
{
    SidecarResponse out;
    SidecarRequest req;
    const char* pol = "allow alice sidecar mod_a\n";

    memset(&g_fw, 0, sizeof(g_fw));
    CHECK(fw_load(&g_fw, pol, strlen(pol)) == 0);
    CHECK(sidecar_init(&g_sc, &g_fw, mock_dispatch, NULL, mock_audit, NULL) == SCAR_OK);
    CHECK(sidecar_register_client(&g_sc, "mod_a", "alice", "tok_alice_12345678",
                                  1u << SCAR_OP_COMPLETION, 32u, 2u) == SCAR_OK);

    req = make_req("mod_a", "tok_alice_12345678", SCAR_OP_COMPLETION, 1u, "hi", 2u);
    req.max_tokens = 33u;
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 1000u, &out) == SCAR_ERR_QUOTA);

    req = make_req("mod_a", "tok_alice_12345678", SCAR_OP_COMPLETION, 1u, "hi", 2u);
    req.max_tokens = 16u;
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 1000u, &out) == SCAR_OK);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 1001u, &out) == SCAR_OK);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 60999u, &out) == SCAR_ERR_RATE);
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 61000u, &out) == SCAR_OK);

    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 60999u, &out) == SCAR_ERR_ARG);

    req = make_req("mod_a", "tok_alice_12345678", SCAR_OP_COMPLETION, 1u, g_disp_in, SIDECAR_MAX_PAYLOAD);
    req.max_tokens = 16u;
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 61000u, &out) == SCAR_ERR_BOUNDS);

    req = make_req("mod_a", "tok_alice_12345678", SCAR_OP_COMPLETION, 1u, "ab\0cd", 5u);
    req.max_tokens = 16u;
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 61001u, &out) == SCAR_ERR_ARG);
}

static void test_redaction_dispatch_and_counters(void)
{
    static char big_x[2040];
    SidecarResponse out;
    SidecarRequest req;
    const char* pol = "allow alice sidecar mod_a\nredact SECRET123\nredact X\n";
    int disp_before;

    memset(big_x, 'X', sizeof(big_x));
    memset(&g_fw, 0, sizeof(g_fw));
    CHECK(fw_load(&g_fw, pol, strlen(pol)) == 0);
    CHECK(sidecar_init(&g_sc, &g_fw, mock_dispatch, NULL, mock_audit, NULL) == SCAR_OK);
    CHECK(sidecar_register_client(&g_sc, "mod_a", "alice", "tok_alice_12345678",
                                  1u << SCAR_OP_COMPLETION, 64u, 10u) == SCAR_OK);

    g_disp_rc = 0;
    g_disp_fill_x = 0;
    g_disp_reply = "reply SECRET123";
    g_disp_reply_len = 0u;
    req = make_req("mod_a", "tok_alice_12345678", SCAR_OP_COMPLETION, 1u, "hi SECRET123", 12u);
    req.max_tokens = 16u;
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 1000u, &out) == SCAR_OK);
    CHECK(strcmp(g_disp_in, "hi [redacted]") == 0);
    CHECK(strcmp(out.body, "reply [redacted]") == 0);
    CHECK(out.body_len == strlen(out.body));

    disp_before = g_disp_calls;
    req = make_req("mod_a", "tok_alice_12345678", SCAR_OP_COMPLETION, 1u, big_x, sizeof(big_x));
    req.max_tokens = 16u;
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 1001u, &out) == SCAR_ERR_REDACT_OVERFLOW);
    CHECK(g_disp_calls == disp_before);
    CHECK(is_zero(out.body, sizeof(out.body)));

    g_disp_fill_x = 2040;
    req = make_req("mod_a", "tok_alice_12345678", SCAR_OP_COMPLETION, 1u, "ok", 2u);
    req.max_tokens = 16u;
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 1002u, &out) == SCAR_ERR_REDACT_OVERFLOW);
    CHECK(is_zero(out.body, sizeof(out.body)));

    g_disp_fill_x = (int)SIDECAR_MAX_REPLY;
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 1003u, &out) == SCAR_ERR_BOUNDS);
    CHECK(is_zero(out.body, sizeof(out.body)));

    g_disp_fill_x = 0;
    g_disp_rc = -1;
    memset(&out, 0xAA, sizeof(out));
    CHECK(sidecar_handle(&g_sc, &req, 1004u, &out) == SCAR_ERR_DENIED);
    CHECK(is_zero(out.body, sizeof(out.body)));

    g_disp_rc = 0;
    CHECK(g_sc.total_ok == 1u);
    CHECK(g_sc.total_denied == 3u);
}

int main(void)
{
    test_strings_register_and_revoke();
    test_auth_version_ops_and_firewall();
    test_quota_rate_and_clock();
    test_redaction_dispatch_and_counters();
    printf("sidecar_test: %d checks, %d failed\n", g_checks, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
