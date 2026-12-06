// Host tests for chat/api_proto.c (the OpenAI-compatible API's protocol part).
// Build and run: gcc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -I chat tests/api_proto_test.c chat/api_proto.c -o build/api_proto_test && build/api_proto_test
#include <stdio.h>
#include <string.h>

#include "api_proto.h"

static int fails, checks;
#define CHECK(c)                                                              \
    do {                                                                      \
        checks++;                                                             \
        if (!(c)) {                                                           \
            fails++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);               \
        }                                                                     \
    } while (0)

static void test_http(void) {
    HttpRequest r;
    const char* post = "POST /v1/chat/completions?x=1 HTTP/1.1\r\nHost: ps4\r\nContent-Type: application/json\r\n"
                       "content-length: 13\r\nAuthorization: Bearer abc\r\n\r\n{\"a\":\"b\"}    ";
    CHECK(api_http_parse(post, strlen(post), &r) == 1);
    CHECK(!strcmp(r.method, "POST"));
    CHECK(!strcmp(r.path, "/v1/chat/completions"));
    CHECK(r.content_length == 13);
    CHECK(r.body_len == 13 && !memcmp(r.body, "{\"a\":\"b\"}    ", 13));
    CHECK(!strcmp(r.auth, "Bearer abc"));
    CHECK(!r.auth_overlong);

    const char* partial = "POST /x HTTP/1.1\r\nContent-Length: 10\r\n\r\nabc";
    CHECK(api_http_parse(partial, strlen(partial), &r) == 0);
    const char* head_only = "GET /v1/models HTTP/1.1\r\nHost: a\r\n";
    CHECK(api_http_parse(head_only, strlen(head_only), &r) == 0);
    const char* get = "GET /v1/models HTTP/1.1\r\nHost: a\r\n\r\n";
    CHECK(api_http_parse(get, strlen(get), &r) == 1);
    CHECK(!strcmp(r.path, "/v1/models") && r.content_length == 0);
    const char* bad = "GET\r\n\r\n";
    CHECK(api_http_parse(bad, strlen(bad), &r) == -1);
    const char* badcl = "POST / HTTP/1.1\r\nContent-Length: nope\r\n\r\n";
    CHECK(api_http_parse(badcl, strlen(badcl), &r) == -1);
    const char* bigcl = "POST / HTTP/1.1\r\nContent-Length: 99999999\r\n\r\n";
    CHECK(api_http_parse(bigcl, strlen(bigcl), &r) == -1);
    // (audit 2026-11-17: the version token is exactly 8 bytes, and Content-Length is digits and nothing else --
    // strtol used to accept "+5" and stop at an embedded NUL)
    const char* version_junk = "GET / HTTP/1.1junk\r\n\r\n";
    CHECK(api_http_parse(version_junk, strlen(version_junk), &r) == -1);
    const char* version_10 = "GET / HTTP/1.0\r\n\r\n";
    CHECK(api_http_parse(version_10, strlen(version_10), &r) == 1);
    const char* plus_cl = "POST / HTTP/1.1\r\nContent-Length: +5\r\n\r\nhello";
    CHECK(api_http_parse(plus_cl, strlen(plus_cl), &r) == -1);
    const char* nul_cl = "POST / HTTP/1.1\r\nContent-Length: 5\r\n\r\nhello";
    CHECK(api_http_parse(nul_cl, strlen(nul_cl), &r) == 1 && r.content_length == 5);
}

// a request with one Authorization header, as a client sends it (so auth and its length are the parser's own)
static int auth_req(HttpRequest* r, const char* with) {
    static char buf[512];
    snprintf(buf, sizeof(buf), "POST / HTTP/1.1\r\nAuthorization: %s\r\nContent-Length: 0\r\n\r\n", with);
    return api_http_parse(buf, strlen(buf), r) == 1;
}

