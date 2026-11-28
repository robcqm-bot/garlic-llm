/* bg_sched.c - Portable C99 background scheduler (P2-07 step 2.2).
 *
 * Implements the contract in bg_sched.h: job submission with a credit
 * budget, thermal/standby/foreground gates in strict order, and a single
 * running job slot. No allocation, no floating point, C99 strict.
 */

#include "bg_sched.h"

#include <string.h>
#include <limits.h>

/* ---- String helpers ---- */

const char* bg_status_str(int status)
{
    switch (status) {
    case BG_OK:            return "ok";
    case BG_ERR_ARG:       return "err_arg";
    case BG_ERR_FULL:      return "err_full";
    case BG_ERR_NOT_FOUND: return "err_not_found";
    case BG_ERR_STATE:     return "err_state";
    case BG_ERR_EXISTS:    return "err_exists";
    default:               return "unknown_status";
    }
}

const char* bg_priority_str(BgPriority p)
{
    switch (p) {
    case BG_PRIO_LOW:    return "low";
    case BG_PRIO_NORMAL: return "normal";
    case BG_PRIO_HIGH:   return "high";
    default:             return "unknown";
    }
}

const char* bg_decision_str(BgDecision d)
{
    switch (d) {
    case BG_DECISION_DISPATCH:         return "dispatch";
    case BG_DECISION_IDLE:             return "idle";
    case BG_DECISION_PAUSED_STANDBY:   return "paused_standby";
    case BG_DECISION_DEFERRED_BUSY:    return "deferred_busy";
    case BG_DECISION_PAUSED_PROTECT:   return "paused_protect";
    case BG_DECISION_DEFERRED_THERMAL: return "deferred_thermal";
    case BG_DECISION_DEFERRED_CREDITS: return "deferred_credits";
    default:                           return "unknown";
    }
}

/* ---- Internal helpers ---- */

/* Valid name: non-NULL, non-empty, shorter than BG_MAX_NAME (room for NUL),
 * only [a-z0-9._-], and no ".." substring. */
static int valid_job_name(const char* name)
{
    size_t i;
    size_t len;

    if (name == NULL) {
        return 0;
    }
    len = strlen(name);
    if (len == 0u || len >= (size_t)BG_MAX_NAME) {
        return 0;
    }
    for (i = 0u; i < len; i++) {
        char c = name[i];
        int ok = ((c >= 'a') && (c <= 'z')) ||
                 ((c >= '0') && (c <= '9')) ||
                 (c == '.') || (c == '_') || (c == '-');
        if (!ok) {
            return 0;
        }
    }
    if (strstr(name, "..") != NULL) {
        return 0;
    }
    return 1;
}

static BgJob* find_slot(BgSched* s, uint64_t job_id)
{
    uint32_t i;
    for (i = 0u; i < (uint32_t)BG_MAX_JOBS; i++) {
        if (s->jobs[i].used && s->jobs[i].id == job_id) {
            return &s->jobs[i];
        }
    }
    return NULL;
}

const BgJob* bg_sched_find(const BgSched* s, uint64_t job_id)
{
    uint32_t i;
    if (s == NULL) {
        return NULL;
    }
    for (i = 0u; i < (uint32_t)BG_MAX_JOBS; i++) {
        if (s->jobs[i].used && s->jobs[i].id == job_id) {
            return &s->jobs[i];
        }
    }
    return NULL;
}

/* ---- Public API ---- */

int bg_sched_init(BgSched* s, const BgSchedConfig* cfg, uint64_t now_ms)
{
    if (s == NULL || cfg == NULL ||
        cfg->max_credits == 0u ||
        cfg->initial_credits > cfg->max_credits ||
        cfg->normal_recharge_per_sec == 0u ||
        cfg->preventive_recharge_per_sec > cfg->normal_recharge_per_sec) {
        return BG_ERR_ARG;
    }
    memset(s, 0, sizeof(*s));
    s->cfg = *cfg;
    s->next_id = 1u;
    s->last_ms = now_ms;
    s->credits = cfg->initial_credits;
    s->initialized = 1;
    return BG_OK;
}

