/*
 * tests/thermal_sensor_test.c
 *
 * Unit tests for chat/thermal_sensor.c (P1-04 Experiment B, observation).
 *
 * Build:
 *   zig cc -std=c99 -Wall -Wextra -Werror -g -I chat \
 *     chat/thermal_sensor.c chat/thermal_gov.c tests/thermal_sensor_test.c -o thermal_sensor_test.exe
 */

#include <stdio.h>
#include <string.h>
#include "thermal_sensor.h"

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

/* One console tick: same order as the console thread. Returns should_log. */
static int tick(ThermalSensorStats* st, ThermalGov* gov, int rc, int c,
                uint64_t now_ms, int soc_rc, int soc_c)
{
    ThermalSample s;
    ThermalDecision dec;
    ThermalState before = gov->state;
    thermal_sensor_to_sample(rc, c, now_ms, &s);
    if (thermal_sensor_should_feed(st, &s)) {
        memset(&dec, 0, sizeof(dec));
        (void)thermal_gov_update(gov, &s, &dec);
    }
    thermal_sensor_record(st, rc, c, &s, soc_rc, soc_c);
    return thermal_sensor_should_log(st, gov->state != before);
}

static ThermalGovConfig cfg3(void)
{
    ThermalGovConfig c;
    c.temp_preventive_mc = 72000;
    c.temp_protect_mc = 82000;
    c.hysteresis_mc = 3000;
    c.min_hold_ms = 5000;
    c.max_sensor_errors = 3;
    c.normal_max_k = 2;
    c.preventive_max_k = 1;
    return c;
}

static void test_conversion(void)
{
    ThermalSample s;
    CHECK(thermal_sensor_to_sample(0, 55, 1234u, &s) == 1);
    CHECK(s.sensor_ok == 1 && s.temp_mc == 55000 && s.now_ms == 1234u);
    CHECK(s.hw_throttle_flag == 0 && s.tok_per_s == 0.0 && s.p95_inter_token_ms == 0.0);

    CHECK(thermal_sensor_to_sample(-1, 55, 10u, &s) == 0);   /* rc != 0 */
    CHECK(s.sensor_ok == 0 && s.temp_mc == 0 && s.now_ms == 10u);
    CHECK(thermal_sensor_to_sample(0, 0, 10u, &s) == 0);
    CHECK(thermal_sensor_to_sample(0, 126, 10u, &s) == 0);
    CHECK(thermal_sensor_to_sample(0, 55000, 10u, &s) == 0); /* unit was mC */
    CHECK(thermal_sensor_to_sample(0, -5, 10u, &s) == 0);
    CHECK(thermal_sensor_to_sample(0, 1, 10u, &s) == 1);
    CHECK(thermal_sensor_to_sample(0, 125, 10u, &s) == 1 && s.temp_mc == 125000);
    CHECK(thermal_sensor_to_sample(0, 55, 10u, NULL) == 0);
}

static void test_feed_and_record(void)
{
    ThermalSensorStats st;
    ThermalSample ok, bad;
    memset(&st, 0, sizeof(st));
    thermal_sensor_to_sample(0, 60, 1u, &ok);
    thermal_sensor_to_sample(-1, 0, 2u, &bad);

    CHECK(thermal_sensor_should_feed(&st, &bad) == 0);   /* never worked */
    CHECK(thermal_sensor_should_feed(&st, &ok) == 1);
    CHECK(thermal_sensor_should_feed(NULL, &ok) == 0);

    thermal_sensor_record(&st, -1, 0, &bad, -1, 0);
    CHECK(st.samples == 1u && st.errors == 1u && st.has_ok == 0);
    CHECK(st.last_rc == -1 && st.min_mc == 0 && st.max_mc == 0 && st.last_mc == 0);
    CHECK(st.soc_ok == 0 && st.soc_c == 0);

    thermal_sensor_record(&st, 0, 60, &ok, 0, 48);
    CHECK(st.samples == 2u && st.errors == 1u && st.has_ok == 1);
    CHECK(st.last_mc == 60000 && st.min_mc == 60000 && st.max_mc == 60000);
    CHECK(st.soc_ok == 1 && st.soc_c == 48 && st.last_ms == 1u);

    CHECK(thermal_sensor_should_feed(&st, &bad) == 1);   /* worked before */

    thermal_sensor_to_sample(0, 70, 3u, &ok);
    thermal_sensor_record(&st, 0, 70, &ok, 0, 200);
    CHECK(st.max_mc == 70000 && st.min_mc == 60000 && st.last_mc == 70000);
    CHECK(st.soc_ok == 0 && st.soc_c == 0);              /* 200 out of range */

    thermal_sensor_to_sample(0, 50, 4u, &ok);
    thermal_sensor_record(&st, 0, 50, &ok, 0, 48);
    CHECK(st.min_mc == 50000 && st.max_mc == 70000);

    thermal_sensor_record(&st, -1, 0, &bad, 0, 48);      /* error keeps min/max/last */
    CHECK(st.min_mc == 50000 && st.max_mc == 70000 && st.last_mc == 50000);
    CHECK(st.errors == 2u && st.last_ms == 2u);
    thermal_sensor_record(NULL, 0, 0, &ok, 0, 0);        /* no crash */
}