// P0-02: framing the API does not implement is refused, not misread (api_http_parse), and the key check reads
// everything it is given either way (api_ct_eq) without ever accepting a truncated header (api_auth_ok).
static void test_hardening(void) {
    HttpRequest r;
    const char* chunked = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n";
    CHECK(api_http_parse(chunked, strlen(chunked), &r) == -1);
    const char* cls = "POST / HTTP/1.1\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\nhello!";
    CHECK(api_http_parse(cls, strlen(cls), &r) == -1);
    const char* same_twice = "POST / HTTP/1.1\r\nContent-Length: 5\r\nContent-Length: 5\r\n\r\nhello";
    CHECK(api_http_parse(same_twice, strlen(same_twice), &r) == 1 && r.body_len == 5);
    const char* two_auths = "POST / HTTP/1.1\r\nAuthorization: Bearer a\r\nAuthorization: Bearer b\r\n\r\n";
    CHECK(api_http_parse(two_auths, strlen(two_auths), &r) == -1);
    const char* bad_version = "GET / HTTPgarbage\r\n\r\n";
    CHECK(api_http_parse(bad_version, strlen(bad_version), &r) == -1);
    const char* http2 = "GET / HTTP/2.0\r\n\r\n";
    CHECK(api_http_parse(http2, strlen(http2), &r) == -1);

    CHECK(api_ct_eq("abc", 3, "abc", 3));
    CHECK(!api_ct_eq("abc", 3, "abd", 3));
    CHECK(!api_ct_eq("abc", 3, "abc", 2));
    CHECK(!api_ct_eq("abc", 2, "abc", 3));
    CHECK(api_ct_eq("", 0, "", 0));

    CHECK(!api_auth_ok(&r, NULL));
    CHECK(!api_auth_ok(&r, ""));
    // the auth decision on requests built by the parser itself (auth and its length as a client sends them)
    CHECK(auth_req(&r, "Bearer abc"));
    CHECK(api_auth_ok(&r, "abc"));
    CHECK(!api_auth_ok(&r, "abd"));
    CHECK(!api_auth_ok(&r, "ab"));
    CHECK(!api_auth_ok(&r, "abcd"));
    CHECK(auth_req(&r, "bearer abc"));
    CHECK(api_auth_ok(&r, "abc"));
    CHECK(auth_req(&r, "bEaReR abc"));
    CHECK(api_auth_ok(&r, "abc"));
    CHECK(!api_auth_ok(&r, "ABC"));
    CHECK(auth_req(&r, "Basic abc"));
    CHECK(!api_auth_ok(&r, "abc"));
    CHECK(auth_req(&r, ""));
    CHECK(!api_auth_ok(&r, "abc"));

    // an Authorization header that did not fit is refused, even when its first 255 characters are the key
    char big[600] = "POST / HTTP/1.1\r\nAuthorization: Bearer ";
    memset(big + strlen(big), 'k', 299);
    strcpy(big + strlen(big), "\r\nContent-Length: 0\r\n\r\n");
    CHECK(api_http_parse(big, strlen(big), &r) == 1);
    CHECK(r.auth_overlong);
    char key[256];
    memset(key, 'k', 255);
    key[255] = 0;
    CHECK(!api_auth_ok(&r, key));
    CHECK(!api_auth_ok(&r, "whatever"));

    char decoded[API_KEY_MAX + 1];
    CHECK(api_key_parse((const unsigned char*)"abc \r\n", 6, decoded));
    CHECK(!strcmp(decoded, "abc"));
    CHECK(!api_key_parse(NULL, 0, decoded) && !decoded[0]);
    CHECK(!api_key_parse((const unsigned char*)" \r\n", 3, decoded));
    CHECK(!api_key_parse((const unsigned char*)"ab\0cd", 5, decoded));
    CHECK(!api_key_parse((const unsigned char*)"ab cd", 5, decoded));
    CHECK(!api_key_parse((const unsigned char*)"ab\t", 3, decoded));
    CHECK(!api_key_parse((const unsigned char*)"a\xff", 2, decoded));
    unsigned char key_bytes[1025]; memset(key_bytes, 'k', sizeof(key_bytes));
    CHECK(api_key_parse(key_bytes, API_KEY_MAX, decoded));
    char bearer[256]; snprintf(bearer, sizeof(bearer), "Bearer %s", decoded);
    CHECK(auth_req(&r, bearer) && api_auth_ok(&r, decoded));
    CHECK(!api_key_parse(key_bytes, API_KEY_MAX + 1, decoded) && !decoded[0]);
    CHECK(!api_key_parse(key_bytes, sizeof(key_bytes), decoded));
}

