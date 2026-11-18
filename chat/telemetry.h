// Telemetry for the benchmark and the observability line (P0-01): counters and recent samples of a session, with
// p50 / p95 and a JSON (Lines) writer, so the log and GET /v1/stats carry machine-readable figures. No console
// calls and no allocation here, so the same code is tested on Windows and Linux (tests/telemetry_test.c); the
// concurrency and clock hooks are set by main.c (a mutex and the TSC), and stay plain in the tests.
//
// Its contract, to be kept as instances appear elsewhere: everything mutable lives in the struct (the
// percentile scratch included), so the per-instance lock guards all of it and two registries under different
// locks never touch each other. set_clock/set_lock are for start-up (before threads exist): telemetry_init
// clears everything, and must not be called on a live registry. Names are cut to TELEMETRY_MAX_NAME - 1 bytes,
// so give distinct metrics names that differ inside that budget.
#ifndef CHAT_TELEMETRY_H
#define CHAT_TELEMETRY_H

#include <stddef.h>
#include <stdint.h>

#include "api_proto.h"   // Sb

#define TELEMETRY_MAX_METRICS 40   // PR-06 adds policy/cost observations alongside all finish/LoRA paths
#define TELEMETRY_MAX_NAME 28
#define TELEMETRY_WINDOW 512   // recent samples kept per metric (a ring; percentiles are over these)

typedef struct {
    char name[TELEMETRY_MAX_NAME];
    int is_counter;             // 1: only `counter` is meaningful; 0: samples
    uint64_t counter;
    double sum, min, max;       // of every sample seen since the last reset (the ring only keeps the recent ones)
    uint64_t seen;              // samples recorded since the last reset
    double samples[TELEMETRY_WINDOW];   // ring: the most recent ones (percentiles are over the window, not all)
} TelemetryMetric;

typedef struct {
    TelemetryMetric m[TELEMETRY_MAX_METRICS];
    int n;
    double t0;                  // the clock at the last reset (seconds); ts in a JSON line is clock() - t0
    double (*clock_fn)(void);   // seconds; NULL = clock() / CLOCKS_PER_SEC (the tests set their own)
    void (*lock)(void*), (*unlock)(void*);   // around every read and write; NULL = none (single-threaded)
    void* user;
    double ranks[TELEMETRY_WINDOW];   // percentile sort scratch, per instance (a static shared it across
                                      // registries that read under different locks: never again)
} Telemetry;

void telemetry_init(Telemetry* t);
void telemetry_reset(Telemetry* t);
void telemetry_set_clock(Telemetry* t, double (*fn)(void));
void telemetry_set_lock(Telemetry* t, void (*lock)(void*), void (*unlock)(void*), void* user);
// A counter goes up (api_prompt_tokens, api_spec_kept); a record is one sample of a distribution (seconds, tok/s).
void telemetry_add(Telemetry* t, const char* name, uint64_t delta);
void telemetry_record(Telemetry* t, const char* name, double value);
// The registry as one JSON object {"ts":seconds since the reset,"metrics":{...}}: metrics sorted by name,
// {"count":N} for counters, and mean, min, max, p50, p95 for samples (p50/p95 are over the recent window).
// Metrics with nothing since the reset are left out.
void telemetry_json(Telemetry* t, Sb* out);
// The same, plus a trailing newline: one line for the log (JSON Lines).
void telemetry_json_line(Telemetry* t, Sb* out);

#endif
