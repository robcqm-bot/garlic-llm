// disposable restart-boundary records; never a production durability capability.
#ifndef CHAT_KV_FS_RECOVERY_H
#define CHAT_KV_FS_RECOVERY_H
#include "kv_fs_probe.h"
#define KV_FS_RECOVERY_BYTES 4096u
enum { KV_REC_MISSING, KV_REC_OLD, KV_REC_NEW, KV_REC_INVALID, KV_REC_IO, KV_REC_UNREAD };
typedef struct {
    KvFsProbeOps files;
    int (*sync_parent)(void* ctx);
} KvFsRecoveryOps;
typedef struct {
    char run_id[33];
    unsigned boundary, completed_mask;
    int verify_only, baseline_synced, current_state, next_state;
    int failed_step, error_code, observation_passed;
} KvFsRecoveryReport;
int kv_fs_recovery_id(const char* run_id);
int kv_fs_recovery_record(const char* run_id, unsigned boundary, unsigned epoch,
                          uint8_t out[KV_FS_RECOVERY_BYTES]);
int kv_fs_recovery_prepare(const KvFsRecoveryOps* ops, const char* run_id,
                           unsigned boundary, KvFsRecoveryReport* out);
// read returns 0/success, ENOENT/absent, or a nonzero diagnostic error. It must
// read through EOF with a one-byte oversize guard and may never write or repair.
typedef int (*KvFsRecoveryRead)(void* ctx, const char* name, uint8_t* out,
                                size_t cap, size_t* size);
int kv_fs_recovery_verify(KvFsRecoveryRead read_record, void* ctx, const char* run_id,
                          unsigned boundary, KvFsRecoveryReport* out);
int kv_fs_recovery_json(const KvFsRecoveryReport* report, char* out, size_t cap);
// prepare exclusively creates <root>/garlic-kv-recovery-<id>-<boundary> and
// syncs its parent before establishing the old record. verify is read-only;
// neither entry point removes records, adopts a directory for writing, or GCs.
int kv_fs_recovery_native(const char* root, const char* run_id, unsigned boundary,
                          int verify_only, KvFsRecoveryReport* out);
#endif
