// SDK memory-pool observations, separate from session metric distributions.
#ifndef CHAT_API_MEMORY_H
#define CHAT_API_MEMORY_H
#include <stdint.h>
#include "telemetry.h"

typedef int32_t (*ApiMemoryQuery)(void* user, uint64_t* bytes);
typedef struct {
    void* user;
    ApiMemoryQuery direct_total;
    ApiMemoryQuery flexible_available;
} ApiMemoryIo;

// Append a stats object with a fresh memory snapshot. Query callbacks run outside
// the telemetry lock. Nonzero SDK results and invalid values produce null bytes,
// never an invented zero. No allocation probes, reservation or engine reads.
void api_memory_stats_json(Sb* out, Telemetry* telemetry, const ApiMemoryIo* io);
#endif