int bg_sched_submit(BgSched* s, const BgJobSpec* spec, uint64_t now_ms,
                    uint64_t* out_id)
{
    uint32_t i;
    BgJob* slot = NULL;

    if (s == NULL || !s->initialized || spec == NULL || now_ms < s->last_ms) {
        return BG_ERR_ARG;
    }
    if (!valid_job_name(spec->name) ||
        spec->priority < BG_PRIO_LOW || spec->priority > BG_PRIO_HIGH ||
        spec->credit_cost < 1u || spec->credit_cost > s->cfg.max_credits) {
        return BG_ERR_ARG;
    }
    /* Reject duplicate names among live jobs (pending or running). */
    for (i = 0u; i < (uint32_t)BG_MAX_JOBS; i++) {
        BgJob* j = &s->jobs[i];
        if (j->used &&
            (j->state == BG_JOB_PENDING || j->state == BG_JOB_RUNNING) &&
            strcmp(j->name, spec->name) == 0) {
            return BG_ERR_EXISTS;
        }
    }
    /* Prefer a free slot; otherwise recycle the first terminal slot. */
    for (i = 0u; i < (uint32_t)BG_MAX_JOBS; i++) {
        if (!s->jobs[i].used) {
            slot = &s->jobs[i];
            break;
        }
    }
    if (slot == NULL) {
        for (i = 0u; i < (uint32_t)BG_MAX_JOBS; i++) {
            BgJobState st = s->jobs[i].state;
            if (st == BG_JOB_DONE || st == BG_JOB_CANCELLED ||
                st == BG_JOB_FAILED) {
                slot = &s->jobs[i];
                break;
            }
        }
    }
    if (slot == NULL) {
        return BG_ERR_FULL;
    }
    memset(slot, 0, sizeof(*slot));
    slot->id = s->next_id++;
    {
        size_t k;
        for (k = 0u; k < (size_t)BG_MAX_NAME; k++) {
            slot->name[k] = spec->name[k];
            if (spec->name[k] == '\0') {
                break;
            }
        }
        slot->name[(size_t)BG_MAX_NAME - 1u] = '\0';
    }
    slot->priority = spec->priority;
    slot->credit_cost = spec->credit_cost;
    slot->allow_in_preventive = (spec->allow_in_preventive != 0) ? 1 : 0;
    slot->max_retries = spec->max_retries;
    slot->attempts = 0u;
    slot->not_before_ms = spec->not_before_ms;
    slot->submitted_ms = now_ms;
    slot->state = BG_JOB_PENDING;
    slot->used = 1;

    s->last_ms = now_ms;
    s->stats.submitted++;
    if (out_id != NULL) {
        *out_id = slot->id;
    }
    return BG_OK;
}

