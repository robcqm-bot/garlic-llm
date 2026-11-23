/*
 * tests/thermal_gov_test.c
 *
 * Unit tests for chat/thermal_gov.c (P1-04 / PR-09, step 2.2).
 * Covers: config validation, monotonic timestamps, immediate escalation,
 * hysteresis + min_hold_ms anti-oscillation, sensor-error fallback,
 * decision flags per state and JSONL / BOUNDS formatting.
 *
 * Build:
 *   zig cc -std=c99 -Wall -Wextra -Werror -g -I chat \
 *     chat/thermal_gov.c tests/thermal_gov_test.c -o thermal_gov_test.exe
 */

#include <stdio.h>
#include <string.h>
#include "thermal_gov.h"

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond)                                                \
    do {                                                           \
        g_checks++;                                                \
        if (!(cond)) {                                             \
            g_failed++;                                            \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                          \
    } while (0)

static ThermalGovConfig base_cfg(void)
{
    ThermalGovConfig c;
    c.temp_preventive_mc = 65000;
    c.temp_protect_mc = 75000;
    c.hysteresis_mc = 3000;
    c.min_hold_ms = 5000;
    c.max_sensor_errors = 3;
    c.normal_max_k = 4;
    c.preventive_max_k = 2;
    return c;
}

static void sample_fill(ThermalSample* s, int sensor_ok, int32_t temp_mc,
                        uint64_t now_ms)
{
    s->sensor_ok = sensor_ok;
    s->temp_mc = temp_mc;
    s->now_ms = now_ms;
    s->hw_throttle_flag = 0;
    s->tok_per_s = 0.0;
    s->p95_inter_token_ms = 0.0;
}

static void test_config_and_state_str(void)
{
    ThermalGov gov;
    ThermalGovConfig cfg;

    CHECK(strcmp(thermal_state_str(THERMAL_STATE_NORMAL), "NORMAL") == 0);
    CHECK(strcmp(thermal_state_str(THERMAL_STATE_PREVENTIVE), "PREVENTIVE") == 0);
    CHECK(strcmp(thermal_state_str(THERMAL_STATE_PROTECT), "PROTECT") == 0);
    CHECK(strcmp(thermal_state_str((ThermalState)99), "UNKNOWN") == 0);

    memset(&gov, 0, sizeof gov);
    cfg = base_cfg();
    CHECK(thermal_gov_init(NULL, &cfg) == THERMAL_ERR_ARG);
    CHECK(thermal_gov_init(&gov, NULL) == THERMAL_ERR_ARG);

    /* temp_preventive_mc <= 0 */
    cfg = base_cfg();
    cfg.temp_preventive_mc = 0;
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_ERR_CONFIG);
    cfg = base_cfg();
    cfg.temp_preventive_mc = -1;
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_ERR_CONFIG);

    /* temp_protect_mc <= temp_preventive_mc */
    cfg = base_cfg();
    cfg.temp_protect_mc = 65000;
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_ERR_CONFIG);
    cfg = base_cfg();
    cfg.temp_protect_mc = 64999;
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_ERR_CONFIG);

    /* hysteresis_mc < 0 */
    cfg = base_cfg();
    cfg.hysteresis_mc = -1;
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_ERR_CONFIG);

    /* hysteresis_mc >= (temp_protect_mc - temp_preventive_mc) */
    cfg = base_cfg();
    cfg.hysteresis_mc = 10000; /* == protect - preventive */
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_ERR_CONFIG);
    cfg = base_cfg();
    cfg.hysteresis_mc = 20000; /* > protect - preventive */
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_ERR_CONFIG);

    /* hysteresis_mc >= temp_preventive_mc */
    cfg = base_cfg();
    cfg.temp_protect_mc = 200000; /* keeps (protect - preventive) > hysteresis */
    cfg.hysteresis_mc = 65000;
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_ERR_CONFIG);

    /* max_sensor_errors == 0 */
    cfg = base_cfg();
    cfg.max_sensor_errors = 0;
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_ERR_CONFIG);

    /* normal_max_k == 0 */
    cfg = base_cfg();
    cfg.normal_max_k = 0;
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_ERR_CONFIG);

    /* preventive_max_k == 0 */
    cfg = base_cfg();
    cfg.preventive_max_k = 0;
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_ERR_CONFIG);

    /* preventive_max_k > normal_max_k */
    cfg = base_cfg();
    cfg.preventive_max_k = 5;
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_ERR_CONFIG);

    /* the base config itself is valid */
    cfg = base_cfg();
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_OK);
    CHECK(gov.initialized == 1);
}

