#include "api_memory.h"
#include <string.h>

typedef struct {
    uint64_t bytes;
    int32_t rc;
    const char* status;
} Reading;

static Reading read_pool(ApiMemoryQuery query, void* user, int allow_zero) {
    Reading r = {0, 0, "unavailable"};
    if (!query) return r;
    r.rc = query(user, &r.bytes);
    r.status = r.rc ? "error" : r.bytes > INT64_MAX || (!allow_zero && !r.bytes) ? "invalid_value" : "ok";
    return r;
}

static void reading_json(Sb* out, const Reading* r, const char* source) {
    sb_str(out, "{\"source\":");
    sb_json_str(out, source, strlen(source));
    sb_str(out, ",\"status\":");
    sb_json_str(out, r->status, strlen(r->status));
    sb_str(out, ",\"bytes\":");
    if (!strcmp(r->status, "ok")) sb_int(out, (long long)r->bytes);
    else sb_str(out, "null");
    sb_str(out, ",\"error_code\":");
    if (!strcmp(r->status, "unavailable")) sb_str(out, "null");
    else sb_int(out, r->rc);
    sb_str(out, "}");
}

void api_memory_stats_json(Sb* out, Telemetry* telemetry, const ApiMemoryIo* io) {
    Reading direct = read_pool(io ? io->direct_total : NULL, io ? io->user : NULL, 0);
    Reading flex = read_pool(io ? io->flexible_available : NULL, io ? io->user : NULL, 1);
    telemetry_json(telemetry, out);
    if (out->oom) return;
    // telemetry_json always closes its object; extend that object, not metrics.
    out->p[--out->n] = 0;
    sb_str(out, ",\"memory\":{\"direct_pool_total\":");
    reading_json(out, &direct, "sceKernelGetDirectMemorySize");
    sb_str(out, ",\"flexible_pool_available\":");
    reading_json(out, &flex, "sceKernelAvailableFlexibleMemorySize");
    sb_str(out, "}}");
}
