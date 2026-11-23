/*
 * sofa_mode_test.c - Portable C99 host tests for PR-14 (P2-06 Sofa Mode).
 */
#include <stdio.h>
#include <string.h>

#include "sofa_mode.h"

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        g_checks++;                                                            \
        if (!(cond)) {                                                         \
            g_failed++;                                                        \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
        }                                                                      \
    } while (0)

typedef struct MockDs4 {
    int light_calls;
    uint8_t r;
    uint8_t g;
    uint8_t b;
} MockDs4;

static int mock_rumble(void* ctx, uint8_t s, uint8_t l)
{
    (void)ctx;
    (void)s;
    (void)l;
    return 0;
}

static int mock_light(void* ctx, uint8_t r, uint8_t g, uint8_t b)
{
    MockDs4* m = (MockDs4*)ctx;
    m->light_calls++;
    m->r = r;
    m->g = g;
    m->b = b;
    return 0;
}

static int is_zero(const void* p, size_t n)
{
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0u; i < n; i++) {
        if (b[i] != 0u) return 0;
    }
    return 1;
}

static void test_strings_init_and_bind_validation(void)
{
    const int codes[7] = {
        SOFA_OK, SOFA_ERR_ARG, SOFA_ERR_AUTH, SOFA_ERR_NOT_BOUND,
        SOFA_ERR_EXISTS, SOFA_ERR_LOCKED, SOFA_ERR_AUDIO_GATE
    };
    const char* strs[7];
    const char* unk = sofa_status_str(-99);
    SofaContext ctx;
    SofaConfig cfg = { 5000u, 0, 1 };

    CHECK(unk != NULL);
    for (int i = 0; i < 7; i++) {
        strs[i] = sofa_status_str(codes[i]);
        CHECK(strs[i] != NULL && strcmp(strs[i], unk) != 0);
        for (int j = 0; j < i; j++) {
            CHECK(strcmp(strs[i], strs[j]) != 0);
        }
    }

    CHECK(sofa_init(NULL, &cfg, 0u) == SOFA_ERR_ARG);
    CHECK(sofa_init(&ctx, NULL, 0u) == SOFA_ERR_ARG);
    CHECK(sofa_init(&ctx, &cfg, 100u) == SOFA_OK);
    CHECK(ctx.active_pad == -1);

    /* Reject bad pad index, clock, privacy, bad principals, duplicates. */
    CHECK(sofa_bind_pad(&ctx, 4u, "alice", SOFA_PRIVACY_PRIVATE, 1, 0, 100u) == SOFA_ERR_ARG);
    CHECK(sofa_bind_pad(&ctx, 0u, "alice", SOFA_PRIVACY_PRIVATE, 1, 0, 99u) == SOFA_ERR_ARG);
    CHECK(sofa_bind_pad(&ctx, 0u, "alice", (SofaPrivacy)9, 1, 0, 100u) == SOFA_ERR_ARG);
    CHECK(sofa_bind_pad(&ctx, 0u, NULL, SOFA_PRIVACY_PRIVATE, 1, 0, 100u) == SOFA_ERR_AUTH);
    CHECK(sofa_bind_pad(&ctx, 0u, "", SOFA_PRIVACY_PRIVATE, 1, 0, 100u) == SOFA_ERR_AUTH);
    CHECK(sofa_bind_pad(&ctx, 0u, "a*b", SOFA_PRIVACY_PRIVATE, 1, 0, 100u) == SOFA_ERR_AUTH);
    CHECK(sofa_bind_pad(&ctx, 0u, "a..b", SOFA_PRIVACY_PRIVATE, 1, 0, 100u) == SOFA_ERR_AUTH);

    CHECK(sofa_bind_pad(&ctx, 0u, "alice", SOFA_PRIVACY_PRIVATE, 1, 0, 100u) == SOFA_OK);
    CHECK(ctx.active_pad == 0);
    /* Cannot bind another user on an already-bound pad or bind duplicate principal on another pad. */
    CHECK(sofa_bind_pad(&ctx, 0u, "carol", SOFA_PRIVACY_PUBLIC, 0, 0, 101u) == SOFA_ERR_EXISTS);
    CHECK(sofa_bind_pad(&ctx, 1u, "alice", SOFA_PRIVACY_PUBLIC, 0, 0, 101u) == SOFA_ERR_EXISTS);
    CHECK(sofa_bind_pad(&ctx, 1u, "bob", SOFA_PRIVACY_PUBLIC, 0, 1, 102u) == SOFA_OK);
    CHECK(strcmp(ctx.pads[0].session_id, ctx.pads[1].session_id) != 0);
}

