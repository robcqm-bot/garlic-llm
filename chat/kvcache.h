// PR-07a1.1 — canonical compatibility-record codec (P1-03 §3 level-1 identity), host-portable, allocation-free.
// Scope of THIS phase only: build/parse/digest of the GVKB-COMPAT-1 record (kv_compat_record_build/parse and
// kv_compat_identity), per docs/design/P1-03-kv-cache-contract.md Anexo A.
// NOT here and NOT to be assumed from this file (later phases): KvBlockHeader parse/serialize and
// kv_block_validate (next step, a1.2, with trusted typed layout descriptors), the prefix-id chain (§3 level 2),
// the block registry, journal/manifests, and any runtime/GPU integration. This codec does NOT prove GPU layout,
// payload semantics or TQ support, and does not close P1-03, DOCX §5.6 or H1–H4 — all PENDING.
//
// The parse result is an UNVALIDATED VIEW into the caller's buffer (view->runtime_use_approved is always 0):
// canonical framing is proven, nothing else. It is not a runtime-use approval and never a base/adapted
// relabelling; a block may only be served under the exact identity it was written with.
//
// Byte-exact format (Anexo A): the record is a flat fixed-order sequence of fields, EVERY field framed as
// u32LE(len) || bytes — fixed-size scalars included (the prefix is part of the canonical form; parse demands
// the exact width). identity = sha256("GVKB-COMPAT-1" || u64LE(record_len) || record).
//
// Host assumptions (documented, all Garlic toolchains): IEEE-754 binary64 doubles (bit access through a union;
// the u64 bit pattern is independent of the host's byte order in memory); little-endian values are assembled by
// explicit shifts, so no host-endianness dependence; size_t covers any u32; the identity never depends on float
// arithmetic — only on stored bits (rope_theta must be a normal positive f64: zero, subnormals, negatives, NaN
// and Inf are refused, see Anexo A.3).
#ifndef CHAT_KVCACHE_H
#define CHAT_KVCACHE_H

#include <stddef.h>
#include <stdint.h>

#include "sha256.h"

// fixed contract caps (Anexo A.4): every id/descriptor/count/record is bounds-checked against these on build
// and parse; nothing is negotiated at runtime and no default is ever substituted for unknown identity.
#define KV_COMPAT_VERSION 1u       // the only format_version build emits and parse accepts
#define KV_COMPAT_DOMAIN "GVKB-COMPAT-1"
#define KV_COMPAT_DOMAIN_LEN 13u
#define KV_COMPAT_MAX_ID 128u      // raw artifact ids: bounded strict UTF-8, no NUL, never empty (adapter ids empty iff base)
#define KV_COMPAT_MAX_DESCRIPTOR 1024u // per-layer and runtime layout descriptors (opaque bytes in a1.1)
#define KV_COMPAT_MAX_LAYERS 64u   // full_mask is u64 (bit i = layer i), so the layer count is capped at 64

// exact worst-case record size with the caps above (every field costs its 4-byte prefix; each layer costs
// 4+4 index + 4+1 kind + 4+descriptor = 17 + descriptor):
#define KV_COMPAT_MAX_RECORD                                                                               \
    (6u                                     /* format_version */                                           \
     + 2u * (4u + KV_COMPAT_MAX_ID + 4u + SHA256_DIGEST)    /* model/tokenizer id + weights/tokenizer sha */ \
     + (4u + SHA256_DIGEST)                                 /* template sha */                              \
     + (4u + 8u) + (4u + 1u) + (4u + SHA256_DIGEST)         /* rope theta + kind + scaling sha */           \
     + (4u + 4u) + (4u + 8u)                                /* n_layers + full_mask */                      \
     + KV_COMPAT_MAX_LAYERS * (17u + KV_COMPAT_MAX_DESCRIPTOR) /* per-layer index/kind/descriptor */        \
     + (4u + KV_COMPAT_MAX_DESCRIPTOR)                      /* runtime descriptor */                        \
     + 2u * (4u + SHA256_DIGEST)                            /* adapter bin + plan digests */                \
     + 2u * (4u + KV_COMPAT_MAX_ID))                        /* adapter artifact + plan ids */

