// P2-03 (PR-12, paso 2.3): tests del runtime determinista de herramientas, compuerta por firewall (fail-closed).
// Build: zig cc -std=c99 -Wall -Wextra -Werror -g -I chat chat/tool_runtime.c chat/firewall.c chat/api_proto.c
//        tests/tool_runtime_test.c -o build/hardware-s060/p2-03/tool_runtime_test.exe
#include <stdio.h>
#include <string.h>

#include "tool_runtime.h"

// ---- harness --------------------------------------------------------------------------------------------------------
static int g_checks;
static int g_failed;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            g_failed++;                                                                                                \
            printf("FAIL %d: %s\n", __LINE__, #cond);                                                                  \
        }                                                                                                              \
    } while (0)

// ---- globals under test (never on the stack) ------------------------------------------------------------------------
static ToolRuntime g_rt;
static Fw g_fw;

// ---- mock audit -----------------------------------------------------------------------------------------------------
typedef struct {
    int lines;
    char last[1024];
} Audit;

static Audit g_audit;

static void mock_audit(void* ctx, const char* json_line, size_t len) {
    Audit* a = (Audit*)ctx;
    CHECK(a == &g_audit);
    CHECK(json_line != NULL);
    CHECK(len > 0);
    CHECK(json_line[len - 1] == '\n');
    size_t n = len < sizeof a->last ? len : sizeof a->last - 1;
    memcpy(a->last, json_line, n);
    a->last[n] = '\0';
    CHECK(strstr(a->last, "allow") != NULL);
    a->lines++;
}

static void check_last_audit(int allow) {
    CHECK(g_audit.lines > 0);
    size_t n = strlen(g_audit.last);
    CHECK(n > 0);
    CHECK(g_audit.last[n - 1] == '\n');
    CHECK(strstr(g_audit.last, allow ? "\"allow\":1" : "\"allow\":0") != NULL);
}

// ---- mock handlers --------------------------------------------------------------------------------------------------
static int g_echo_calls;
static int g_secret_calls;
static int g_fail_calls;
static char g_last_args[TOOL_MAX_ARGS + 1];
static char g_secret_payload[64];
static size_t g_secret_payload_len; // 0: use strlen(g_secret_payload)

static int echo_handler(void* ctx, const char* principal, const char* target, const char* args_json, char* out_buf,
                        size_t out_cap, size_t* out_len) {
    (void)ctx;
    (void)principal;
    g_echo_calls++;
    snprintf(g_last_args, sizeof g_last_args, "%s", args_json != NULL ? args_json : "");
    static char tmp[TOOL_MAX_ARGS + 128];
    int n = snprintf(tmp, sizeof tmp, "eq=%s|t=%s", args_json != NULL ? args_json : "",
                     target != NULL ? target : "");
    if (n < 0)
        return -1;
    size_t need = (size_t)n;
    *out_len = need;
    if (need + 1 > out_cap) {
        // copy what fits (no terminator); the runtime must reject out_len >= out_cap fail-closed
        size_t c = out_cap < sizeof tmp ? out_cap : sizeof tmp;
        memcpy(out_buf, tmp, c);
        return 0;
    }
    memcpy(out_buf, tmp, need + 1);
    return 0;
}

static int secret_handler(void* ctx, const char* principal, const char* target, const char* args_json, char* out_buf,
                          size_t out_cap, size_t* out_len) {
    (void)ctx;
    (void)principal;
    (void)target;
    (void)args_json;
    g_secret_calls++;
    size_t n = g_secret_payload_len > 0 ? g_secret_payload_len : strlen(g_secret_payload);
    if (n > out_cap)
        n = out_cap;
    memcpy(out_buf, g_secret_payload, n);
    if (n < out_cap)
        out_buf[n] = '\0';
    *out_len = n;
    return 0;
}

static int fail_handler(void* ctx, const char* principal, const char* target, const char* args_json, char* out_buf,
                        size_t out_cap, size_t* out_len) {
    (void)ctx;
    (void)principal;
    (void)target;
    (void)args_json;
    (void)out_buf;
    (void)out_cap;
    (void)out_len;
    g_fail_calls++;
    return -1;
}

