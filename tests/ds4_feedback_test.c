/*
 * ds4_feedback_test.c - Portable host-side tests for PR-10 / P1-05 paso 1.3
 * (haptic semantic controller + light bar state machine).
 *
 * Groups:
 *   test_strings_rgb_and_init_validation
 *   test_events_priority_and_privacy
 *   test_activity_levels_and_limits
 *   test_tick_autostop_silence_and_device_errors
 */
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include "ds4_feedback.h"

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { \
        g_failed++; \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* ---- Mock device ops ---- */

typedef struct MockDs4Dev {
    int rumble_calls;
    int light_calls;
    uint8_t last_small;
    uint8_t last_large;
    uint8_t last_r;
    uint8_t last_g;
    uint8_t last_b;
    int fail_rumble;
    int fail_lightbar;
} MockDs4Dev;

static int mock_set_rumble(void* ctx, uint8_t small_motor, uint8_t large_motor) {
    MockDs4Dev* m = (MockDs4Dev*)ctx;
    m->rumble_calls++;
    m->last_small = small_motor;
    m->last_large = large_motor;
    return m->fail_rumble ? -1 : 0;
}

static int mock_set_lightbar(void* ctx, uint8_t r, uint8_t g, uint8_t b) {
    MockDs4Dev* m = (MockDs4Dev*)ctx;
    m->light_calls++;
    m->last_r = r;
    m->last_g = g;
    m->last_b = b;
    return m->fail_lightbar ? -1 : 0;
}

static void mock_reset(MockDs4Dev* m) {
    memset(m, 0, sizeof(*m));
}

static Ds4DeviceOps mock_ops(MockDs4Dev* m) {
    Ds4DeviceOps ops;
    ops.ctx = m;
    ops.set_rumble = mock_set_rumble;
    ops.set_lightbar = mock_set_lightbar;
    return ops;
}

static Ds4FeedbackConfig base_cfg(void) {
    Ds4FeedbackConfig cfg;
    cfg.rumble_enabled = 1;
    cfg.lightbar_enabled = 1;
    cfg.max_motor = 120;
    cfg.pulse_ms = 200;
    return cfg;
}

static int contains_unknown(const char* s) {
    char buf[64];
    size_t i = 0;
    if (s == NULL) return 0;
    while (s[i] != '\0' && i < sizeof(buf) - 1) {
        buf[i] = (char)tolower((unsigned char)s[i]);
        i++;
    }
    buf[i] = '\0';
    return strstr(buf, "unknown") != NULL;
}

/* ---- 1. strings, rgb and init validation ---- */

static void test_strings_rgb_and_init_validation(void) {
    const Ds4Event evs[6] = { DS4_EV_IDLE, DS4_EV_GEN_START, DS4_EV_TOOL_RUN,
                              DS4_EV_CONFIRM_REQ, DS4_EV_ERROR, DS4_EV_GEN_DONE };
    const Ds4LightState sts[6] = { DS4_LIGHT_IDLE_PRIVATE, DS4_LIGHT_IDLE_PUBLIC,
                                   DS4_LIGHT_GENERATING, DS4_LIGHT_TOOL_RUN,
                                   DS4_LIGHT_CONFIRM_REQ, DS4_LIGHT_ERROR };
    const char* es[6];
    const char* ls[6];
    Ds4Rgb cols[6];
    int i, j;
    MockDs4Dev m;
    Ds4DeviceOps ops;
    Ds4FeedbackConfig cfg;
    Ds4Feedback fb;

    for (i = 0; i < 6; i++) {
        es[i] = ds4_event_str(evs[i]);
        CHECK(es[i] != NULL);
        ls[i] = ds4_light_state_str(sts[i]);
        CHECK(ls[i] != NULL);
    }
    for (i = 0; i < 6; i++) {
        for (j = i + 1; j < 6; j++) {
            CHECK(strcmp(es[i], es[j]) != 0);
            CHECK(strcmp(ls[i], ls[j]) != 0);
        }
    }
    /* unknown outside range */
    CHECK(contains_unknown(ds4_event_str((Ds4Event)-1)));
    CHECK(contains_unknown(ds4_event_str((Ds4Event)6)));
    CHECK(contains_unknown(ds4_event_str((Ds4Event)99)));
    CHECK(contains_unknown(ds4_light_state_str((Ds4LightState)-1)));
    CHECK(contains_unknown(ds4_light_state_str((Ds4LightState)6)));
    CHECK(contains_unknown(ds4_light_state_str((Ds4LightState)99)));

    /* 6 distinct rgb colors for IDLE_PRIVATE..ERROR */
    for (i = 0; i < 6; i++) cols[i] = ds4_light_rgb(sts[i]);
    for (i = 0; i < 6; i++) {
        for (j = i + 1; j < 6; j++) {
            CHECK(!(cols[i].r == cols[j].r && cols[i].g == cols[j].g &&
                    cols[i].b == cols[j].b));
        }
    }

    /* init argument validation */
    mock_reset(&m);
    ops = mock_ops(&m);
    cfg = base_cfg();
    CHECK(ds4_fb_init(NULL, &ops, &cfg, 1) == DS4_ERR_ARG);
    CHECK(ds4_fb_init(&fb, NULL, &cfg, 1) == DS4_ERR_ARG);
    CHECK(ds4_fb_init(&fb, &ops, NULL, 1) == DS4_ERR_ARG);

    cfg = base_cfg();
    cfg.pulse_ms = 9;
    CHECK(ds4_fb_init(&fb, &ops, &cfg, 1) == DS4_ERR_ARG);
    cfg = base_cfg();
    cfg.pulse_ms = 2001;
    CHECK(ds4_fb_init(&fb, &ops, &cfg, 1) == DS4_ERR_ARG);

    cfg = base_cfg();
    ops = mock_ops(&m);
    ops.set_rumble = NULL;
    CHECK(ds4_fb_init(&fb, &ops, &cfg, 1) == DS4_ERR_ARG);
    ops = mock_ops(&m);
    ops.set_lightbar = NULL;
    CHECK(ds4_fb_init(&fb, &ops, &cfg, 1) == DS4_ERR_ARG);

    /* disabled features allow NULL callbacks and never call the device */
    mock_reset(&m);
    ops.ctx = &m;
    ops.set_rumble = NULL;
    ops.set_lightbar = NULL;
    cfg = base_cfg();
    cfg.rumble_enabled = 0;
    cfg.lightbar_enabled = 0;
    CHECK(ds4_fb_init(&fb, &ops, &cfg, 1) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PRIVATE);
    CHECK(ds4_fb_emit(&fb, DS4_EV_GEN_START, (uint64_t)10) == DS4_OK);
    CHECK(ds4_fb_tick(&fb, (uint64_t)100) == DS4_OK);
    CHECK(ds4_fb_emit(&fb, DS4_EV_GEN_DONE, (uint64_t)110) == DS4_OK);

    mock_reset(&m);
    ops = mock_ops(&m);
    CHECK(ds4_fb_init(&fb, &ops, &cfg, 0) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PUBLIC);
    CHECK(ds4_fb_emit(&fb, DS4_EV_GEN_START, (uint64_t)200) == DS4_OK);
    CHECK(ds4_fb_emit(&fb, DS4_EV_GEN_DONE, (uint64_t)210) == DS4_OK);
    CHECK(ds4_fb_tick(&fb, (uint64_t)400) == DS4_OK);
    CHECK(m.rumble_calls == 0);
    CHECK(m.light_calls == 0);

    /* initial light depends on privacy */
    mock_reset(&m);
    ops = mock_ops(&m);
    cfg = base_cfg();
    CHECK(ds4_fb_init(&fb, &ops, &cfg, 1) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PRIVATE);
    CHECK(ds4_fb_init(&fb, &ops, &cfg, 0) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PUBLIC);
}

/* ---- 2. events, priority and privacy ---- */

static void test_events_priority_and_privacy(void) {
    MockDs4Dev m;
    Ds4DeviceOps ops;
    Ds4FeedbackConfig cfg;
    Ds4Feedback fb;
    uint64_t t;

    mock_reset(&m);
    ops = mock_ops(&m);
    cfg = base_cfg();
    CHECK(ds4_fb_init(&fb, &ops, &cfg, 1) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PRIVATE);

    /* privacy toggle while idle alternates the two idle lights */
    CHECK(ds4_fb_set_privacy(&fb, 0, (uint64_t)10) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PUBLIC);
    CHECK(ds4_fb_set_privacy(&fb, 1, (uint64_t)20) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PRIVATE);
    CHECK(ds4_fb_set_privacy(&fb, 0, (uint64_t)30) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PUBLIC);
    CHECK(ds4_fb_set_privacy(&fb, 1, (uint64_t)40) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PRIVATE);

    /* full event sequence */
    t = 100;
    CHECK(ds4_fb_emit(&fb, DS4_EV_GEN_START, t) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_GENERATING);
    CHECK(fb.current_rumble.small_motor <= cfg.max_motor);
    CHECK(fb.current_rumble.large_motor <= cfg.max_motor);
    CHECK(fb.rumble_active == 1);
    t += 10;
    CHECK(ds4_fb_emit(&fb, DS4_EV_TOOL_RUN, t) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_TOOL_RUN);
    t += 10;
    CHECK(ds4_fb_emit(&fb, DS4_EV_CONFIRM_REQ, t) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_CONFIRM_REQ);
    CHECK(fb.pending_confirm == 1);
    t += 10;
    CHECK(ds4_fb_emit(&fb, DS4_EV_ERROR, t) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_ERROR);
    CHECK(fb.error_active == 1);

    /* ERROR wins over everything: lower-priority events are swallowed */
    t += 10;
    (void)ds4_fb_emit(&fb, DS4_EV_GEN_START, t);
    CHECK(fb.light_state == DS4_LIGHT_ERROR);
    t += 10;
    (void)ds4_fb_emit(&fb, DS4_EV_TOOL_RUN, t);
    CHECK(fb.light_state == DS4_LIGHT_ERROR);
    t += 10;
    (void)ds4_fb_emit(&fb, DS4_EV_GEN_DONE, t);
    CHECK(fb.light_state == DS4_LIGHT_ERROR);

    /* clear error -> light drops to the current (non-error) state */
    t += 10;
    CHECK(ds4_fb_clear_error(&fb, t) == DS4_OK);
    CHECK(fb.error_active == 0);
    CHECK(fb.light_state != DS4_LIGHT_ERROR);

    /* GEN_DONE now accepted -> idle per privacy with a short pulse */
    t += 10;
    CHECK(ds4_fb_emit(&fb, DS4_EV_GEN_DONE, t) == DS4_OK);
    CHECK(fb.light_state == (fb.is_private_session ? DS4_LIGHT_IDLE_PRIVATE
                                                   : DS4_LIGHT_IDLE_PUBLIC));
    CHECK(fb.rumble_active == 1);
    CHECK(fb.rumble_until_ms > t);
    CHECK(fb.rumble_until_ms - t <= (uint64_t)cfg.pulse_ms);

    /* invalid events */
    CHECK(ds4_fb_emit(&fb, (Ds4Event)-1, t + 10) == DS4_ERR_ARG);
    CHECK(ds4_fb_emit(&fb, (Ds4Event)99, t + 20) == DS4_ERR_ARG);
}

/* ---- 3. activity levels and limits ---- */

static void test_activity_levels_and_limits(void) {
    MockDs4Dev m;
    Ds4DeviceOps ops;
    Ds4FeedbackConfig cfg;
    Ds4Feedback fb;
    uint8_t s_low, l_low, s_med, l_med, s_high, l_high;
    uint64_t t;
    Ds4Event ev_before;
    Ds4LightState ls_before;
    Ds4ActivityLevel act_before;

    mock_reset(&m);
    ops = mock_ops(&m);
    cfg = base_cfg();
    CHECK(ds4_fb_init(&fb, &ops, &cfg, 0) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PUBLIC);

    /* activity requires an active generation */
    CHECK(ds4_fb_set_activity(&fb, DS4_ACT_LOW, (uint64_t)50) == DS4_ERR_STATE);
    CHECK(fb.rumble_active == 0);
    CHECK(fb.current_rumble.small_motor == 0 && fb.current_rumble.large_motor == 0);
    CHECK(fb.activity == DS4_ACT_OFF);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PUBLIC);

    t = 100;
    CHECK(ds4_fb_emit(&fb, DS4_EV_GEN_START, t) == DS4_OK);
    CHECK(fb.light_state == DS4_LIGHT_GENERATING);

    CHECK(ds4_fb_set_activity(&fb, DS4_ACT_LOW, t + 10) == DS4_OK);
    s_low = fb.current_rumble.small_motor;
    l_low = fb.current_rumble.large_motor;
    CHECK(fb.rumble_active == 1);
    CHECK(ds4_fb_set_activity(&fb, DS4_ACT_MEDIUM, t + 20) == DS4_OK);
    s_med = fb.current_rumble.small_motor;
    l_med = fb.current_rumble.large_motor;
    CHECK(ds4_fb_set_activity(&fb, DS4_ACT_HIGH, t + 30) == DS4_OK);
    s_high = fb.current_rumble.small_motor;
    l_high = fb.current_rumble.large_motor;

    {
        int increasing = (s_low < s_med && s_med < s_high) &&
                         (l_low < l_med && l_med < l_high);
        int capped = (s_low <= cfg.max_motor && s_med <= cfg.max_motor &&
                      s_high <= cfg.max_motor && l_low <= cfg.max_motor &&
                      l_med <= cfg.max_motor && l_high <= cfg.max_motor);
        CHECK(increasing || capped);
    }

    /* OFF stops the motors */
    CHECK(ds4_fb_set_activity(&fb, DS4_ACT_OFF, t + 40) == DS4_OK);
    CHECK(fb.current_rumble.small_motor == 0 && fb.current_rumble.large_motor == 0);
    CHECK(fb.rumble_active == 0);

    /* backwards clock is rejected without mutating state or event */
    ev_before = fb.last_event;
    ls_before = fb.light_state;
    act_before = fb.activity;
    CHECK(ds4_fb_emit(&fb, DS4_EV_TOOL_RUN, t) == DS4_ERR_ARG);
    CHECK(fb.last_event == ev_before);
    CHECK(fb.light_state == ls_before);
    CHECK(fb.activity == act_before);
    CHECK(fb.rumble_active == 0);
    CHECK(m.last_small == 0 && m.last_large == 0);
}

