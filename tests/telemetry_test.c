// Host tests for chat/telemetry.c (the benchmark and observability registry, P0-01).
// Build and run: gcc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -I chat tests/telemetry_test.c chat/telemetry.c chat/api_proto.c -o build/telemetry_test && build/telemetry_test
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "telemetry.h"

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
    return t += 1.0;   // one second per call, so ts is deterministic
}

static int contains(const char* hay, const char* needle) { return strstr(hay, needle) != NULL; }

static void test_counters(void) {
    static Telemetry t;   // (static: Telemetry is ~128 KiB, too big for a test stack)
    telemetry_init(&t);
    telemetry_set_clock(&t, fake_clock);
    telemetry_add(&t, "api_prompt_tokens", 27);
    telemetry_add(&t, "api_prompt_tokens", 5);
    telemetry_add(&t, "api_spec_kept", 3);
    Sb s;
    sb_init(&s);
    telemetry_json(&t, &s);
    CHECK(s.p && contains(s.p, "\"api_prompt_tokens\":{\"count\":32}"));
    CHECK(contains(s.p, "\"api_spec_kept\":{\"count\":3}"));
    sb_free(&s);
}

static void test_samples_and_percentiles(void) {
    static Telemetry t;
    telemetry_init(&t);
    telemetry_set_clock(&t, fake_clock);
    // 100 samples 1..100: p50 = 50, p95 = 95 (nearest-rank on a whole window)
    for (int i = 1; i <= 100; i++) telemetry_record(&t, "api_wall_seconds", (double)i);
    Sb s;
    sb_init(&s);
    telemetry_json(&t, &s);
    CHECK(s.p && contains(s.p, "\"count\":100"));
    CHECK(contains(s.p, "\"mean\":50.5"));
    CHECK(contains(s.p, "\"min\":1"));
    CHECK(contains(s.p, "\"max\":100"));
    CHECK(contains(s.p, "\"p50\":50"));
    CHECK(contains(s.p, "\"p95\":95"));
    sb_free(&s);
}

static void test_ring_window(void) {
    static Telemetry t;
    telemetry_init(&t);
    telemetry_set_clock(&t, fake_clock);
    // past TELEMETRY_WINDOW samples the percentiles must come from the most recent ones only
    for (int i = 0; i < TELEMETRY_WINDOW + 10; i++) telemetry_record(&t, "m", i < 10 ? 1000.0 : (double)(i - 9));
    Sb s;
    sb_init(&s);
    telemetry_json(&t, &s);
    // min/max cover everything since the reset (ten 1000s, then 1..512); the window holds the last 512 samples
    // (values 1..512), so the percentiles no longer see the 1000s
    CHECK(s.p && contains(s.p, "\"min\":1,"));
    CHECK(contains(s.p, "\"max\":1000"));
    CHECK(!contains(s.p, "\"p50\":1000"));
    sb_free(&s);
}

static void test_reset_and_empty(void) {
    static Telemetry t;
    telemetry_init(&t);
    telemetry_set_clock(&t, fake_clock);
    Sb s;
    sb_init(&s);
    telemetry_json(&t, &s);
    CHECK(s.p && !strcmp(s.p, "{\"ts\":1.000,\"metrics\":{}}"));
    sb_free(&s);
    telemetry_record(&t, "x", 1.0);
    telemetry_reset(&t);
    sb_init(&s);
    telemetry_json(&t, &s);
    // (the reset restarted the clock: ts counts from it, whatever came before)
    CHECK(!strcmp(s.p, "{\"ts\":1.000,\"metrics\":{}}"));
    sb_free(&s);
}

static void test_json_line(void) {
    static Telemetry t;
    telemetry_init(&t);
    telemetry_set_clock(&t, fake_clock);
    telemetry_add(&t, "c", 1);
    Sb s;
    sb_init(&s);
    telemetry_json_line(&t, &s);
    CHECK(s.p && s.n > 0 && s.p[s.n - 1] == '\n');
    CHECK(contains(s.p, "\"ts\":"));
    CHECK(contains(s.p, "\"c\":{\"count\":1}"));
    sb_free(&s);
}