static void test_monotonic_and_escalation(void)
{
    ThermalGov gov;
    ThermalGovConfig cfg = base_cfg();
    ThermalSample s;
    ThermalDecision d;
    ThermalDecision before;
    ThermalState before_state;
    uint32_t before_transitions;
    uint64_t before_last_ms;

    /* update on a non-initialized gov must fail */
    memset(&gov, 0, sizeof gov);
    sample_fill(&s, 1, 50000, 0);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_ERR_ARG);

    /* fresh gov: initial sample at now_ms=0 lands in NORMAL */
    memset(&gov, 0, sizeof gov);
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_OK);
    sample_fill(&s, 1, 50000, 0);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_NORMAL);
    CHECK(d.allow_background == 1);
    CHECK(d.pause_non_critical == 0);
    CHECK(d.throttle_generation == 0);
    CHECK(d.max_spec_k == 4);
    CHECK(d.transitions == 0);
    CHECK(d.consecutive_sensor_errors == 0);
    CHECK(gov.has_sample == 1);
    CHECK(gov.last_sample_ms == 0);
    CHECK(gov.state_entered_ms == 0);

    /* advance the clock once so a backwards sample is strictly older */
    sample_fill(&s, 1, 52000, 1000);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_NORMAL);
    before = d;
    before_state = gov.state;
    before_transitions = gov.transitions;
    before_last_ms = gov.last_sample_ms;

    /* backwards monotonic clock: rejected without mutating state */
    sample_fill(&s, 1, 65000, 999);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_ERR_ARG);
    CHECK(gov.state == before_state);
    CHECK(gov.transitions == before_transitions);
    CHECK(gov.last_sample_ms == before_last_ms);
    CHECK(gov.has_sample == 1);
    CHECK(d.state == before.state);
    CHECK(d.transitions == before.transitions);

    /* immediate escalation to PREVENTIVE at the preventive threshold */
    sample_fill(&s, 1, 65000, 2000);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PREVENTIVE);
    CHECK(d.allow_background == 0);
    CHECK(d.pause_non_critical == 0);
    CHECK(d.throttle_generation == 0);
    CHECK(d.max_spec_k == 2);
    CHECK(d.transitions == 1);

    /* immediate escalation to PROTECT at the protect threshold */
    sample_fill(&s, 1, 75000, 3000);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PROTECT);
    CHECK(d.allow_background == 0);
    CHECK(d.pause_non_critical == 1);
    CHECK(d.throttle_generation == 1);
    CHECK(d.max_spec_k == 0);
    CHECK(d.transitions == 2);

    /* fresh gov: direct NORMAL -> PROTECT jump */
    memset(&gov, 0, sizeof gov);
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_OK);
    sample_fill(&s, 1, 76000, 0);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PROTECT);
    CHECK(d.transitions == 1);
    CHECK(d.pause_non_critical == 1);
    CHECK(d.max_spec_k == 0);

    /* fresh gov: hw_throttle_flag=1 escalates to PROTECT even when cool */
    memset(&gov, 0, sizeof gov);
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_OK);
    sample_fill(&s, 1, 50000, 0);
    s.hw_throttle_flag = 1;
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PROTECT);
    CHECK(d.transitions == 1);
    CHECK(d.pause_non_critical == 1);
    CHECK(d.max_spec_k == 0);
}

