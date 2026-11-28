/*
 * ds4_feedback.c - Implementation of the P1-05 (PR-10) DS4 haptic semantic
 * controller + light bar state machine. See chat/ds4_feedback.h.
 */
#include <string.h>

#include "ds4_feedback.h"

/* ------------------------------------------------------------------ */
/* Deterministic strings and RGB tables (verifiable states only)       */
/* ------------------------------------------------------------------ */

const char* ds4_event_str(Ds4Event ev)
{
    switch (ev) {
    case DS4_EV_IDLE:        return "idle";
    case DS4_EV_GEN_START:   return "gen_start";
    case DS4_EV_TOOL_RUN:    return "tool_run";
    case DS4_EV_CONFIRM_REQ: return "confirm_req";
    case DS4_EV_ERROR:       return "error";
    case DS4_EV_GEN_DONE:    return "gen_done";
    default:                 return "unknown";
    }
}

const char* ds4_light_state_str(Ds4LightState st)
{
    switch (st) {
    case DS4_LIGHT_IDLE_PRIVATE: return "idle_private";
    case DS4_LIGHT_IDLE_PUBLIC:  return "idle_public";
    case DS4_LIGHT_GENERATING:   return "generating";
    case DS4_LIGHT_TOOL_RUN:     return "tool_run";
    case DS4_LIGHT_CONFIRM_REQ:  return "confirm_req";
    case DS4_LIGHT_ERROR:        return "error";
    default:                     return "unknown";
    }
}

Ds4Rgb ds4_light_rgb(Ds4LightState st)
{
    Ds4Rgb rgb = { 255, 20, 20 }; /* default: error */
    switch (st) {
    case DS4_LIGHT_IDLE_PRIVATE: rgb.r = 0;   rgb.g = 140; rgb.b = 60;  break;
    case DS4_LIGHT_IDLE_PUBLIC:  rgb.r = 20;  rgb.g = 90;  rgb.b = 220; break;
    case DS4_LIGHT_GENERATING:   rgb.r = 0;   rgb.g = 180; rgb.b = 220; break;
    case DS4_LIGHT_TOOL_RUN:     rgb.r = 150; rgb.g = 40;  rgb.b = 220; break;
    case DS4_LIGHT_CONFIRM_REQ:  rgb.r = 255; rgb.g = 170; rgb.b = 0;   break;
    case DS4_LIGHT_ERROR:
    default:                     break;
    }
    return rgb;
}

/* ------------------------------------------------------------------ */
/* Internal helpers                                                    */
/* ------------------------------------------------------------------ */

static Ds4LightState compute_light_state(const Ds4Feedback* fb)
{
    if (fb->error_active != 0) {
        return DS4_LIGHT_ERROR;
    }
    if (fb->pending_confirm != 0) {
        return DS4_LIGHT_CONFIRM_REQ;
    }
    if (fb->last_event == DS4_EV_TOOL_RUN) {
        return DS4_LIGHT_TOOL_RUN;
    }
    if (fb->last_event == DS4_EV_GEN_START || fb->activity != DS4_ACT_OFF) {
        return DS4_LIGHT_GENERATING;
    }
    if (fb->is_private_session != 0) {
        return DS4_LIGHT_IDLE_PRIVATE;
    }
    return DS4_LIGHT_IDLE_PUBLIC;
}

static int apply_lightbar(Ds4Feedback* fb)
{
    Ds4LightState st = compute_light_state(fb);
    fb->light_state = st;
    fb->current_rgb = ds4_light_rgb(st);
    if (fb->cfg.lightbar_enabled != 0) {
        if (fb->dev.set_lightbar(fb->dev.ctx, fb->current_rgb.r,
                                 fb->current_rgb.g, fb->current_rgb.b) != 0) {
            return DS4_ERR_DEVICE;
        }
    }
    return DS4_OK;
}

static uint8_t clamp_u8(uint32_t v, uint8_t max_v)
{
    return (v > (uint32_t)max_v) ? max_v : (uint8_t)v;
}

