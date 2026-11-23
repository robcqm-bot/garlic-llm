/* bg_sched_test.c - Portable host test suite for bg_sched (P2-07 step 2.3).
 *
 * Covers: string helpers, init/submit validation, standby/busy/thermal gates
 * (integrated with the real ThermalGov), fractional credit recharge and
 * priority dispatch, and complete/retry/cancel semantics. Plain C99, no
 * allocation, exits 0 only when every check passes.
 */

#include <stdio.h>
#include <string.h>
#include <limits.h>

#include "bg_sched.h"
#include "thermal_gov.h"

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        g_checks++;                                                       \
        if (!(cond)) {                                                    \
            g_failed++;                                                   \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                 \
    } while (0)

static BgSched g_sched;      /* big: never on the stack */
static ThermalGov g_gov;     /* big: never on the stack */

/* ---- Helpers ---- */

static BgSchedConfig make_cfg(uint32_t maxc, uint32_t initc, uint32_t nrate,
                              uint32_t prate, uint32_t backoff_ms)
{
    BgSchedConfig cfg;
    cfg.max_credits = maxc;
    cfg.initial_credits = initc;
    cfg.normal_recharge_per_sec = nrate;
    cfg.preventive_recharge_per_sec = prate;
    cfg.retry_backoff_ms = backoff_ms;
    return cfg;
}

static BgJobSpec make_spec(const char* name, BgPriority prio, uint32_t cost,
                           int allow_prev, uint32_t retries, uint64_t nb_ms)
{
    BgJobSpec sp;
    sp.name = name;
    sp.priority = prio;
    sp.credit_cost = cost;
    sp.allow_in_preventive = allow_prev;
    sp.max_retries = retries;
    sp.not_before_ms = nb_ms;
    return sp;
}

static uint64_t submit_ok(BgSched* s, const char* name, BgPriority prio,
                          uint32_t cost, int allow_prev, uint32_t retries,
                          uint64_t nb_ms, uint64_t now)
{
    BgJobSpec sp = make_spec(name, prio, cost, allow_prev, retries, nb_ms);
    uint64_t id = 0u;
    CHECK(bg_sched_submit(s, &sp, now, &id) == BG_OK);
    return id;
}

static int init_sched(uint32_t maxc, uint32_t initc, uint32_t nrate,
                      uint32_t prate, uint32_t backoff_ms, uint64_t now)
{
    BgSchedConfig cfg = make_cfg(maxc, initc, nrate, prate, backoff_ms);
    return bg_sched_init(&g_sched, &cfg, now);
}

static BgDecision tick_with(BgSched* s, uint64_t now, int awake, int busy,
                            ThermalState th, BgTickResult* out)
{
    BgTickInput in;
    in.now_ms = now;
    in.console_awake = awake;
    in.foreground_busy = busy;
    in.thermal_state = th;
    CHECK(bg_sched_tick(s, &in, out) == BG_OK);
    return out->decision;
}

static ThermalState gov_feed(int32_t temp_mc, uint64_t now_ms)
{
    ThermalSample smp;
    ThermalDecision dec;
    memset(&smp, 0, sizeof(smp));
    smp.sensor_ok = 1;
    smp.temp_mc = temp_mc;
    smp.now_ms = now_ms;
    CHECK(thermal_gov_update(&g_gov, &smp, &dec) == THERMAL_OK);
    return dec.state;
}

/* ---- Group 1: strings, init and submit validation ---- */

static const char g_name48[] =
    "aaaaaaaa" "aaaaaaaa" "aaaaaaaa" "aaaaaaaa" "aaaaaaaa" "aaaaaaaa";
static const char g_name47[] =
    "aaaaaaaa" "aaaaaaaa" "aaaaaaaa" "aaaaaaaa" "aaaaaaaa" "aaaaaaa";