static void test_json(void) {
    JNode pool[64];
    const char* doc = "{ \"a\" : [1, 2.5, -3e2, true, false, null], \"s\": \"x\\\"y\\\\\\n\\u00e9\\ud83d\\ude00\" }";
    int root = json_parse(doc, strlen(doc), pool, 64);
    CHECK(root >= 0);
    int a = json_get(pool, root, "a");
    CHECK(a >= 0 && pool[a].type == J_ARR && pool[a].count == 6);
    int c = pool[a].first;
    CHECK(pool[c].type == J_NUM && pool[c].num == 1);
    c = pool[c].next;
    CHECK(pool[c].num == 2.5);
    c = pool[c].next;
    CHECK(pool[c].num == -300);
    c = pool[c].next;
    CHECK(pool[c].type == J_BOOL && pool[c].b == 1);
    int s = json_get(pool, root, "s");
    Sb out;
    sb_init(&out);
    json_str_sb(pool, s, &out);
    CHECK(out.n == strlen("x\"y\\\n\xc3\xa9\xf0\x9f\x98\x80"));
    CHECK(out.p && !memcmp(out.p, "x\"y\\\n\xc3\xa9\xf0\x9f\x98\x80", out.n));
    sb_free(&out);

    CHECK(json_parse("{\"a\":}", 6, pool, 64) == -1);
    CHECK(json_parse("[1,2", 4, pool, 64) == -1);
    CHECK(json_parse("{} x", 4, pool, 64) == -1);
    CHECK(json_parse("[1,2]", 5, pool, 2) == -1);   // pool too small
    CHECK(json_get(pool, root, "missing") == -1);
}

