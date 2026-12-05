// gcc -std=c99 -Wall -Wextra -I chat tests/spec_control_test.c chat/spec_control.c -lm -o build/spec_control_test
#include "spec_control.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
static int checks, fails;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
static const char config[] = "k_min=1\nk_start=2\nk_max=3\nwindow=2\ndwell=2\nwarmup=2\nlow=0.3\nhigh=0.8\nimprove=0.05\nworsen=0.1\ndraft_ratio=1";
static int observe(SpecControl* s, int j, double d, double v) {
    SpecObservation o = {s->k, s->k, j, 0, d, v};
    return sc_observe(s, &o);
}
int main(void) {
    SpecConfig c;
    CHECK(!sc_parse(&c, config, strlen(config)));
    char crlf[1024]; size_t at = 0;
    for (const char* p = config; *p; p++) { if (*p == '\n') crlf[at++] = '\r'; crlf[at++] = *p; }
    memcpy(crlf + at, " \t\r\n", 4); at += 4;
    CHECK(!sc_parse(&c, crlf, at));
    SpecConfig saved = c;
    const char* bad[] = {"\nk_min=1", "\nunknown=2", "\nlow=nan", "\nk_max=4", "\nlow=0.2junk"};
    for (unsigned i = 0; i < sizeof(bad)/sizeof(*bad); i++) {
        snprintf(crlf, sizeof(crlf), "%s%s", config, bad[i]);
        CHECK(sc_parse(&c, crlf, strlen(crlf)) < 0);
        CHECK(!memcmp(&c, &saved, sizeof(c)));
    }
    memcpy(crlf, config, sizeof(config)); crlf[10] = 0;
    CHECK(sc_parse(&c, crlf, sizeof(config)-1) < 0);
    CHECK(sc_parse(&c, config, 0) < 0);
    CHECK(sc_parse(&c, config, 4097) < 0);
    SpecControl s;
    CHECK(!sc_init(&s, &c));
    CHECK(observe(&s, 2, 1, 3) == 2);
    CHECK(observe(&s, 2, 1, 3) == 3 && s.candidate && s.up == 1);
    CHECK(observe(&s, 3, 2, 6) == 3);
    CHECK(observe(&s, 3, 2, 6) == 2 && s.revert == 1);
    CHECK(observe(&s, 0, 1, 3) == 2);
    CHECK(observe(&s, 0, 1, 3) == 1 && s.down == 1);
    CHECK(observe(&s, 0, 1, 3) == 1);
    CHECK(observe(&s, 0, 1, 3) == 1 && s.fallback == 0); // no normal reference
    sc_normal(&s, NAN); sc_normal(&s, 0);
    CHECK(s.warm_n == 0);
    sc_normal(&s, 0.5); sc_normal(&s, 0.5);
    CHECK(s.normal == 0.5);
    observe(&s, 0, 1, 3);
    CHECK(observe(&s, 0, 1, 3) == 0 && s.fallback == 1);
    CHECK(observe(&s, 0, 1, 3) == 0 && s.fallback == 1);
    CHECK(!sc_init(&s, &c));
    SpecObservation o = {2, 2, 2, 1, 1, 3};
    CHECK(sc_observe(&s, &o) == 2 && s.n == 0);
    o.truncated = 0; o.requested = 1;
    CHECK(sc_observe(&s, &o) == 2 && s.n == 0);
    o.requested = 2; o.verify = NAN;
    CHECK(sc_observe(&s, &o) == 2 && s.n == 0);
    o.verify = 0;
    CHECK(sc_observe(&s, &o) == 2 && s.n == 0);
    o.verify = 3; o.accepted = 3;
    CHECK(sc_observe(&s, &o) == 2 && s.n == 0);
    // successful probe and upper bound, with a full dwell before another decision
    observe(&s, 2, 1, 3); observe(&s, 2, 1, 3);
    observe(&s, 3, 1, 3);
    CHECK(observe(&s, 3, 1, 3) == 3 && !s.candidate);
    for (int i = 0; i < 20; i++) CHECK(observe(&s, 3, 1, 3) == 3);
    CHECK(!sc_init(&s, &c) && s.up == 0 && s.normal == 0);
    // ratio uses the whole window, not only the last favourable sample
    observe(&s, 2, 20, 1);
    CHECK(observe(&s, 2, 0, 1) == 2);
    c.k_max = 4; CHECK(sc_init(&s, &c) < 0);
    c = saved; c.dwell = 1; CHECK(!sc_valid(&c));
    c = saved; c.low = c.high; CHECK(!sc_valid(&c));
    c = saved; c.improve = INFINITY; CHECK(!sc_valid(&c));
    // independent review: high acceptance must still converge to fallback when normal is cheaper
    CHECK(!sc_init(&s, &saved));
    sc_normal(&s, 1); sc_normal(&s, 1);
    CHECK(observe(&s, 2, 2, 4) == 2);
    CHECK(observe(&s, 2, 2, 4) == 1 && s.down == 1);
    CHECK(observe(&s, 1, 2, 4) == 1);
    CHECK(observe(&s, 1, 2, 4) == 0 && s.fallback == 1);
    SpecControl untraced;
    CHECK(!sc_init(&untraced, &saved));
    untraced.trace_disabled = 1;
    sc_normal(&untraced, 1); sc_normal(&untraced, 1);
    CHECK(observe(&untraced, 2, 2, 4) == 2);
    CHECK(observe(&untraced, 2, 2, 4) == 1);
    CHECK(observe(&untraced, 1, 2, 4) == 1);
    CHECK(observe(&untraced, 1, 2, 4) == 0);
    CHECK(untraced.normal == s.normal && untraced.down == s.down && untraced.fallback == s.fallback);
    CHECK(untraced.trace_total == 0 && untraced.warm_seq[0] == 0);
    CHECK(!sc_init(&untraced, &saved) && !untraced.trace_disabled);
    // dwell exceeds the ring: only the latest observations decide, with no early oscillation
    c = saved; c.dwell = 4; CHECK(!sc_init(&s, &c));
    CHECK(observe(&s, 0, 1, 3) == 2);
    CHECK(observe(&s, 0, 1, 3) == 2);
    CHECK(observe(&s, 2, 1, 3) == 2);
    CHECK(observe(&s, 2, 1, 3) == 3); // old low acceptance no longer in the ring
    // acceptance is sum(accepted)/sum(proposed), including theta-shortened chains
    CHECK(!sc_init(&s, &saved));
    o = (SpecObservation){2, 0, 0, 0, 1, 3};
    CHECK(sc_observe(&s, &o) == 2);
    o = (SpecObservation){2, 2, 2, 0, 1, 3};
    CHECK(sc_observe(&s, &o) == 3); // 2/2, not mean(0,1)
    // no universal config defaults: incomplete or nondecimal fields are refused
    const char* suffixes[] = {"x", "\r", "\nlow=0x1", "\n# ok\r\n"};
    for (int i = 0; i < 4; i++) {
        snprintf(crlf, sizeof(crlf), "%s%s", config, suffixes[i]);
        CHECK((sc_parse(&c, crlf, strlen(crlf)) == 0) == (i == 1 || i == 3));
    }
    // fractional integer, negative and exponent syntax are not silently truncated
    const char* invalid_values[] = {"1.5", "-1", "+1", "1e1", "nan", "99999999999999999999999"};
    const char* rest = strchr(config, '\n');
    for (unsigned i = 0; i < sizeof(invalid_values)/sizeof(*invalid_values); i++) {
        snprintf(crlf, sizeof(crlf), "k_min=%s%s", invalid_values[i], rest);
        CHECK(sc_parse(&c, crlf, strlen(crlf)) < 0);
    }
    // P1-02 v2: zero-warmup mode (warmup=0) allowed; warmup=1 stays invalid
    c = saved; c.warmup = 0; CHECK(sc_valid(&c));
    c = saved; c.warmup = 1; CHECK(!sc_valid(&c));
    const char* zero_warm_cfg = "k_min=1\nk_start=2\nk_max=3\nwindow=2\ndwell=2\nwarmup=0\nlow=0.3\nhigh=0.8\nimprove=0.05\nworsen=0.1\ndraft_ratio=1";
    CHECK(!sc_parse(&c, zero_warm_cfg, strlen(zero_warm_cfg)) && c.warmup == 0);
    // P1-02 v2: exponential cooldown after SC_REVERT prevents immediate K+1 thrashing
    CHECK(!sc_init(&s, &c));
    CHECK(observe(&s, 2, 1, 3) == 2);
    CHECK(observe(&s, 2, 1, 3) == 3 && s.candidate && s.up == 1);
    CHECK(observe(&s, 3, 2, 6) == 3);
    CHECK(observe(&s, 3, 2, 6) == 2 && s.revert == 1 && s.revert_streak == 1 && s.cooldown == 4);
    // during cooldown (4 blocks), high acceptance holds K=2 instead of re-probing K=3
    CHECK(observe(&s, 2, 1, 3) == 2 && s.cooldown == 3);
    CHECK(observe(&s, 2, 1, 3) == 2 && s.up == 1 && s.cooldown == 2);
    CHECK(observe(&s, 2, 1, 3) == 2 && s.cooldown == 1);
    // once cooldown reaches 0 on the 4th block, trial up is allowed again
    CHECK(observe(&s, 2, 1, 3) == 3 && s.candidate && s.up == 2 && s.cooldown == 0);
    // successful trial accept resets revert_streak and cooldown
    CHECK(observe(&s, 3, 0.5, 1.5) == 3);
    CHECK(observe(&s, 3, 0.5, 1.5) == 3 && !s.candidate && s.revert_streak == 0 && s.cooldown == 0);
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
