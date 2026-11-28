// typed CPU byte transfer, not a GPU coherence or complete checkpoint API.
#ifndef CHAT_KVCACHE_TRANSFER_H
#define CHAT_KVCACHE_TRANSFER_H
#include "kvcache.h"

#define KV_TRANSFER_ERR_ALIAS -40
#define KV_TRANSFER_ERR_PADDING -41

typedef struct {
    KvLayerLayout layout;
    uint8_t layer_kind;
    uint32_t valid_len, capacity;
    uint8_t *k, *v, *table, *conv, *state, *carry;
    size_t k_bytes, v_bytes, table_bytes, conv_bytes, state_bytes, carry_bytes;
} KvTransferView;

// caller owns a generation lease and coherent CPU mappings throughout the call.
// spans are exact logical allocations, pairwise disjoint; no input/output alias.
// dense body: compact transposed K, then position-major V (and V scales for i8).
// TQ body: 160B table, fixed-stride K codes/scales, V codes/scales. unused positions
// are zero. recurrent body: conv/state/carry, each zero-padded to 256B.
// this body-order version must be bound by the trusted runtime descriptor.
// capture validates everything before touching output; restore additionally
// verifies the trusted body digest, table and canonical padding before any write.
// identity/prefix authorization and full block validation belong to the caller.
int kv_transfer_capture(const KvTransferView* view, uint8_t* out, size_t cap,
                         size_t* out_len, uint8_t body_sha[SHA256_DIGEST]);
int kv_transfer_restore(const KvTransferView* view, const uint8_t* body, size_t len,
                         const uint8_t expected_sha[SHA256_DIGEST]);
#endif
