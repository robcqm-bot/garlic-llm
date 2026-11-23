/* duplex_voice.c - Live duplex voice state machine, AEC barge-in and latency budget (P2-10). */
#include "duplex_voice.h"

#include <string.h>

static int finite_f(float x)
{
    return x == x && (x - x) == 0.0f;
}

static uint32_t clamp_elapsed_u32(uint64_t start_ms, uint64_t now_ms)
{
    uint64_t diff = (now_ms >= start_ms) ? (now_ms - start_ms) : 0u;
    return (diff > (uint64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)diff;
}

static void clear_tracking(DuplexController* d)
{
    d->vad_active_tracking = 0;
    d->silence_tracking = 0;
    d->barge_tracking = 0;
    d->vad_active_start_ms = 0u;
    d->silence_start_ms = 0u;
    d->barge_start_ms = 0u;
}

static void fill_out(const DuplexController* d, DuplexStepOut* out, uint64_t now_ms,
                     uint32_t actions, int barge_triggered)
{
    if (!out) { return; }
    out->state = d->state;
    out->actions = actions;
    out->barge_in_triggered = barge_triggered;
    if (d->state == DUPLEX_LISTENING || d->state == DUPLEX_THINKING ||
        d->state == DUPLEX_SPEAKING || d->state == DUPLEX_BARGE_IN) {
        out->turn_elapsed_ms = clamp_elapsed_u32(d->turn_start_ms, now_ms);
    } else if (d->vad_active_tracking) {
        out->turn_elapsed_ms = clamp_elapsed_u32(d->vad_active_start_ms, now_ms);
    } else {
        out->turn_elapsed_ms = 0u;
    }
}

static int valid_config(const DuplexConfig* cfg)
{
    if (!cfg) { return 0; }
    if (!finite_f(cfg->vad_onset_db) || !finite_f(cfg->barge_in_db) ||
        !finite_f(cfg->aec_margin_db) || cfg->aec_margin_db < 0.0f) {
        return 0;
    }
    if (cfg->vad_onset_ms == 0u || cfg->endpoint_silence_ms == 0u ||
        cfg->barge_in_ms == 0u || cfg->max_turn_latency_ms == 0u) {
        return 0;
    }
    return 1;
}

const char* duplex_status_str(int status)
{
    switch (status) {
        case DUPLEX_OK:             return "ok";
        case DUPLEX_ERR_ARG:        return "err-arg";
        case DUPLEX_ERR_AUDIO_GATE: return "err-audio-gate";
        case DUPLEX_ERR_STATE:      return "err-state";
        case DUPLEX_ERR_BUDGET:     return "err-budget";
        case DUPLEX_ERR_CLOCK:      return "err-clock";
        default:                    return "unknown-status";
    }
}

const char* duplex_state_str(DuplexState state)
{
    switch ((int)state) {
        case DUPLEX_IDLE:      return "idle";
        case DUPLEX_LISTENING: return "listening";
        case DUPLEX_THINKING:  return "thinking";
        case DUPLEX_SPEAKING:  return "speaking";
        case DUPLEX_BARGE_IN:  return "barge-in";
        case DUPLEX_ABORTED:   return "aborted";
        default:               return "unknown-state";
    }
}

void duplex_default_config(DuplexConfig* cfg)
{
    if (!cfg) { return; }
    memset(cfg, 0, sizeof(*cfg));
    cfg->audio_route_verified = 0;   /* fail-closed until D5 audio route passes */
    cfg->vad_onset_db = -32.0f;
    cfg->vad_onset_ms = 120u;
    cfg->endpoint_silence_ms = 650u;
    cfg->barge_in_db = -24.0f;
    cfg->barge_in_ms = 150u;
    cfg->aec_margin_db = 6.0f;
    cfg->max_turn_latency_ms = 1800u;
}

int duplex_init(DuplexController* d, const DuplexConfig* cfg)
{
    DuplexConfig local;
    if (!d) { return DUPLEX_ERR_ARG; }
    if (cfg) {
        local = *cfg;
    } else {
        duplex_default_config(&local);
    }
    if (!valid_config(&local)) { return DUPLEX_ERR_ARG; }
    memset(d, 0, sizeof(*d));
    d->cfg = local;
    d->cfg.audio_route_verified = local.audio_route_verified ? 1 : 0;
    d->state = DUPLEX_IDLE;
    d->initialized = 1;
    return DUPLEX_OK;
}

int duplex_set_audio_verified(DuplexController* d, int verified)
{
    if (!d || !d->initialized) { return DUPLEX_ERR_ARG; }
    d->cfg.audio_route_verified = verified ? 1 : 0;
    if (!d->cfg.audio_route_verified && d->state != DUPLEX_IDLE) {
        clear_tracking(d);
        d->state = DUPLEX_IDLE;
        d->turn_start_ms = 0u;
    }
    return DUPLEX_OK;
}

int duplex_reset(DuplexController* d)
{
    if (!d || !d->initialized) { return DUPLEX_ERR_ARG; }
    clear_tracking(d);
    d->state = DUPLEX_IDLE;
    d->has_clock = 0;
    d->last_ms = 0u;
    d->turn_start_ms = 0u;
    return DUPLEX_OK;
}

static int check_common(DuplexController* d, uint64_t now_ms, DuplexStepOut* out)
{
    if (out) { memset(out, 0, sizeof(*out)); }
    if (!d || !d->initialized) { return DUPLEX_ERR_ARG; }
    if (!d->cfg.audio_route_verified) { return DUPLEX_ERR_AUDIO_GATE; }
    if (d->has_clock && now_ms < d->last_ms) { return DUPLEX_ERR_CLOCK; }
    return DUPLEX_OK;
}

int duplex_step(DuplexController* d, const DuplexFrame* frame, DuplexStepOut* out)
{
    uint32_t actions = DUPLEX_ACT_NONE;
    int barge_triggered = 0;
    int rc;

    if (out) { memset(out, 0, sizeof(*out)); }
    if (!d || !d->initialized || !frame || !out) { return DUPLEX_ERR_ARG; }
    if (!finite_f(frame->mic_db) || !finite_f(frame->aec_residual_db)) {
        return DUPLEX_ERR_ARG;
    }
    rc = check_common(d, frame->now_ms, out);
    if (rc != DUPLEX_OK) { return rc; }

    d->has_clock = 1;
    d->last_ms = frame->now_ms;

    switch (d->state) {
        case DUPLEX_IDLE:
        case DUPLEX_ABORTED:
            if (frame->mic_db >= d->cfg.vad_onset_db) {
                if (!d->vad_active_tracking) {
                    d->vad_active_tracking = 1;
                    d->vad_active_start_ms = frame->now_ms;
                }
                if ((frame->now_ms - d->vad_active_start_ms) >= (uint64_t)d->cfg.vad_onset_ms) {
                    d->turn_start_ms = d->vad_active_start_ms;
                    clear_tracking(d);
                    d->state = DUPLEX_LISTENING;
                    actions |= DUPLEX_ACT_START_ASR;
                }
            } else if (d->vad_active_tracking) {
                d->vad_active_tracking = 0;
                d->vad_active_start_ms = 0u;
                d->total_false_triggers++;
            }
            break;

        case DUPLEX_LISTENING:
            if ((frame->now_ms - d->turn_start_ms) > (uint64_t)d->cfg.max_turn_latency_ms) {
                clear_tracking(d);
                d->state = DUPLEX_ABORTED;
                d->total_budget_aborts++;
                fill_out(d, out, frame->now_ms, DUPLEX_ACT_ABORT_TURN, 0);
                return DUPLEX_ERR_BUDGET;
            }
            if (frame->mic_db < d->cfg.vad_onset_db) {
                if (!d->silence_tracking) {
                    d->silence_tracking = 1;
                    d->silence_start_ms = frame->now_ms;
                }
                if ((frame->now_ms - d->silence_start_ms) >= (uint64_t)d->cfg.endpoint_silence_ms) {
                    clear_tracking(d);
                    d->state = DUPLEX_THINKING;
                    d->turn_start_ms = frame->now_ms;
                    actions |= DUPLEX_ACT_COMMIT_ASR;
                }
            } else {
                d->silence_tracking = 0;
                d->silence_start_ms = 0u;
            }
            break;

        case DUPLEX_THINKING:
            if ((frame->now_ms - d->turn_start_ms) > (uint64_t)d->cfg.max_turn_latency_ms) {
                clear_tracking(d);
                d->state = DUPLEX_ABORTED;
                d->total_budget_aborts++;
                fill_out(d, out, frame->now_ms, DUPLEX_ACT_ABORT_TURN, 0);
                return DUPLEX_ERR_BUDGET;
            }
            break;

        case DUPLEX_SPEAKING: {
            int above = (frame->mic_db >= d->cfg.barge_in_db) &&
                        (frame->mic_db >= (frame->aec_residual_db + d->cfg.aec_margin_db));
            if (above) {
                if (!d->barge_tracking) {
                    d->barge_tracking = 1;
                    d->barge_start_ms = frame->now_ms;
                }
                if ((frame->now_ms - d->barge_start_ms) >= (uint64_t)d->cfg.barge_in_ms) {
                    d->turn_start_ms = d->barge_start_ms;
                    clear_tracking(d);
                    d->state = DUPLEX_BARGE_IN;
                    d->total_barge_ins++;
                    barge_triggered = 1;
                    actions |= (DUPLEX_ACT_CANCEL_TTS | DUPLEX_ACT_START_ASR);
                }
            } else if (d->barge_tracking) {
                d->barge_tracking = 0;
                d->barge_start_ms = 0u;
                d->total_false_triggers++;
            }
            break;
        }

        case DUPLEX_BARGE_IN:
            if (!frame->tts_active) {
                clear_tracking(d);
                d->state = DUPLEX_LISTENING;
            }
            break;

        default:
            return DUPLEX_ERR_STATE;
    }

    fill_out(d, out, frame->now_ms, actions, barge_triggered);
    return DUPLEX_OK;
}

int duplex_notify_asr_ready(DuplexController* d, uint64_t now_ms, DuplexStepOut* out)
{
    int rc = check_common(d, now_ms, out);
    if (rc != DUPLEX_OK) { return rc; }
    if (d->state != DUPLEX_LISTENING) { return DUPLEX_ERR_STATE; }
    d->has_clock = 1;
    d->last_ms = now_ms;
    clear_tracking(d);
    d->state = DUPLEX_THINKING;
    d->turn_start_ms = now_ms;
    fill_out(d, out, now_ms, DUPLEX_ACT_COMMIT_ASR, 0);
    return DUPLEX_OK;
}

int duplex_notify_tts_begin(DuplexController* d, uint64_t now_ms, DuplexStepOut* out)
{
    int rc = check_common(d, now_ms, out);
    if (rc != DUPLEX_OK) { return rc; }
    if (d->state != DUPLEX_THINKING) { return DUPLEX_ERR_STATE; }
    d->has_clock = 1;
    d->last_ms = now_ms;
    if ((now_ms - d->turn_start_ms) > (uint64_t)d->cfg.max_turn_latency_ms) {
        clear_tracking(d);
        d->state = DUPLEX_ABORTED;
        d->total_budget_aborts++;
        fill_out(d, out, now_ms, DUPLEX_ACT_ABORT_TURN, 0);
        return DUPLEX_ERR_BUDGET;
    }
    clear_tracking(d);
    d->state = DUPLEX_SPEAKING;
    fill_out(d, out, now_ms, DUPLEX_ACT_START_TTS, 0);
    return DUPLEX_OK;
}

int duplex_notify_tts_end(DuplexController* d, uint64_t now_ms, DuplexStepOut* out)
{
    int rc = check_common(d, now_ms, out);
    if (rc != DUPLEX_OK) { return rc; }
    if (d->state == DUPLEX_SPEAKING) {
        d->has_clock = 1;
        d->last_ms = now_ms;
        clear_tracking(d);
        d->state = DUPLEX_IDLE;
        d->total_turns++;
        fill_out(d, out, now_ms, DUPLEX_ACT_NONE, 0);
        return DUPLEX_OK;
    }
    if (d->state == DUPLEX_BARGE_IN) {
        d->has_clock = 1;
        d->last_ms = now_ms;
        clear_tracking(d);
        d->state = DUPLEX_LISTENING;
        fill_out(d, out, now_ms, DUPLEX_ACT_NONE, 0);
        return DUPLEX_OK;
    }
    return DUPLEX_ERR_STATE;
}