static int apply_rumble(Ds4Feedback* fb, uint8_t small_m, uint8_t large_m,
                        uint64_t now_ms, int is_pulse)
{
    small_m = clamp_u8(small_m, fb->cfg.max_motor);
    large_m = clamp_u8(large_m, fb->cfg.max_motor);

    if (fb->cfg.rumble_enabled == 0) {
        fb->current_rumble.small_motor = 0;
        fb->current_rumble.large_motor = 0;
        fb->rumble_active = 0;
        fb->rumble_until_ms = 0;
        return DS4_OK;
    }

    if (fb->dev.set_rumble(fb->dev.ctx, small_m, large_m) != 0) {
        return DS4_ERR_DEVICE;
    }
    fb->current_rumble.small_motor = small_m;
    fb->current_rumble.large_motor = large_m;
    if (is_pulse != 0 && (small_m != 0 || large_m != 0)) {
        fb->rumble_active = 1;
        fb->rumble_until_ms = (now_ms <= UINT64_MAX - (uint64_t)fb->cfg.pulse_ms)
                                  ? (now_ms + (uint64_t)fb->cfg.pulse_ms)
                                  : UINT64_MAX;
    } else {
        fb->rumble_active = 0;
        fb->rumble_until_ms = 0;
    }
    return DS4_OK;
}

static int check_time(Ds4Feedback* fb, uint64_t now_ms)
{
    if (fb == NULL || fb->initialized == 0) {
        return DS4_ERR_ARG;
    }
    if (fb->has_tick != 0 && now_ms < fb->last_ms) {
        return DS4_ERR_ARG;
    }
    fb->has_tick = 1;
    fb->last_ms = now_ms;
    return DS4_OK;
}

/* ------------------------------------------------------------------ */
/* Control functions                                                   */
/* ------------------------------------------------------------------ */

int ds4_fb_init(Ds4Feedback* fb, const Ds4DeviceOps* dev,
                const Ds4FeedbackConfig* cfg, int is_private_session)
{
    int rc;

    if (fb == NULL || dev == NULL || cfg == NULL) {
        return DS4_ERR_ARG;
    }
    if (cfg->pulse_ms < 10u || cfg->pulse_ms > 2000u) {
        return DS4_ERR_ARG;
    }
    if (cfg->rumble_enabled != 0 && dev->set_rumble == NULL) {
        return DS4_ERR_ARG;
    }
    if (cfg->lightbar_enabled != 0 && dev->set_lightbar == NULL) {
        return DS4_ERR_ARG;
    }

    memset(fb, 0, sizeof(*fb));
    fb->dev = *dev;
    fb->cfg = *cfg;
    fb->is_private_session = (is_private_session != 0);
    fb->initialized = 1;

    rc = apply_lightbar(fb);
    if (rc != DS4_OK) {
        fb->initialized = 0;
        return DS4_ERR_DEVICE;
    }
    rc = apply_rumble(fb, 0, 0, 0u, 0);
    if (rc != DS4_OK) {
        fb->initialized = 0;
        return DS4_ERR_DEVICE;
    }
    return DS4_OK;
}

int ds4_fb_set_privacy(Ds4Feedback* fb, int is_private_session, uint64_t now_ms)
{
    int rc = check_time(fb, now_ms);
    if (rc != DS4_OK) {
        return rc;
    }
    fb->is_private_session = (is_private_session != 0);
    return apply_lightbar(fb);
}