static void test_focus_ds4_sync_and_unbind_zeroing(void)
{
    SofaContext ctx;
    SofaConfig cfg = { 0u, 0, 1 };
    Ds4Feedback fb;
    MockDs4 m;
    Ds4DeviceOps ops;
    Ds4FeedbackConfig fb_cfg = { 0, 1, 128, 100 };
    uint8_t pad = 99u;
    char prin[SOFA_MAX_PRINCIPAL];
    char sess[SOFA_MAX_SESSION_ID];
    SofaPrivacy priv = SOFA_PRIVACY_PRIVATE;
    int tools = 99, shared = 99;

    memset(&m, 0, sizeof(m));
    ops.ctx = &m;
    ops.set_rumble = mock_rumble;
    ops.set_lightbar = mock_light;
    CHECK(ds4_fb_init(&fb, &ops, &fb_cfg, 0) == DS4_OK);

    CHECK(sofa_init(&ctx, &cfg, 10u) == SOFA_OK);
    CHECK(sofa_bind_pad(&ctx, 0u, "alice", SOFA_PRIVACY_PRIVATE, 1, 0, 20u) == SOFA_OK);
    CHECK(sofa_bind_pad(&ctx, 1u, "bob", SOFA_PRIVACY_PUBLIC, 0, 1, 30u) == SOFA_OK);

    /* Focusing pad 0 sets Ds4Feedback private lightbar. */
    CHECK(sofa_focus_pad(&ctx, 0u, 40u, &fb) == SOFA_OK);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PRIVATE);
    CHECK(sofa_active_identity(&ctx, &pad, prin, sess, &priv, &tools, &shared) == SOFA_OK);
    CHECK(pad == 0u && strcmp(prin, "alice") == 0 && priv == SOFA_PRIVACY_PRIVATE);
    CHECK(tools == 1 && shared == 0);

    /* Switching focus to pad 1 flips Ds4Feedback to public lightbar. */
    CHECK(sofa_focus_pad(&ctx, 1u, 50u, &fb) == SOFA_OK);
    CHECK(fb.light_state == DS4_LIGHT_IDLE_PUBLIC);
    CHECK(sofa_active_identity(&ctx, &pad, prin, sess, &priv, &tools, &shared) == SOFA_OK);
    CHECK(pad == 1u && strcmp(prin, "bob") == 0 && priv == SOFA_PRIVACY_PUBLIC);
    CHECK(tools == 0 && shared == 1);

    /* Unbinding active pad clears slot RAM and active_pad == -1 (never auto-falls back to alice!). */
    CHECK(sofa_unbind_pad(&ctx, 1u, 60u) == SOFA_OK);
    CHECK(is_zero(&ctx.pads[1], sizeof(ctx.pads[1])));
    CHECK(ctx.active_pad == -1);

    /* Active identity error clears every output parameter up front. */
    pad = 9u;
    memset(prin, 0xAA, sizeof(prin));
    memset(sess, 0xAA, sizeof(sess));
    priv = SOFA_PRIVACY_PRIVATE;
    tools = 1;
    shared = 1;
    CHECK(sofa_active_identity(&ctx, &pad, prin, sess, &priv, &tools, &shared) == SOFA_ERR_NOT_BOUND);
    CHECK(pad == 0u && is_zero(prin, sizeof(prin)) && is_zero(sess, sizeof(sess)));
    CHECK(priv == SOFA_PRIVACY_PUBLIC && tools == 0 && shared == 0);
}