static void test_chat(void) {
    JNode pool[API_MAX_NODES];
    ChatRequest req;
    const char* err = NULL;
    const char* body =
        "{\"model\":\"x\",\"messages\":[{\"role\":\"system\",\"content\":\"Be brief.\"},"
        "{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":\"Hi \"},{\"type\":\"text\",\"text\":\"there\"}]}],"
        "\"temperature\":0.2,\"max_tokens\":64,\"stream\":true,\"seed\":7}";
    CHECK(api_chat_parse(body, strlen(body), pool, API_MAX_NODES, &req, &err) == 0);
    CHECK(req.n_messages == 2 && req.stream == 1 && req.max_tokens == 64 && req.has_seed && req.seed == 7);
    CHECK(req.temperature > 0.19 && req.temperature < 0.21);
    char role[16];
    Sb content;
    sb_init(&content);
    int m = pool[req.messages].first;
    CHECK(api_message(pool, m, role, sizeof(role), &content) == 0 && !strcmp(role, "system"));
    CHECK(content.n == 9 && !memcmp(content.p, "Be brief.", 9));
    sb_free(&content);
    sb_init(&content);
    m = pool[m].next;
    CHECK(api_message(pool, m, role, sizeof(role), &content) == 0 && !strcmp(role, "user"));
    CHECK(content.n == 8 && !memcmp(content.p, "Hi there", 8));
    sb_free(&content);

    const char* defaults = "{\"messages\":[{\"role\":\"user\",\"content\":\"yo\"}]}";
    CHECK(api_chat_parse(defaults, strlen(defaults), pool, API_MAX_NODES, &req, &err) == 0);
    CHECK(req.max_tokens == 512 && req.stream == 0 && !req.has_seed);
    CHECK(req.loop_state == 0 && req.loop_passes == 0);   // no "loop": the request is as before

    // "loop" (P3-13): the parser reads it and never rejects the request for it (the job answers invalid_loop)
    struct { const char* field; int state; unsigned s, e, p; } loops[] = {
        {"{\"start\":12,\"end\":23,\"passes\":2}", 1, 12, 23, 2},
        {"{\"passes\":3,\"end\":0,\"start\":0}", 1, 0, 0, 3},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"extra\":true}", 1, 12, 23, 2},
        {"null", 0, 0, 0, 0},
        {"{}", 2, 0, 0, 0},
        {"{\"start\":12,\"end\":23}", 2, 0, 0, 0},
        {"{\"start\":12,\"end\":23,\"passes\":\"2\"}", 2, 0, 0, 0},
        {"{\"start\":1.5,\"end\":23,\"passes\":2}", 2, 0, 0, 0},
        {"{\"start\":-1,\"end\":23,\"passes\":2}", 2, 0, 0, 0},
        {"{\"start\":12,\"end\":1e12,\"passes\":2}", 2, 0, 0, 0},
        {"[12,23,2]", 2, 0, 0, 0},
        {"true", 2, 0, 0, 0},
    };
    for (size_t i = 0; i < sizeof(loops) / sizeof(loops[0]); i++) {
        char lb[256];
        snprintf(lb, sizeof(lb), "{\"messages\":[{\"role\":\"user\",\"content\":\"yo\"}],\"loop\":%s}", loops[i].field);
        CHECK(api_chat_parse(lb, strlen(lb), pool, API_MAX_NODES, &req, &err) == 0);
        CHECK(req.loop_state == loops[i].state);
        CHECK(req.loop_start == loops[i].s && req.loop_end == loops[i].e && req.loop_passes == loops[i].p);
    }

    // "alpha" inside "loop" (F0b): absent = 1.0; null = absent; a non-number makes the loop malformed (state 2); the range
    // (0 < alpha <= 1) is the job's check (loop_alpha_valid), the parser keeps the number
    struct { const char* field; int state; double alpha; } alphas[] = {
        {"{\"start\":12,\"end\":23,\"passes\":2}", 1, 1.0},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"alpha\":0.5}", 1, 0.5},
        {"{\"alpha\":0.25,\"start\":12,\"end\":23,\"passes\":3}", 1, 0.25},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"alpha\":null}", 1, 1.0},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"alpha\":0}", 1, 0.0},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"alpha\":1.5}", 1, 1.5},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"alpha\":-1}", 1, -1.0},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"alpha\":\"0.5\"}", 2, 0.0},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"alpha\":true}", 2, 0.0},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"alpha\":[0.5]}", 2, 0.0},
    };
    for (size_t i = 0; i < sizeof(alphas) / sizeof(alphas[0]); i++) {
        char lb[256];
        snprintf(lb, sizeof(lb), "{\"messages\":[{\"role\":\"user\",\"content\":\"yo\"}],\"loop\":%s}", alphas[i].field);
        CHECK(api_chat_parse(lb, strlen(lb), pool, API_MAX_NODES, &req, &err) == 0);
        CHECK(req.loop_state == alphas[i].state);
        CHECK(req.loop_alpha == alphas[i].alpha);
    }
    // "euler" inside "loop" (F0c): absent/null/false = 0; true without alpha -> alpha = 1/passes; with alpha it is the step;
    // a non-boolean makes the loop malformed (state 2)
    struct { const char* field; int state; int euler; double alpha; } eulers[] = {
        {"{\"start\":12,\"end\":23,\"passes\":2}", 1, 0, 1.0},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"euler\":null}", 1, 0, 1.0},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"euler\":false}", 1, 0, 1.0},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"euler\":false,\"alpha\":0.5}", 1, 0, 0.5},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"euler\":true}", 1, 1, 0.5},
        {"{\"start\":12,\"end\":23,\"passes\":3,\"euler\":true}", 1, 1, 1.0 / 3.0},
        {"{\"start\":12,\"end\":23,\"passes\":3,\"euler\":true,\"alpha\":null}", 1, 1, 1.0 / 3.0},
        {"{\"start\":12,\"end\":23,\"passes\":1,\"euler\":true}", 1, 1, 1.0},
        {"{\"start\":12,\"end\":23,\"passes\":3,\"euler\":true,\"alpha\":0.25}", 1, 1, 0.25},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"euler\":1}", 2, 0, 0.0},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"euler\":\"true\"}", 2, 0, 0.0},
        {"{\"start\":12,\"end\":23,\"passes\":2,\"euler\":[true]}", 2, 0, 0.0},
    };
    for (size_t i = 0; i < sizeof(eulers) / sizeof(eulers[0]); i++) {
        char lb[256];
        snprintf(lb, sizeof(lb), "{\"messages\":[{\"role\":\"user\",\"content\":\"yo\"}],\"loop\":%s}", eulers[i].field);
        CHECK(api_chat_parse(lb, strlen(lb), pool, API_MAX_NODES, &req, &err) == 0);
        CHECK(req.loop_state == eulers[i].state);
        CHECK(req.loop_euler == eulers[i].euler);
        CHECK(req.loop_alpha == eulers[i].alpha);
    }
    {   // (an infinite number is no JSON number for the parser: the whole body is refused as before)
        const char* inf = "{\"messages\":[{\"role\":\"user\",\"content\":\"yo\"}],\"loop\":{\"start\":12,\"end\":23,\"passes\":2,\"alpha\":1e999}}";
        CHECK(api_chat_parse(inf, strlen(inf), pool, API_MAX_NODES, &req, &err) != 0);
    }

    const char* bad[] = {
        "[]",
        "{\"messages\":[]}",
        "{\"messages\":[1]}",
        "{\"messages\":[{\"role\":\"user\",\"content\":\"a\"}],\"n\":2}",
        "{\"messages\":[{\"role\":\"user\",\"content\":\"a\"}],\"temperature\":3}",
        "{\"messages\":[{\"role\":\"user\",\"content\":\"a\"}],\"max_tokens\":0}",
        "{\"messages\":[{\"role\":\"user\",\"content\":\"a\"}],\"stream\":\"yes\"}",
        "{\"messages\":[{\"role\":\"user\"",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(api_chat_parse(bad[i], strlen(bad[i]), pool, API_MAX_NODES, &req, &err) == -1);
        CHECK(err != NULL);
    }
}