int ds4_fb_emit(Ds4Feedback* fb, Ds4Event ev, uint64_t now_ms)
{
    uint8_t m;
    uint8_t small_m = 0;
    uint8_t large_m = 0;
    int is_pulse = 1;
    int rc;

    if (fb == NULL || ev < DS4_EV_IDLE || ev > DS4_EV_GEN_DONE) {
        return DS4_ERR_ARG;
    }
    rc = check_time(fb, now_ms);
    if (rc != DS4_OK) {
        return rc;
    }

    m = fb->cfg.max_motor;
    switch (ev) {
    case DS4_EV_IDLE:
        fb->pending_confirm = 0;
        fb->activity = DS4_ACT_OFF;
        small_m = 0;
        large_m = 0;
        is_pulse = 0;
        break;
    case DS4_EV_GEN_START:
        fb->pending_confirm = 0;
        small_m = (m / 3u != 0u) ? (uint8_t)(m / 3u) : ((m != 0u) ? 1u : 0u);
        large_m = 0;
        break;
    case DS4_EV_TOOL_RUN:
        fb->pending_confirm = 0;
        small_m = (m / 2u != 0u) ? (uint8_t)(m / 2u) : ((m != 0u) ? 1u : 0u);
        large_m = (uint8_t)(m / 4u);
        break;
    case DS4_EV_CONFIRM_REQ:
        fb->pending_confirm = 1;
        small_m = (uint8_t)((m * 2u) / 3u);
        large_m = (uint8_t)(m / 2u);
        break;
    case DS4_EV_ERROR:
        fb->error_active = 1;
        small_m = m;
        large_m = m;
        break;
    case DS4_EV_GEN_DONE:
        fb->pending_confirm = 0;
        fb->activity = DS4_ACT_OFF;
        small_m = (m / 4u != 0u) ? (uint8_t)(m / 4u) : ((m != 0u) ? 1u : 0u);
        large_m = 0;
        break;
    default:
        return DS4_ERR_ARG;
    }

    fb->last_event = ev;
    fb->event_count++;

    rc = apply_lightbar(fb);
    if (rc != DS4_OK) {
        return rc;
    }
    return apply_rumble(fb, small_m, large_m, now_ms, is_pulse);
}

int ds4_fb_set_activity(Ds4Feedback* fb, Ds4ActivityLevel level, uint64_t now_ms)
{
    uint8_t m;
    uint8_t small_m = 0;
    uint8_t large_m = 0;
    int is_pulse;
    int rc;

    if (fb == NULL || level < DS4_ACT_OFF || level > DS4_ACT_HIGH) {
        return DS4_ERR_ARG;
    }
    rc = check_time(fb, now_ms);
    if (rc != DS4_OK) {
        return rc;
    }
    if (level != DS4_ACT_OFF && fb->last_event != DS4_EV_GEN_START) {
        return DS4_ERR_STATE;
    }

    fb->activity = level;
    is_pulse = (level != DS4_ACT_OFF);

    m = fb->cfg.max_motor;
    switch (level) {
    case DS4_ACT_LOW: {
        uint32_t s32 = (uint32_t)m * 30u / 100u;
        small_m = (s32 != 0u) ? (uint8_t)s32 : ((m != 0u) ? 1u : 0u);
        large_m = 0;
        break;
    }
    case DS4_ACT_MEDIUM:
        small_m = (uint8_t)((uint32_t)m * 60u / 100u);
        large_m = (uint8_t)((uint32_t)m * 30u / 100u);
        break;
    case DS4_ACT_HIGH:
        small_m = m;
        large_m = m;
        break;
    case DS4_ACT_OFF:
    default:
        small_m = 0;
        large_m = 0;
        break;
    }

    rc = apply_lightbar(fb);
    if (rc != DS4_OK) {
        return rc;
    }
    return apply_rumble(fb, small_m, large_m, now_ms, is_pulse);
}

int ds4_fb_clear_error(Ds4Feedback* fb, uint64_t now_ms)
{
    int rc = check_time(fb, now_ms);
    if (rc != DS4_OK) {
        return rc;
    }
    fb->error_active = 0;
    return apply_lightbar(fb);
}

int ds4_fb_tick(Ds4Feedback* fb, uint64_t now_ms)
{
    int rc = check_time(fb, now_ms);
    if (rc != DS4_OK) {
        return rc;
    }
    if (fb->rumble_active != 0 && now_ms >= fb->rumble_until_ms) {
        return apply_rumble(fb, 0, 0, now_ms, 0);
    }
    return DS4_OK;
}

int ds4_fb_silence(Ds4Feedback* fb, uint64_t now_ms)
{
    int rc = check_time(fb, now_ms);
    if (rc != DS4_OK) {
        return rc;
    }
    fb->pending_confirm = 0;
    fb->activity = DS4_ACT_OFF;
    fb->last_event = DS4_EV_IDLE;
    rc = apply_rumble(fb, 0, 0, now_ms, 0);
    if (rc != DS4_OK) {
        return rc;
    }
    return apply_lightbar(fb);
}
