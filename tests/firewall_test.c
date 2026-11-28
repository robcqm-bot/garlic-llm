// Host tests for chat/firewall.c (the semantic firewall, P0-03): the deterministic, default-deny gate every
// outbound capability must go through, with its audit line.
// Build and run: gcc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -I chat tests/firewall_test.c chat/firewall.c chat/api_proto.c -o build/firewall_test && build/firewall_test
#include <stdio.h>
#include <string.h>

#include "firewall.h"

static int fails, checks;
#define CHECK(c)                                                              \
    do {                                                                      \
        checks++;                                                             \
        if (!(c)) {                                                           \
            fails++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);               \
        }                                                                     \
    } while (0)

static double fake_clock(void) {
    static double t;
    return t += 1.0;
}

static int contains(const char* hay, const char* needle) { return strstr(hay, needle) != NULL; }

static void test_load(void) {
    Fw fw;
    static const char* policy =
        "# Garlic's firewall\n"
        "\n"
        "allow *              egress-lan   *\n"
        "deny  *              egress-wan   *\n"
        "allow alexa          tool:volume  *            50\n"
        "allow *              tool:volume  speaker-*\n"
        "redact 192.168.1.5\n";
    CHECK(fw_load(&fw, policy, strlen(policy)) == 0);
    CHECK(fw.loaded && fw.nrules == 4 && fw.nredact == 1);
    CHECK(fw.rule[0].line == 3 && fw.rule[1].line == 4 && fw.rule[2].line == 5);
    CHECK(fw.rule[2].quota == 50 && fw.rule[0].quota == 0);
    CHECK(!strcmp(fw.rule[3].target, "speaker-*"));
    CHECK(!strcmp(fw.redact[0].pattern, "192.168.1.5"));

    // an empty policy loads fine: it allows nothing, and every call gets the default deny
    CHECK(fw_load(&fw, "# only comments\n\n", strlen("# only comments\n\n")) == 0 && fw.loaded && fw.nrules == 0);

    // a policy written the way a PC editor writes it (CRLF endings, blanks after the last field, no newline at
    // the end) loads the same as one written with bare LF
    CHECK(fw_load(&fw, "allow * api *\r\ndeny * egress-wan *\r\n", strlen("allow * api *\r\ndeny * egress-wan *\r\n")) == 0 && fw.nrules == 2);
    CHECK(fw_load(&fw, "allow * api * 10 \n", strlen("allow * api * 10 \n")) == 0 && fw.nrules == 1 && fw.rule[0].quota == 10);
    CHECK(fw_load(&fw, "allow * api *", strlen("allow * api *")) == 0 && fw.nrules == 1);   // (no trailing newline: still a whole line)

    // the fixed ceilings refuse the policy, they do not silently drop the rest
    char many[8192];
    many[0] = 0;
    for (int i = 0; i < 65; i++) snprintf(many + strlen(many), 32, "allow * api t%d\n", i);
    CHECK(fw_load(&fw, many, strlen(many)) == -1 && contains(fw.error, "over 64 rules"));
    char reds[2048];
    reds[0] = 0;
    for (int i = 0; i < 17; i++) snprintf(reds + strlen(reds), 32, "redact p%02d\n", i);
    CHECK(fw_load(&fw, reds, strlen(reds)) == -1 && contains(fw.error, "over 16 redact"));
    char longfield[160];
    strcpy(longfield, "allow ");
    memset(longfield + 6, 't', 100);   // (a user of 100 bytes: over the 95 a field keeps)
    longfield[106] = 0;
    CHECK(fw_load(&fw, longfield, strlen(longfield)) == -1 && contains(fw.error, "too long"));

    // any broken line refuses the whole policy (fail-closed), with the line in the error
    static const char* bad[] = {
        "grant * api *\n",                                    // unknown keyword
        "allow * api\n",                                      // a field short
        "allow * shutdown *\n",                               // unknown capability
        "allow * tool: *\n",                                  // tool: without a name
        "allow * api * extra words\n",                        // trailing fields on an unlimited allow
        "allow * api * 0\n",                                  // quota 0
        "allow * api * -3\n",                                 // quota negative
        "allow * api * abc\n",                                // quota not a number
        "deny * api * 5\n",                                   // deny with a quota
        "deny * api *\nextra\n",                              // unknown keyword after a fine one
        "allow * api a*b*c\n",                                // two stars in a target
        "redact *\n",                                         // a redact pattern is literal
        "redact\n",                                           // redact without a pattern
        "allow\n",                                            // allow without anything
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(fw_load(&fw, bad[i], strlen(bad[i])) == -1 && fw.error[0] && !fw.loaded);
    CHECK(fw_load(&fw, "allow *  api *\n", strlen("allow *  api *\n")) == 0 && fw.nrules == 1);   // (blanks separate tokens: valid)
}

static void test_decisions(void) {
    Fw fw;
    static const char* policy =
        "allow *                        egress-lan    *\n"
        "deny  alexa                    python-net    *\n"
        "allow *                        python-net    speaker-*\n"
        "allow *                        tool:volume   *\n"
        "allow *                        tool:quota    *            2\n";
    CHECK(fw_load(&fw, policy, strlen(policy)) == 0);

    // default deny: no rule covers it
    FwDecision d = fw_check(&fw, "alexa", "egress-wan", "https://x.example");
    CHECK(!d.allow && d.rule == -1 && contains(d.reason, "no rule allowed it"));

    // first match wins: alexa's blanket python-net deny beats the speaker-* allow that follows
    d = fw_check(&fw, "alexa", "python-net", "speaker-1");
    CHECK(!d.allow && d.rule == 2 && contains(d.reason, "line 2"));
    // another user takes the allow the deny blocked
    d = fw_check(&fw, "sofia", "python-net", "speaker-1");
    CHECK(d.allow && d.rule == 3);

    // wildcards: a lone * matches anything; a trailing * matches a prefix
    d = fw_check(&fw, "alexa", "egress-lan", "192.168.1.44");
    CHECK(d.allow && d.rule == 1);
    d = fw_check(&fw, "sofia", "tool:volume", "speaker-kitchen");
    CHECK(d.allow && d.rule == 4);
    // sofia's python-net has only speaker-* allowed: a target without the prefix falls to the default deny
    d = fw_check(&fw, "sofia", "python-net", "tv");
    CHECK(!d.allow && d.rule == -1 && contains(d.reason, "no rule allowed it"));

    // the quota rule spends, then refuses with its own reason, and it recovers for no one
    d = fw_check(&fw, "sofia", "tool:quota", "*");
    CHECK(d.allow && d.rule == 5);
    d = fw_check(&fw, "alexa", "tool:quota", "*");
    CHECK(d.allow && d.rule == 5);
    d = fw_check(&fw, "sofia", "tool:quota", "*");
    CHECK(!d.allow && d.rule == 5 && contains(d.reason, "quota is spent"));
    // an unlimited rule keeps answering after another rule's quota is spent
    d = fw_check(&fw, "sofia", "tool:volume", "speaker-1");
    CHECK(d.allow && d.rule == 4);

    // determinism: the same inputs give the same decision, a thousand times over (unlimited rules)
    int same = 1;
    for (int i = 0; i < 1000; i++) {
        FwDecision e = fw_check(&fw, "sofia", "tool:volume", "speaker-1");
        same &= e.allow && e.rule == 4 && !strcmp(e.reason, "line 4");
    }
    CHECK(same);

    // no policy loaded: everything is denied, before fw_load is even tried
    Fw empty = {0};
    d = fw_check(&empty, "sofia", "api", "*");
    CHECK(!d.allow && d.rule == -1 && contains(d.reason, "no policy loaded"));

    // a specific user does not match another's name, and * matches both
    CHECK(fw_load(&fw, "allow alexa api *\n", strlen("allow alexa api *\n")) == 0);
    CHECK(fw_check(&fw, "alexa", "api", "*").allow);
    CHECK(!fw_check(&fw, "sofia", "api", "*").allow);
}

static void test_redact(void) {
    Fw fw;
    CHECK(fw_load(&fw, "redact 192.168.1.5\nredact leo@garlicllm.dev\n", strlen("redact 192.168.1.5\nredact leo@garlicllm.dev\n")) == 0);
    char text[256];
    // every occurrence goes, and the buffer ends NUL-terminated at the new length
    strcpy(text, "from 192.168.1.5 to 192.168.1.5 signed leo@garlicllm.dev");
    size_t n = fw_redact(&fw, text, strlen(text), sizeof(text));
    text[n] = 0;
    CHECK(!strcmp(text, "from [redacted] to [redacted] signed [redacted]"));
    CHECK(n == strlen(text));
    // a pattern that overlaps the mark's own bytes still goes (patterns apply in policy order)
    CHECK(fw_load(&fw, "redact red\n", strlen("redact red\n")) == 0);
    strcpy(text, "credredred");
    n = fw_redact(&fw, text, strlen(text), sizeof(text));
    text[n] = 0;
    CHECK(!strcmp(text, "c[redacted][redacted][redacted]") && n == strlen(text));
    // nothing to redact: the text comes back untouched
    CHECK(fw_load(&fw, "redact zzz\n", strlen("redact zzz\n")) == 0);
    strcpy(text, "untouched");
    n = fw_redact(&fw, text, strlen(text), sizeof(text));
    CHECK(n == 9 && !strcmp(text, "untouched"));
    // redaction never overflows to make room for itself: an occurrence whose mark would not fit stays literal
    // (the buffer keeps exactly the original text and its terminator, cap = n + 1)
    CHECK(fw_load(&fw, "redact a\n", strlen("redact a\n")) == 0);
    strcpy(text, "aaaa");
    n = fw_redact(&fw, text, 4, 5);
    text[n] = 0;
    CHECK(n == 4 && !strcmp(text, "aaaa"));
    // and one that fits (the grown text plus its terminator need cap >= 12 here) goes through
    strcpy(text, "xa");
    n = fw_redact(&fw, text, 2, 12);
    text[n] = 0;
    CHECK(n == 11 && !strcmp(text, "x[redacted]"));   // ("x" + the 10-byte mark)
    // (audit 2026-11-17: an occurrence that stays literal is the sensitive bytes REMAINING -- the ex variant
    // counts them so the caller can decide whether that is acceptable for the destination)
    strcpy(text, "aaaa");
    int dropped = -1;
    n = fw_redact_ex(&fw, text, 4, 5, &dropped);
    text[n] = 0;
    CHECK(n == 4 && dropped == 4);   // (each of the four "a"s stayed literal: the buffer keeps the secret)
    strcpy(text, "xa");
    n = fw_redact_ex(&fw, text, 2, 12, &dropped);
    CHECK(n == 11 && dropped == 0);  // (fully redacted: dropped says so)
}

static void test_nul_policy(void) {
    Fw fw;
    // (audit 2026-11-17: a NUL anywhere in the policy would truncate a name into a different, valid-looking
    // user or target once the field becomes a C string -- malformed is refused whole, fail-closed)
    char text[128];
    int n = snprintf(text, sizeof(text), "allow leo api *\n");
    text[n] = '\0';   // (the same policy with a NUL right after the name: the byte stream differs)
    char with_nul[128];
    int m = snprintf(with_nul, sizeof(with_nul), "allow leo");
    with_nul[m] = '\0';
    m = snprintf(with_nul + m + 1, (size_t)(sizeof(with_nul) - m - 1), " api *\n");
    CHECK(fw_load(&fw, with_nul, (size_t)(10 + 1 + m)) == -1 && contains(fw.error, "NUL"));
    CHECK(fw_load(&fw, text, (size_t)n) == 0);   // (the clean one still loads)
}

static void test_audit_line(void) {
    Fw fw;
    CHECK(fw_load(&fw, "deny * egress-wan *\n", strlen("deny * egress-wan *\n")) == 0);
    fw_set_clock(&fw, fake_clock);
    JNode pool[32];
    // the deny's line, validated with the project's own JSON parser (a substring check would let broken JSON pass)
    FwDecision d = fw_check(&fw, "sofia", "egress-wan", "https://x.example");
    Sb s;
    sb_init(&s);
    fw_decision_json(&s, &fw, &d, "sofia", "egress-wan", "https://x.example");
    CHECK(s.p && s.n > 0 && s.p[s.n - 1] == '\n');   // (a JSONL line is complete: the caller only appends it)
    int root = json_parse(s.p, s.n - 1, pool, 32);
    CHECK(root >= 0 && pool[root].type == J_OBJ);
    CHECK(json_get(pool, root, "allow") >= 0 && pool[json_get(pool, root, "allow")].type == J_NUM &&
          pool[json_get(pool, root, "allow")].num == 0);
    CHECK(json_get(pool, root, "rule") >= 0 && pool[json_get(pool, root, "rule")].num == 1);
    CHECK(contains(s.p, "\"user\":\"sofia\"") && contains(s.p, "\"target\":\"https://x.example\""));
    CHECK(contains(s.p, "\"reason\":\"line 1\""));
    sb_free(&s);
    // the allow's line and the default deny's line (rule -1) are JSON too
    CHECK(fw_load(&fw, "allow * egress-lan *\n", strlen("allow * egress-lan *\n")) == 0);
    fw_set_clock(&fw, fake_clock);
    d = fw_check(&fw, "sofia", "egress-lan", "printer.local");
    sb_init(&s);
    fw_decision_json(&s, &fw, &d, "sofia", "egress-lan", "printer.local");
    root = json_parse(s.p, s.n - 1, pool, 32);
    CHECK(root >= 0 && pool[json_get(pool, root, "allow")].type == J_NUM &&
          pool[json_get(pool, root, "allow")].num == 1 && pool[json_get(pool, root, "rule")].num == 1);
    sb_free(&s);
    d = fw_check(&fw, "sofia", "egress-wan", "https://x.example");
    sb_init(&s);
    fw_decision_json(&s, &fw, &d, "sofia", "egress-wan", "https://x.example");
    root = json_parse(s.p, s.n - 1, pool, 32);
    CHECK(root >= 0 && pool[json_get(pool, root, "rule")].num == -1);
    CHECK(contains(s.p, "\"reason\":\"no rule allowed it\""));
    sb_free(&s);
    // quotes in the fields survive as JSON
    d = fw_check(&fw, "a\"b", "egress-wan", "*");
    sb_init(&s);
    fw_decision_json(&s, &fw, &d, "a\"b", "egress-wan", "*");
    root = json_parse(s.p, s.n - 1, pool, 32);
    CHECK(root >= 0 && pool[json_get(pool, root, "user")].type == J_STR);
    CHECK(contains(s.p, "\"user\":\"a\\\"b\""));
    sb_free(&s);
}


static void test_all_field_stars(void) {
    const char* bad[]={"deny *admin* egress-wan *\nallow * egress-wan *\n", "deny * tool:*shell* *\nallow * tool:* *\n", "deny * tool:** *\n"};
    for(int i=0;i<3;i++) { Fw fw; memset(&fw,0,sizeof(fw)); CHECK(fw_load(&fw,bad[i],strlen(bad[i]))<0); CHECK(!fw.loaded); FwDecision d=fw_check(&fw,"superadmin","egress-wan","host"); CHECK(!d.allow); }
}
static void test_tool_call_filter(void) {
    Fw fw;
    const char* pol =
        "allow agent tool:calculator *\n"
        "deny  agent tool:shell      *\n"
        "redact TOP_SECRET_KEY\n";
    CHECK(fw_load(&fw, pol, strlen(pol)) == 0);

    ApiToolCall calls[3];
    memset(calls, 0, sizeof(calls));
    strcpy(calls[0].name, "shell");
    strcpy(calls[0].args, "{\"cmd\":\"id\"}");
    calls[0].args_len = strlen(calls[0].args);

    strcpy(calls[1].name, "calculator");
    strcpy(calls[1].args, "{\"note\":\"TOP_SECRET_KEY\",\"expr\":\"2+2\"}");
    calls[1].args_len = strlen(calls[1].args);

    strcpy(calls[2].name, "unlisted_tool");
    strcpy(calls[2].args, "{}");
    calls[2].args_len = 2;

    int denied = 0;
    int kept = fw_filter_tool_calls(&fw, "agent", calls, 3, &denied);
    CHECK(kept == 1 && denied == 2);
    CHECK(!strcmp(calls[0].name, "calculator"));
    CHECK(strstr(calls[0].args, "TOP_SECRET_KEY") == NULL);
    CHECK(strstr(calls[0].args, "[redacted]") != NULL);
}

int main(void) {
    test_all_field_stars();
    test_load();
    test_decisions();
    test_redact();
    test_nul_policy();
    test_audit_line();
    test_tool_call_filter();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