static void test_writers(void) {
    Sb s;
    sb_init(&s);
    api_json_completion(&s, "chatcmpl-1", "Qwen3.5-9B", 1700000000, "Hola \"mundo\"\n", 13, "stop", 5, 4);
    CHECK(s.p && strstr(s.p, "\"content\":\"Hola \\\"mundo\\\"\\n\"") != NULL);
    CHECK(strstr(s.p, "\"total_tokens\":9") != NULL);
    CHECK(strstr(s.p, "\"finish_reason\":\"stop\"") != NULL);
    sb_free(&s);

    sb_init(&s);
    api_json_chunk(&s, "c", "m", 1, "assistant", "", 0, NULL);
    CHECK(!strcmp(s.p, "{\"id\":\"c\",\"object\":\"chat.completion.chunk\",\"created\":1,\"model\":\"m\","
                       "\"choices\":[{\"index\":0,\"delta\":{\"role\":\"assistant\"},\"finish_reason\":null}]}"));
    sb_free(&s);

    sb_init(&s);
    api_json_error(&s, "bad \x01 input", "invalid_request_error", "bad_body");
    CHECK(!strcmp(s.p, "{\"error\":{\"message\":\"bad \\u0001 input\",\"type\":\"invalid_request_error\","
                       "\"code\":\"bad_body\"}}"));
    sb_free(&s);

    sb_init(&s);
    api_json_models(&s, "Qwen3.5-9B", 0);
    CHECK(strstr(s.p, "\"data\":[{\"id\":\"Qwen3.5-9B\",\"object\":\"model\"") != NULL);
    sb_free(&s);
}


