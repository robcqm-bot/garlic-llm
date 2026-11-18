// bounded policy for the next draft; no engine, clock or allocation dependencies.
#ifndef CHAT_SPEC_CONTROL_H
#define CHAT_SPEC_CONTROL_H
#include <stddef.h>
#include <stdint.h>
#define SC_KMAX 3
#define SC_WINDOW 128
typedef struct {
    int k_min, k_start, k_max, window, dwell, warmup;
    double low, high, improve, worsen, draft_ratio;
} SpecConfig;
typedef struct {
    int requested, proposed, accepted, truncated;
    double draft, verify;
} SpecObservation;
typedef struct { double draft, verify; uint32_t tokens, proposed, accepted; } SpecSample;
typedef struct {
    SpecConfig cfg;
    SpecSample samples[SC_WINDOW];
    int k, n, at, age, candidate;
    double reference, normal, warm_cost;
    int warm_n;
    uint64_t up, down, revert, fallback;
} SpecControl;
// complete named configuration, up to 4096 bytes; failure leaves output untouched.
int sc_parse(SpecConfig* out, const char* text, size_t len);
int sc_valid(const SpecConfig* c);
int sc_init(SpecControl* s, const SpecConfig* c);
void sc_normal(SpecControl* s, double seconds);
// returns next K, or zero for request-local economic fallback; invalid samples do nothing.
int sc_observe(SpecControl* s, const SpecObservation* o);
#endif