int bg_sched_tick(BgSched* s, const BgTickInput* in, BgTickResult* out)
{
    uint64_t elapsed_ms;
    uint32_t rate = 0u;
    uint32_t i;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (s == NULL || !s->initialized || in == NULL || out == NULL ||
        in->now_ms < s->last_ms ||
        in->thermal_state < THERMAL_STATE_NORMAL ||
        in->thermal_state > THERMAL_STATE_PROTECT) {
        return BG_ERR_ARG;
    }

    /* Credit recharge with fractional remainder (acc in ms*credits units). */
    elapsed_ms = in->now_ms - s->last_ms;
    s->last_ms = in->now_ms;
    if (!in->console_awake || in->thermal_state == THERMAL_STATE_PROTECT) {
        rate = 0u;
        s->credit_rem_ms = 0u;
    } else if (in->thermal_state == THERMAL_STATE_PREVENTIVE) {
        rate = s->cfg.preventive_recharge_per_sec;
    } else {
        rate = s->cfg.normal_recharge_per_sec;
    }
    if (rate > 0u && s->credits < s->cfg.max_credits) {
        if (elapsed_ms > (UINT64_MAX - s->credit_rem_ms) / (uint64_t)rate) {
            s->credits = s->cfg.max_credits;
            s->credit_rem_ms = 0u;
        } else {
            uint64_t acc = s->credit_rem_ms + elapsed_ms * (uint64_t)rate;
            uint64_t gain = acc / 1000u;
            uint64_t room = (uint64_t)(s->cfg.max_credits - s->credits);
            if (gain >= room) {
                s->credits = s->cfg.max_credits;
                s->credit_rem_ms = 0u;
            } else {
                s->credits += (uint32_t)gain;
                s->credit_rem_ms = acc % 1000u;
            }
        }
    } else if (s->credits >= s->cfg.max_credits) {
        s->credit_rem_ms = 0u;
    }
    out->credits_after = s->credits;

    /* Yield signal for a running job, evaluated before the gates. */
    if (s->running_job_id != 0u) {
        const BgJob* running = NULL;
        for (i = 0u; i < (uint32_t)BG_MAX_JOBS; i++) {
            if (s->jobs[i].used && s->jobs[i].id == s->running_job_id) {
                running = &s->jobs[i];
                break;
            }
        }
        out->should_yield_running =
            (!in->console_awake || in->foreground_busy != 0 ||
             in->thermal_state == THERMAL_STATE_PROTECT ||
             (in->thermal_state == THERMAL_STATE_PREVENTIVE &&
              running != NULL && running->allow_in_preventive == 0))
                ? 1 : 0;
    }

    /* Gate 1: standby. */
    if (!in->console_awake) {
        out->decision = BG_DECISION_PAUSED_STANDBY;
        s->stats.paused_standby++;
        return BG_OK;
    }
    /* Gate 2: hard thermal protection. */
    if (in->thermal_state == THERMAL_STATE_PROTECT) {
        out->decision = BG_DECISION_PAUSED_PROTECT;
        s->stats.paused_protect++;
        return BG_OK;
    }
    /* Gate 3: foreground busy or a job already running. */
    if (in->foreground_busy != 0 || s->running_job_id != 0u) {
        out->decision = BG_DECISION_DEFERRED_BUSY;
        s->stats.deferred_busy++;
        return BG_OK;
    }

    /* Gate 4: pick the best ready, thermally eligible pending job. */
    {
        BgJob* best = NULL;
        uint32_t ready_count = 0u;
        for (i = 0u; i < (uint32_t)BG_MAX_JOBS; i++) {
            BgJob* j = &s->jobs[i];
            int eligible;
            if (!j->used || j->state != BG_JOB_PENDING ||
                j->not_before_ms > in->now_ms) {
                continue;
            }
            ready_count++;
            eligible = (in->thermal_state == THERMAL_STATE_NORMAL ||
                        j->allow_in_preventive != 0);
            if (!eligible) {
                continue;
            }
            if (best == NULL || (int)j->priority > (int)best->priority ||
                (j->priority == best->priority && j->id < best->id)) {
                best = j;
            }
        }
        if (ready_count == 0u) {
            out->decision = BG_DECISION_IDLE;
            return BG_OK;
        }
        if (best == NULL) {
            out->decision = BG_DECISION_DEFERRED_THERMAL;
            s->stats.deferred_thermal++;
            return BG_OK;
        }
        if (s->credits < best->credit_cost) {
            out->decision = BG_DECISION_DEFERRED_CREDITS;
            s->stats.deferred_credits++;
            return BG_OK;
        }
        s->credits -= best->credit_cost;
        best->state = BG_JOB_RUNNING;
        best->attempts++;
        s->running_job_id = best->id;
        s->stats.dispatched++;
        out->decision = BG_DECISION_DISPATCH;
        out->job_id = best->id;
        out->credits_after = s->credits;
        return BG_OK;
    }
}

int bg_sched_complete(BgSched* s, uint64_t job_id, int ok, uint64_t now_ms)
{
    BgJob* slot;

    if (s == NULL || !s->initialized || job_id == 0u || now_ms < s->last_ms) {
        return BG_ERR_ARG;
    }
    slot = find_slot(s, job_id);
    if (slot == NULL) {
        return BG_ERR_NOT_FOUND;
    }
    if (slot->state != BG_JOB_RUNNING || s->running_job_id != job_id) {
        return BG_ERR_STATE;
    }
    s->last_ms = now_ms;
    s->running_job_id = 0u; /* credits are never refunded */
    if (ok != 0) {
        slot->state = BG_JOB_DONE;
        s->stats.completed++;
    } else if (slot->attempts <= (uint64_t)slot->max_retries) {
        slot->state = BG_JOB_PENDING;
        slot->not_before_ms = (now_ms > UINT64_MAX - s->cfg.retry_backoff_ms)
                                  ? UINT64_MAX
                                  : now_ms + s->cfg.retry_backoff_ms;
        s->stats.retried++;
    } else {
        slot->state = BG_JOB_FAILED;
        s->stats.failed++;
    }
    return BG_OK;
}

int bg_sched_cancel(BgSched* s, uint64_t job_id, uint64_t now_ms)
{
    BgJob* slot;

    if (s == NULL || !s->initialized || job_id == 0u || now_ms < s->last_ms) {
        return BG_ERR_ARG;
    }
    slot = find_slot(s, job_id);
    if (slot == NULL) {
        return BG_ERR_NOT_FOUND;
    }
    if (slot->state != BG_JOB_PENDING && slot->state != BG_JOB_RUNNING) {
        return BG_ERR_STATE;
    }
    s->last_ms = now_ms;
    if (s->running_job_id == job_id) {
        s->running_job_id = 0u;
    }
    slot->state = BG_JOB_CANCELLED;
    s->stats.cancelled++;
    return BG_OK;
}