static void test_audit_numbers_headers(void) {
    JNode pool[128];
    const char* bad[]={"01","1.","1e","1e+","+1","--1","1e999","[1,01]"};
    for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++) CHECK(json_parse(bad[i],strlen(bad[i]),pool,128)<0);
    const char binary[]={'[','1',0,'9',']'};
    CHECK(json_parse(binary,sizeof(binary),pool,128)<0);
    const char* seeds[]={"0","4294967295","4294967296","5000000000","1e999","-1","0.5","\"bad\""};
    for(int i=0;i<8;i++) {
        char text[256]; ChatRequest req; const char* err=NULL;
        snprintf(text,sizeof(text),"{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"seed\":%s}",seeds[i]);
        int rc=api_chat_parse(text,strlen(text),pool,128,&req,&err);
        CHECK((rc==0)==(i<2)); if(i<2) CHECK(req.has_seed && req.seed==(i ? 4294967295u : 0));
    }
    const char* headers[]={"X: a\rTransfer-Encoding: chunked","X: a\rContent-Length: 50","orphan","Bad\rName: x",": x"};
    for(int i=0;i<5;i++) { char text[256]; HttpRequest req;
        snprintf(text,sizeof(text),"GET / HTTP/1.1\r\n%s\r\n\r\n",headers[i]);
        CHECK(api_http_parse(text,strlen(text),&req)<0);
    }
    HttpRequest req; const char* lf="GET / HTTP/1.1\nX: good\n\n";
    CHECK(api_http_parse(lf,strlen(lf),&req)==1);
}