// distinguishable closed-fail reasons (Anexo A.3); on failure, human-readable detail lands in view->err
typedef enum {
    KV_COMPAT_OK = 0,
    KV_COMPAT_ERR_ARG = -1,        // null pointer or impossible argument
    KV_COMPAT_ERR_VERSION = -2,    // format_version != 1
    KV_COMPAT_ERR_BOUNDS = -3,     // a length or count exceeds a fixed cap of Anexo A.4
    KV_COMPAT_ERR_CAPACITY = -4,   // build: caller's output buffer too small; nothing was written
    KV_COMPAT_ERR_TRUNCATED = -5,  // parse: record ends inside a field
    KV_COMPAT_ERR_TRAILING = -6,   // parse: bytes left over after the last field
    KV_COMPAT_ERR_FIELD_LEN = -7,  // parse: fixed-size field with a non-canonical length prefix
    KV_COMPAT_ERR_LAYER = -8,      // parse: layer index != position (duplicate/out-of-order/missing)
    KV_COMPAT_ERR_MASK = -9,       // full_mask has bits set at or above n_layers
    KV_COMPAT_ERR_UTF8 = -10,      // raw id is not strict UTF-8 or contains a NUL byte
    KV_COMPAT_ERR_ID = -11,        // a required id is empty
    KV_COMPAT_ERR_DESC = -12,      // a required descriptor (layer or runtime) is empty
    KV_COMPAT_ERR_THETA = -13,     // rope_theta is not a normal positive f64
    KV_COMPAT_ERR_ADAPTER = -14    // adapter digests/ids are incoherent (base ⟺ 0^32 ⟺ empty ids)
} KvCompatStatus;

const char* kv_compat_status_str(int status);

// a borrowed byte span: points into the caller's record buffer, never owned, never NUL-terminated —
// length is always explicit
typedef struct {
    const uint8_t* p;
    uint32_t n;
} KvCompatBytes;

// everything the record must bind (Anexo A.2 order); there are no optional/implicit fields — unknown
// identity is never defaulted, and this struct is serialized field by field, never dumped as raw bytes
typedef struct {
    uint16_t format_version;           // must be KV_COMPAT_VERSION

    KvCompatBytes model_id;            // strict UTF-8, 1..KV_COMPAT_MAX_ID, no NUL
    const uint8_t* weights_sha;        // SHA256_DIGEST bytes (any value)

    KvCompatBytes tokenizer_id;        // same rules as model_id
    const uint8_t* tokenizer_sha;      // SHA256_DIGEST bytes

    const uint8_t* template_sha;       // SHA256_DIGEST bytes
    const uint8_t* rope_scaling_sha;   // SHA256_DIGEST bytes (covers ALL scaling fields the config defines)

    double rope_theta;                 // normal positive f64 (zero/subnormal/negative/NaN/Inf refused)
    uint8_t rope_kind;                 // identity material; the codec does not interpret it

    uint32_t n_layers;                 // 1..KV_COMPAT_MAX_LAYERS
    uint64_t full_mask;                // bit i = layer i is full attention; bits >= n_layers must be clear
    const uint8_t* layer_kind;         // [n_layers] u8 values (identity material, not interpreted here)
    const KvCompatBytes* layer_desc;   // [n_layers] opaque canonical descriptors, 1..KV_COMPAT_MAX_DESCRIPTOR

    KvCompatBytes runtime_desc;        // complete runtime-config descriptor, opaque in a1.1, 1..MAX_DESCRIPTOR

    const uint8_t* adapter_bin_sha;    // SHA256_DIGEST bytes; 0^32 = base without adapter
    const uint8_t* adapter_plan_sha;   // SHA256_DIGEST bytes; 0^32 = base without adapter
    KvCompatBytes adapter_art_id;      // verified adapter artifact id; empty iff both digests are 0^32
    KvCompatBytes adapter_plan_id;     // frozen plan artifact id; same rule
} KvCompatRecordIn;

