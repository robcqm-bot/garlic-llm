/* tests/duplex_voice_test.c - Host unit tests for P2-10 live duplex voice controller. */
#include <stdio.h>
#include <string.h>

#include "duplex_voice.h"

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static DuplexFrame make_frame(uint64_t now_ms, float mic_db, float aec_db, int tts_active)
{
    DuplexFrame f;
    f.now_ms = now_ms;
    f.mic_db = mic_db;
    f.aec_residual_db = aec_db;
    f.tts_active = tts_active;
    return f;
}

static void test_strings_defaults_and_d5_gate(void)
{
    DuplexController ctrl;
    DuplexConfig cfg;
    DuplexFrame fr;
    DuplexStepOut out;
    int s;
    float nan_val = 0.0f;
    volatile float zero = 0.0f;
    nan_val = zero / zero;

    for (s = 0; s >= -5; s--) {
        CHECK(strcmp(duplex_status_str(s), "unknown-status") != 0);
    }
    CHECK(strcmp(duplex_status_str(-99), "unknown-status") == 0);
    for (s = 0; s <= 5; s++) {
        CHECK(strcmp(duplex_state_str((DuplexState)s), "unknown-state") != 0);
    }
    CHECK(strcmp(duplex_state_str((DuplexState)99), "unknown-state") == 0);

    CHECK(duplex_init(NULL, NULL) == DUPLEX_ERR_ARG);
    duplex_default_config(&cfg);
    CHECK(cfg.audio_route_verified == 0);
    cfg.vad_onset_ms = 0u;
    CHECK(duplex_init(&ctrl, &cfg) == DUPLEX_ERR_ARG);
    duplex_default_config(&cfg);
    cfg.aec_margin_db = -1.0f;
    CHECK(duplex_init(&ctrl, &cfg) == DUPLEX_ERR_ARG);
    duplex_default_config(&cfg);
    cfg.vad_onset_db = nan_val;
    CHECK(duplex_init(&ctrl, &cfg) == DUPLEX_ERR_ARG);

    /* Fail-closed Experimento D5 hardware audio gate */
    CHECK(duplex_init(&ctrl, NULL) == DUPLEX_OK);
    fr = make_frame(100u, -18.0f, -50.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_ERR_AUDIO_GATE);
    CHECK(duplex_notify_asr_ready(&ctrl, 100u, &out) == DUPLEX_ERR_AUDIO_GATE);
    CHECK(duplex_notify_tts_begin(&ctrl, 100u, &out) == DUPLEX_ERR_AUDIO_GATE);
    CHECK(duplex_notify_tts_end(&ctrl, 100u, &out) == DUPLEX_ERR_AUDIO_GATE);

    CHECK(duplex_set_audio_verified(&ctrl, 1) == DUPLEX_OK);
    fr.mic_db = nan_val;
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_ERR_ARG);

    /* Monotonic clock check */
    fr = make_frame(500u, -45.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    fr = make_frame(499u, -45.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_ERR_CLOCK);
}

