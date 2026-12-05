/*
 * chat/thermal_sensor.h
 *
 * Portable glue between the PS4 temperature readings and the thermal governor
 * (P1-04 / Experiment B, observation phase). No sce dependencies: the console
 * code reads the sensor and passes (rc, celsius) here.
 *
 * UNVERIFIED until measured on the console: the sensor API
 * (sceKernelGetCpuTemperature / sceKernelGetSocSensorTemperature) is assumed
 * to return whole degrees Celsius. The 1..125 range filter below protects the
 * governor if the unit turns out to be different (e.g. milli-Celsius): such a
 * reading is treated as a sensor error, not as a temperature.
 *
 * Call order per tick (the console thread does exactly this):
 *   1. thermal_sensor_to_sample()
 *   2. thermal_sensor_should_feed()   (BEFORE record)
 *   3. thermal_gov_update() if it said yes
 *   4. thermal_sensor_record()
 *   5. thermal_sensor_should_log()    (AFTER record: st already holds this tick)
 */
#ifndef CHAT_THERMAL_SENSOR_H
#define CHAT_THERMAL_SENSOR_H

#include <stdint.h>

#include "thermal_gov.h"

#define THERMAL_SENSOR_PERIOD_MS 5000
#define THERMAL_SENSOR_LOG_EVERY 60   /* samples: 5 min at 5 s */
#define THERMAL_SENSOR_MIN_C 1
#define THERMAL_SENSOR_MAX_C 125
#define THERMAL_SENSOR_MAX_INIT_ERRORS 12u   /* stop polling after 1 min if no reading ever succeeded */

typedef struct ThermalSensorStats {
    uint64_t samples;       /* ticks recorded */
    uint64_t errors;        /* ticks with an invalid CPU reading */
    int has_ok;             /* at least one valid reading so far */
    int stopped;            /* 1 once init-only error threshold stops the poll thread */
    int last_rc;            /* rc of the last CPU read */
    int last_c;             /* raw value of the last CPU read */
    int32_t last_mc;        /* last VALID temperature (mC), 0 if none yet */
    int32_t min_mc;         /* min over valid samples, 0 if none yet */
    int32_t max_mc;         /* max over valid samples, 0 if none yet */
    int soc_ok;             /* last SoC read valid */
    int soc_c;              /* last SoC value when valid, else 0 */
    uint64_t last_ms;       /* now_ms of the last recorded tick */
    uint32_t consec_errors; /* current run of invalid CPU readings */
} ThermalSensorStats;

/* Build a governor sample from a CPU read; returns sensor_ok (1 valid, 0 not).
 * Valid iff rc == 0 and 1 <= celsius <= 125. *out is zeroed first. */
int thermal_sensor_to_sample(int rc, int celsius, uint64_t now_ms, ThermalSample* out);

/* Update counters. min/max/last_mc only move on valid samples (s->sensor_ok). */
void thermal_sensor_record(ThermalSensorStats* st, int rc, int celsius,
                           const ThermalSample* s, int soc_rc, int soc_c);

/* 1 if the sample should reach the governor: it is valid, or it is an error
 * and a valid one was seen before. A sensor that never worked therefore never
 * pushes the governor towards its error fallback. Call BEFORE record. */
int thermal_sensor_should_feed(const ThermalSensorStats* st, const ThermalSample* s);

/* 1 on the first sample, every THERMAL_SENSOR_LOG_EVERY samples, on any state
 * transition, and on the first error after a run of valid samples.
 * Call AFTER record. */
int thermal_sensor_should_log(const ThermalSensorStats* st, int transitioned);

/* 1 when no valid reading was ever observed and consecutive errors reached
 * THERMAL_SENSOR_MAX_INIT_ERRORS; the console thread then exits cleanly. */
int thermal_sensor_should_stop(const ThermalSensorStats* st);

#endif /* CHAT_THERMAL_SENSOR_H */
