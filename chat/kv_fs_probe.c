#include "kv_fs_probe.h"
#include <stdio.h>
#include <string.h>

int kv_fs_probe_run(const KvFsProbeOps* o, KvFsProbeReport* r) {
    uint8_t old[KV_FS_PROBE_BYTES], next[KV_FS_PROBE_BYTES];
    int owned = 0, rc = 0, step = KV_FS_PROBE_BEGIN;
    if (!r) return -1;
    memset(r, 0, sizeof(*r));
    if (!o || !o->begin || !o->write_new || !o->sync_file || !o->replace ||
        !o->sync_dir || !o->verify || !o->absent || !o->cleanup) {
        r->error_code = -1;
        return -1;
    }
    for (size_t i = 0; i < sizeof(old); i++) {
        old[i] = (uint8_t)(i * 17u + 3u);
        next[i] = (uint8_t)(i * 29u + 11u);
    }
    // stop at the first failed prerequisite; cleanup retains a separate error.
    for (; step < KV_FS_PROBE_FINISHED; step++) {
        switch (step) {
        case KV_FS_PROBE_BEGIN: rc = o->begin(o->ctx); owned = rc == 0; break;
        case KV_FS_PROBE_WRITE_OLD: rc = o->write_new(o->ctx, "current", old, sizeof(old)); break;
        case KV_FS_PROBE_SYNC_OLD: rc = o->sync_file(o->ctx, "current"); break;
        case KV_FS_PROBE_WRITE_NEXT: rc = o->write_new(o->ctx, "next", next, sizeof(next)); break;
        case KV_FS_PROBE_SYNC_NEXT: rc = o->sync_file(o->ctx, "next"); break;
        case KV_FS_PROBE_REPLACE: rc = o->replace(o->ctx, "next", "current"); break;
        case KV_FS_PROBE_SYNC_DIR: rc = o->sync_dir(o->ctx); break;
        case KV_FS_PROBE_VERIFY: rc = o->verify(o->ctx, "current", next, sizeof(next)); break;
        case KV_FS_PROBE_ABSENT: rc = o->absent(o->ctx, "next"); break;
        default: rc = -1; break;
        }
        if (rc) { r->failed_step = step; r->error_code = rc; break; }
        r->completed_mask |= 1u << step;
    }
    if (owned) r->cleanup_error = o->cleanup(o->ctx);
    r->io_passed = step == KV_FS_PROBE_FINISHED && r->cleanup_error == 0;
    return r->io_passed ? 0 : -1;
}

int kv_fs_probe_json(const KvFsProbeReport* r, char* out, size_t cap) {
    int n;
    if (!r || !out || !cap) return -1;
    n = snprintf(out, cap,
        "{\"schema_version\":1,\"kind\":\"kv_fs_syscall_probe\","
        "\"io_passed\":%s,\"completed_mask\":%u,\"failed_step\":%d,"
        "\"error_code\":%d,\"cleanup_error\":%d,\"payload_bytes\":%u,"
        "\"atomicity_verified\":false,\"durability_verified\":false}",
        r->io_passed ? "true" : "false", (unsigned)r->completed_mask,
        r->failed_step, r->error_code, r->cleanup_error, KV_FS_PROBE_BYTES);
    if (n < 0 || (size_t)n >= cap) { out[0] = 0; return -1; }
    return n;
}
