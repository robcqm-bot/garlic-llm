/*
 * ds4_feedback.h - Portable host-side state machine in C99 for P1-05 (PR-10):
 * haptic semantic controller + light bar for the DualShock 4.
 *
 * Honesty notes:
 *   - The real PS4 APIs (scePadSetVibration / scePadSetLightBar) and on-device
 *     testing remain PENDING Experimento C. This header only defines portable
 *     types and the controller contract via Ds4DeviceOps function pointers.
 *   - The 3 activity levels during generation are discrete activity feedback
 *     (never a tokens/s meter).
 *   - The light bar encodes only observable, verifiable states (never inferred
 *     factual confidence).
 */
#ifndef CHAT_DS4_FEEDBACK_H
#define CHAT_DS4_FEEDBACK_H

#include <stddef.h>
#include <stdint.h>

typedef enum Ds4Status {
    DS4_OK = 0,
    DS4_ERR_ARG = -1,
    DS4_ERR_DEVICE = -2,
    DS4_ERR_STATE = -3
} Ds4Status;

typedef enum Ds4Event {
    DS4_EV_IDLE = 0,
    DS4_EV_GEN_START = 1,
    DS4_EV_TOOL_RUN = 2,
    DS4_EV_CONFIRM_REQ = 3,
    DS4_EV_ERROR = 4,
    DS4_EV_GEN_DONE = 5
} Ds4Event;

typedef enum Ds4ActivityLevel {
    DS4_ACT_OFF = 0,
    DS4_ACT_LOW = 1,
    DS4_ACT_MEDIUM = 2,
    DS4_ACT_HIGH = 3
} Ds4ActivityLevel;

typedef enum Ds4LightState {
    DS4_LIGHT_IDLE_PRIVATE = 0,
    DS4_LIGHT_IDLE_PUBLIC = 1,
    DS4_LIGHT_GENERATING = 2,
    DS4_LIGHT_TOOL_RUN = 3,
    DS4_LIGHT_CONFIRM_REQ = 4,
    DS4_LIGHT_ERROR = 5
} Ds4LightState;

typedef struct Ds4Rgb {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} Ds4Rgb;

typedef struct Ds4Rumble {
    uint8_t small_motor;
    uint8_t large_motor;
} Ds4Rumble;

typedef struct Ds4DeviceOps {
    void* ctx;
    int (*set_rumble)(void* ctx, uint8_t small_motor, uint8_t large_motor);
    int (*set_lightbar)(void* ctx, uint8_t r, uint8_t g, uint8_t b);
} Ds4DeviceOps;

typedef struct Ds4FeedbackConfig {
    int rumble_enabled;
    int lightbar_enabled;
    uint8_t max_motor;
    uint32_t pulse_ms;
} Ds4FeedbackConfig;

typedef struct Ds4Feedback {
    Ds4DeviceOps dev;
    Ds4FeedbackConfig cfg;
    Ds4Event last_event;
    Ds4ActivityLevel activity;
    Ds4LightState light_state;
    Ds4Rumble current_rumble;
    Ds4Rgb current_rgb;
    int is_private_session;
    int pending_confirm;
    int error_active;
    int rumble_active;
    uint64_t rumble_until_ms;
    uint64_t last_ms;
    int initialized;
    int has_tick;
    uint32_t event_count;
} Ds4Feedback;

const char* ds4_event_str(Ds4Event ev);
const char* ds4_light_state_str(Ds4LightState st);
Ds4Rgb ds4_light_rgb(Ds4LightState st);
int ds4_fb_init(Ds4Feedback* fb, const Ds4DeviceOps* dev,
                const Ds4FeedbackConfig* cfg, int is_private_session);
int ds4_fb_set_privacy(Ds4Feedback* fb, int is_private_session, uint64_t now_ms);
int ds4_fb_emit(Ds4Feedback* fb, Ds4Event ev, uint64_t now_ms);
int ds4_fb_set_activity(Ds4Feedback* fb, Ds4ActivityLevel level, uint64_t now_ms);
int ds4_fb_clear_error(Ds4Feedback* fb, uint64_t now_ms);
int ds4_fb_tick(Ds4Feedback* fb, uint64_t now_ms);
int ds4_fb_silence(Ds4Feedback* fb, uint64_t now_ms);

#endif /* CHAT_DS4_FEEDBACK_H */