static void test_agent_api_and_cache(void) {
    JNode pool[API_MAX_NODES];
    ChatRequest req;
    const char* err = NULL;

    // 1. stream_options.include_usage + tools + named tool_choice
    const char* body =
        "{\"messages\":[{\"role\":\"user\",\"content\":\"check stats\"}],"
        "\"stream\":true,\"stream_options\":{\"include_usage\":true},"
        "\"tools\":[{\"type\":\"function\",\"function\":{\"name\":\"telemetry\"}}],"
        "\"tool_choice\":{\"type\":\"function\",\"function\":{\"name\":\"telemetry\"}}}";
    CHECK(api_chat_parse(body, strlen(body), pool, API_MAX_NODES, &req, &err) == 0);
    CHECK(req.stream == 1 && req.include_usage == 1 && req.tools >= 0 && req.n_tools == 1);
    CHECK(req.tool_choice == API_TOOL_CHOICE_NAMED && !strcmp(req.tool_choice_name, "telemetry"));

    // Invalid tools type fails closed
    const char* bad_tools = "{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"tools\":123}";
    CHECK(api_chat_parse(bad_tools, strlen(bad_tools), pool, API_MAX_NODES, &req, &err) == -1);

    // 2. reasoning_content in completion & chunk + usage chunk
    Sb s;
    sb_init(&s);
    api_json_completion_ex(&s, "id1", "Qwen3.5-9B", 1, "thinking...", 11, "42", 2, "stop", 10, 5);
    CHECK(strstr(s.p, "\"reasoning_content\":\"thinking...\"") != NULL);
    CHECK(strstr(s.p, "\"content\":\"42\"") != NULL);
    sb_free(&s);

    sb_init(&s);
    api_json_chunk_ex(&s, "id1", "Qwen3.5-9B", 1, NULL, "step", 4, "", 0, NULL);
    CHECK(strstr(s.p, "\"reasoning_content\":\"step\"") != NULL);
    sb_free(&s);

    sb_init(&s);
    api_json_usage_chunk(&s, "id1", "Qwen3.5-9B", 1, 12, 8);
    CHECK(strstr(s.p, "\"choices\":[]") != NULL && strstr(s.p, "\"total_tokens\":20") != NULL);
    sb_free(&s);

    // 3. Qwen3.5 XML & JSON tool call extraction
    const char* xml_reply =
        "Let me check.\n<tool_call>\n<function=console_telemetry>\n<parameter=section>memory</parameter>\n</function>\n</tool_call>";
    ApiToolCall calls[4];
    size_t clean_len = 0;
    int nc = api_extract_tool_calls(xml_reply, strlen(xml_reply), calls, 4, &clean_len);
    CHECK(nc == 1 && clean_len == 14);
    CHECK(!strcmp(calls[0].name, "console_telemetry"));
    CHECK(!strcmp(calls[0].args, "{\"section\":\"memory\"}"));

    const char* json_reply = "<tool_call>{\"name\":\"calculator\",\"arguments\":{\"expr\":\"2+2\"}}</tool_call>";
    nc = api_extract_tool_calls(json_reply, strlen(json_reply), calls, 4, &clean_len);
    CHECK(nc == 1 && clean_len == 0);
    CHECK(!strcmp(calls[0].name, "calculator"));
    CHECK(strstr(calls[0].args, "\"expr\":\"2+2\"") != NULL);

    // 4. 2-slot prompt prefix cache hit + LRU eviction
    ApiPromptCache cache;
    api_prompt_cache_init(&cache);
    uint32_t p1[] = {10, 20, 30, 40, 50};
    uint32_t p2[] = {99, 88, 77};
    uint32_t p3[] = {10, 20, 30, 99};
    api_prompt_cache_store(&cache, p1, 5);
    api_prompt_cache_store(&cache, p2, 3);
    int slot = -1;
    CHECK(api_prompt_cache_match(&cache, p3, 4, &slot) == 3 && slot == 0);
    // p1 (slot 0) is now MRU; storing disjoint p4 evicts slot 1 (p2)
    uint32_t p4[] = {7, 8, 9};
    api_prompt_cache_store(&cache, p4, 3);
    CHECK(api_prompt_cache_match(&cache, p1, 5, &slot) == 5);
    CHECK(api_prompt_cache_match(&cache, p2, 3, &slot) == 0);

    // 5. psychoastronaut schema types (string, array, anyOf) & Luckydynasty endpoint-alias rejection
    const char* schema_ok =
        "{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],"
        "\"tools\":[{\"type\":\"function\",\"function\":{\"name\":\"f\",\"parameters\":"
        "{\"anyOf\":[{\"type\":[\"string\",\"null\"]},{\"type\":\"integer\"}]}}}]}";
    CHECK(api_chat_parse(schema_ok, strlen(schema_ok), pool, API_MAX_NODES, &req, &err) == 0);
    const char* schema_bad =
        "{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],"
        "\"tools\":[{\"type\":\"function\",\"function\":{\"name\":\"f\",\"parameters\":{\"type\":\"bogus\"}}}]}";
    CHECK(api_chat_parse(schema_bad, strlen(schema_bad), pool, API_MAX_NODES, &req, &err) == -1);

    sb_init(&s);
    api_json_completion_tools(&s, "id2", "Qwen3.5-9B", 1, "r", 1, "ok", 2, calls, 1, 10, 4);
    CHECK(strstr(s.p, "\"finish_reason\":\"tool_calls\"") != NULL);
    CHECK(strstr(s.p, "\"tool_calls\":[{\"id\":\"call_0\"") != NULL);
    sb_free(&s);

    // P2-03: api_tools_prompt_sb across auto / required / named / none
    const char* tp_req =
        "{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],"
        "\"tools\":[{\"type\":\"function\",\"function\":{\"name\":\"lora_status\",\"parameters\":{\"type\":\"object\"}}}],"
        "\"tool_choice\":\"required\"}";
    CHECK(api_chat_parse(tp_req, strlen(tp_req), pool, API_MAX_NODES, &req, &err) == 0);
    sb_init(&s);
    CHECK(api_tools_prompt_sb(pool, &req, &s) == 0);
    CHECK(strstr(s.p, "<tools>") != NULL && strstr(s.p, "\"lora_status\"") != NULL);
    CHECK(strstr(s.p, "You MUST call at least one tool from <tools>.") != NULL);
    sb_free(&s);

    const char* tp_named =
        "{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],"
        "\"tools\":[{\"type\":\"function\",\"function\":{\"name\":\"lora_status\"}}],"
        "\"tool_choice\":{\"type\":\"function\",\"function\":{\"name\":\"lora_status\"}}}";
    CHECK(api_chat_parse(tp_named, strlen(tp_named), pool, API_MAX_NODES, &req, &err) == 0);
    sb_init(&s);
    CHECK(api_tools_prompt_sb(pool, &req, &s) == 0);
    CHECK(strstr(s.p, "You MUST call the function \"lora_status\".") != NULL);
    sb_free(&s);

    const char* tp_none =
        "{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],"
        "\"tools\":[{\"type\":\"function\",\"function\":{\"name\":\"lora_status\"}}],"
        "\"tool_choice\":\"none\"}";
    CHECK(api_chat_parse(tp_none, strlen(tp_none), pool, API_MAX_NODES, &req, &err) == 0);
    sb_init(&s);
    CHECK(api_tools_prompt_sb(pool, &req, &s) == 0 && s.n == 0);
    sb_free(&s);

    HttpRequest alias_req;
    const char* alias1 = "GET /v1/../v1/models HTTP/1.1\r\nHost: x\r\n\r\n";
    const char* alias2 = "GET //v1/models HTTP/1.1\r\nHost: x\r\n\r\n";
    const char* alias3 = "GET /v1\\models HTTP/1.1\r\nHost: x\r\n\r\n";
    CHECK(api_http_parse(alias1, strlen(alias1), &alias_req) == -1);
    CHECK(api_http_parse(alias2, strlen(alias2), &alias_req) == -1);
    CHECK(api_http_parse(alias3, strlen(alias3), &alias_req) == -1);
}

