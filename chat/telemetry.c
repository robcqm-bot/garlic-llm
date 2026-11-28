// Telemetry (see telemetry.h).
#include "telemetry.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double telemetry_clock_default(void) { return (double)clock() / CLOCKS_PER_SEC; }

void telemetry_init(Telemetry* t) {
    memset(t, 0, sizeof(*t));
    t->clock_fn = telemetry_clock_default;
    t->t0 = t->clock_fn();
}

void telemetry_reset(Telemetry* t) {
    if (t->lock) t->lock(t->user);
    memset(t->m, 0, sizeof(t->m));
    t->n = 0;
    t->t0 = t->clock_fn ? t->clock_fn() : 0;
    if (t->unlock) t->unlock(t->user);
}

void telemetry_set_clock(Telemetry* t, double (*fn)(void)) {
    t->clock_fn = fn;
    t->t0 = fn ? fn() : 0;
}

void telemetry_set_lock(Telemetry* t, void (*lock)(void*), void (*unlock)(void*), void* user) {
    t->lock = lock;
    t->unlock = unlock;
    t->user = user;
}

static TelemetryMetric* telemetry_metric(Telemetry* t, const char* name, int is_counter) {
    // the name is identified by its kept form (TELEMETRY_MAX_NAME - 1 bytes): looking the full name up against
    // truncated storage would let one long metric become several with the same name
    char cut[TELEMETRY_MAX_NAME];
    snprintf(cut, sizeof(cut), "%s", name);
    for (int i = 0; i < t->n; i++)
        if (!strcmp(t->m[i].name, cut)) return &t->m[i];
    if (t->n == TELEMETRY_MAX_METRICS) return NULL;   // full registry: this metric is dropped
    TelemetryMetric* m = &t->m[t->n++];
    snprintf(m->name, sizeof(m->name), "%s", cut);
    m->is_counter = is_counter;
    m->min = DBL_MAX;
    m->max = -DBL_MAX;
    return m;
}

void telemetry_add(Telemetry* t, const char* name, uint64_t delta) {
    if (t->lock) t->lock(t->user);
    TelemetryMetric* m = telemetry_metric(t, name, 1);
    if (m) m->counter += delta;
    if (t->unlock) t->unlock(t->user);
}

void telemetry_record(Telemetry* t, const char* name, double value) {
    if (!isfinite(value)) return;
    if (t->lock) t->lock(t->user);
    TelemetryMetric* m = telemetry_metric(t, name, 0);
    if (m && isfinite(m->sum + value)) {
        m->seen++;
        m->sum += value;
        if (value < m->min) m->min = value;
        if (value > m->max) m->max = value;
        m->samples[(uint32_t)((m->seen - 1) % TELEMETRY_WINDOW)] = value;   // the ring keeps the most recent ones
    }
    if (t->unlock) t->unlock(t->user);
}

// nearest-rank percentile of n samples (p out of 100); n is at most TELEMETRY_WINDOW
static int cmp_double(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

// the sort scratch lives IN the registry (t->ranks): a static here would be shared by every instance, and two
// registries read under different locks would corrupt each other's sort (the audit's multi-instance class)
static double percentile_of(Telemetry* t, const double* v, int n, double p) {
    memcpy(t->ranks, v, sizeof(double) * (size_t)n);
    qsort(t->ranks, (size_t)n, sizeof(double), cmp_double);
    int idx = (int)ceil((p / 100.0) * n) - 1;   // nearest-rank
    if (idx >= n) idx = n - 1;
    if (idx < 0) idx = 0;
    return t->ranks[idx];
}

// one metric as "name":{...} (counters as {"count":N}; samples with mean, min, max and the window's p50/p95)
static void telemetry_json_metric(Telemetry* t, Sb* out, const TelemetryMetric* m) {
    char b[64];
    sb_json_str(out, m->name, strlen(m->name));
    sb_str(out, ":{\"count\":");
    snprintf(b, sizeof(b), "%llu", (unsigned long long)(m->is_counter ? m->counter : m->seen));
    sb_str(out, b);
    if (m->is_counter) {
        sb_str(out, "}");
        return;
    }
    sb_str(out, ",\"mean\":");
    snprintf(b, sizeof(b), "%.6g", m->seen ? m->sum / (double)m->seen : 0.0);
    sb_str(out, b);
    sb_str(out, ",\"min\":");
    snprintf(b, sizeof(b), "%.6g", m->seen ? m->min : 0.0);
    sb_str(out, b);
    sb_str(out, ",\"max\":");
    snprintf(b, sizeof(b), "%.6g", m->seen ? m->max : 0.0);
    sb_str(out, b);
    int n = (int)(m->seen < TELEMETRY_WINDOW ? m->seen : TELEMETRY_WINDOW);
    if (n) {
        sb_str(out, ",\"p50\":");
        snprintf(b, sizeof(b), "%.6g", percentile_of(t, m->samples, n, 50.0));
        sb_str(out, b);
        sb_str(out, ",\"p95\":");
        snprintf(b, sizeof(b), "%.6g", percentile_of(t, m->samples, n, 95.0));
        sb_str(out, b);
    }
    sb_str(out, "}");
}

static void telemetry_json_body(Telemetry* t, Sb* out) {
    sb_str(out, "{\"ts\":");
    char b[32];
    double elapsed = t->clock_fn ? t->clock_fn() - t->t0 : 0.0;
    int written = isfinite(elapsed) ? snprintf(b, sizeof(b), "%.3f", elapsed) : -1;
    if (written < 0 || (size_t)written >= sizeof(b)) snprintf(b, sizeof(b), "null");
    sb_str(out, b);
    sb_str(out, ",\"metrics\":{");
    int idx[TELEMETRY_MAX_METRICS];
    for (int i = 0; i < t->n; i++) idx[i] = i;
    for (int i = 1; i < t->n; i++)   // insertion sort: metrics emitted sorted by name, so reports diff cleanly
        for (int j = i; j > 0 && strcmp(t->m[idx[j - 1]].name, t->m[idx[j]].name) > 0; j--) {
            int k = idx[j - 1];
            idx[j - 1] = idx[j];
            idx[j] = k;
        }
    int first = 1;
    for (int i = 0; i < t->n; i++) {
        const TelemetryMetric* m = &t->m[idx[i]];
        if (m->is_counter ? !m->counter : !m->seen) continue;   // nothing since the reset: left out
        if (!first) sb_str(out, ",");
        first = 0;
        telemetry_json_metric(t, out, m);
    }
    sb_str(out, "}}");
}

void telemetry_json(Telemetry* t, Sb* out) {
    if (t->lock) t->lock(t->user);
    telemetry_json_body(t, out);
    if (t->unlock) t->unlock(t->user);
}

// telemetry_json's object with a newline: one line for the log (JSON Lines)
void telemetry_json_line(Telemetry* t, Sb* out) {
    telemetry_json(t, out);
    sb_str(out, "\n");
}