/* ---- 4. tick autostop, silence and device errors ---- */

static void test_tick_autostop_silence_and_device_errors(void) {
    MockDs4Dev m;
    Ds4DeviceOps ops;
    Ds4FeedbackConfig cfg;
    Ds4Feedback fb;
    MockDs4Dev m2;
    Ds4DeviceOps ops2;
    Ds4Feedback fb2;

    /* pulse autostop: never stays on */
    mock_reset(&m);
    ops = mock_ops(&m);
    cfg = base_cfg();
    CHECK(ds4_fb_init(&fb, &ops, &cfg, 1) == DS4_OK);
    CHECK(ds4_fb_emit(&fb, DS4_EV_GEN_START, (uint64_t)1000) == DS4_OK);
    CHECK(fb.rumble_active == 1);
    CHECK(fb.rumble_until_ms == (uint64_t)1200);
    CHECK(ds4_fb_tick(&fb, (uint64_t)1199) == DS4_OK);
    CHECK(fb.rumble_active == 1);
    CHECK(ds4_fb_tick(&fb, (uint64_t)1200) == DS4_OK);
    CHECK(fb.rumble_active == 0);
    CHECK(fb.current_rumble.small_motor == 0 && fb.current_rumble.large_motor == 0);
    CHECK(m.last_small == 0 && m.last_large == 0);

    /* silence stops everything and clears pending confirm */
    CHECK(ds4_fb_emit(&fb, DS4_EV_GEN_START, (uint64_t)2000) == DS4_OK);
    CHECK(ds4_fb_emit(&fb, DS4_EV_CONFIRM_REQ, (uint64_t)2010) == DS4_OK);
    CHECK(fb.pending_confirm == 1);
    CHECK(ds4_fb_silence(&fb, (uint64_t)2020) == DS4_OK);
    CHECK(fb.current_rumble.small_motor == 0 && fb.current_rumble.large_motor == 0);
    CHECK(m.last_small == 0 && m.last_large == 0);
    CHECK(fb.pending_confirm == 0);
    CHECK(fb.light_state == (fb.is_private_session ? DS4_LIGHT_IDLE_PRIVATE
                                                   : DS4_LIGHT_IDLE_PUBLIC));

    /* device errors propagate from init */
    mock_reset(&m2);
    ops2 = mock_ops(&m2);
    m2.fail_rumble = 1;
    m2.fail_lightbar = 1;
    CHECK(ds4_fb_init(&fb2, &ops2, &cfg, 1) == DS4_ERR_DEVICE);
    mock_reset(&m2);
    m2.fail_lightbar = 1;
    CHECK(ds4_fb_init(&fb2, &ops2, &cfg, 1) == DS4_ERR_DEVICE);

    /* device errors propagate from emit */
    mock_reset(&m2);
    CHECK(ds4_fb_init(&fb2, &ops2, &cfg, 1) == DS4_OK);
    m2.fail_rumble = 1;
    CHECK(ds4_fb_emit(&fb2, DS4_EV_GEN_START, (uint64_t)100) == DS4_ERR_DEVICE);
    mock_reset(&m2);
    CHECK(ds4_fb_init(&fb2, &ops2, &cfg, 1) == DS4_OK);
    m2.fail_lightbar = 1;
    CHECK(ds4_fb_emit(&fb2, DS4_EV_GEN_START, (uint64_t)100) == DS4_ERR_DEVICE);

    /* device error from tick exactly when the pulse expires */
    mock_reset(&m2);
    CHECK(ds4_fb_init(&fb2, &ops2, &cfg, 1) == DS4_OK);
    CHECK(ds4_fb_emit(&fb2, DS4_EV_GEN_START, (uint64_t)1000) == DS4_OK);
    CHECK(fb2.rumble_active == 1);
    m2.fail_rumble = 1;
    CHECK(ds4_fb_tick(&fb2, (uint64_t)1200) == DS4_ERR_DEVICE);
}

int main(void) {
    printf("[RUN] test_strings_rgb_and_init_validation\n");
    test_strings_rgb_and_init_validation();
    printf("[RUN] test_events_priority_and_privacy\n");
    test_events_priority_and_privacy();
    printf("[RUN] test_activity_levels_and_limits\n");
    test_activity_levels_and_limits();
    printf("[RUN] test_tick_autostop_silence_and_device_errors\n");
    test_tick_autostop_silence_and_device_errors();

    printf("ds4_feedback_test: checks=%d failed=%d\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
