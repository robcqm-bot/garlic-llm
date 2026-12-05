// bounded policy for the next draft; no engine, clock or allocation dependencies.
#ifndef CHAT_SPEC_CONTROL_H
#define CHAT_SPEC_CONTROL_H
#include <stddef.h>
#include <stdint.h>
#define SC_KMAX 3
#define SC_WINDOW 128
#define SC_TRACE_MAX 128

typedef enum {
    SC_HOLD, SC_ECON_DOWN, SC_ECON_FALLBACK, SC_REVERT, SC_TRIAL_ACCEPT,
    SC_ACCEPT_DOWN, SC_COST_DOWN, SC_TRIAL_UP, SC_ACCEPT_FLOOR, SC_COST_FLOOR
} SpecReason;
typedef struct {
    int k_min, k_start, k_max, window, dwell, warmup;
    double low, high, improve, worsen, draft_ratio;
} SpecConfig;
typedef struct {
    int requested, proposed, accepted, truncated;
    double draft, verify;
} SpecObservation;
typedef struct { double draft, verify; uint32_t tokens, proposed, accepted; } SpecSample;

// A decision photograph, before the window is cleared; no timing or allocation in the policy.
typedef struct {
    uint64_t sequence;
    SpecReason reason;
    int k_before, k_after, candidate;
    uint32_t window_samples, age, tokens, proposed, accepted;
    double draft, verify, per_token, normal, reference;
} SpecDecision;

typedef struct {
    SpecConfig config;
    int warm_n, final_k;
    uint32_t n;
    uint64_t total;
    double normal, warm[SC_WINDOW];
    SpecDecision decisions[SC_TRACE_MAX];   // last decisions, oldest first
} SpecTrace;
typedef struct {
    SpecConfig cfg;
    SpecSample samples[SC_WINDOW];
    int k, n, at, age, candidate;
    int revert_streak, cooldown;           // P1-02 v2: exponential backoff after SC_REVERT
    double reference, normal, warm_cost;
    int warm_n;
    uint64_t up, down, revert, fallback;
    double warm_seq[SC_WINDOW];
    SpecDecision trace[SC_TRACE_MAX];
    uint64_t trace_total;
    int trace_disabled;                    // owner benchmark only; reset by sc_init
} SpecControl;
// complete named configuration, up to 4096 bytes; failure leaves output untouched.
int sc_parse(SpecConfig* out, const char* text, size_t len);
int sc_valid(const SpecConfig* c);
int sc_init(SpecControl* s, const SpecConfig* c);
void sc_normal(SpecControl* s, double seconds);
// returns next K, or zero for request-local economic fallback; invalid samples do nothing.
int sc_observe(SpecControl* s, const SpecObservation* o);
void sc_trace_copy(const SpecControl* s, SpecTrace* out);
#endif