static void test_hysteresis_and_hold(void)
{
    ThermalGov gov;
    ThermalGovConfig cfg = base_cfg();
    ThermalSample s;
    ThermalDecision d;
    uint32_t t_preventive;

    memset(&gov, 0, sizeof gov);
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_OK);

    /* enter PROTECT at t=1000 */
    sample_fill(&s, 1, 76000, 1000);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PROTECT);
    CHECK(d.transitions == 1);
    CHECK(gov.state_entered_ms == 1000);

    /* still inside min_hold_ms=5000: stays in PROTECT even when cool */
    sample_fill(&s, 1, 50000, 5999);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PROTECT);
    CHECK(d.transitions == 1);

    /* hold expired but temp above protect - hyst (72000): anti-oscillation */
    sample_fill(&s, 1, 72001, 6000);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PROTECT);
    CHECK(d.transitions == 1);

    /* hold expired and temp <= protect - hyst: one step down to PREVENTIVE */
    sample_fill(&s, 1, 50000, 6001);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PREVENTIVE);
    CHECK(d.transitions == 2);
    CHECK(d.allow_background == 0);
    CHECK(d.pause_non_critical == 0);
    CHECK(d.max_spec_k == 2);
    CHECK(gov.state_entered_ms == 6001);

    /* still inside min_hold_ms inside PREVENTIVE: stays */
    sample_fill(&s, 1, 50000, 11000);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PREVENTIVE);
    CHECK(d.transitions == 2);

    /* hold expired but temp above preventive - hyst (62000): stays */
    sample_fill(&s, 1, 62001, 11001);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PREVENTIVE);
    CHECK(d.transitions == 2);

    /* temp at preventive - hyst: finally drops to NORMAL */
    sample_fill(&s, 1, 62000, 11002);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_NORMAL);
    CHECK(d.transitions == 3);
    CHECK(d.allow_background == 1);
    CHECK(d.max_spec_k == 4);
    CHECK(gov.state_entered_ms == 11002);

    /* oscillation around the preventive threshold: zero bouncing */
    sample_fill(&s, 1, 65000, 11003);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PREVENTIVE);
    t_preventive = d.transitions;
    CHECK(t_preventive == 4);

    sample_fill(&s, 1, 64900, 11103);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PREVENTIVE);
    CHECK(d.transitions == t_preventive);

    sample_fill(&s, 1, 65100, 11203);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PREVENTIVE);
    CHECK(d.transitions == t_preventive);

    sample_fill(&s, 1, 62100, 11303);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PREVENTIVE);
    CHECK(d.transitions == t_preventive);

    /* past min_hold but still above preventive - hyst: stays PREVENTIVE */
    sample_fill(&s, 1, 62100, 16003);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PREVENTIVE);
    CHECK(d.transitions == t_preventive);
}

static void test_sensor_error_fallback(void)
{
    ThermalGov gov;
    ThermalGovConfig cfg = base_cfg();
    ThermalSample s;
    ThermalDecision d;

    /* NORMAL: consecutive sensor errors escalate conservatively */
    memset(&gov, 0, sizeof gov);
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_OK);

    sample_fill(&s, 0, 0, 0);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_NORMAL);
    CHECK(d.consecutive_sensor_errors == 1);
    CHECK(gov.consecutive_sensor_errors == 1);

    sample_fill(&s, 0, 0, 1000);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_NORMAL);
    CHECK(d.allow_background == 1);
    CHECK(d.max_spec_k == 4);
    CHECK(d.consecutive_sensor_errors == 2);
    CHECK(gov.consecutive_sensor_errors == 2);

    /* third consecutive failure: conservative escalation to PREVENTIVE */
    sample_fill(&s, 0, 0, 2000);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PREVENTIVE);
    CHECK(d.allow_background == 0);
    CHECK(d.max_spec_k == 2);
    CHECK(d.transitions == 1);

    /* PROTECT: a failed sensor must never cause a step down */
    memset(&gov, 0, sizeof gov);
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_OK);
    sample_fill(&s, 1, 76000, 1000);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PROTECT);
    CHECK(d.transitions == 1);

    sample_fill(&s, 0, 0, 6000); /* hold already expired */
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PROTECT);
    CHECK(d.transitions == 1);

    /* recovery with a good, cool sample: controlled step down */
    sample_fill(&s, 1, 50000, 6001);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PREVENTIVE);
    CHECK(d.consecutive_sensor_errors == 0);
    CHECK(gov.consecutive_sensor_errors == 0);
    CHECK(d.transitions == 2);
    CHECK(d.max_spec_k == 2);

    sample_fill(&s, 1, 50000, 11002);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_NORMAL);
    CHECK(d.consecutive_sensor_errors == 0);
    CHECK(d.transitions == 3);
    CHECK(d.max_spec_k == 4);
    CHECK(d.allow_background == 1);
}