// ---- helpers --------------------------------------------------------------------------------------------------------
static void init_rt(const char* policy_text) {
    memset(&g_audit, 0, sizeof g_audit);
    memset(&g_fw, 0, sizeof g_fw);
    memset(&g_rt, 0, sizeof g_rt);
    g_echo_calls = 0;
    g_secret_calls = 0;
    g_fail_calls = 0;
    g_last_args[0] = '\0';
    g_secret_payload[0] = '\0';
    g_secret_payload_len = 0;
    if (policy_text != NULL)
        CHECK(fw_load(&g_fw, policy_text, strlen(policy_text)) == 0);
    CHECK(tool_rt_init(&g_rt, &g_fw, mock_audit, &g_audit) == TOOL_OK);
}

static int do_invoke(const char* principal, int auth, const char* tool, const char* args, size_t args_len, int confirm,
                     char* out, size_t cap, ToolCallResult* res) {
    ToolCaller caller;
    ToolCallReq req;
    memset(&caller, 0, sizeof caller);
    snprintf(caller.principal, sizeof caller.principal, "%s", principal);
    caller.authenticated = auth;
    memset(&req, 0, sizeof req);
    req.tool_name = tool;
    req.target = "t1";
    req.args_json = args;
    req.args_len = args_len;
    req.confirm_granted = confirm;
    memset(res, 0, sizeof *res);
    return tool_rt_invoke(&g_rt, &caller, &req, out, cap, res);
}

// ---- tests ----------------------------------------------------------------------------------------------------------
static void test_status_and_register_validation(void) {
    printf("== test_status_and_register_validation\n");
    const char* known[12];
    const char* unknown = tool_status_str(-99);
    CHECK(unknown != NULL);
    for (int i = 0; i < 12; i++) {
        known[i] = tool_status_str(-i);
        CHECK(known[i] != NULL);
        CHECK(strcmp(known[i], unknown) != 0);
    }
    for (int i = 0; i < 12; i++)
        for (int j = i + 1; j < 12; j++)
            CHECK(strcmp(known[i], known[j]) != 0);
    CHECK(strcmp(tool_status_str(-12), unknown) == 0);

    init_rt(NULL);
    ToolSpec spec;
    memset(&spec, 0, sizeof spec);
    spec.name = "echo";
    spec.handler = echo_handler;
    CHECK(tool_rt_register(NULL, &spec) == TOOL_ERR_ARG);
    CHECK(tool_rt_register(&g_rt, NULL) == TOOL_ERR_ARG);
    spec.handler = NULL;
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_ERR_ARG);
    spec.handler = echo_handler;
    spec.name = "";
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_ERR_ARG);
    spec.name = "to*ol";
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_ERR_ARG);
    spec.name = "to ol";
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_ERR_ARG);
    spec.name = "Tool";
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_ERR_ARG);

    spec.name = "echo";
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_OK);
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_ERR_EXISTS);
    char nm[16];
    int filled = 1;
    for (int i = 0; filled < (int)TOOL_MAX_TOOLS; i++) {
        snprintf(nm, sizeof nm, "t%d", i);
        spec.name = nm;
        CHECK(tool_rt_register(&g_rt, &spec) == TOOL_OK);
        filled++;
    }
    spec.name = "overflow1";
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_ERR_FULL);
}