static void test_strings_init_and_submit_validation(void)
{
    const struct { int code; const char* name; } sts[] = {
        { BG_OK, "ok" },             { BG_ERR_ARG, "err_arg" },
        { BG_ERR_FULL, "err_full" }, { BG_ERR_NOT_FOUND, "err_not_found" },
        { BG_ERR_STATE, "err_state" }, { BG_ERR_EXISTS, "err_exists" }
    };
    const struct { BgPriority p; const char* name; } prios[] = {
        { BG_PRIO_LOW, "low" }, { BG_PRIO_NORMAL, "normal" },
        { BG_PRIO_HIGH, "high" }
    };
    const struct { BgDecision d; const char* name; } decs[] = {
        { BG_DECISION_DISPATCH, "dispatch" },
        { BG_DECISION_IDLE, "idle" },
        { BG_DECISION_PAUSED_STANDBY, "paused_standby" },
        { BG_DECISION_DEFERRED_BUSY, "deferred_busy" },
        { BG_DECISION_PAUSED_PROTECT, "paused_protect" },
        { BG_DECISION_DEFERRED_THERMAL, "deferred_thermal" },
        { BG_DECISION_DEFERRED_CREDITS, "deferred_credits" }
    };
    const char* sfb = bg_status_str(999);
    const char* pfb = bg_priority_str((BgPriority)99);
    const char* dfb = bg_decision_str((BgDecision)99);
    BgJobSpec sp;
    BgSchedConfig cfg;
    uint64_t ids[BG_MAX_JOBS];
    uint64_t id_dup;
    char nm[8];
    size_t i;
    int n;

    for (i = 0u; i < sizeof(sts) / sizeof(sts[0]); i++) {
        CHECK(strcmp(bg_status_str(sts[i].code), sts[i].name) == 0);
        CHECK(strcmp(sfb, sts[i].name) != 0);
    }
    for (i = 0u; i < sizeof(prios) / sizeof(prios[0]); i++) {
        CHECK(strcmp(bg_priority_str(prios[i].p), prios[i].name) == 0);
        CHECK(strcmp(pfb, prios[i].name) != 0);
    }
    for (i = 0u; i < sizeof(decs) / sizeof(decs[0]); i++) {
        CHECK(strcmp(bg_decision_str(decs[i].d), decs[i].name) == 0);
        CHECK(strcmp(dfb, decs[i].name) != 0);
    }

    cfg = make_cfg(100u, 100u, 5u, 2u, 100u);
    CHECK(bg_sched_init(NULL, &cfg, 0u) == BG_ERR_ARG);
    CHECK(bg_sched_init(&g_sched, NULL, 0u) == BG_ERR_ARG);
    cfg = make_cfg(0u, 0u, 5u, 2u, 100u);
    CHECK(bg_sched_init(&g_sched, &cfg, 0u) == BG_ERR_ARG);
    cfg = make_cfg(100u, 101u, 5u, 2u, 100u);
    CHECK(bg_sched_init(&g_sched, &cfg, 0u) == BG_ERR_ARG);
    cfg = make_cfg(100u, 100u, 0u, 2u, 100u);
    CHECK(bg_sched_init(&g_sched, &cfg, 0u) == BG_ERR_ARG);
    cfg = make_cfg(100u, 100u, 5u, 6u, 100u);
    CHECK(bg_sched_init(&g_sched, &cfg, 0u) == BG_ERR_ARG);
    cfg = make_cfg(100u, 100u, 5u, 2u, 100u);
    CHECK(bg_sched_init(&g_sched, &cfg, 1000u) == BG_OK);
    CHECK(g_sched.credits == 100u);

    CHECK(bg_sched_submit(&g_sched, NULL, 1000u, NULL) == BG_ERR_ARG);
    sp = make_spec("ok", BG_PRIO_NORMAL, 1u, 0, 0u, 0u);
    CHECK(bg_sched_submit(&g_sched, &sp, 999u, NULL) == BG_ERR_ARG); /* clock back */
    sp = make_spec("", BG_PRIO_NORMAL, 1u, 0, 0u, 0u);
    CHECK(bg_sched_submit(&g_sched, &sp, 1000u, NULL) == BG_ERR_ARG);
    sp = make_spec("Job", BG_PRIO_NORMAL, 1u, 0, 0u, 0u);
    CHECK(bg_sched_submit(&g_sched, &sp, 1000u, NULL) == BG_ERR_ARG);
    sp = make_spec("j*b", BG_PRIO_NORMAL, 1u, 0, 0u, 0u);
    CHECK(bg_sched_submit(&g_sched, &sp, 1000u, NULL) == BG_ERR_ARG);
    sp = make_spec("j b", BG_PRIO_NORMAL, 1u, 0, 0u, 0u);
    CHECK(bg_sched_submit(&g_sched, &sp, 1000u, NULL) == BG_ERR_ARG);
    sp = make_spec("a..b", BG_PRIO_NORMAL, 1u, 0, 0u, 0u);
    CHECK(bg_sched_submit(&g_sched, &sp, 1000u, NULL) == BG_ERR_ARG);
    sp = make_spec(g_name48, BG_PRIO_NORMAL, 1u, 0, 0u, 0u);
    CHECK(bg_sched_submit(&g_sched, &sp, 1000u, NULL) == BG_ERR_ARG);
    sp = make_spec("ok", (BgPriority)99, 1u, 0, 0u, 0u);
    CHECK(bg_sched_submit(&g_sched, &sp, 1000u, NULL) == BG_ERR_ARG);
    sp = make_spec("ok", BG_PRIO_NORMAL, 0u, 0, 0u, 0u);
    CHECK(bg_sched_submit(&g_sched, &sp, 1000u, NULL) == BG_ERR_ARG);
    sp = make_spec("ok", BG_PRIO_NORMAL, 101u, 0, 0u, 0u);
    CHECK(bg_sched_submit(&g_sched, &sp, 1000u, NULL) == BG_ERR_ARG);

    /* Duplicate active name. */
    id_dup = submit_ok(&g_sched, "dup", BG_PRIO_NORMAL, 1u, 0, 0u, 0u, 1000u);
    sp = make_spec("dup", BG_PRIO_NORMAL, 1u, 0, 0u, 0u);
    CHECK(bg_sched_submit(&g_sched, &sp, 1000u, NULL) == BG_ERR_EXISTS);
    CHECK(bg_sched_cancel(&g_sched, id_dup, 1001u) == BG_OK);

    /* Fill the table, hit BG_ERR_FULL, then recycle terminal slots. */
    for (n = 0; n < (int)BG_MAX_JOBS; n++) {
        nm[0] = 'j';
        nm[1] = (char)('0' + (n / 10));
        nm[2] = (char)('0' + (n % 10));
        nm[3] = '\0';
        ids[n] = submit_ok(&g_sched, nm, BG_PRIO_NORMAL, 1u, 0, 0u, 0u, 1002u);
    }
    sp = make_spec("j32", BG_PRIO_NORMAL, 1u, 0, 0u, 0u);
    CHECK(bg_sched_submit(&g_sched, &sp, 1002u, NULL) == BG_ERR_FULL);
    CHECK(bg_sched_cancel(&g_sched, ids[5], 1003u) == BG_OK);
    CHECK(bg_sched_find(&g_sched, ids[5]) != NULL);   /* still findable */
    CHECK(bg_sched_find(&g_sched, ids[5])->state == BG_JOB_CANCELLED);
    ids[5] = submit_ok(&g_sched, g_name47, BG_PRIO_NORMAL, 1u, 0, 0u, 0u, 1004u);
    CHECK(bg_sched_cancel(&g_sched, ids[10], 1005u) == BG_OK);
    ids[10] = submit_ok(&g_sched, "j32", BG_PRIO_NORMAL, 1u, 0, 0u, 0u, 1006u);
    CHECK(bg_sched_find(&g_sched, 0u) == NULL);
    CHECK(bg_sched_find(&g_sched, 0xDEADBEEFULL) == NULL);
}

