/* bg_sched.h - Portable C99 background scheduler header (P2-07 step 2.1).
 *
 * Schedules background jobs only while the console is awake (powered on).
 * Never assumes nor implements execution during PS4 standby (see P3-09,
 * kept separate). Includes a thermal-credit budget that gates dispatch:
 * credits recharge over time at a rate set by the current ThermalState
 * (THERMAL_STATE_NORMAL / PREVENTIVE / PROTECT from thermal_gov.h).
 */

#ifndef CHAT_BG_SCHED_H
#define CHAT_BG_SCHED_H

#include <stddef.h>
#include <stdint.h>

#include "thermal_gov.h"

/* Capacity limits. */
#define BG_MAX_JOBS 32u
#define BG_MAX_NAME 48u

/* Status codes returned by the public API. */
typedef enum BgStatus {
    BG_OK = 0,
    BG_ERR_ARG = -1,
    BG_ERR_FULL = -2,
    BG_ERR_NOT_FOUND = -3,
    BG_ERR_STATE = -4,
    BG_ERR_EXISTS = -5
} BgStatus;

/* Job scheduling priority. */
typedef enum BgPriority {
    BG_PRIO_LOW = 0,
    BG_PRIO_NORMAL = 1,
    BG_PRIO_HIGH = 2
} BgPriority;

/* Lifecycle state of a submitted job. */
typedef enum BgJobState {
    BG_JOB_PENDING = 0,
    BG_JOB_RUNNING = 1,
    BG_JOB_DONE = 2,
    BG_JOB_CANCELLED = 3,
    BG_JOB_FAILED = 4
} BgJobState;

/* Decision produced by bg_sched_tick for the current instant. */
typedef enum BgDecision {
    BG_DECISION_DISPATCH = 0,
    BG_DECISION_IDLE = 1,
    BG_DECISION_PAUSED_STANDBY = 2,
    BG_DECISION_DEFERRED_BUSY = 3,
    BG_DECISION_PAUSED_PROTECT = 4,
    BG_DECISION_DEFERRED_THERMAL = 5,
    BG_DECISION_DEFERRED_CREDITS = 6
} BgDecision;

/* Scheduler configuration: thermal-credit budget and recharge rates. */
typedef struct BgSchedConfig {
    uint32_t max_credits;
    uint32_t initial_credits;
    uint32_t normal_recharge_per_sec;      /* credits/sec in THERMAL_STATE_NORMAL */
    uint32_t preventive_recharge_per_sec;  /* credits/sec in THERMAL_STATE_PREVENTIVE */
    uint32_t retry_backoff_ms;             /* base backoff before a retry */
} BgSchedConfig;

/* Description of a job to submit. */
typedef struct BgJobSpec {
    const char* name;
    BgPriority priority;
    uint32_t credit_cost;
    int allow_in_preventive;   /* nonzero: may run in THERMAL_STATE_PREVENTIVE */
    uint32_t max_retries;
    uint64_t not_before_ms;    /* earliest dispatch time */
} BgJobSpec;

/* A job slot tracked by the scheduler. */
typedef struct BgJob {
    uint64_t id;
    char name[BG_MAX_NAME];
    BgPriority priority;
    uint32_t credit_cost;
    int allow_in_preventive;
    uint32_t max_retries;
    uint32_t attempts;
    uint64_t not_before_ms;
    uint64_t submitted_ms;
    BgJobState state;
    int used;
} BgJob;

/* Inputs for one scheduler tick. */
typedef struct BgTickInput {
    uint64_t now_ms;
    int console_awake;         /* nonzero: console powered on (no standby) */
    int foreground_busy;       /* nonzero: foreground owns the resources */
    ThermalState thermal_state;
} BgTickInput;

/* Output of one scheduler tick. */
typedef struct BgTickResult {
    BgDecision decision;
    uint64_t job_id;           /* valid when decision == BG_DECISION_DISPATCH */
    uint32_t credits_after;
    int should_yield_running;  /* nonzero: running job should yield now */
} BgTickResult;

/* Lifetime counters for observability. */
typedef struct BgSchedStats {
    uint32_t submitted;
    uint32_t dispatched;
    uint32_t completed;
    uint32_t failed;
    uint32_t retried;
    uint32_t cancelled;
    uint32_t deferred_busy;
    uint32_t deferred_thermal;
    uint32_t deferred_credits;
    uint32_t paused_protect;
    uint32_t paused_standby;
} BgSchedStats;

/* Scheduler instance (plain struct, no allocation). */
typedef struct BgSched {
    BgSchedConfig cfg;
    BgJob jobs[BG_MAX_JOBS];
    uint64_t next_id;
    uint64_t last_ms;
    uint64_t credit_rem_ms;    /* remainder accumulator for credit recharge */
    uint32_t credits;
    uint64_t running_job_id;   /* 0 when no job is running */
    BgSchedStats stats;
    int initialized;
} BgSched;

/* Human-readable name for a BgStatus code. */
const char* bg_status_str(int status);

/* Human-readable name for a BgPriority. */
const char* bg_priority_str(BgPriority p);

/* Human-readable name for a BgDecision. */
const char* bg_decision_str(BgDecision d);

/* Initialize scheduler with cfg; seeds credits and time base. BG_OK or BG_ERR_ARG. */
int bg_sched_init(BgSched* s, const BgSchedConfig* cfg, uint64_t now_ms);

/* Submit a job from spec; on success stores the assigned id in *out_id.
 * BG_OK, BG_ERR_ARG, BG_ERR_FULL or BG_ERR_EXISTS. */
int bg_sched_submit(BgSched* s, const BgJobSpec* spec, uint64_t now_ms, uint64_t* out_id);

/* Advance the scheduler one tick: recharges credits, evaluates thermal/
 * standby/busy gates, and reports the decision (and job to dispatch) in out.
 * BG_OK or BG_ERR_ARG. */
int bg_sched_tick(BgSched* s, const BgTickInput* in, BgTickResult* out);

/* Report completion of a dispatched job: ok != 0 completes it, otherwise
 * schedules a retry if retries remain. BG_OK, BG_ERR_ARG or BG_ERR_NOT_FOUND. */
int bg_sched_complete(BgSched* s, uint64_t job_id, int ok, uint64_t now_ms);

/* Cancel a pending/running job. BG_OK, BG_ERR_ARG or BG_ERR_NOT_FOUND. */
int bg_sched_cancel(BgSched* s, uint64_t job_id, uint64_t now_ms);

/* Find a used job slot by id; NULL if not found. */
const BgJob* bg_sched_find(const BgSched* s, uint64_t job_id);

#endif /* CHAT_BG_SCHED_H */