static void test_default_deny_auth_and_firewall(void) {
    printf("== test_default_deny_auth_and_firewall\n");
    static char out[TOOL_MAX_OUTPUT];
    ToolCallResult res;
    ToolSpec spec;

    // without a loaded policy everything is denied, but audited
    init_rt(NULL);
    memset(&spec, 0, sizeof spec);
    spec.name = "echo";
    spec.handler = echo_handler;
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_OK);
    memset(out, 'X', sizeof out);
    CHECK(do_invoke("alice", 1, "echo", "{}", 2, 1, out, sizeof out, &res) == TOOL_ERR_DENIED);
    CHECK(g_echo_calls == 0);
    CHECK(g_audit.lines == 1);
    CHECK(g_rt.total_denied == 1);
    CHECK(g_rt.total_allowed == 0);
    check_last_audit(0);

    // policy: allow alice tool:echo * 2 / deny * tool:secret * / redact s3
    init_rt("allow alice tool:echo * 2\ndeny * tool:secret *\nredact s3\n");
    memset(&spec, 0, sizeof spec);
    spec.name = "echo";
    spec.handler = echo_handler;
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_OK);
    spec.name = "secret";
    spec.handler = secret_handler;
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_OK);

    // unauthenticated caller: no audit, no handler
    CHECK(do_invoke("alice", 0, "echo", "{}", 2, 1, out, sizeof out, &res) == TOOL_ERR_AUTH);
    CHECK(g_echo_calls == 0);
    CHECK(g_audit.lines == 0);
    // the wildcard principal is not a real caller
    CHECK(do_invoke("*", 1, "echo", "{}", 2, 1, out, sizeof out, &res) == TOOL_ERR_AUTH);
    CHECK(g_echo_calls == 0);
    CHECK(g_audit.lines == 0);
    // unregistered tool
    CHECK(do_invoke("alice", 1, "nope", "{}", 2, 1, out, sizeof out, &res) == TOOL_ERR_NOT_FOUND);
    // bob is not in the policy
    int a0 = g_audit.lines;
    CHECK(do_invoke("bob", 1, "echo", "{}", 2, 1, out, sizeof out, &res) == TOOL_ERR_DENIED);
    CHECK(g_echo_calls == 0);
    CHECK(g_audit.lines == a0 + 1);
    check_last_audit(0);
    // alice may not call secret (deny rule)
    a0 = g_audit.lines;
    CHECK(do_invoke("alice", 1, "secret", "{}", 2, 1, out, sizeof out, &res) == TOOL_ERR_DENIED);
    CHECK(g_secret_calls == 0);
    CHECK(g_audit.lines == a0 + 1);
    check_last_audit(0);
    // alice calls echo twice: quota 2/day
    CHECK(do_invoke("alice", 1, "echo", "{}", 2, 1, out, sizeof out, &res) == TOOL_OK);
    CHECK(do_invoke("alice", 1, "echo", "{}", 2, 1, out, sizeof out, &res) == TOOL_OK);
    CHECK(g_echo_calls == 2);
    CHECK(g_rt.total_allowed == 2);
    CHECK(g_rt.total_executed == 2);
    check_last_audit(1);
    // the 3rd call is stopped by the firewall's daily quota
    a0 = g_audit.lines;
    CHECK(do_invoke("alice", 1, "echo", "{}", 2, 1, out, sizeof out, &res) == TOOL_ERR_DENIED);
    CHECK(g_echo_calls == 2);
    CHECK(g_audit.lines == a0 + 1);
    check_last_audit(0);
    CHECK(g_rt.total_allowed == 2);
}

static void test_confirm_quota_and_exec_errors(void) {
    printf("== test_confirm_quota_and_exec_errors\n");
    static char out[TOOL_MAX_OUTPUT];
    ToolCallResult res;
    init_rt("allow alice tool:* *\n");
    ToolSpec spec;
    memset(&spec, 0, sizeof spec);
    spec.name = "danger";
    spec.handler = echo_handler;
    spec.requires_confirm = 1;
    spec.max_calls = 2;
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_OK);
    spec.name = "failtool";
    spec.handler = fail_handler;
    spec.requires_confirm = 0;
    spec.max_calls = 0;
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_OK);

    // without confirmation it never reaches the handler
    memset(out, 'X', sizeof out);
    CHECK(do_invoke("alice", 1, "danger", "{}", 2, 0, out, sizeof out, &res) == TOOL_ERR_CONFIRM_REQUIRED);
    CHECK(g_echo_calls == 0);
    // two confirmed calls spend the tool's quota
    CHECK(do_invoke("alice", 1, "danger", "{}", 2, 1, out, sizeof out, &res) == TOOL_OK);
    CHECK(do_invoke("alice", 1, "danger", "{}", 2, 1, out, sizeof out, &res) == TOOL_OK);
    CHECK(g_echo_calls == 2);
    CHECK(g_rt.total_executed == 2);
    // the 3rd confirmed call hits the tool quota
    CHECK(do_invoke("alice", 1, "danger", "{}", 2, 1, out, sizeof out, &res) == TOOL_ERR_QUOTA);
    CHECK(g_echo_calls == 2);
    // a failing handler is TOOL_ERR_EXEC, out is cleared, executed does not climb
    memset(out, 'X', sizeof out);
    CHECK(do_invoke("alice", 1, "failtool", "{}", 2, 1, out, sizeof out, &res) == TOOL_ERR_EXEC);
    CHECK(out[0] == 0);
    CHECK(g_fail_calls == 1);
    CHECK(g_rt.total_executed == 2);
}

