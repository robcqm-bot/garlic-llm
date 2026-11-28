// finite concurrent replacement observation, never a power-loss durability claim.
#ifndef CHAT_KV_FS_OBSERVER_H
#define CHAT_KV_FS_OBSERVER_H
#include <stddef.h>
#include <stdint.h>

#define KV_FS_OBSERVER_BYTES 65536u
#define KV_FS_OBSERVER_ROUNDS 128u
#define KV_FS_OBSERVER_MAX_READS 4096u

typedef struct {
    uint32_t rounds, replacements, reads, during_writer, transitions, last_epoch;
    uint32_t missing, invalid, backwards;
    int failed_step, error_code, cleanup_error, negative_control, observation_passed;
} KvFsObserverReport;

int kv_fs_observer_record(uint32_t epoch, uint8_t* out, size_t len);
int kv_fs_observer_check(const uint8_t* data, size_t len, uint32_t max_epoch, uint32_t* epoch);
// Only an exclusively created private directory is ever touched. inject_gap is
// a diagnostic negative control: unlink current before replacement, then wait
// until the reader sees it. It must never be interpreted as a passing observation.
int kv_fs_observer_run(const char* directory, uint32_t rounds, int inject_gap, KvFsObserverReport* out);
int kv_fs_observer_json(const KvFsObserverReport* report, char* out, size_t cap);
#endif