// the parse result: a borrow of the caller's buffer plus decoded scalars. Lifetime: every pointer/span
// points into the record buffer the caller passed and stays valid only while that memory is unchanged.
typedef struct {
    uint8_t identity[SHA256_DIGEST];   // written ONLY after the whole record validated as canonical

    uint16_t format_version;
    KvCompatBytes model_id, tokenizer_id;                    // borrows into the caller's record buffer
    const uint8_t *weights_sha, *tokenizer_sha;              // 32-byte borrows
    const uint8_t *template_sha, *rope_scaling_sha;          // 32-byte borrows
    uint64_t rope_theta_bits;          // canonical f64 bits as stored (authoritative)
    double rope_theta;                 // host reinterpretation of the same bits (IEEE-754 host)
    uint8_t rope_kind;
    uint32_t n_layers;
    uint64_t full_mask;
    uint8_t layer_kind[KV_COMPAT_MAX_LAYERS];                // only [0, n_layers) is filled
    KvCompatBytes layer_desc[KV_COMPAT_MAX_LAYERS];          // borrows; only [0, n_layers) is filled
    KvCompatBytes runtime_desc;                              // borrow (opaque in a1.1)
    const uint8_t *adapter_bin_sha, *adapter_plan_sha;       // 32-byte borrows; 0^32 = base
    KvCompatBytes adapter_art_id, adapter_plan_id;           // borrows; empty iff base

    uint8_t runtime_use_approved;      // ALWAYS 0 in a1.1: this view is not a runtime-use approval; a1.2 must
                                       // add trusted typed layout validation before any runtime consumption
    char err[128];                     // on failure: reason ("layer 2 index out of order"); "" on success
} KvCompatView;

// Serializes the canonical record and its identity digest. Two-pass: every input is validated and the exact
// size is computed BEFORE the first output byte is written, so on any failure — including
// KV_COMPAT_ERR_CAPACITY — nothing is written and *out_len is set to 0 (no partial accepted output).
// Returns KV_COMPAT_OK or a negative KvCompatStatus. out and out_len must be non-NULL; identity may be NULL.
// Input storage must stay immutable during the call; out, out_len and identity must not overlap it or each other.
int kv_compat_record_build(const KvCompatRecordIn* in, uint8_t* out, uint32_t cap, uint32_t* out_len,
                           uint8_t identity[SHA256_DIGEST]);

// Parses and canonically validates a record and computes its identity digest (only on full success; on
// failure view->err says why and identity is all zeroes). The view borrows the record buffer — see
// KvCompatView. record must be non-NULL with len in [1, KV_COMPAT_MAX_RECORD]. Returns KV_COMPAT_OK or a
// negative status; on failure the view contents other than err are unspecified.
// record and view storage must not overlap. Check the return code before consuming any borrowed field.
int kv_compat_record_parse(const uint8_t* record, size_t len, KvCompatView* view);

// Identity digest of an already-built canonical record (the P1-03 §3 level-1 identity): hashes
// "GVKB-COMPAT-1" || u64LE(len) || record. It validates nothing — parse owns validation.
int kv_compat_identity(const uint8_t* record, size_t len, uint8_t out[SHA256_DIGEST]);

// ---- PR-07a1.2a: fixed immutable block header (P1-03 §2) + prefix-id chain (§3 level 2) ----
// Byte-exact little-endian layout, no alignment padding, serialized field by field with explicit shifts —
// never a raw struct dump. header_sha256 covers exactly the bytes [0,350); the digest itself is [350,382).
#define KV_BLOCK_HEADER_SIZE 382u
#define KV_BLOCK_MAGIC "GVKB"   // 4 ASCII bytes at offset 0
#define KV_BLOCK_VERSION 1u     // the only format_version serialize emits and parse accepts

// payload dtype of the block body (exact; unknown -> closed failure)
typedef enum {
    KV_DTYPE_F16 = 0,
    KV_DTYPE_BF16 = 1,
    KV_DTYPE_TQ4 = 2,
    KV_DTYPE_F32 = 3,
    KV_DTYPE_I8 = 4
} KvDtype;

// per-block layer family (metadata of this block's layer, checked against the §3 record, never identity material)
typedef enum {
    KV_LAYER_FULL = 0,
    KV_LAYER_DELTANET = 1,
    KV_LAYER_CONV = 2
} KvLayerKind;