static void test_fail_closed_redaction_in_and_out(void) {
    printf("== test_fail_closed_redaction_in_and_out\n");
    static char out[TOOL_MAX_OUTPUT];
    static char big[TOOL_MAX_ARGS];
    ToolCallResult res;
    init_rt("allow alice tool:* *\nredact s3\n");
    ToolSpec spec;
    memset(&spec, 0, sizeof spec);
    spec.name = "echo";
    spec.handler = echo_handler;
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_OK);
    spec.name = "secret";
    spec.handler = secret_handler;
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_OK);
    spec.name = "failtool";
    spec.handler = fail_handler;
    CHECK(tool_rt_register(&g_rt, &spec) == TOOL_OK);

    // input redaction, clean path: the handler sees the redacted args, the echo reflects it
    memset(out, 'X', sizeof out);
    CHECK(do_invoke("alice", 1, "echo", "abc-s3-xyz", 10, 1, out, sizeof out, &res) == TOOL_OK);
    CHECK(strcmp(g_last_args, "abc-[redacted]-xyz") == 0);
    CHECK(strstr(out, "eq=abc-[redacted]-xyz|t=t1") != NULL);
    CHECK(strstr(out, "s3") == NULL);
    CHECK(res.out_len == strlen(out));

    // input redaction overflow: TOOL_MAX_ARGS - 3 bytes packed with the s3 pattern
    memset(big, 'a', sizeof big);
    big[sizeof big - 1] = '\0';
    for (size_t i = 0; i + 2 <= TOOL_MAX_ARGS - 3; i += 8) {
        big[i] = 's';
        big[i + 1] = '3';
    }
    memset(out, 'X', sizeof out);
    int calls0 = g_echo_calls;
    CHECK(do_invoke("alice", 1, "echo", big, TOOL_MAX_ARGS - 3, 1, out, sizeof out, &res) == TOOL_ERR_REDACT_OVERFLOW);
    CHECK(g_echo_calls == calls0); // the truncated secret never reached the handler

    // output redaction, clean path
    snprintf(g_secret_payload, sizeof g_secret_payload, "secret_val=tok-s3-val");
    g_secret_payload_len = 0;
    memset(out, 'X', sizeof out);
    CHECK(do_invoke("alice", 1, "secret", "{}", 2, 1, out, 64, &res) == TOOL_OK);
    CHECK(strstr(out, "secret_val=tok-[redacted]-val") != NULL);
    CHECK(strstr(out, "s3") == NULL);
    CHECK(res.out_len == strlen(out));

    // output redaction overflow: 12 raw bytes with s3, cap 16 -> the whole out_buf comes back zeroed
    snprintf(g_secret_payload, sizeof g_secret_payload, "secret_s3val");
    g_secret_payload_len = 12;
    memset(out, 'Z', 16);
    CHECK(do_invoke("alice", 1, "secret", "{}", 2, 1, out, 16, &res) == TOOL_ERR_REDACT_OVERFLOW);
    for (size_t i = 0; i < 16; i++)
        CHECK(out[i] == 0); // no unredacted byte ever leaks

    // handler overflow: the reported length does not fit -> BOUNDS, out cleared
    char longargs[64];
    memset(longargs, 'a', sizeof longargs - 1);
    longargs[sizeof longargs - 1] = '\0';
    memset(out, 'Q', 64);
    CHECK(do_invoke("alice", 1, "echo", longargs, 63, 1, out, 16, &res) == TOOL_ERR_BOUNDS);
    CHECK(out[0] == 0);

    // handler failure -> EXEC, out cleared
    memset(out, 'X', sizeof out);
    CHECK(do_invoke("alice", 1, "failtool", "{}", 2, 1, out, sizeof out, &res) == TOOL_ERR_EXEC);
    CHECK(out[0] == 0);
}

int main(void) {
    test_status_and_register_validation();
    test_default_deny_auth_and_firewall();
    test_confirm_quota_and_exec_errors();
    test_fail_closed_redaction_in_and_out();
    printf("checks=%d failed=%d\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
