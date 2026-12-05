/*
 * chat/thermal_sensor.c - see thermal_sensor.h (P1-04 Experiment B, observation).
 */
#include "thermal_sensor.h"

#include <string.h>

static int celsius_valid(int rc, int c)
{
    return rc == 0 && c >= THERMAL_SENSOR_MIN_C && c <= THERMAL_SENSOR_MAX_C;
}

int thermal_sensor_to_sample(int rc, int celsius, uint64_t now_ms, ThermalSample* out)
{
    if (out == NULL) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    out->now_ms = now_ms;
    if (celsius_valid(rc, celsius)) {
        out->sensor_ok = 1;
        out->temp_mc = (int32_t)celsius * 1000;
    }
    return out->sensor_ok;
}

void thermal_sensor_record(ThermalSensorStats* st, int rc, int celsius,
                           const ThermalSample* s, int soc_rc, int soc_c)
{
    if (st == NULL || s == NULL) {
        return;
    }
    st->samples++;
    st->last_rc = rc;
    st->last_c = celsius;
    st->last_ms = s->now_ms;
    if (s->sensor_ok != 0) {
        if (st->has_ok == 0 || s->temp_mc < st->min_mc) {
            st->min_mc = s->temp_mc;
        }
        if (st->has_ok == 0 || s->temp_mc > st->max_mc) {
            st->max_mc = s->temp_mc;
        }
        st->has_ok = 1;
        st->last_mc = s->temp_mc;
        st->consec_errors = 0u;
    } else {
        st->errors++;
        if (st->consec_errors != UINT32_MAX) {
            st->consec_errors++;
        }
    }
    st->soc_ok = celsius_valid(soc_rc, soc_c);
    st->soc_c = st->soc_ok ? soc_c : 0;
}

int thermal_sensor_should_feed(const ThermalSensorStats* st, const ThermalSample* s)
{
    if (st == NULL || s == NULL) {
        return 0;
    }
    return s->sensor_ok != 0 || st->has_ok != 0;
}

int thermal_sensor_should_log(const ThermalSensorStats* st, int transitioned)
{
    if (st == NULL || st->samples == 0u) {
        return 0;
    }
    if (st->samples == 1u || (st->samples % THERMAL_SENSOR_LOG_EVERY) == 0u) {
        return 1;
    }
    if (transitioned != 0) {
        return 1;
    }
    return st->consec_errors == 1u && st->has_ok != 0;
}

int thermal_sensor_should_stop(const ThermalSensorStats* st)
{
    if (st == NULL) {
        return 0;
    }
    return st->has_ok == 0 && st->consec_errors >= THERMAL_SENSOR_MAX_INIT_ERRORS;
}