static void test_user_agent(void) {
    HttpRequest r;
    const char* a = "GET /v1/stats HTTP/1.1\r\nuser-AGENT: curl/8.5.0\r\nHost: x\r\n\r\n";
    CHECK(api_http_parse(a, strlen(a), &r) == 1 && !strcmp(r.user_agent, "curl/8.5.0"));
    const char* none = "GET /health HTTP/1.1\r\nHost: x\r\n\r\n";
    CHECK(api_http_parse(none, strlen(none), &r) == 1 && r.user_agent[0] == 0);
    // a repeated User-Agent is not malformed: the first one stays
    const char* dup = "GET /health HTTP/1.1\r\nUser-Agent: first\r\nUser-Agent: second\r\n\r\n";
    CHECK(api_http_parse(dup, strlen(dup), &r) == 1 && !strcmp(r.user_agent, "first"));
    // too long: cut to fit with the NUL, and the headers after it still parse
    char big[400];
    strcpy(big, "GET /health HTTP/1.1\r\nUser-Agent: ");
    size_t n = strlen(big);
    memset(big + n, 'u', 200);
    strcpy(big + n + 200, "\r\nAuthorization: Bearer k\r\n\r\n");
    CHECK(api_http_parse(big, strlen(big), &r) == 1);
    CHECK(strlen(r.user_agent) == sizeof(r.user_agent) - 1 && r.user_agent[0] == 'u');
    CHECK(!strcmp(r.auth, "Bearer k"));
    // anything outside 0x20..0x7e (tab inside, UTF-8, DEL) becomes '?'
    const char* odd = "GET /health HTTP/1.1\r\nUser-Agent: a\tb\xc3\xa9\x7f\"c\r\n\r\n";
    CHECK(api_http_parse(odd, strlen(odd), &r) == 1 && !strcmp(r.user_agent, "a?b???\"c"));
}

int main(void) {
    test_user_agent();
    test_audit_numbers_headers();
    test_http();
    test_hardening();
    test_json();
    test_chat();
    test_writers();
    test_agent_api_and_cache();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