// body organization (exact; unknown -> closed failure)
typedef enum {
    KV_FORMAT_PLANAR = 0,
    KV_FORMAT_TQ_TABLE = 1,
    KV_FORMAT_V_INT8 = 2,
    KV_FORMAT_RECURRENT = 3
} KvFormat;

// distinguishable closed-fail reasons for the block header and the prefix-id chain
typedef enum {
    KV_BLOCK_OK = 0,
    KV_BLOCK_ERR_ARG = -1,         // null pointer or impossible argument
    KV_BLOCK_ERR_SIZE = -2,        // parse: len != KV_BLOCK_HEADER_SIZE
    KV_BLOCK_ERR_MAGIC = -3,       // magic != "GVKB"
    KV_BLOCK_ERR_VERSION = -4,     // format_version != 1
    KV_BLOCK_ERR_FLAGS = -5,       // flags != 0 (reserved must be zero, §2)
    KV_BLOCK_ERR_DTYPE = -6,       // unknown kv_dtype
    KV_BLOCK_ERR_KIND = -7,        // unknown layer_kind
    KV_BLOCK_ERR_FORMAT = -8,      // unknown kv_format
    KV_BLOCK_ERR_BOUNDS = -9,      // n_layers/layer/n_heads/n_kv/head_dim out of range
    KV_BLOCK_ERR_MASK = -10,       // full_mask has bits at or above n_layers
    KV_BLOCK_ERR_SPAN = -11,       // pos_first > pos_last or valid_len > pos span
    KV_BLOCK_ERR_THETA = -12,      // rope_theta is not a normal positive f64
    KV_BLOCK_ERR_CHECKSUM = -13,   // header_sha256 mismatch
    KV_BLOCK_ERR_IDENTITY = -14,   // identity_sha mismatch (PR-07a1.2b)
    KV_BLOCK_ERR_COMPAT_MISMATCH = -15, // trusted compat view disagrees with header
    KV_BLOCK_ERR_PREFIX = -16,     // prefix_id_sha mismatch
    KV_BLOCK_ERR_UNSUPPORTED_LAYOUT = -17, // layout family/version not supported
    KV_BLOCK_ERR_BODY_LEN = -18,   // body_len != expected body length
    KV_BLOCK_ERR_OVERFLOW = -19,   // arithmetic overflow computing body length
    KV_BLOCK_ERR_CAP = -20,        // body exceeds backend capacity
    KV_BLOCK_ERR_BODY_CHECKSUM = -21 // body_sha256 mismatch
} KvBlockStatus;

const char* kv_block_status_str(int status);

// everything the fixed 382-byte header binds (exact §2 field order); digests are raw SHA256_DIGEST bytes.
// rope_theta_bits carries the stored f64 bits (authoritative on parse); serialize re-derives them from
// rope_theta via theta_bits, so only rope_theta matters on build.
typedef struct {
    uint16_t format_version;       // must be KV_BLOCK_VERSION
    uint8_t kv_dtype, layer_kind;  // KvDtype / KvLayerKind as u8
    uint32_t layer;                // 0..n_layers-1
    uint16_t n_layers, n_heads, n_kv, head_dim;
    uint64_t full_mask;            // bit i = layer i is full attention; bits >= n_layers must be clear
    uint32_t pos_first, pos_last, valid_len;   // valid_len <= pos_last - pos_first + 1 (checked in u64)
    uint64_t body_len;
    double rope_theta;             // normal positive f64 (theta_canonical)
    uint64_t rope_theta_bits;      // stored IEEE-754 bits (written on parse; derived on serialize)
    uint8_t rope_kind, kv_format;  // identity material u8 / KvFormat as u8
    uint32_t flags;                // reserved: must be 0
    uint8_t weights_sha[SHA256_DIGEST];
    uint8_t tokenizer_sha[SHA256_DIGEST];
    uint8_t template_sha[SHA256_DIGEST];
    uint8_t rope_scaling_sha[SHA256_DIGEST];
    uint8_t adapter_bin_sha[SHA256_DIGEST];    // 0^32 = base without adapter
    uint8_t adapter_plan_sha[SHA256_DIGEST];   // 0^32 = base without adapter
    uint8_t identity_sha[SHA256_DIGEST];       // §3 level-1 record digest
    uint8_t prefix_id_sha[SHA256_DIGEST];      // §3 level-2 prefix chain digest
    uint8_t body_sha[SHA256_DIGEST];           // covers exactly body_len body bytes
    uint8_t header_sha[SHA256_DIGEST];         // covers the first 350 header bytes
} KvBlockHeader;

