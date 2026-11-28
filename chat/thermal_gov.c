/*
 * chat/thermal_gov.c
 *
 * Implementation of the portable 3-state thermal governor machine and the
 * JSONL logger for Experiment B (P1-04 / PR-09). See chat/thermal_gov.h for
 * the portable contract. This module never assumes or controls a fan.
 */
#include "thermal_gov.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char* thermal_state_str(ThermalState st)
{
    switch (st) {
    case THERMAL_STATE_NORMAL:
        return "NORMAL";
    case THERMAL_STATE_PREVENTIVE:
        return "PREVENTIVE";
    case THERMAL_STATE_PROTECT:
        return "PROTECT";
    default:
        return "UNKNOWN";
    }
}

int thermal_gov_init(ThermalGov* gov, const ThermalGovConfig* cfg)
{
    if (gov == NULL || cfg == NULL) {
        return THERMAL_ERR_ARG;
    }

    if (cfg->temp_preventive_mc <= 0 ||
        cfg->temp_protect_mc <= cfg->temp_preventive_mc ||
        cfg->hysteresis_mc < 0 ||
        cfg->hysteresis_mc >= (cfg->temp_protect_mc - cfg->temp_preventive_mc) ||
        cfg->hysteresis_mc >= cfg->temp_preventive_mc ||
        cfg->max_sensor_errors < 1u ||
        cfg->normal_max_k < 1u ||
        cfg->preventive_max_k < 1u ||
        cfg->preventive_max_k > cfg->normal_max_k) {
        return THERMAL_ERR_CONFIG;
    }

    memset(gov, 0, sizeof(*gov));
    gov->cfg = *cfg;
    gov->state = THERMAL_STATE_NORMAL;
    gov->initialized = 1;
    gov->has_sample = 0;
    return THERMAL_OK;
}

int thermal_gov_update(ThermalGov* gov, const ThermalSample* sample,
                       ThermalDecision* out)
{
    ThermalState next;

    if (gov == NULL || sample == NULL || out == NULL || gov->initialized == 0) {
        return THERMAL_ERR_ARG;
    }

    if (gov->has_sample != 0 && sample->now_ms < gov->last_sample_ms) {
        return THERMAL_ERR_ARG;
    }

    if (gov->has_sample == 0) {
        gov->state_entered_ms = sample->now_ms;
        gov->has_sample = 1;
    }
    gov->last_sample_ms = sample->now_ms;

    next = gov->state;

    if (sample->sensor_ok == 0) {
        if (gov->consecutive_sensor_errors != UINT32_MAX) {
            gov->consecutive_sensor_errors++;
        }
        /* Conservative fallback: never step down on sensor failure. */
        if (gov->consecutive_sensor_errors >= gov->cfg.max_sensor_errors &&
            gov->state < THERMAL_STATE_PREVENTIVE) {
            next = THERMAL_STATE_PREVENTIVE;
        }
    } else {
        gov->consecutive_sensor_errors = 0u;

        /* Immediate escalation. */
        if (sample->temp_mc >= gov->cfg.temp_protect_mc ||
            sample->hw_throttle_flag != 0) {
            next = THERMAL_STATE_PROTECT;
        } else if (sample->temp_mc >= gov->cfg.temp_preventive_mc &&
                   gov->state < THERMAL_STATE_PREVENTIVE) {
            next = THERMAL_STATE_PREVENTIVE;
        }

        /* Controlled step-down, one state at a time, after min dwell. */
        if (sample->hw_throttle_flag == 0 &&
            (sample->now_ms - gov->state_entered_ms) >= gov->cfg.min_hold_ms) {
            if (gov->state == THERMAL_STATE_PROTECT &&
                sample->temp_mc <= gov->cfg.temp_protect_mc - gov->cfg.hysteresis_mc) {
                next = THERMAL_STATE_PREVENTIVE;
            } else if (gov->state == THERMAL_STATE_PREVENTIVE &&
                       sample->temp_mc <= gov->cfg.temp_preventive_mc - gov->cfg.hysteresis_mc) {
                next = THERMAL_STATE_NORMAL;
            }
        }
    }

    if (next != gov->state) {
        gov->state = next;
        gov->state_entered_ms = sample->now_ms;
        gov->transitions++;
    }

    out->state = gov->state;
    out->transitions = gov->transitions;
    out->consecutive_sensor_errors = gov->consecutive_sensor_errors;
    switch (gov->state) {
    case THERMAL_STATE_PREVENTIVE:
        out->allow_background = 0;
        out->pause_non_critical = 0;
        out->throttle_generation = 0;
        out->max_spec_k = gov->cfg.preventive_max_k;
        break;
    case THERMAL_STATE_PROTECT:
        out->allow_background = 0;
        out->pause_non_critical = 1;
        out->throttle_generation = 1;
        out->max_spec_k = 0;
        break;
    case THERMAL_STATE_NORMAL:
    default:
        out->allow_background = 1;
        out->pause_non_critical = 0;
        out->throttle_generation = 0;
        out->max_spec_k = gov->cfg.normal_max_k;
        break;
    }

    return THERMAL_OK;
}

int thermal_gov_format_jsonl(const ThermalGov* gov, const ThermalSample* sample,
                             const ThermalDecision* dec, char* out, size_t cap,
                             size_t* out_len)
{
    int n;

    if (out != NULL && cap > 0u) {
        out[0] = '\0';
    }
    if (out_len != NULL) {
        *out_len = 0u;
    }

    if (gov == NULL || sample == NULL || dec == NULL || out == NULL ||
        cap == 0u || gov->initialized == 0) {
        return THERMAL_ERR_ARG;
    }

    n = snprintf(out, cap,
                 "{\"now_ms\":%llu,\"state\":\"%s\",\"sensor_ok\":%d,"
                 "\"temp_mc\":%lld,\"hw_throttle\":%u,\"allow_bg\":%d,"
                 "\"pause_nc\":%d,\"throttle_gen\":%d,\"max_spec_k\":%u,"
                 "\"transitions\":%u,\"sensor_errs\":%u,"
                 "\"tok_per_s\":%.2f,\"p95_ms\":%.2f}\n",
                 (unsigned long long)sample->now_ms,
                 thermal_state_str(dec->state),
                 sample->sensor_ok,
                 (long long)sample->temp_mc,
                 (unsigned)sample->hw_throttle_flag,
                 dec->allow_background,
                 dec->pause_non_critical,
                 dec->throttle_generation,
                 dec->max_spec_k,
                 dec->transitions,
                 dec->consecutive_sensor_errors,
                 sample->tok_per_s,
                 sample->p95_inter_token_ms);

    if (n < 0 || (size_t)n >= cap) {
        out[0] = '\0';
        return THERMAL_ERR_BOUNDS;
    }

    if (out_len != NULL) {
        *out_len = (size_t)n;
    }
    return THERMAL_OK;
}
