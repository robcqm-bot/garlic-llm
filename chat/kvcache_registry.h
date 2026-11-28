// PR-07a2 step 1.1 — KV block registry types, limits and prototypes (P1-03 H2, H5, H6, H8, H10).
// portable C99 metadata registry with inline or bounded caller-owned L1 storage.
// journal and native GPU capture are separate integration layers.
#ifndef CHAT_KVCACHE_REGISTRY_H
#define CHAT_KVCACHE_REGISTRY_H

#include <stddef.h>
#include <stdint.h>

#include "kvcache.h"
#include "sha256.h"

// registry limits (H2): every id/principal/session/block/range/payload is bounds-checked against these.
#define KV_REG_MAX_ID 96u
#define KV_REG_MAX_PRINCIPAL 64u
#define KV_REG_MAX_SESSION 64u
#define KV_REG_MAX_BLOCKS 128u
#define KV_REG_MAX_LEND_RANGES 32u
#define KV_REG_MAX_PAYLOAD 4096u

// status codes; kv_reg_status_str maps any of these to a stable non-NULL string.
enum KvRegStatus {
    KV_REG_OK = 0,
    KV_REG_ERR_ARG = -1,
    KV_REG_ERR_AUTH = -2,
    KV_REG_ERR_NOT_FOUND = -3,
    KV_REG_ERR_EXISTS = -4,
    KV_REG_ERR_FULL = -5,
    KV_REG_ERR_BUDGET = -6,
    KV_REG_ERR_LEASE = -7,
    KV_REG_ERR_GPU_PENDING = -8,
    KV_REG_ERR_IMMUTABLE = -9,
    KV_REG_ERR_DIRTY = -10,
    KV_REG_ERR_REF_UNDERFLOW = -11,
    KV_REG_ERR_COW_SPLIT = -12,
    KV_REG_ERR_OVERFLOW = -13
};
const char* kv_reg_status_str(int status);

// caller-side lease ops (§5): acquire/release bracket every registry call that serves or mutates blocks;
// gpu_pending reports that the GPU still holds the layout and serving must wait (H10).
typedef struct KvRegLeaseOps {
    void* ctx;
    int (*acquire)(void* ctx);
    void (*release)(void* ctx);
    int (*gpu_pending)(void* ctx);
} KvRegLeaseOps;

// free callback (§6): invoked exactly once per destroyed block, before the slot is reusable (H6).
typedef struct KvRegFreeOps {
    void* ctx;
    void (*on_free)(void* ctx, const char* block_id, uint64_t bytes);
} KvRegFreeOps;

// optional L1 storage for real-sized payloads; allocation must return a unique
// owned buffer. callbacks run under the registry lease and must not reenter it.
typedef struct KvRegStorageOps {
    void* ctx;
    void* (*allocate)(void* ctx, size_t bytes);
    void (*release)(void* ctx, void* payload, size_t bytes);
} KvRegStorageOps;

// identity of the caller for every namespaced operation (§8): principal/session strings and auth flag.
typedef struct KvRegCaller {
    char principal[KV_REG_MAX_PRINCIPAL];
    char session[KV_REG_MAX_SESSION];
    int authenticated;
} KvRegCaller;

// kv hi lending layout (§5 / H10): thread-group split facts a lender exposes to a borrower.
typedef struct KvLendLayout {
    uint8_t tq;
    uint8_t tq_split;
    uint32_t lend_ctx;
    uint64_t kv_split;
} KvLendLayout;

// one lent position range; in_use slots a lend record, active_lent marks it currently outstanding,
// dirty is set by overlap writes and cleared only by lend_release_verified with content_rebuilt_verified.
typedef struct KvLendRange {
    uint32_t id;
    KvLendLayout layout;
    uint32_t pos_begin;
    uint32_t pos_end;
    uint8_t in_use;
    uint8_t active_lent;
    uint8_t dirty;
    uint8_t retained;
} KvLendRange;

// registry block (§5): small payloads use inline storage, larger ones an owned L1
// allocation. clients must not copy a live registry or mutate its payload directly.
typedef struct KvRegBlock {
    uint8_t in_use;
    char block_id[KV_REG_MAX_ID];
    char principal[KV_REG_MAX_PRINCIPAL];
    char session[KV_REG_MAX_SESSION];
    uint8_t identity_sha[SHA256_DIGEST];
    uint8_t prefix_id_sha[SHA256_DIGEST];
    uint32_t layer;
    uint32_t pos_first;
    uint32_t pos_last;
    uint32_t valid_len;
    uint32_t bytes_per_pos;
    uint64_t bytes;
    uint32_t live_pins;
    uint32_t durable_refs;
    uint8_t is_private;
    uint8_t is_dirty;
    uint8_t evicted;
    uint64_t last_touch_tick;
    uint8_t payload[KV_REG_MAX_PAYLOAD];
    size_t payload_len;
    uint8_t* external_payload;
    size_t external_capacity;
} KvRegBlock;

// registry state (§6): lease/free ops, byte budget accounting, monotonic tick and all slots.
typedef struct KvReg {
    KvRegLeaseOps lease;
    KvRegFreeOps free_ops;
    KvRegStorageOps storage;
    uint64_t payload_budget_bytes, payload_used_bytes;
    size_t payload_limit;
    uint64_t budget_bytes;
    uint64_t used_bytes;
    uint64_t tick;
    uint32_t next_lend_id;
    KvRegBlock blocks[KV_REG_MAX_BLOCKS];
    KvLendRange lends[KV_REG_MAX_LEND_RANGES];
} KvReg;

