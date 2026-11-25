/*
 * time_travel.h - Portable C99 Time Travel snapshots and COW branching over
 * P1-03 KvReg for P2-08 (PR-17).
 *
 * §5.5 Honesty contract:
 *   Practical reproducibility is tracked via immutable KV durable references,
 *   recurrent state digest, explicit model/tokenizer/quantization fingerprint,
 *   sampler RNG/temperature state, and sampled token trace. Bit-exact GCN kernel
 *   determinism across runs is NOT promised unless hardware evidence proves it.
 */
#ifndef CHAT_TIME_TRAVEL_H
#define CHAT_TIME_TRAVEL_H

#include <stddef.h>
#include <stdint.h>

#include "kvcache_registry.h"
#include "sha256.h"

#define TT_MAX_SNAPSHOTS 32u
#define TT_MAX_BLOCKS_PER_SNAP 64u
#define TT_MAX_TRACE_TOKENS 64u
#define TT_MAX_LABEL 48u
#define TT_MAX_VER_STR 64u

typedef enum TtStatus {
    TT_OK = 0,
    TT_ERR_ARG = -1,
    TT_ERR_AUTH = -2,
    TT_ERR_NOT_FOUND = -3,
    TT_ERR_FULL = -4,
    TT_ERR_INCOMPAT = -5,
    TT_ERR_KV = -6,
    TT_ERR_HAS_CHILDREN = -7
} TtStatus;

typedef struct TtModelVersion {
    char model_id[TT_MAX_VER_STR];
    char tokenizer_id[TT_MAX_VER_STR];
    char arch[16];
    uint32_t weights_crc32;
    uint32_t quant_mode;
} TtModelVersion;

typedef struct TtSamplerState {
    uint64_t rng_seed;
    uint64_t step_index;
    float temperature;
    float top_p;
    uint32_t top_k;
    uint32_t prompt_pos;
    uint32_t trace_tokens[TT_MAX_TRACE_TOKENS];
    size_t trace_len;
} TtSamplerState;

typedef struct TtSnapshot {
    uint64_t id;
    uint64_t parent_id;
    char owner[KV_REG_MAX_PRINCIPAL];
    char label[TT_MAX_LABEL];
    TtModelVersion version;
    TtSamplerState sampler;
    uint8_t recurrent_state_sha[SHA256_DIGEST];
    char block_ids[TT_MAX_BLOCKS_PER_SNAP][KV_REG_MAX_ID];
    size_t block_count;
    uint64_t created_ms;
    int active;
} TtSnapshot;

typedef struct TtCreateReq {
    uint64_t parent_id;
    const char* label;
    const TtModelVersion* version;
    const TtSamplerState* sampler;
    const uint8_t* recurrent_state_sha;
    const char* const* block_ids;
    size_t block_count;
} TtCreateReq;

typedef struct TtBranchReq {
    uint64_t parent_snap_id;
    const char* branch_label;
    size_t replace_block_index;
    const char* new_block_id;
    uint32_t fork_pos;
    const uint8_t* parent_prefix_sha;
    const uint32_t* token_ids;
    const uint32_t* positions;
    size_t token_count;
    const TtSamplerState* new_sampler;
} TtBranchReq;

typedef struct TtStore {
    KvReg* reg;
    TtSnapshot snaps[TT_MAX_SNAPSHOTS];
    uint32_t active_count;
    uint64_t next_id;
    uint64_t last_ms;
    int initialized;
} TtStore;

const char* tt_status_str(int status);
int tt_init(TtStore* st, KvReg* reg);
int tt_create_snapshot(TtStore* st, const KvRegCaller* caller,
                       const TtCreateReq* req, uint64_t now_ms,
                       uint64_t* out_snap_id, char err[128]);
int tt_restore_snapshot(const TtStore* st, const KvRegCaller* caller,
                        uint64_t snap_id, const TtModelVersion* current_version,
                        TtSnapshot* out_snap, char err[128]);
int tt_branch_snapshot(TtStore* st, const KvRegCaller* caller,
                       const TtBranchReq* req,
                       const TtModelVersion* current_version, uint64_t now_ms,
                       uint64_t* out_branch_id, char err[128]);
int tt_delete_snapshot(TtStore* st, const KvRegCaller* caller, uint64_t snap_id,
                       int refuse_if_parent, uint64_t now_ms, char err[128]);
int tt_list_principal(const TtStore* st, const KvRegCaller* caller,
                      uint64_t* out_ids, size_t max_ids, size_t* out_count);

#endif /* CHAT_TIME_TRAVEL_H */