// Serializes the fixed 382-byte header. Validates EVERY field before the first output byte is written, so
// on any failure nothing is written to out. Returns KV_BLOCK_OK or a negative KvBlockStatus.
int kv_block_header_serialize(const KvBlockHeader* in, uint8_t out[KV_BLOCK_HEADER_SIZE]);

// Parses and validates a fixed 382-byte header. err may be NULL; on failure out is zeroed and err (if
// given) says why; on success err[0] is 0. Returns KV_BLOCK_OK or a negative KvBlockStatus.
int kv_block_header_parse(const uint8_t in[KV_BLOCK_HEADER_SIZE], size_t len, KvBlockHeader* out, char err[128]);

// P1-03 §3 level-2 prefix identity:
//   sha256(identity_sha || parent_prefix_sha || sha256(token_ids u32LE || positions u32LE))
// streaming, allocation-free. The root prefix passes parent_prefix_sha = 0^32. NULL arguments or
// count == 0 are rejected (KV_BLOCK_ERR_ARG).
int kv_prefix_id(const uint8_t identity_sha[SHA256_DIGEST], const uint8_t parent_prefix_sha[SHA256_DIGEST],
                 const uint32_t* token_ids, const uint32_t* positions, size_t count, uint8_t out[SHA256_DIGEST]);

// PR-07a1.2b: 44-byte per-layer layout record ("GVLD", version 1) describing how V/KV bytes are laid
// out inside a block body (dense, v_int8, tq4, recurrent families).
#define KV_LAYER_LAYOUT_SIZE 44u
#define KV_LAYER_LAYOUT_MAGIC "GVLD"
#define KV_LAYER_LAYOUT_VERSION 1u

typedef enum {
    KV_LAYOUT_DENSE = 0,
    KV_LAYOUT_V_INT8 = 1,
    KV_LAYOUT_TQ4 = 2,
    KV_LAYOUT_RECURRENT = 3
} KvLayoutFamily;

typedef struct {
    uint16_t version;                          // must be KV_LAYER_LAYOUT_VERSION
    uint8_t family, kv_dtype, kv_format, reserved; // KvLayoutFamily / KvDtype / KvFormat as u8; reserved = 0
    uint16_t n_heads, n_kv, head_dim;
    uint32_t tq_block_pos, tq_sides, tq_table_bytes;
    uint32_t conv_bytes, state_bytes, carry_bytes, flags;
} KvLayerLayout;

// Serializes the fixed 44-byte layout record. Returns a KvBlockStatus or KV_LAYOUT_ERR_*.
int kv_layer_layout_encode(const KvLayerLayout* in, uint8_t out[KV_LAYER_LAYOUT_SIZE]);

// Parses and validates a 44-byte layout record; err may be NULL and says why on failure.
int kv_layer_layout_decode(const uint8_t* in, size_t len, KvLayerLayout* out, char err[128]);

// Computes the expected body length for a block from its layout, layer kind, valid token count.
int kv_block_expected_body_len(const KvLayerLayout* layout, uint8_t layer_kind, uint32_t valid_len,
                               uint64_t* out_len, char err[128]);

// Full one-shot block validation: header identity, trusted compat view, prefix chain, body length
// against backend_cap, and body checksum. err may be NULL; on failure err (if given) says why.
int kv_block_validate(const KvBlockHeader* header, const uint8_t* body, size_t body_len,
                      const KvCompatView* trusted_compat, const uint8_t* expected_prefix_sha,
                      uint64_t backend_cap, char err[128]);

#endif
