// owner-controlled diagnostic fixture; only the API generation boundary consumes it.
#ifndef CHAT_SPEC_BENCH_H
#define CHAT_SPEC_BENCH_H
#include <stddef.h>
#include "spec_control.h"
typedef enum {
    SPEC_BENCH_CONFIGURED = -1,
    SPEC_BENCH_NORMAL = 0,
    SPEC_BENCH_FIXED = 1,
    SPEC_BENCH_ADAPTIVE = 2,
    SPEC_BENCH_ADAPTIVE_UNTRACED = 3,
    SPEC_BENCH_LORA_SPEC_FIXED = 4,
    SPEC_BENCH_FIXED_LEGACY = 5,
    SPEC_BENCH_FIXED_PROBE = 6,
    SPEC_BENCH_NORMAL_LEGACY = 7,
    SPEC_BENCH_FIXED_157 = 8,
    SPEC_BENCH_FIXED_SERIAL = 9,
    SPEC_BENCH_NORMAL_TUNED = 10,
    SPEC_BENCH_FIXED_TUNED = 11,
    SPEC_BENCH_NORMAL_PREV = 12,
    SPEC_BENCH_FIXED_PREV = 13
} SpecBenchMode;
typedef struct {
    SpecBenchMode mode;
    SpecConfig adaptive;
} SpecBenchConfig;
// Exactly one mode word with optional surrounding ASCII whitespace. Output unchanged on failure.
int spec_bench_parse_mode(const char* text, size_t len, SpecBenchMode* mode);
#endif