static void test_autolock_unlock_isolation_and_d5_gate(void)
{
    SofaContext ctx;
    SofaConfig cfg = { 1000u, 0, 1 };
    uint32_t newly_locked = 0u;
    char prin[SOFA_MAX_PRINCIPAL];

    CHECK(sofa_init(&ctx, &cfg, 0u) == SOFA_OK);
    CHECK(sofa_bind_pad(&ctx, 0u, "alice", SOFA_PRIVACY_PRIVATE, 1, 0, 100u) == SOFA_OK);
    CHECK(sofa_bind_pad(&ctx, 2u, "bob", SOFA_PRIVACY_PUBLIC, 1, 1, 500u) == SOFA_OK);

    /* Experiment D5 audio gate fails closed while private_audio_gate_passed == 0. */
    CHECK(sofa_request_private_audio(&ctx, 0u) == SOFA_ERR_AUDIO_GATE);

    /* Access isolation checks. */
    CHECK(sofa_can_access_session(&ctx, 0u, "alice", 1) == 1);
    CHECK(sofa_can_access_session(&ctx, 0u, "bob", 1) == 0);
    CHECK(sofa_can_access_session(&ctx, 0u, "bob", 0) == 0); /* alice allow_shared_memory=0 */
    CHECK(sofa_can_access_session(&ctx, 2u, "alice", 1) == 0); /* private resource blocked */
    CHECK(sofa_can_access_session(&ctx, 2u, "alice", 0) == 1); /* bob allow_shared_memory=1 */

    /* Auto-lock at t=1100 locks alice (idle >= 1000ms) and clears active_pad; bob still unlocked. */
    CHECK(sofa_tick(&ctx, 1100u, &newly_locked) == SOFA_OK);
    CHECK(newly_locked == 1u);
    CHECK(ctx.pads[0].locked == 1 && ctx.pads[2].locked == 0 && ctx.active_pad == -1);
    CHECK(sofa_focus_pad(&ctx, 0u, 1101u, NULL) == SOFA_ERR_LOCKED);
    CHECK(sofa_can_access_session(&ctx, 0u, "alice", 1) == 0);
    CHECK(sofa_request_private_audio(&ctx, 0u) == SOFA_ERR_LOCKED);

    /* Wrong principal cannot unlock pad 0; right principal unlocks cleanly. */
    CHECK(sofa_unlock_pad(&ctx, 0u, "bob", 1102u) == SOFA_ERR_AUTH);
    CHECK(sofa_unlock_pad(&ctx, 0u, "alice", 1103u) == SOFA_OK);
    CHECK(sofa_focus_pad(&ctx, 0u, 1104u, NULL) == SOFA_OK);
    CHECK(sofa_active_identity(&ctx, NULL, prin, NULL, NULL, NULL, NULL) == SOFA_OK);
    CHECK(strcmp(prin, "alice") == 0);

    /* Only when D5 hardware gate is explicitly marked passed may private audio return SOFA_OK. */
    cfg.private_audio_gate_passed = 1;
    CHECK(sofa_init(&ctx, &cfg, 0u) == SOFA_OK);
    CHECK(sofa_bind_pad(&ctx, 0u, "alice", SOFA_PRIVACY_PRIVATE, 1, 0, 10u) == SOFA_OK);
    CHECK(sofa_request_private_audio(&ctx, 0u) == SOFA_OK);
}

int main(void)
{
    printf("== sofa_mode_test ==\n");
    test_strings_init_and_bind_validation();
    printf("group 1: strings/init/bind validation\n");
    test_focus_ds4_sync_and_unbind_zeroing();
    printf("group 2: focus/ds4 sync/unbind zeroing\n");
    test_autolock_unlock_isolation_and_d5_gate();
    printf("group 3: autolock/unlock/isolation/D5 gate\n");
    printf("checks=%d failed=%d\n", g_checks, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
