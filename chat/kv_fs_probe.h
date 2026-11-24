// bounded filesystem preflight; syscall success never proves power-loss durability.
#ifndef CHAT_KV_FS_PROBE_H
#define CHAT_KV_FS_PROBE_H

#include <stddef.h>
#include <stdint.h>

#define KV_FS_PROBE_BYTES 4096u
enum {
    KV_FS_PROBE_BEGIN = 1, KV_FS_PROBE_WRITE_OLD, KV_FS_PROBE_SYNC_OLD,
    KV_FS_PROBE_WRITE_NEXT, KV_FS_PROBE_SYNC_NEXT, KV_FS_PROBE_REPLACE,
    KV_FS_PROBE_SYNC_DIR, KV_FS_PROBE_VERIFY, KV_FS_PROBE_ABSENT,
    KV_FS_PROBE_FINISHED
};

// begin must create a new private directory, refusing existing paths. cleanup
// may remove only files in that owned directory and must report any failure.
// callbacks return zero on success, a diagnostic error code otherwise.
typedef struct {
    void* ctx;
    int (*begin)(void* ctx);
    int (*write_new)(void* ctx, const char* name, const uint8_t* data, size_t len);
    int (*sync_file)(void* ctx, const char* name);
    int (*replace)(void* ctx, const char* src, const char* dst);
    int (*sync_dir)(void* ctx);
    int (*verify)(void* ctx, const char* name, const uint8_t* data, size_t len);
    int (*absent)(void* ctx, const char* name);
    int (*cleanup)(void* ctx);
} KvFsProbeOps;

typedef struct {
    uint32_t completed_mask;
    int failed_step;
    int error_code;
    int cleanup_error;
    int io_passed;
    // these stay false: a non-concurrent syscall probe cannot establish either.
    int atomicity_verified;
    int durability_verified;
} KvFsProbeReport;

int kv_fs_probe_run(const KvFsProbeOps* ops, KvFsProbeReport* out);
int kv_fs_probe_json(const KvFsProbeReport* report, char* out, size_t cap);

#endif
