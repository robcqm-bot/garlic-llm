/*
 * chat/thermal_gov.h
 *
 * Portable 3-state thermal governor machine + JSONL logger for the host
 * (P1-04 / PR-09, Experiment B instrumentation).
 *
 * This header only defines the portable contract: states, configuration,
 * samples, decisions and the JSONL record formatter. The real PS4 sensor
 * API and its empirical thresholds remain PENDING until Experiment B is
 * executed; they must NOT be assumed here. This module never assumes or
 * controls a fan.
 *
 * States:
 *   NORMAL     - nominal operation, background work allowed.
 *   PREVENTIVE - soft thermal pressure: cap concurrency to preventive_max_k,
 *                pause non-critical background work.
 *   PROTECT    - hard thermal pressure: pause non-critical work, minimal K.
 *
 * Temperatures are expressed in milli-Celsius (mc) so the portable core
 * avoids floating point for thresholds. Timestamps are milliseconds from a
 * monotonic host clock.
 */
#ifndef CHAT_THERMAL_GOV_H
#define CHAT_THERMAL_GOV_H

#include <stddef.h>
#include <stdint.h>

/* Thermal machine states. */
typedef enum ThermalState {
    THERMAL_STATE_NORMAL = 0,
    THERMAL_STATE_PREVENTIVE = 1,
    THERMAL_STATE_PROTECT = 2
} ThermalState;

/* Status codes returned by the thermal_gov_* entry points. */
typedef enum ThermalStatus {
    THERMAL_OK = 0,
    THERMAL_ERR_ARG = -1,
    THERMAL_ERR_CONFIG = -2,
    THERMAL_ERR_BOUNDS = -3
} ThermalStatus;

/* Governor configuration; thresholds in milli-Celsius. */
typedef struct ThermalGovConfig {
    int32_t temp_preventive_mc;   /* enter PREVENTIVE at >= this temp */
    int32_t temp_protect_mc;      /* enter PROTECT at >= this temp */
    int32_t hysteresis_mc;        /* exit requires temp < threshold - hysteresis */
    uint64_t min_hold_ms;         /* minimum dwell time in a state before exit */
    uint32_t max_sensor_errors;   /* consecutive sensor failures before PROTECT */
    uint32_t normal_max_k;        /* max concurrency K in NORMAL */
    uint32_t preventive_max_k;    /* max concurrency K in PREVENTIVE */
} ThermalGovConfig;

/* One observation fed into the governor per tick. */
typedef struct ThermalSample {
    int sensor_ok;                /* 0 = sensor read failed on this tick */
    int32_t temp_mc;              /* valid only when sensor_ok != 0 */
    uint64_t now_ms;              /* monotonic timestamp of the sample */
    uint8_t hw_throttle_flag;     /* hardware throttle flag, if reported */
    double tok_per_s;             /* observed throughput (tokens/s) */
    double p95_inter_token_ms;    /* observed p95 inter-token latency */
} ThermalSample;

/* Governor output for one update tick. */
typedef struct ThermalDecision {
    ThermalState state;
    int allow_background;         /* background work allowed in this state */
    int pause_non_critical;       /* non-critical work paused in this state */
    int throttle_generation;      /* bumped on every state transition */
    uint32_t max_spec_k;          /* max concurrency K enforced for this state */
    uint32_t transitions;         /* total transitions since init */
    uint32_t consecutive_sensor_errors;
} ThermalDecision;

/* Portable governor state (single-instance per process on host). */
typedef struct ThermalGov {
    ThermalGovConfig cfg;
    ThermalState state;
    uint64_t state_entered_ms;
    uint64_t last_sample_ms;
    uint32_t transitions;
    uint32_t consecutive_sensor_errors;
    int initialized;
    int has_sample;
} ThermalGov;

/* Human-readable state name ("NORMAL"/"PREVENTIVE"/"PROTECT"/"UNKNOWN"). */
const char* thermal_state_str(ThermalState st);

/* Validate cfg and initialize gov; returns a ThermalStatus code. */
int thermal_gov_init(ThermalGov* gov, const ThermalGovConfig* cfg);

/* Feed one sample, advance the state machine, fill *out; returns ThermalStatus. */
int thermal_gov_update(ThermalGov* gov, const ThermalSample* sample,
                       ThermalDecision* out);

/* Render one JSONL record for Experiment B into out (NUL-terminated) and set
 * *out_len; returns ThermalStatus, THERMAL_ERR_BOUNDS if cap is insufficient. */
int thermal_gov_format_jsonl(const ThermalGov* gov, const ThermalSample* sample,
                             const ThermalDecision* dec, char* out, size_t cap,
                             size_t* out_len);

#endif /* CHAT_THERMAL_GOV_H */