static void test_vad_false_trigger_and_full_turn(void)
{
    DuplexController ctrl;
    DuplexConfig cfg;
    DuplexFrame fr;
    DuplexStepOut out;

    duplex_default_config(&cfg);
    cfg.audio_route_verified = 1;
    CHECK(duplex_init(&ctrl, &cfg) == DUPLEX_OK);

    /* Short 60ms spike below vad_onset_ms=120 -> false trigger */
    fr = make_frame(1000u, -25.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_IDLE);
    fr = make_frame(1060u, -50.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_IDLE);
    CHECK(ctrl.total_false_triggers == 1u);

    /* Sustained >= 120ms onset -> LISTENING + START_ASR */
    fr = make_frame(1200u, -22.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    fr = make_frame(1320u, -20.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_LISTENING);
    CHECK(out.actions == DUPLEX_ACT_START_ASR);

    /* Endpoint silence >= 650ms -> THINKING + COMMIT_ASR */
    fr = make_frame(1400u, -48.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_LISTENING);
    fr = make_frame(2050u, -48.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_THINKING);
    CHECK(out.actions == DUPLEX_ACT_COMMIT_ASR);

    CHECK(duplex_notify_tts_begin(&ctrl, 2400u, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_SPEAKING);
    CHECK(out.actions == DUPLEX_ACT_START_TTS);

    CHECK(duplex_notify_tts_end(&ctrl, 3000u, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_IDLE);
    CHECK(ctrl.total_turns == 1u);
}

static void test_aec_barge_in_and_asr_ready(void)
{
    DuplexController ctrl;
    DuplexConfig cfg;
    DuplexFrame fr;
    DuplexStepOut out;

    duplex_default_config(&cfg);
    cfg.audio_route_verified = 1;
    CHECK(duplex_init(&ctrl, &cfg) == DUPLEX_OK);

    fr = make_frame(100u, -20.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    fr = make_frame(220u, -20.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_LISTENING);

    CHECK(duplex_notify_asr_ready(&ctrl, 500u, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_THINKING);
    CHECK(duplex_notify_asr_ready(&ctrl, 510u, &out) == DUPLEX_ERR_STATE);
    CHECK(duplex_notify_tts_begin(&ctrl, 700u, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_SPEAKING);

    /* Loud mic caused by speaker echo (mic=-18, aec=-20 -> diff 2dB < 6dB margin) */
    fr = make_frame(800u, -18.0f, -20.0f, 1);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    fr = make_frame(1000u, -18.0f, -20.0f, 1);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_SPEAKING);
    CHECK(out.barge_in_triggered == 0);
    CHECK(ctrl.total_barge_ins == 0u);

    /* Real user barge-in above both barge_in_db and aec+margin for >= 150ms */
    fr = make_frame(1100u, -12.0f, -22.0f, 1);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    fr = make_frame(1250u, -12.0f, -22.0f, 1);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_BARGE_IN);
    CHECK(out.barge_in_triggered == 1);
    CHECK(out.actions == (DUPLEX_ACT_CANCEL_TTS | DUPLEX_ACT_START_ASR));
    CHECK(ctrl.total_barge_ins == 1u);

    /* Once TTS stops, smooth transition back to LISTENING */
    fr = make_frame(1280u, -20.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_LISTENING);
}

static void test_budget_aborts_and_gate_revoke(void)
{
    DuplexController ctrl;
    DuplexConfig cfg;
    DuplexFrame fr;
    DuplexStepOut out;

    duplex_default_config(&cfg);
    cfg.audio_route_verified = 1;
    cfg.max_turn_latency_ms = 500u;
    CHECK(duplex_init(&ctrl, &cfg) == DUPLEX_OK);

    /* Budget abort in THINKING */
    fr = make_frame(100u, -20.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    fr = make_frame(220u, -20.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    CHECK(duplex_notify_asr_ready(&ctrl, 300u, &out) == DUPLEX_OK);
    fr = make_frame(801u, -50.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_ERR_BUDGET);
    CHECK(out.state == DUPLEX_ABORTED);
    CHECK(out.actions == DUPLEX_ACT_ABORT_TURN);
    CHECK(ctrl.total_budget_aborts == 1u);

    /* Recovery from ABORTED on fresh speech + budget abort in notify_tts_begin */
    fr = make_frame(900u, -20.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    fr = make_frame(1020u, -20.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    CHECK(out.state == DUPLEX_LISTENING);
    CHECK(duplex_notify_asr_ready(&ctrl, 1100u, &out) == DUPLEX_OK);
    CHECK(duplex_notify_tts_begin(&ctrl, 1601u, &out) == DUPLEX_ERR_BUDGET);
    CHECK(ctrl.state == DUPLEX_ABORTED);
    CHECK(ctrl.total_budget_aborts == 2u);

    /* Revoking audio route mid-turn drops safely back to IDLE and rejects further steps */
    fr = make_frame(2000u, -20.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    fr = make_frame(2120u, -20.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_OK);
    CHECK(ctrl.state == DUPLEX_LISTENING);
    CHECK(duplex_set_audio_verified(&ctrl, 0) == DUPLEX_OK);
    CHECK(ctrl.state == DUPLEX_IDLE);
    fr = make_frame(2200u, -20.0f, -60.0f, 0);
    CHECK(duplex_step(&ctrl, &fr, &out) == DUPLEX_ERR_AUDIO_GATE);

    CHECK(duplex_reset(&ctrl) == DUPLEX_OK);
    CHECK(ctrl.state == DUPLEX_IDLE);
}

int main(void)
{
    test_strings_defaults_and_d5_gate();
    test_vad_false_trigger_and_full_turn();
    test_aec_barge_in_and_asr_ready();
    test_budget_aborts_and_gate_revoke();
    printf("duplex_voice_test: %d checks, %d failed\n", g_checks, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
