/*
 * duplex_voice.h - Live duplex voice turn, barge-in and latency-budget controller (P2-10).
 *
 * Strict C99, zero dynamic allocation. Enforces the Experimento D5 hardware audio-route
 * verification gate (fail-closed until verified) and AEC-aware barge-in debouncing.
 */

#ifndef CHAT_DUPLEX_VOICE_H
#define CHAT_DUPLEX_VOICE_H

#include <stddef.h>
#include <stdint.h>

typedef enum DuplexStatus {
    DUPLEX_OK = 0,
    DUPLEX_ERR_ARG = -1,
    DUPLEX_ERR_AUDIO_GATE = -2,
    DUPLEX_ERR_STATE = -3,
    DUPLEX_ERR_BUDGET = -4,
    DUPLEX_ERR_CLOCK = -5
} DuplexStatus;

typedef enum DuplexState {
    DUPLEX_IDLE = 0,
    DUPLEX_LISTENING = 1,
    DUPLEX_THINKING = 2,
    DUPLEX_SPEAKING = 3,
    DUPLEX_BARGE_IN = 4,
    DUPLEX_ABORTED = 5
} DuplexState;

#define DUPLEX_ACT_NONE       0u
#define DUPLEX_ACT_START_ASR  (1u << 0)
#define DUPLEX_ACT_COMMIT_ASR (1u << 1)
#define DUPLEX_ACT_CANCEL_TTS (1u << 2)
#define DUPLEX_ACT_START_TTS  (1u << 3)
#define DUPLEX_ACT_ABORT_TURN (1u << 4)

typedef struct DuplexConfig {
    int audio_route_verified;       /* D5 gate: default 0 (fail-closed) */
    float vad_onset_db;             /* default -32.0f */
    uint32_t vad_onset_ms;          /* default 120u */
    uint32_t endpoint_silence_ms;   /* default 650u */
    float barge_in_db;              /* default -24.0f */
    uint32_t barge_in_ms;           /* default 150u */
    float aec_margin_db;            /* default 6.0f */
    uint32_t max_turn_latency_ms;   /* default 1800u */
} DuplexConfig;

typedef struct DuplexFrame {
    uint64_t now_ms;
    float mic_db;
    float aec_residual_db;
    int tts_active;
} DuplexFrame;

typedef struct DuplexStepOut {
    DuplexState state;
    uint32_t actions;
    uint32_t turn_elapsed_ms;
    int barge_in_triggered;
} DuplexStepOut;

typedef struct DuplexController {
    DuplexConfig cfg;
    DuplexState state;
    int has_clock;
    uint64_t last_ms;
    uint64_t turn_start_ms;
    uint64_t vad_active_start_ms;
    uint64_t silence_start_ms;
    uint64_t barge_start_ms;
    int vad_active_tracking;
    int silence_tracking;
    int barge_tracking;
    uint64_t total_turns;
    uint64_t total_barge_ins;
    uint64_t total_budget_aborts;
    uint64_t total_false_triggers;
    int initialized;
} DuplexController;

const char* duplex_status_str(int status);
const char* duplex_state_str(DuplexState state);
void duplex_default_config(DuplexConfig* cfg);
int duplex_init(DuplexController* d, const DuplexConfig* cfg);
int duplex_set_audio_verified(DuplexController* d, int verified);
int duplex_reset(DuplexController* d);
int duplex_step(DuplexController* d, const DuplexFrame* frame, DuplexStepOut* out);
int duplex_notify_asr_ready(DuplexController* d, uint64_t now_ms, DuplexStepOut* out);
int duplex_notify_tts_begin(DuplexController* d, uint64_t now_ms, DuplexStepOut* out);
int duplex_notify_tts_end(DuplexController* d, uint64_t now_ms, DuplexStepOut* out);

#endif /* CHAT_DUPLEX_VOICE_H */