// insert request (§5): pointers remain immutable and must not alias registry-owned
// memory during insertion/eviction. payload and digests are copied, never borrowed.
typedef struct KvRegBlockIn {
    const char* block_id;
    const uint8_t* identity_sha;
    const uint8_t* prefix_id_sha;
    uint32_t layer;
    uint32_t pos_first;
    uint32_t pos_last;
    uint32_t valid_len;
    uint32_t bytes_per_pos;
    uint64_t bytes;
    uint32_t initial_live_pins;
    uint32_t initial_durable_refs;
    uint8_t is_private;
    const uint8_t* payload;
    size_t payload_len;
} KvRegBlockIn;

// lifecycle and accounting (§5, §6): init seeds ops and budget; insert honors initial pins/refs.
int kv_reg_init(KvReg* reg, uint64_t budget_bytes, const KvRegLeaseOps* lease, const KvRegFreeOps* free_ops);
// configure only an empty registry. external payload bytes have a separate L1
// budget, including old+new peak during replacement/COW. no allocation occurs
// until a payload exceeds the inline limit. never reinit/copy a live registry.
int kv_reg_set_storage(KvReg* reg, const KvRegStorageOps* storage, uint64_t payload_budget,
                       size_t max_payload, char err[128]);
int kv_reg_insert(KvReg* reg, const KvRegCaller* caller, const KvRegBlockIn* in, char err[128]);

// read path (§8): namespace-scoped serve; claimed_meta_principal must match the block's principal (H5).
int kv_reg_open_read(KvReg* reg, const KvRegCaller* caller, const char* claimed_meta_principal, const char* block_id, uint8_t* out_buf, size_t cap, size_t* out_len, char err[128]);

// in-place write (H8): only by the owning principal/session; marks the block dirty.
int kv_reg_write_inplace(KvReg* reg, const KvRegCaller* caller, const char* block_id, const uint8_t* data, size_t len, char err[128]);

// namespace listing and principal wipe (§8): list shows only ids the caller may see (H5); delete drops all
// blocks of target_principal after caller authorization, reporting counts of dropped
// and physically freed blocks (byte accounting is in used_bytes/payload_used_bytes).
int kv_reg_list_namespace(const KvReg* reg, const KvRegCaller* caller, const char* target_principal, char out_ids[][KV_REG_MAX_ID], size_t max_ids, size_t* out_count, char err[128]);
int kv_reg_delete_principal(KvReg* reg, const KvRegCaller* caller, const char* target_principal, uint32_t* out_dropped, uint32_t* out_freed, char err[128]);

// pin accounting (§6): live pins block eviction and drop; durable refs block destruction until released (H6).
int kv_reg_pin_live(KvReg* reg, const KvRegCaller* caller, const char* block_id, char err[128]);
int kv_reg_unpin_live(KvReg* reg, const KvRegCaller* caller, const char* block_id, char err[128]);
int kv_reg_add_durable_ref(KvReg* reg, const KvRegCaller* caller, const char* block_id, char err[128]);
int kv_reg_release_durable_ref(KvReg* reg, const KvRegCaller* caller, const char* block_id, char err[128]);

// explicit drop (§6): refuses pinned or durable-referenced blocks; invokes free_ops.on_free on success.
int kv_reg_drop_block(KvReg* reg, const KvRegCaller* caller, const char* block_id, char err[128]);

// budget enforcement (§6): evict LRU-clean unpinned blocks until used_bytes <= target_bytes (H2).
int kv_reg_evict_to_budget(KvReg* reg, uint64_t target_bytes, uint32_t* out_evicted, uint32_t* out_freed, char err[128]);

// copy-on-write fork (H8): copies the linear prefix [pos_first,fork_pos) under a
// new private id. bytes_per_pos==0 denotes opaque/recurrent/TQ storage and partial
// COW is refused until a format-aware reconstruction exists. the trusted caller
// supplies the preceding-block prefix and token trace to derive the new digest.
int kv_reg_cow_fork_tail(KvReg* reg, const KvRegCaller* caller, const char* src_block_id, const char* new_block_id, uint32_t fork_pos, const uint8_t parent_prefix_sha[SHA256_DIGEST], const uint32_t* token_ids, const uint32_t* positions, size_t token_count, uint8_t out_new_prefix_sha[SHA256_DIGEST], char err[128]);

// non-erring probe (§6): returns 1 when the block exists and is pinned (live pin or durable ref), 0 otherwise.
int kv_reg_block_is_pinned(const KvReg* reg, const char* block_id);

// lending (H10): register a lend range for a layout, return it, and account overlap writes; an unbounded
// overlap over an active lend is refused; a bounded one marks ranges and touched blocks dirty.
int kv_reg_lend_register(KvReg* reg, const KvLendLayout* layout, uint32_t pos_begin, uint32_t pos_end, uint32_t* out_range_id, char err[128]);
int kv_reg_lend_return(KvReg* reg, uint32_t range_id, char err[128]);
int kv_reg_notify_overlap_write(KvReg* reg, const KvLendLayout* layout, uint32_t write_pos_begin, uint32_t write_pos_end, int overlap_provably_bounded, uint32_t* out_dirty_ranges, uint32_t* out_dirty_blocks, char err[128]);
int kv_reg_lend_release_verified(KvReg* reg, uint32_t range_id, int content_rebuilt_verified, char err[128]);

#endif // CHAT_KVCACHE_REGISTRY_H
