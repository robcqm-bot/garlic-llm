// shared engine/mock figures contract; no console dependencies.
#ifndef CHAT_SPEC_FIGURES_H
#define CHAT_SPEC_FIGURES_H
#include <stdint.h>
// The draft chain's cap (engine_spec.inc's chain; spec_kmax adjusts it at runtime, PR-06 will drive it).
#define SPEC_KMAX 3
// The per-cycle figures are kept for the last SPEC_FIG_RING completed cycles, IN EXECUTION ORDER: the consumer's
// window (telemetry's 512) must see the same order the cycles ran in, or its p95 of accepted prefixes would
// depend on the emission order instead of the run (the audit's numeric case: 600 cycles that keep 40 early
// drafts and 560 late duds must read p95 0, and the same counts in the other order must read p95 1).
#define SPEC_FIG_RING 512
// One photograph of the head's counters (cumulative since the last spec_stats_reset, which the app does once per
// reply, so consecutive photos differ by exactly one request). GPU totals are integer milliseconds: the mean per
// cycle is ms/cycles across ANY span, without weighting one 1-cycle request like a 100-cycle one. j_seq[0..j_n)
// and w_seq[0..w_n) are the accepted prefixes and wall durations of the last completed cycles, oldest first.
typedef struct {
    uint64_t cycles, proposed, kept;
    uint64_t gpu_v_ms, gpu_d_ms, wall_ms;
    uint32_t j_seq[SPEC_FIG_RING];   // accepted prefixes (drafts kept per cycle), oldest first
    uint32_t w_ms_seq[SPEC_FIG_RING];   // wall duration of each of those cycles, milliseconds
    uint32_t j_n, w_n;               // how many of the rings hold a completed cycle (<= SPEC_FIG_RING)
    uint32_t k_seq[SPEC_FIG_RING], requested_seq[SPEC_FIG_RING];
    double draft_seq[SPEC_FIG_RING], verify_seq[SPEC_FIG_RING];
    uint64_t adaptive_up, adaptive_down, adaptive_revert, adaptive_fallback;
} SpecFigures;
#endif