static void test_jsonl_format_and_bounds(void)
{
    ThermalGov gov;
    ThermalGovConfig cfg = base_cfg();
    ThermalSample s;
    ThermalDecision d;
    char buf[512];
    char small[16];
    char exact[1024];
    size_t len = 0;
    size_t len2 = 0;
    int ret;

    memset(&gov, 0, sizeof gov);
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_OK);
    sample_fill(&s, 1, 50000, 0);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    sample_fill(&s, 1, 65000, 1000);
    CHECK(thermal_gov_update(&gov, &s, &d) == THERMAL_OK);
    CHECK(d.state == THERMAL_STATE_PREVENTIVE);

    /* well-sized buffer: one NUL-terminated JSONL line */
    memset(buf, 'X', sizeof buf);
    ret = thermal_gov_format_jsonl(&gov, &s, &d, buf, sizeof buf, &len);
    CHECK(ret == THERMAL_OK);
    CHECK(len > 0);
    CHECK(len < sizeof buf);
    CHECK(buf[len - 1] == '\n');
    CHECK(buf[len] == '\0');
    CHECK(strstr(buf, "now_ms") != NULL);
    CHECK(strstr(buf, "PREVENTIVE") != NULL ||
          strstr(buf, "NORMAL") != NULL);
    CHECK(strstr(buf, "max_spec_k") != NULL);
    CHECK(strstr(buf, "tok_per_s") != NULL);
    CHECK(strstr(buf, "p95_ms") != NULL);

    /* capacity far too small: BOUNDS, buffer cleared, no length */
    memset(small, 'Y', sizeof small);
    len2 = 1234;
    ret = thermal_gov_format_jsonl(&gov, &s, &d, small, sizeof small, &len2);
    CHECK(ret == THERMAL_ERR_BOUNDS);
    CHECK(small[0] == 0);
    CHECK(len2 == 0);

    /* capacity exactly len (missing room for NUL): still BOUNDS */
    memset(exact, 'Z', sizeof exact);
    len2 = 999;
    ret = thermal_gov_format_jsonl(&gov, &s, &d, exact, len, &len2);
    CHECK(ret == THERMAL_ERR_BOUNDS);
    CHECK(exact[0] == 0);
    CHECK(len2 == 0);

    /* null pointers, zero capacity and uninitialized gov are ARG errors */
    CHECK(thermal_gov_format_jsonl(NULL, &s, &d, buf, sizeof buf, &len) ==
          THERMAL_ERR_ARG);
    CHECK(thermal_gov_format_jsonl(&gov, NULL, &d, buf, sizeof buf, &len) ==
          THERMAL_ERR_ARG);
    CHECK(thermal_gov_format_jsonl(&gov, &s, NULL, buf, sizeof buf, &len) ==
          THERMAL_ERR_ARG);
    CHECK(thermal_gov_format_jsonl(&gov, &s, &d, NULL, sizeof buf, &len) ==
          THERMAL_ERR_ARG);
    CHECK(thermal_gov_format_jsonl(&gov, &s, &d, buf, 0, &len) ==
          THERMAL_ERR_ARG);
    /* NULL out_len is tolerated (length simply not reported) */
    CHECK(thermal_gov_format_jsonl(&gov, &s, &d, buf, sizeof buf, NULL) ==
          THERMAL_OK);

    memset(&gov, 0, sizeof gov);
    CHECK(thermal_gov_format_jsonl(&gov, &s, &d, buf, sizeof buf, &len) ==
          THERMAL_ERR_ARG);
}

int main(void)
{
    test_config_and_state_str();
    test_monotonic_and_escalation();
    test_hysteresis_and_hold();
    test_sensor_error_fallback();
    test_jsonl_format_and_bounds();

    printf("thermal_gov_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