static void test_should_log(void)
{
    ThermalSensorStats st;
    ThermalSample ok, bad;
    uint64_t i;
    int logged = 0;
    memset(&st, 0, sizeof(st));
    thermal_sensor_to_sample(0, 60, 1u, &ok);
    thermal_sensor_to_sample(-1, 0, 1u, &bad);

    CHECK(thermal_sensor_should_log(&st, 0) == 0);       /* nothing recorded */
    thermal_sensor_record(&st, 0, 60, &ok, 0, 40);
    CHECK(thermal_sensor_should_log(&st, 0) == 1);       /* first sample */
    for (i = 2; i <= 59; i++) {
        thermal_sensor_record(&st, 0, 60, &ok, 0, 40);
        CHECK(thermal_sensor_should_log(&st, 0) == 0);
    }
    thermal_sensor_record(&st, 0, 60, &ok, 0, 40);       /* 60th */
    CHECK(st.samples == 60u && thermal_sensor_should_log(&st, 0) == 1);
    thermal_sensor_record(&st, 0, 60, &ok, 0, 40);       /* 61st */
    CHECK(thermal_sensor_should_log(&st, 0) == 0);
    CHECK(thermal_sensor_should_log(&st, 1) == 1);       /* transition */

    thermal_sensor_record(&st, -1, 0, &bad, 0, 40);      /* first error after OK */
    CHECK(thermal_sensor_should_log(&st, 0) == 1);
    thermal_sensor_record(&st, -1, 0, &bad, 0, 40);      /* second error: quiet */
    CHECK(thermal_sensor_should_log(&st, 0) == 0);
    thermal_sensor_record(&st, 0, 60, &ok, 0, 40);
    CHECK(thermal_sensor_should_log(&st, 0) == 0);
    thermal_sensor_record(&st, -1, 0, &bad, 0, 40);      /* new streak */
    CHECK(thermal_sensor_should_log(&st, 0) == 1);

    /* A sensor that never worked: errors are not logged one by one. */
    memset(&st, 0, sizeof(st));
    thermal_sensor_record(&st, -1, 0, &bad, -1, 0);
    CHECK(thermal_sensor_should_log(&st, 0) == 1);       /* first sample */
    for (i = 0; i < 5; i++) {
        thermal_sensor_record(&st, -1, 0, &bad, -1, 0);
        logged += thermal_sensor_should_log(&st, 0);
    }
    CHECK(logged == 0);
    CHECK(thermal_sensor_should_log(NULL, 0) == 0);
}

static void test_governor_integration(void)
{
    ThermalGov gov;
    ThermalSensorStats st;
    ThermalGovConfig cfg = cfg3();
    uint64_t t = 1000u;
    int i;

    /* Sensor that never worked: governor never sees a sample. */
    memset(&st, 0, sizeof(st));
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_OK);
    for (i = 0; i < 3; i++) {
        (void)tick(&st, &gov, -1, 0, t += 5000u, -1, 0);
    }
    CHECK(gov.state == THERMAL_STATE_NORMAL);
    CHECK(gov.has_sample == 0 && gov.consecutive_sensor_errors == 0u);
    CHECK(st.samples == 3u && st.errors == 3u && st.has_ok == 0);

    /* One valid reading, then 3 errors: governor falls back to its error
     * state (thermal_gov.c escalates to PREVENTIVE, not PROTECT). */
    memset(&st, 0, sizeof(st));
    CHECK(thermal_gov_init(&gov, &cfg) == THERMAL_OK);
    (void)tick(&st, &gov, 0, 55, t += 5000u, 0, 45);
    CHECK(gov.state == THERMAL_STATE_NORMAL && gov.has_sample == 1);
    (void)tick(&st, &gov, -1, 0, t += 5000u, -1, 0);
    (void)tick(&st, &gov, -1, 0, t += 5000u, -1, 0);
    CHECK(gov.state == THERMAL_STATE_NORMAL);
    (void)tick(&st, &gov, -1, 0, t += 5000u, -1, 0);
    CHECK(gov.consecutive_sensor_errors == 3u);
    CHECK(gov.state != THERMAL_STATE_NORMAL);
    CHECK(gov.state == THERMAL_STATE_PREVENTIVE);

    /* Never-valid sensor stops polling after THERMAL_SENSOR_MAX_INIT_ERRORS;
     * a sensor that succeeded once stays active across transient errors. */
    memset(&st, 0, sizeof(st));
    for (i = 0; i < (int)THERMAL_SENSOR_MAX_INIT_ERRORS - 1; i++) {
        (void)tick(&st, &gov, -1, 0, t += 5000u, -1, 0);
        CHECK(thermal_sensor_should_stop(&st) == 0);
    }
    (void)tick(&st, &gov, -1, 0, t += 5000u, -1, 0);
    CHECK(thermal_sensor_should_stop(&st) == 1);

    memset(&st, 0, sizeof(st));
    (void)tick(&st, &gov, 0, 55, t += 5000u, 0, 45);
    for (i = 0; i < 15; i++) {
        (void)tick(&st, &gov, -1, 0, t += 5000u, -1, 0);
        CHECK(thermal_sensor_should_stop(&st) == 0);
    }
    CHECK(thermal_sensor_should_stop(NULL) == 0);
}

int main(void)
{
    test_conversion();
    test_feed_and_record();
    test_should_log();
    test_governor_integration();

    printf("thermal_sensor_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