// a name longer than TELEMETRY_MAX_NAME - 1 is cut: two long names that share the kept prefix become one metric
// (documented in telemetry.h; this pins the behaviour so a change to it is a decision, not an accident)
static void test_long_names(void) {
    static Telemetry t;
    telemetry_init(&t);
    telemetry_set_clock(&t, fake_clock);
    char a[64], b[64];
    memset(a, 'x', sizeof(a) - 1);
    memset(b, 'x', sizeof(b) - 1);
    a[sizeof(a) - 1] = b[sizeof(b) - 1] = 0;
    a[27] = '1';
    b[27] = '2';   // (identical but for one byte that falls outside the 27 bytes the name keeps)
    telemetry_add(&t, a, 1);
    telemetry_add(&t, b, 1);
    Sb s, expected;
    sb_init(&s);
    telemetry_json(&t, &s);
    char kept[TELEMETRY_MAX_NAME];
    snprintf(kept, sizeof(kept), "%s", a);   // the name as the registry truncates it (27 x's)
    sb_init(&expected);
    sb_json_str(&expected, kept, strlen(kept));
    sb_str(&expected, ":{\"count\":2}");   // both adds landed on the one truncated metric
    CHECK(s.p && contains(s.p, expected.p));
    sb_free(&expected);
    sb_free(&s);
}

// the registry is emitted sorted by name, whatever order the metrics were created in (so two reports diff cleanly)
static void test_sorted_output(void) {
    static Telemetry t;
    telemetry_init(&t);
    telemetry_set_clock(&t, fake_clock);
    telemetry_add(&t, "zz_last", 1);
    telemetry_record(&t, "mm_middle", 1.0);
    telemetry_add(&t, "aa_first", 2);
    Sb s;
    sb_init(&s);
    telemetry_json(&t, &s);
    CHECK(s.p);
    const char* a = strstr(s.p, "\"aa_first\"");
    const char* m = strstr(s.p, "\"mm_middle\"");
    const char* z = strstr(s.p, "\"zz_last\"");
    CHECK(a && m && z && a < m && m < z);
    sb_free(&s);
}

static void test_registry_full(void) {
    static Telemetry t;
    telemetry_init(&t);
    telemetry_set_clock(&t, fake_clock);
    char name[16];
    for (int i = 0; i < TELEMETRY_MAX_METRICS + 3; i++) {
        snprintf(name, sizeof(name), "m%d", i);
        telemetry_add(&t, name, 1);
    }
    Sb s;
    sb_init(&s);
    telemetry_json(&t, &s);
    snprintf(name, sizeof(name), "\"m%d\"", TELEMETRY_MAX_METRICS - 1);
    CHECK(s.p && contains(s.p, "\"m0\"") && contains(s.p, name));
    snprintf(name, sizeof(name), "\"m%d\"", TELEMETRY_MAX_METRICS);
    CHECK(!contains(s.p, name));   // a full registry drops, never corrupts
    sb_free(&s);
}

static void test_prefill_headroom(void) {
    Telemetry t; telemetry_init(&t);
    // existing API/bench/spec/finish/registry paths can occupy 37 distinct names.
    char name[24];
    for(int i=0;i<37;i++) {
        snprintf(name,sizeof(name),"existing_%d",i);
        telemetry_add(&t,name,1);
    }
    telemetry_add(&t,"api_prefill_attempts",3);
    telemetry_record(&t,"api_prefill_seconds",1.0);
    telemetry_record(&t,"api_prefill_failed_seconds",2.0);
    telemetry_record(&t,"api_prefill_cancel_seconds",3.0);
    CHECK(t.n==41);
    Sb s; sb_init(&s); telemetry_json(&t,&s);
    CHECK(contains(s.p,"\"api_prefill_attempts\":{\"count\":3}"));
    CHECK(contains(s.p,"\"api_prefill_seconds\":{\"count\":1,\"mean\":1"));
    CHECK(contains(s.p,"\"api_prefill_failed_seconds\":{\"count\":1,\"mean\":2"));
    CHECK(contains(s.p,"\"api_prefill_cancel_seconds\":{\"count\":1,\"mean\":3"));
    sb_free(&s);
}


static double bad_clock(void) { return INFINITY; }
static void test_nonfinite(void) {
    Telemetry t; telemetry_init(&t);
    telemetry_record(&t,"bad",NAN); telemetry_record(&t,"bad",INFINITY); CHECK(t.n==0);
    telemetry_record(&t,"huge",DBL_MAX); telemetry_record(&t,"huge",DBL_MAX);
    CHECK(t.m[0].seen==1 && isfinite(t.m[0].sum));
    telemetry_set_clock(&t,bad_clock);
    Sb s; sb_init(&s); telemetry_json(&t,&s); JNode nodes[128];
    CHECK(json_parse(s.p,s.n,nodes,128)>=0); CHECK(strstr(s.p,"\"ts\":null")!=NULL); sb_free(&s);
}
int main(void) {
    test_nonfinite();
    test_counters();
    test_samples_and_percentiles();
    test_ring_window();
    test_reset_and_empty();
    test_json_line();
    test_long_names();
    test_sorted_output();
    test_registry_full();
    test_prefill_headroom();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