/* ---- Group 2: gates (standby/busy/thermal) with the real governor ---- */

static void test_gates_standby_busy_and_thermal_gov(void)
{
    ThermalGovConfig gcfg;
    BgTickResult res;
    uint64_t ida, idb, idc, idf;

    gcfg.temp_preventive_mc = 75000;
    gcfg.temp_protect_mc = 85000;
    gcfg.hysteresis_mc = 5000;
    gcfg.min_hold_ms = 1000u;
    gcfg.max_sensor_errors = 3u;
    gcfg.normal_max_k = 2u;
    gcfg.preventive_max_k = 1u;
    CHECK(thermal_gov_init(&g_gov, &gcfg) == THERMAL_OK);
    CHECK(gov_feed(40000, 0u) == THERMAL_STATE_NORMAL);

    CHECK(init_sched(100u, 20u, 5u, 2u, 200u, 0u) == BG_OK);
    ida = submit_ok(&g_sched, "joba", BG_PRIO_NORMAL, 5u, 0, 0u, 0u, 1000u);
    CHECK(gov_feed(40000, 1000u) == THERMAL_STATE_NORMAL);
    CHECK(tick_with(&g_sched, 1000u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.job_id == ida);
    CHECK(res.credits_after == 15u);

    CHECK(gov_feed(76000, 1500u) == THERMAL_STATE_PREVENTIVE);
    CHECK(tick_with(&g_sched, 1500u, 1, 0, THERMAL_STATE_PREVENTIVE, &res) ==
          BG_DECISION_DEFERRED_BUSY);
    CHECK(res.should_yield_running == 1);
    CHECK(res.credits_after == 16u);

    CHECK(gov_feed(86000, 1600u) == THERMAL_STATE_PROTECT);
    CHECK(tick_with(&g_sched, 1600u, 1, 0, THERMAL_STATE_PROTECT, &res) ==
          BG_DECISION_PAUSED_PROTECT);
    CHECK(res.should_yield_running == 1);
    CHECK(res.credits_after == 16u);          /* no recharge in PROTECT */

    CHECK(tick_with(&g_sched, 1700u, 0, 0, THERMAL_STATE_PROTECT, &res) ==
          BG_DECISION_PAUSED_STANDBY);
    CHECK(res.should_yield_running == 1);
    CHECK(res.credits_after == 16u);          /* no recharge in standby */

    CHECK(gov_feed(76000, 2700u) == THERMAL_STATE_PREVENTIVE); /* hysteresis exit */
    CHECK(tick_with(&g_sched, 2700u, 1, 0, THERMAL_STATE_PREVENTIVE, &res) ==
          BG_DECISION_DEFERRED_BUSY);
    CHECK(res.should_yield_running == 1);     /* non-preventive job running */
    CHECK(bg_sched_complete(&g_sched, ida, 1, 2800u) == BG_OK);
    CHECK(tick_with(&g_sched, 2800u, 1, 0, THERMAL_STATE_PREVENTIVE, &res) ==
          BG_DECISION_IDLE);
    CHECK(res.credits_after == 18u);          /* completed: no refund */

    idb = submit_ok(&g_sched, "jobb", BG_PRIO_NORMAL, 5u, 0, 0u, 0u, 2850u);
    CHECK(tick_with(&g_sched, 2850u, 1, 0, THERMAL_STATE_PREVENTIVE, &res) ==
          BG_DECISION_DEFERRED_THERMAL);
    CHECK(res.should_yield_running == 0);
    idc = submit_ok(&g_sched, "jobc", BG_PRIO_NORMAL, 5u, 1, 0u, 0u, 2900u);
    CHECK(tick_with(&g_sched, 2900u, 1, 0, THERMAL_STATE_PREVENTIVE, &res) ==
          BG_DECISION_DISPATCH);              /* allow_in_preventive runs */
    CHECK(res.job_id == idc);
    CHECK(bg_sched_complete(&g_sched, idc, 1, 3000u) == BG_OK);

    CHECK(gov_feed(69000, 3100u) == THERMAL_STATE_PREVENTIVE); /* min hold */
    CHECK(tick_with(&g_sched, 3100u, 1, 0, THERMAL_STATE_PREVENTIVE, &res) ==
          BG_DECISION_DEFERRED_THERMAL);
    CHECK(gov_feed(69000, 3800u) == THERMAL_STATE_NORMAL);
    CHECK(tick_with(&g_sched, 3800u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.job_id == idb);
    CHECK(bg_sched_complete(&g_sched, idb, 1, 3900u) == BG_OK);

    /* foreground_busy gate, with and without a running job. */
    idf = submit_ok(&g_sched, "fg", BG_PRIO_NORMAL, 1u, 0, 0u, 0u, 3950u);
    CHECK(tick_with(&g_sched, 3950u, 1, 1, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DEFERRED_BUSY);
    CHECK(res.should_yield_running == 0);
    CHECK(tick_with(&g_sched, 4000u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.job_id == idf);
    CHECK(tick_with(&g_sched, 4100u, 1, 1, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DEFERRED_BUSY);
    CHECK(res.should_yield_running == 1);
    CHECK(bg_sched_complete(&g_sched, idf, 1, 4200u) == BG_OK);
    CHECK(tick_with(&g_sched, 4200u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_IDLE);
    CHECK(res.credits_after == 11u);
}

/* ---- Group 3: fractional recharge, cap, priority and not_before ---- */

static void test_credits_fractional_recharge_and_priority(void)
{
    BgTickResult res;
    uint64_t idf, idl, idh, idn, idf1, idf2, idbig, idlow, idlater;
    int k;

    /* 10 ticks x 100 ms at 5 credits/s == exactly +5 credits. */
    CHECK(init_sched(100u, 0u, 5u, 1u, 100u, 0u) == BG_OK);
    idf = submit_ok(&g_sched, "frac", BG_PRIO_NORMAL, 10u, 0, 0u, 0u, 0u);
    for (k = 1; k <= 10; k++) {
        CHECK(tick_with(&g_sched, (uint64_t)(k * 100), 1, 0,
                        THERMAL_STATE_NORMAL, &res) == BG_DECISION_DEFERRED_CREDITS);
        if (k == 2) {
            CHECK(res.credits_after == 1u);   /* 200 ms: 1 credit, rem dropped */
        }
    }
    CHECK(res.credits_after == 5u);

    /* Huge time jump saturates exactly at max_credits, no overflow. */
    CHECK(tick_with(&g_sched, 0x7fffffffffffffffULL, 1, 0,
                    THERMAL_STATE_NORMAL, &res) == BG_DECISION_DISPATCH);
    CHECK(res.job_id == idf);
    CHECK(res.credits_after == 90u);          /* saturated at max, minus cost */
    CHECK(g_sched.credits == 90u);
    CHECK(bg_sched_complete(&g_sched, idf, 1, 0x7fffffffffffffffULL) == BG_OK);
    CHECK(tick_with(&g_sched, 0x7fffffffffffffffULL + 100000u, 1, 0,
                    THERMAL_STATE_NORMAL, &res) == BG_DECISION_IDLE);
    CHECK(res.credits_after == 100u);         /* cap exactly at max_credits */

    /* Strict priority HIGH > NORMAL > LOW. */
    CHECK(init_sched(100u, 100u, 5u, 2u, 100u, 0u) == BG_OK);
    idl = submit_ok(&g_sched, "plow", BG_PRIO_LOW, 1u, 0, 0u, 0u, 0u);
    idn = submit_ok(&g_sched, "pnorm", BG_PRIO_NORMAL, 1u, 0, 0u, 0u, 0u);
    idh = submit_ok(&g_sched, "phigh", BG_PRIO_HIGH, 1u, 0, 0u, 0u, 0u);
    CHECK(tick_with(&g_sched, 100u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.job_id == idh);
    CHECK(bg_sched_complete(&g_sched, idh, 1, 100u) == BG_OK);
    CHECK(tick_with(&g_sched, 200u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.job_id == idn);
    CHECK(bg_sched_complete(&g_sched, idn, 1, 200u) == BG_OK);
    CHECK(tick_with(&g_sched, 300u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.job_id == idl);
    CHECK(bg_sched_complete(&g_sched, idl, 1, 300u) == BG_OK);

    /* FIFO tie-break on equal priority: lower id first. */
    idf1 = submit_ok(&g_sched, "f1", BG_PRIO_NORMAL, 1u, 0, 0u, 0u, 300u);
    idf2 = submit_ok(&g_sched, "f2", BG_PRIO_NORMAL, 1u, 0, 0u, 0u, 300u);
    CHECK(tick_with(&g_sched, 400u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.job_id == idf1);
    CHECK(bg_sched_complete(&g_sched, idf1, 1, 400u) == BG_OK);
    CHECK(tick_with(&g_sched, 500u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.job_id == idf2);
    CHECK(bg_sched_complete(&g_sched, idf2, 1, 500u) == BG_OK);

    /* LOW must not steal credits from an unaffordable HIGH. */
    CHECK(init_sched(100u, 5u, 5u, 2u, 100u, 0u) == BG_OK);
    idbig = submit_ok(&g_sched, "bigh", BG_PRIO_HIGH, 8u, 0, 0u, 0u, 0u);
    idlow = submit_ok(&g_sched, "lowl", BG_PRIO_LOW, 2u, 0, 0u, 0u, 0u);
    CHECK(tick_with(&g_sched, 100u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DEFERRED_CREDITS);
    CHECK(res.credits_after == 5u);
    CHECK(res.job_id == 0u);
    CHECK(bg_sched_find(&g_sched, idbig)->state == BG_JOB_PENDING);
    CHECK(bg_sched_find(&g_sched, idlow)->state == BG_JOB_PENDING);

    /* not_before_ms defers dispatch until the time is reached. */
    CHECK(init_sched(100u, 100u, 5u, 2u, 100u, 0u) == BG_OK);
    idlater = submit_ok(&g_sched, "later", BG_PRIO_NORMAL, 1u, 0, 0u, 5000u, 0u);
    CHECK(tick_with(&g_sched, 1000u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_IDLE);
    CHECK(tick_with(&g_sched, 5000u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.job_id == idlater);
    CHECK(bg_sched_complete(&g_sched, idlater, 1, 5000u) == BG_OK);
}

/* ---- Group 4: complete, retry/backoff, cancel, no refund ---- */

static void test_complete_retry_backoff_cancel_and_no_refund(void)
{
    BgTickResult res;
    uint64_t ida, ida2, idfl, idr;

    CHECK(init_sched(100u, 10u, 5u, 2u, 200u, 0u) == BG_OK);
    ida = submit_ok(&g_sched, "okjob", BG_PRIO_NORMAL, 3u, 0, 0u, 0u, 0u);
    CHECK(tick_with(&g_sched, 100u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.credits_after == 7u);
    CHECK(bg_sched_complete(&g_sched, ida, 1, 200u) == BG_OK);
    CHECK(bg_sched_find(&g_sched, ida)->state == BG_JOB_DONE);
    CHECK(tick_with(&g_sched, 200u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_IDLE);
    CHECK(res.credits_after == 7u);           /* credits never refunded */
    ida2 = submit_ok(&g_sched, "okjob", BG_PRIO_NORMAL, 3u, 0, 0u, 0u, 200u);

    /* Cancel a PENDING job; second cancel is BG_ERR_STATE. */
    CHECK(bg_sched_cancel(&g_sched, ida2, 250u) == BG_OK);
    CHECK(bg_sched_find(&g_sched, ida2)->state == BG_JOB_CANCELLED);
    CHECK(bg_sched_cancel(&g_sched, ida2, 250u) == BG_ERR_STATE);

    /* Two retries with backoff, then BG_JOB_FAILED. */
    idfl = submit_ok(&g_sched, "flaky", BG_PRIO_NORMAL, 2u, 0, 2u, 0u, 300u);
    CHECK(tick_with(&g_sched, 300u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.credits_after == 5u);
    CHECK(bg_sched_complete(&g_sched, idfl, 0, 400u) == BG_OK);
    CHECK(bg_sched_find(&g_sched, idfl)->state == BG_JOB_PENDING);
    CHECK(bg_sched_find(&g_sched, idfl)->not_before_ms == 600u);
    CHECK(tick_with(&g_sched, 500u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_IDLE);                 /* backoff not elapsed */
    CHECK(tick_with(&g_sched, 600u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.job_id == idfl);
    CHECK(bg_sched_find(&g_sched, idfl)->attempts == 2u);
    CHECK(bg_sched_complete(&g_sched, idfl, 0, 700u) == BG_OK);
    CHECK(tick_with(&g_sched, 800u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_IDLE);
    CHECK(tick_with(&g_sched, 900u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.job_id == idfl);
    CHECK(bg_sched_complete(&g_sched, idfl, 0, 1000u) == BG_OK);
    CHECK(bg_sched_find(&g_sched, idfl)->state == BG_JOB_FAILED);
    CHECK(g_sched.stats.retried == 2u);
    CHECK(g_sched.stats.failed == 1u);

    /* Cancel a RUNNING job clears running_job_id. */
    idr = submit_ok(&g_sched, "cr", BG_PRIO_NORMAL, 1u, 0, 0u, 0u, 1100u);
    CHECK(tick_with(&g_sched, 1100u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_DISPATCH);
    CHECK(res.job_id == idr);
    CHECK(bg_sched_cancel(&g_sched, idr, 1200u) == BG_OK);
    CHECK(g_sched.running_job_id == 0u);
    CHECK(tick_with(&g_sched, 1300u, 1, 0, THERMAL_STATE_NORMAL, &res) ==
          BG_DECISION_IDLE);
    CHECK(bg_sched_cancel(&g_sched, idr, 1300u) == BG_ERR_STATE);

    CHECK(bg_sched_complete(&g_sched, 99999u, 1, 1400u) == BG_ERR_NOT_FOUND);
    CHECK(bg_sched_cancel(&g_sched, 99999u, 1400u) == BG_ERR_NOT_FOUND);
    CHECK(bg_sched_find(&g_sched, idr) != NULL);
    CHECK(bg_sched_find(&g_sched, idr)->state == BG_JOB_CANCELLED);
}

int main(void)
{
    printf("== bg_sched_test ==\n");
    test_strings_init_and_submit_validation();
    printf("group 1: strings/init/submit validation\n");
    test_gates_standby_busy_and_thermal_gov();
    printf("group 2: gates standby/busy/thermal (real governor)\n");
    test_credits_fractional_recharge_and_priority();
    printf("group 3: credits recharge/priority/not_before\n");
    test_complete_retry_backoff_cancel_and_no_refund();
    printf("group 4: complete/retry/cancel/no-refund\n");
    printf("checks=%d failed=%d\n", g_checks, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
