// Canonical compatibility-record codec (see kvcache.h, PR-07a1.1; byte format: P1-03 Anexo A). Deliberately
// boring: fixed field order, every field u32LE-length-prefixed, every length bounds-checked before use, and
// the identity digest is only produced after the whole record validated as canonical. No allocation, no FS,
// no runtime/GPU knowledge: the caller owns all bytes; spans borrow them.
#include "kvcache.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

const char* kv_compat_status_str(int status) {
    switch (status) {
        case KV_COMPAT_OK: return "ok";
        case KV_COMPAT_ERR_ARG: return "bad argument";
        case KV_COMPAT_ERR_VERSION: return "unknown format_version";
        case KV_COMPAT_ERR_BOUNDS: return "over contract cap";
        case KV_COMPAT_ERR_CAPACITY: return "output capacity too small";
        case KV_COMPAT_ERR_TRUNCATED: return "truncated";
        case KV_COMPAT_ERR_TRAILING: return "trailing bytes";
        case KV_COMPAT_ERR_FIELD_LEN: return "non-canonical field length";
        case KV_COMPAT_ERR_LAYER: return "layer index out of order";
        case KV_COMPAT_ERR_MASK: return "full_mask bits at or above n_layers";
        case KV_COMPAT_ERR_UTF8: return "id not strict UTF-8";
        case KV_COMPAT_ERR_ID: return "required id empty";
        case KV_COMPAT_ERR_DESC: return "required descriptor empty";
        case KV_COMPAT_ERR_THETA: return "rope_theta not a normal positive f64";
        case KV_COMPAT_ERR_ADAPTER: return "adapter digests/ids incoherent";
    }
    return "unknown status";
}

static void errf(KvCompatView* v, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(v->err, sizeof(v->err), fmt, ap);
    va_end(ap);
}

// ---- canonical little-endian writers (explicit shifts: no host-endianness dependence) ----

static uint8_t* put_len(uint8_t* p, uint32_t n) {
    p[0] = (uint8_t)n;
    p[1] = (uint8_t)(n >> 8);
    p[2] = (uint8_t)(n >> 16);
    p[3] = (uint8_t)(n >> 24);
    return p + 4;
}

static uint8_t* put_bytes(uint8_t* p, const void* b, uint32_t n) {
    p = put_len(p, n);
    if (n) memcpy(p, b, n);
    return p + n;
}

static uint8_t* put_u8(uint8_t* p, uint8_t v) {
    p = put_len(p, 1);
    p[0] = v;
    return p + 1;
}

static uint8_t* put_u16(uint8_t* p, uint16_t v) {
    p = put_len(p, 2);
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    return p + 2;
}

static uint8_t* put_u32(uint8_t* p, uint32_t v) {
    p = put_len(p, 4);
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
    return p + 4;
}

static uint8_t* put_u64(uint8_t* p, uint64_t v) {
    p = put_len(p, 8);
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
    return p + 8;
}

// ---- shared value rules (Anexo A.3) ----

// the host assumption lives here (kvcache.h): double <-> its IEEE-754 bit pattern through a union; the u64
// value that comes out is endianness-independent, and the wire bytes are written with explicit shifts.
static uint64_t theta_bits(double d) {
    union {
        double d;
        uint64_t u;
    } c;
    c.d = d;
    return c.u;
}

static double theta_double(uint64_t b) {
    union {
        double d;
        uint64_t u;
    } c;
    c.u = b;
    return c.d;
}

// canonical rope_theta: sign 0, exponent 1..0x7FE — a normal strictly positive f64. +0.0/-0.0, negatives,
// subnormals (FTZ/DAZ-sensitive on some hosts), NaN and Inf are refused so identity never depends on the host.
static int theta_canonical(uint64_t bits) {
    uint64_t e = (bits >> 52) & 0x7FF;
    return !(bits >> 63) && e >= 1 && e <= 0x7FE;
}

// strict UTF-8 for raw ids (RFC 3629: no overlongs, no UTF-16 surrogates, <= U+10FFFF) plus no NUL byte —
// ids are explicit-length byte strings, but an embedded NUL would invite strlen misuse downstream.
static int utf8_id_ok(const uint8_t* p, uint32_t n) {
    if (n == 0 || n > KV_COMPAT_MAX_ID) return 0;
    uint32_t i = 0;
    while (i < n) {
        uint8_t c = p[i];
        if (c == 0) return 0;
        if (c < 0x80) {
            i++;
            continue;
        }
        uint32_t cont, cp, min, max;
        if (c >= 0xC2 && c <= 0xDF) {
            cont = 1, min = 0x80, max = 0x7FF;
        } else if (c >= 0xE0 && c <= 0xEF) {
            cont = 2, min = 0x800, max = 0xFFFF;
        } else if (c >= 0xF0 && c <= 0xF4) {
            cont = 3, min = 0x10000, max = 0x10FFFF;
        } else {
            return 0;   // 0x80..0xC1 and 0xF5..0xFF can never start a sequence
        }
        if (i + cont >= n) return 0;   // continuations must stay inside the id
        cp = cont == 1 ? c & 0x1F : cont == 2 ? c & 0x0F : c & 0x07;
        for (uint32_t k = 1; k <= cont; k++) {
            uint8_t cc = p[i + k];
            if ((cc & 0xC0) != 0x80) return 0;
            cp = cp << 6 | (cc & 0x3F);
        }
        if (cp < min || cp > max || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
        i += cont + 1;
    }
    return 1;
}

static int is_zero32(const uint8_t* p) {
    uint8_t acc = 0;
    for (int i = 0; i < SHA256_DIGEST; i++) acc |= p[i];
    return acc == 0;
}

// ---- build: validate everything, size it exactly, only then write (no partial accepted output) ----

// one raw id: pointer iff length > 0, strict UTF-8, capped. required = non-empty (adapter ids may be empty
// when the record is base — their cross-field coherence is checked separately).
static int check_id(const KvCompatBytes* id, int required, uint64_t* sz) {
    if (id->n > 0 && !id->p) return KV_COMPAT_ERR_ARG;
    if (id->n == 0) {
        if (required) return KV_COMPAT_ERR_ID;
    } else {
        if (id->n > KV_COMPAT_MAX_ID) return KV_COMPAT_ERR_BOUNDS;
        if (!utf8_id_ok(id->p, id->n)) return KV_COMPAT_ERR_UTF8;
    }
    *sz += 4 + id->n;
    return KV_COMPAT_OK;
}

// one opaque descriptor (per-layer payload or runtime config): pointer iff length > 0, capped, never empty —
// a family without a declared descriptor is not a complete identity (Anexo A.3).
static int check_desc(const KvCompatBytes* d, uint64_t* sz) {
    if (d->n > 0 && !d->p) return KV_COMPAT_ERR_ARG;
    if (d->n == 0) return KV_COMPAT_ERR_DESC;
    if (d->n > KV_COMPAT_MAX_DESCRIPTOR) return KV_COMPAT_ERR_BOUNDS;
    *sz += 4 + d->n;
    return KV_COMPAT_OK;
}

static int validate_and_size(const KvCompatRecordIn* in, uint64_t* size) {
    if (!in) return KV_COMPAT_ERR_ARG;
    if (!in->weights_sha || !in->tokenizer_sha || !in->template_sha || !in->rope_scaling_sha ||
        !in->layer_kind || !in->layer_desc || !in->adapter_bin_sha || !in->adapter_plan_sha)
        return KV_COMPAT_ERR_ARG;
    if (in->format_version != KV_COMPAT_VERSION) return KV_COMPAT_ERR_VERSION;   // no other version is emitted

    uint64_t sz = 0;
    int rc;
    sz += 6;                                            // format_version: prefix + u16
    if ((rc = check_id(&in->model_id, 1, &sz))) return rc;
    sz += 4 + SHA256_DIGEST;                            // weights_sha256
    if ((rc = check_id(&in->tokenizer_id, 1, &sz))) return rc;
    sz += 4 + SHA256_DIGEST;                            // tokenizer_sha256
    sz += 4 + SHA256_DIGEST;                            // template_sha256
    if (!theta_canonical(theta_bits(in->rope_theta))) return KV_COMPAT_ERR_THETA;
    sz += 12;                                           // rope_theta: prefix + f64
    sz += 5;                                            // rope_kind: prefix + u8
    sz += 4 + SHA256_DIGEST;                            // rope_scaling_sha256
    if (in->n_layers < 1 || in->n_layers > KV_COMPAT_MAX_LAYERS) return KV_COMPAT_ERR_BOUNDS;
    sz += 8;                                            // n_layers: prefix + u32
    if (in->n_layers < 64 && (in->full_mask >> in->n_layers) != 0) return KV_COMPAT_ERR_MASK;
    sz += 12;                                           // full_mask: prefix + u64
    for (uint32_t i = 0; i < in->n_layers; i++) {
        if ((rc = check_desc(&in->layer_desc[i], &sz))) return rc;
        sz += 8 + 5;                                    // index field + kind field
    }
    if ((rc = check_desc(&in->runtime_desc, &sz))) return rc;
    sz += 2 * (4 + SHA256_DIGEST);                      // adapter bin + plan digests: prefix + 32 bytes each
    if ((rc = check_id(&in->adapter_art_id, 0, &sz))) return rc;
    if ((rc = check_id(&in->adapter_plan_id, 0, &sz))) return rc;

    // adapter coherence: base ⟺ bin 0^32 ⟺ plan 0^32 ⟺ ids empty (no relabelling, Anexo A.3)
    int base = is_zero32(in->adapter_bin_sha);
    if (base != is_zero32(in->adapter_plan_sha)) return KV_COMPAT_ERR_ADAPTER;
    if (base ? (in->adapter_art_id.n != 0 || in->adapter_plan_id.n != 0)
             : (in->adapter_art_id.n == 0 || in->adapter_plan_id.n == 0))
        return KV_COMPAT_ERR_ADAPTER;

    // every component is capped above, so this cannot trigger; kept as the explicit checked-arithmetic guard
    if (sz > KV_COMPAT_MAX_RECORD) return KV_COMPAT_ERR_BOUNDS;
    *size = sz;
    return KV_COMPAT_OK;
}

static uint8_t* write_record(const KvCompatRecordIn* in, uint8_t* p) {
    p = put_u16(p, in->format_version);
    p = put_bytes(p, in->model_id.p, in->model_id.n);
    p = put_bytes(p, in->weights_sha, SHA256_DIGEST);
    p = put_bytes(p, in->tokenizer_id.p, in->tokenizer_id.n);
    p = put_bytes(p, in->tokenizer_sha, SHA256_DIGEST);
    p = put_bytes(p, in->template_sha, SHA256_DIGEST);
    p = put_u64(p, theta_bits(in->rope_theta));
    p = put_u8(p, in->rope_kind);
    p = put_bytes(p, in->rope_scaling_sha, SHA256_DIGEST);
    p = put_u32(p, in->n_layers);
    p = put_u64(p, in->full_mask);
    for (uint32_t i = 0; i < in->n_layers; i++) {
        p = put_u32(p, i);
        p = put_u8(p, in->layer_kind[i]);
        p = put_bytes(p, in->layer_desc[i].p, in->layer_desc[i].n);
    }
    p = put_bytes(p, in->runtime_desc.p, in->runtime_desc.n);
    p = put_bytes(p, in->adapter_bin_sha, SHA256_DIGEST);
    p = put_bytes(p, in->adapter_plan_sha, SHA256_DIGEST);
    p = put_bytes(p, in->adapter_art_id.p, in->adapter_art_id.n);
    p = put_bytes(p, in->adapter_plan_id.p, in->adapter_plan_id.n);
    return p;
}

int kv_compat_record_build(const KvCompatRecordIn* in, uint8_t* out, uint32_t cap, uint32_t* out_len,
                           uint8_t identity[SHA256_DIGEST]) {
    if (!in || !out || !out_len) return KV_COMPAT_ERR_ARG;
    *out_len = 0;
    uint64_t sz;
    int rc = validate_and_size(in, &sz);
    if (rc) return rc;
    if (sz > (uint64_t)cap) return KV_COMPAT_ERR_CAPACITY;   // nothing written, *out_len stays 0
    write_record(in, out);
    if (identity && (rc = kv_compat_identity(out, (size_t)sz, identity))) return rc;
    *out_len = (uint32_t)sz;
    return KV_COMPAT_OK;
}

int kv_compat_identity(const uint8_t* record, size_t len, uint8_t out[SHA256_DIGEST]) {
    if (!record || !out || len == 0) return KV_COMPAT_ERR_ARG;
    if (len > (size_t)KV_COMPAT_MAX_RECORD) return KV_COMPAT_ERR_BOUNDS;
    Sha256 s;
    sha256_init(&s);
    sha256_update(&s, KV_COMPAT_DOMAIN, KV_COMPAT_DOMAIN_LEN);
    uint64_t l = (uint64_t)len;
    uint8_t l8[8];
    for (int i = 0; i < 8; i++) l8[i] = (uint8_t)(l >> (8 * i));
    sha256_update(&s, l8, 8);
    sha256_update(&s, record, len);
    sha256_final(&s, out);
    return KV_COMPAT_OK;
}

// ---- parse: canonical validation first, digest only after everything holds ----

typedef struct {
    const uint8_t* p;    // cursor
    const uint8_t* end;  // one past the last record byte
    KvCompatView* v;
} Reader;

#define RD_NONEMPTY 1u
#define RD_UTF8 2u

// one length-prefixed field. exact != 0 demands that width (fixed-size scalars are canonical only at their
// exact width); max != 0 caps the width. Every bound is checked against the remaining bytes before advancing,
// so no prefix value can push the cursor out of the caller's buffer.
static int rd_field(Reader* r, const char* what, uint32_t exact, uint32_t max, unsigned flags,
                    const uint8_t** pp, uint32_t* np) {
    if ((size_t)(r->end - r->p) < 4) {
        errf(r->v, "%s: record ends in the length prefix", what);
        return KV_COMPAT_ERR_TRUNCATED;
    }
    uint32_t n = (uint32_t)r->p[0] | (uint32_t)r->p[1] << 8 | (uint32_t)r->p[2] << 16 | (uint32_t)r->p[3] << 24;
    r->p += 4;
    if (exact && n != exact) {
        errf(r->v, "%s: length prefix is %u, canonical form requires %u", what, (unsigned)n, (unsigned)exact);
        return KV_COMPAT_ERR_FIELD_LEN;
    }
    if (max && n > max) {
        errf(r->v, "%s: length %u over the contract cap %u", what, (unsigned)n, (unsigned)max);
        return KV_COMPAT_ERR_BOUNDS;
    }
    if ((size_t)(r->end - r->p) < n) {
        errf(r->v, "%s: field cut short (%u declared, %u left)", what, (unsigned)n,
             (unsigned)(r->end - r->p));
        return KV_COMPAT_ERR_TRUNCATED;
    }
    if ((flags & RD_NONEMPTY) && n == 0) {
        errf(r->v, "%s: empty", what);
        return (flags & RD_UTF8) ? KV_COMPAT_ERR_ID : KV_COMPAT_ERR_DESC;
    }
    if ((flags & RD_UTF8) && n > 0 && !utf8_id_ok(r->p, n)) {
        errf(r->v, "%s: not strict UTF-8 (or contains NUL)", what);
        return KV_COMPAT_ERR_UTF8;
    }
    *pp = r->p;
    *np = n;
    r->p += n;
    return KV_COMPAT_OK;
}

static int rd_u8(Reader* r, const char* what, uint8_t* out) {
    const uint8_t* p;
    uint32_t n;
    int rc = rd_field(r, what, 1, 0, 0, &p, &n);
    if (rc) return rc;
    *out = p[0];
    return KV_COMPAT_OK;
}

static int rd_u16(Reader* r, const char* what, uint16_t* out) {
    const uint8_t* p;
    uint32_t n;
    int rc = rd_field(r, what, 2, 0, 0, &p, &n);
    if (rc) return rc;
    *out = (uint16_t)(p[0] | p[1] << 8);
    return KV_COMPAT_OK;
}

static int rd_u32(Reader* r, const char* what, uint32_t* out) {
    const uint8_t* p;
    uint32_t n;
    int rc = rd_field(r, what, 4, 0, 0, &p, &n);
    if (rc) return rc;
    *out = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    return KV_COMPAT_OK;
}

static int rd_u64(Reader* r, const char* what, uint64_t* out) {
    const uint8_t* p;
    uint32_t n;
    int rc = rd_field(r, what, 8, 0, 0, &p, &n);
    if (rc) return rc;
    uint64_t acc = 0;
    for (int i = 7; i >= 0; i--) acc = acc << 8 | p[i];
    *out = acc;
    return KV_COMPAT_OK;
}

static int rd_sha(Reader* r, const char* what, const uint8_t** out) {
    const uint8_t* p;
    uint32_t n;
    int rc = rd_field(r, what, SHA256_DIGEST, 0, 0, &p, &n);
    if (rc) return rc;
    *out = p;
    return KV_COMPAT_OK;
}

static int rd_id(Reader* r, const char* what, KvCompatBytes* out, int required) {
    const uint8_t* p;
    uint32_t n;
    unsigned flags = RD_UTF8 | (required ? RD_NONEMPTY : 0);
    int rc = rd_field(r, what, 0, KV_COMPAT_MAX_ID, flags, &p, &n);
    if (rc) return rc;
    out->p = p;
    out->n = n;
    return KV_COMPAT_OK;
}

static int rd_desc(Reader* r, const char* what, KvCompatBytes* out) {
    const uint8_t* p;
    uint32_t n;
    int rc = rd_field(r, what, 0, KV_COMPAT_MAX_DESCRIPTOR, RD_NONEMPTY, &p, &n);
    if (rc) return rc;
    out->p = p;
    out->n = n;
    return KV_COMPAT_OK;
}

int kv_compat_record_parse(const uint8_t* record, size_t len, KvCompatView* v) {
    if (!v) return KV_COMPAT_ERR_ARG;
    memset(v, 0, sizeof(*v));   // predictable view: nothing is filled unless the parse reaches it
    if (!record || len == 0) {
        errf(v, "record is NULL or empty");
        return KV_COMPAT_ERR_ARG;
    }
    if (len > (size_t)KV_COMPAT_MAX_RECORD) {
        errf(v, "record over the KV_COMPAT_MAX_RECORD cap");
        return KV_COMPAT_ERR_BOUNDS;   // rejected before the first byte is read
    }

    Reader r = {record, record + len, v};
    int rc;
    if ((rc = rd_u16(&r, "format_version", &v->format_version))) return rc;
    if (v->format_version != KV_COMPAT_VERSION) {
        errf(v, "format_version %u unknown (only %u is specified)", (unsigned)v->format_version,
             (unsigned)KV_COMPAT_VERSION);
        return KV_COMPAT_ERR_VERSION;
    }
    if ((rc = rd_id(&r, "model_id", &v->model_id, 1))) return rc;
    if ((rc = rd_sha(&r, "weights_sha256", &v->weights_sha))) return rc;
    if ((rc = rd_id(&r, "tokenizer_id", &v->tokenizer_id, 1))) return rc;
    if ((rc = rd_sha(&r, "tokenizer_sha256", &v->tokenizer_sha))) return rc;
    if ((rc = rd_sha(&r, "template_sha256", &v->template_sha))) return rc;
    if ((rc = rd_u64(&r, "rope_theta", &v->rope_theta_bits))) return rc;
    if (!theta_canonical(v->rope_theta_bits)) {
        errf(v, "rope_theta bits %llx: not a normal positive f64", (unsigned long long)v->rope_theta_bits);
        return KV_COMPAT_ERR_THETA;
    }
    v->rope_theta = theta_double(v->rope_theta_bits);
    if ((rc = rd_u8(&r, "rope_kind", &v->rope_kind))) return rc;
    if ((rc = rd_sha(&r, "rope_scaling_sha256", &v->rope_scaling_sha))) return rc;
    if ((rc = rd_u32(&r, "n_layers", &v->n_layers))) return rc;
    if (v->n_layers < 1 || v->n_layers > KV_COMPAT_MAX_LAYERS) {
        errf(v, "n_layers %u outside 1..%u", (unsigned)v->n_layers, (unsigned)KV_COMPAT_MAX_LAYERS);
        return KV_COMPAT_ERR_BOUNDS;
    }
    if ((rc = rd_u64(&r, "full_mask", &v->full_mask))) return rc;
    if (v->n_layers < 64 && (v->full_mask >> v->n_layers) != 0) {
        errf(v, "full_mask has bits at or above n_layers %u", (unsigned)v->n_layers);
        return KV_COMPAT_ERR_MASK;
    }
    for (uint32_t i = 0; i < v->n_layers; i++) {
        char what[64];
        uint32_t idx;
        snprintf(what, sizeof(what), "layer %u index", (unsigned)i);
        if ((rc = rd_u32(&r, what, &idx))) return rc;
        if (idx != i) {   // strict equality to the position: duplicate, out-of-order and missing all fail here
            errf(v, "%s: %u (must equal the position)", what, (unsigned)idx);
            return KV_COMPAT_ERR_LAYER;
        }
        snprintf(what, sizeof(what), "layer %u kind", (unsigned)i);
        if ((rc = rd_u8(&r, what, &v->layer_kind[i]))) return rc;
        snprintf(what, sizeof(what), "layer %u descriptor", (unsigned)i);
        if ((rc = rd_desc(&r, what, &v->layer_desc[i]))) return rc;
    }
    if ((rc = rd_desc(&r, "runtime descriptor", &v->runtime_desc))) return rc;
    if ((rc = rd_sha(&r, "adapter_bin_sha256", &v->adapter_bin_sha))) return rc;
    if ((rc = rd_sha(&r, "adapter_plan_sha256", &v->adapter_plan_sha))) return rc;
    if ((rc = rd_id(&r, "adapter_artifact_id", &v->adapter_art_id, 0))) return rc;
    if ((rc = rd_id(&r, "adapter_plan_id", &v->adapter_plan_id, 0))) return rc;
    if (r.p != r.end) {
        errf(v, "%u trailing bytes after the last field", (unsigned)(r.end - r.p));
        return KV_COMPAT_ERR_TRAILING;
    }

    // adapter coherence: base ⟺ bin 0^32 ⟺ plan 0^32 ⟺ ids empty (no relabelling, Anexo A.3)
    int base = is_zero32(v->adapter_bin_sha);
    if (base != is_zero32(v->adapter_plan_sha)) {
        errf(v, "one adapter digest is 0^32 and the other is not");
        return KV_COMPAT_ERR_ADAPTER;
    }
    if (base ? (v->adapter_art_id.n != 0 || v->adapter_plan_id.n != 0)
             : (v->adapter_art_id.n == 0 || v->adapter_plan_id.n == 0)) {
        errf(v, "%s", base ? "base record with non-empty adapter ids"
                           : "adapter record missing an artifact id");
        return KV_COMPAT_ERR_ADAPTER;
    }

    // framing and canonical form are fully proven — only now is the identity digest accepted (Anexo A.2)
    return kv_compat_identity(record, len, v->identity);
}

// ---- PR-07a1.2a: fixed 382-byte block-header codec (P1-03 §2) + prefix-id chain (§3 level 2) ----
// Fixed little-endian layout, explicit shifts, no malloc and no struct dump (§2 table). header_sha256
// covers exactly [0,350). Every rule fails closed in BOTH directions: serialize validates the whole input
// before the first output byte, parse zeroes its output and reports a reason on any failure.

#define KB_FIELD_END 350u  // header_sha256 covers [0,KB_FIELD_END); the digest occupies [350,382)
#define KB_ERR_CAP 128     // matches the err[128] contract of kv_block_header_parse

// compile-time layout guards (C99): the §2 offsets are fixed by design, not by accident
typedef char kb_size_check[(KB_FIELD_END + SHA256_DIGEST) == KV_BLOCK_HEADER_SIZE ? 1 : -1];
typedef char kb_digest_check[(62u + 9u * SHA256_DIGEST) == KB_FIELD_END ? 1 : -1];

const char* kv_block_status_str(int status) {
    switch (status) {
        case KV_BLOCK_OK: return "ok";
        case KV_BLOCK_ERR_ARG: return "null or impossible argument";
        case KV_BLOCK_ERR_SIZE: return "len != KV_BLOCK_HEADER_SIZE";
        case KV_BLOCK_ERR_MAGIC: return "magic != \"GVKB\"";
        case KV_BLOCK_ERR_VERSION: return "format_version != 1";
        case KV_BLOCK_ERR_FLAGS: return "flags != 0";
        case KV_BLOCK_ERR_DTYPE: return "unknown kv_dtype";
        case KV_BLOCK_ERR_KIND: return "unknown layer_kind";
        case KV_BLOCK_ERR_FORMAT: return "unknown kv_format";
        case KV_BLOCK_ERR_BOUNDS: return "n_layers/layer/n_heads/n_kv/head_dim out of range";
        case KV_BLOCK_ERR_MASK: return "full_mask has bits at or above n_layers";
        case KV_BLOCK_ERR_SPAN: return "pos_first > pos_last or valid_len > pos span";
        case KV_BLOCK_ERR_THETA: return "rope_theta is not a normal positive f64";
        case KV_BLOCK_ERR_CHECKSUM: return "header_sha256 mismatch";
        case KV_BLOCK_ERR_IDENTITY: return "identity_sha mismatch";
        case KV_BLOCK_ERR_COMPAT_MISMATCH: return "trusted compat view disagrees with header";
        case KV_BLOCK_ERR_PREFIX: return "prefix_id_sha mismatch";
        case KV_BLOCK_ERR_UNSUPPORTED_LAYOUT: return "layout family/version not supported";
        case KV_BLOCK_ERR_BODY_LEN: return "body_len != expected body length";
        case KV_BLOCK_ERR_OVERFLOW: return "arithmetic overflow computing body length";
        case KV_BLOCK_ERR_CAP: return "body exceeds backend capacity";
        case KV_BLOCK_ERR_BODY_CHECKSUM: return "body_sha256 mismatch";
        default: return "unknown status";
    }
}

static void kb_err(char* err, const char* msg) {
    if (err) snprintf(err, KB_ERR_CAP, "%s", msg);
}

static int kb_fail(char* err, int code, const char* msg) {
    kb_err(err, msg);
    return code;
}

static uint8_t* kb_put_u16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    return p + 2;
}

static uint8_t* kb_put_u32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
    return p + 4;
}

static uint8_t* kb_put_u64(uint8_t* p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
    return p + 8;
}

static const uint8_t* kb_get_u16(const uint8_t* p, uint16_t* v) {
    *v = (uint16_t)(p[0] | (p[1] << 8));
    return p + 2;
}

static const uint8_t* kb_get_u32(const uint8_t* p, uint32_t* v) {
    uint32_t x = 0;
    for (int i = 0; i < 4; i++) x |= (uint32_t)p[i] << (8 * i);
    *v = x;
    return p + 4;
}

static const uint8_t* kb_get_u64(const uint8_t* p, uint64_t* v) {
    uint64_t x = 0;
    for (int i = 0; i < 8; i++) x |= (uint64_t)p[i] << (8 * i);
    *v = x;
    return p + 8;
}

// PR-07a1.2b: fixed 44-byte "GVLD" v1 layout record, little-endian wire order:
// magic[4] | u16 version | u8 family | u8 kv_dtype | u8 kv_format | u8 reserved | u16 n_heads |
// u16 n_kv | u16 head_dim | u32 tq_block_pos | u32 tq_sides | u32 tq_table_bytes | u32 conv_bytes |
// u32 state_bytes | u32 carry_bytes | u32 flags.

// checked u64 arithmetic for the body-length math (P1-03 §2): every helper fails closed with
// KV_BLOCK_ERR_OVERFLOW instead of wrapping.
static int kb_mul64(uint64_t a, uint64_t b, uint64_t* out, char err[128]) {
    if (a != 0 && b > UINT64_MAX / a) return kb_fail(err, KV_BLOCK_ERR_OVERFLOW, "overflow in u64 multiply");
    *out = a * b;
    return KV_BLOCK_OK;
}

static int kb_add64(uint64_t a, uint64_t b, uint64_t* out, char err[128]) {
    if (a > UINT64_MAX - b) return kb_fail(err, KV_BLOCK_ERR_OVERFLOW, "overflow in u64 add");
    *out = a + b;
    return KV_BLOCK_OK;
}

static int kb_align256_u64(uint64_t x, uint64_t* out, char err[128]) {
    if (x == 0) {
        *out = 0;
        return KV_BLOCK_OK;
    }
    if (x > UINT64_MAX - 255u) return kb_fail(err, KV_BLOCK_ERR_OVERFLOW, "overflow aligning to 256");
    *out = (x + 255u) & ~(uint64_t)255u;
    return KV_BLOCK_OK;
}

// closed per-family coherence rules (P1-03 §2): dtype/format must match the family's canonical variant
// and every field the family does not use must be zero; any incoherence fails with
// KV_BLOCK_ERR_UNSUPPORTED_LAYOUT.
static int kb_layout_validate(const KvLayerLayout* l, char err[128]) {
    if (!l) return kb_fail(err, KV_BLOCK_ERR_ARG, "null layout");
    if (l->version != KV_LAYER_LAYOUT_VERSION)
        return kb_fail(err, KV_BLOCK_ERR_VERSION, "layout version != KV_LAYER_LAYOUT_VERSION");
    if (l->reserved != 0) return kb_fail(err, KV_BLOCK_ERR_FLAGS, "layout reserved must be zero");
    if (l->flags != 0) return kb_fail(err, KV_BLOCK_ERR_UNSUPPORTED_LAYOUT, "layout flags must be zero");
    switch (l->family) {
        case KV_LAYOUT_DENSE:
            if ((l->kv_dtype != KV_DTYPE_F16 && l->kv_dtype != KV_DTYPE_BF16) ||
                l->kv_format != KV_FORMAT_PLANAR || l->n_heads == 0 || l->n_kv == 0 ||
                l->n_kv > l->n_heads || l->head_dim == 0 || (l->head_dim % 2u) != 0 ||
                l->tq_block_pos != 0 || l->tq_sides != 0 || l->tq_table_bytes != 0 ||
                l->conv_bytes != 0 || l->state_bytes != 0 || l->carry_bytes != 0)
                return kb_fail(err, KV_BLOCK_ERR_UNSUPPORTED_LAYOUT, "layout incoherent with dense family");
            break;
        case KV_LAYOUT_V_INT8:
            // asymmetric variant: K stays at a 2-byte dtype (§2 formula), V is the int8 side
            if ((l->kv_dtype != KV_DTYPE_F16 && l->kv_dtype != KV_DTYPE_BF16) ||
                l->kv_format != KV_FORMAT_V_INT8 || l->n_heads == 0 || l->n_kv == 0 ||
                l->n_kv > l->n_heads || l->head_dim == 0 ||
                l->tq_block_pos != 0 || l->tq_sides != 0 || l->tq_table_bytes != 0 ||
                l->conv_bytes != 0 || l->state_bytes != 0 || l->carry_bytes != 0)
                return kb_fail(err, KV_BLOCK_ERR_UNSUPPORTED_LAYOUT, "layout incoherent with v_int8 family");
            break;
        case KV_LAYOUT_TQ4:
            if (l->kv_dtype != KV_DTYPE_TQ4 || l->kv_format != KV_FORMAT_TQ_TABLE ||
                l->n_heads == 0 || l->n_kv == 0 || l->n_kv > l->n_heads || l->head_dim == 0 ||
                (l->head_dim % 2u) != 0 || l->tq_block_pos == 0 ||
                (l->tq_sides != 1u && l->tq_sides != 2u) || l->tq_table_bytes != 160u ||
                l->conv_bytes != 0 || l->state_bytes != 0 || l->carry_bytes != 0)
                return kb_fail(err, KV_BLOCK_ERR_UNSUPPORTED_LAYOUT, "layout incoherent with tq4 family");
            break;
        case KV_LAYOUT_RECURRENT:
            if (l->kv_dtype > KV_DTYPE_I8 || l->kv_format != KV_FORMAT_RECURRENT ||
                l->tq_block_pos != 0 || l->tq_sides != 0 || l->tq_table_bytes != 0 ||
                (l->conv_bytes == 0 && l->state_bytes == 0 && l->carry_bytes == 0))
                return kb_fail(err, KV_BLOCK_ERR_UNSUPPORTED_LAYOUT, "layout incoherent with recurrent family");
            break;
        default:
            return kb_fail(err, KV_BLOCK_ERR_UNSUPPORTED_LAYOUT, "unknown layout family");
    }
    return KV_BLOCK_OK;
}

int kv_layer_layout_encode(const KvLayerLayout* in, uint8_t out[KV_LAYER_LAYOUT_SIZE]) {
    if (!in || !out) return KV_BLOCK_ERR_ARG;
    int st = kb_layout_validate(in, NULL);
    if (st != KV_BLOCK_OK) return st;
    uint8_t* p = out;
    memcpy(p, KV_LAYER_LAYOUT_MAGIC, 4u);
    p += 4;
    p = kb_put_u16(p, in->version);
    *p++ = in->family;
    *p++ = in->kv_dtype;
    *p++ = in->kv_format;
    *p++ = in->reserved;
    p = kb_put_u16(p, in->n_heads);
    p = kb_put_u16(p, in->n_kv);
    p = kb_put_u16(p, in->head_dim);
    p = kb_put_u32(p, in->tq_block_pos);
    p = kb_put_u32(p, in->tq_sides);
    p = kb_put_u32(p, in->tq_table_bytes);
    p = kb_put_u32(p, in->conv_bytes);
    p = kb_put_u32(p, in->state_bytes);
    p = kb_put_u32(p, in->carry_bytes);
    kb_put_u32(p, in->flags);
    return KV_BLOCK_OK;
}

int kv_layer_layout_decode(const uint8_t* in, size_t len, KvLayerLayout* out, char err[128]) {
    if (err) err[0] = 0;
    if (out) memset(out, 0, sizeof *out); // zeroed on every outcome, like the header parse
    if (!in || !out) return kb_fail(err, KV_BLOCK_ERR_ARG, "null layout input or output");
    if (len != KV_LAYER_LAYOUT_SIZE) return kb_fail(err, KV_BLOCK_ERR_SIZE, "len != KV_LAYER_LAYOUT_SIZE");
    if (memcmp(in, KV_LAYER_LAYOUT_MAGIC, 4u) != 0)
        return kb_fail(err, KV_BLOCK_ERR_MAGIC, "magic != \"GVLD\"");
    KvLayerLayout tmp;
    const uint8_t* p = in + 4;
    p = kb_get_u16(p, &tmp.version);
    tmp.family = *p++;
    tmp.kv_dtype = *p++;
    tmp.kv_format = *p++;
    tmp.reserved = *p++;
    p = kb_get_u16(p, &tmp.n_heads);
    p = kb_get_u16(p, &tmp.n_kv);
    p = kb_get_u16(p, &tmp.head_dim);
    p = kb_get_u32(p, &tmp.tq_block_pos);
    p = kb_get_u32(p, &tmp.tq_sides);
    p = kb_get_u32(p, &tmp.tq_table_bytes);
    p = kb_get_u32(p, &tmp.conv_bytes);
    p = kb_get_u32(p, &tmp.state_bytes);
    p = kb_get_u32(p, &tmp.carry_bytes);
    kb_get_u32(p, &tmp.flags);
    int st = kb_layout_validate(&tmp, err);
    if (st != KV_BLOCK_OK) return st; // *out stays zeroed on failure
    *out = tmp;
    return KV_BLOCK_OK;
}

// PR-07a1.2b: expected body length from the 44B layout record, layer kind and valid token count
// (P1-03 §2 closed formulas):
//   dense:     2 * n_kv * head_dim * 2 * valid_len
//   v_int8:    (n_kv*head_dim*2 + n_kv*(head_dim+4)) * valid_len
//   tq4:       valid_len <= tq_block_pos, then
//              tq_sides * n_kv * tq_block_pos * (head_dim/2 + 4) + tq_table_bytes
//   recurrent: align256(conv_bytes) + align256(state_bytes) + align256(carry_bytes)
// Attention layer_kinds only pair with attention families and recurrent layer_kinds only with the
// recurrent family; every arithmetic step is checked in u64 and fails closed.
int kv_block_expected_body_len(const KvLayerLayout* layout, uint8_t layer_kind, uint32_t valid_len,
                               uint64_t* out_len, char err[128]) {
    if (out_len) *out_len = 0u;
    if (!layout || !out_len) return kb_fail(err, KV_BLOCK_ERR_ARG, "null layout or out_len");
    int st = kb_layout_validate(layout, err);
    if (st != KV_BLOCK_OK) return st;
    const int attn = (layer_kind == KV_LAYER_FULL);
    const int rec = (layer_kind == KV_LAYER_DELTANET || layer_kind == KV_LAYER_CONV);
    if (!attn && !rec)
        return kb_fail(err, KV_BLOCK_ERR_UNSUPPORTED_LAYOUT, "unknown layer_kind");
    if (attn && layout->family == KV_LAYOUT_RECURRENT)
        return kb_fail(err, KV_BLOCK_ERR_UNSUPPORTED_LAYOUT, "attention layer_kind with recurrent layout");
    if (rec && layout->family != KV_LAYOUT_RECURRENT)
        return kb_fail(err, KV_BLOCK_ERR_UNSUPPORTED_LAYOUT, "recurrent layer_kind with attention layout");
    uint64_t len = 0;
    switch (layout->family) {
        case KV_LAYOUT_DENSE: {
            uint64_t a = 0, b = 0, c = 0;
            st = kb_mul64(2u, (uint64_t)layout->n_kv, &a, err);
            if (st == KV_BLOCK_OK) st = kb_mul64(a, (uint64_t)layout->head_dim, &b, err);
            if (st == KV_BLOCK_OK) st = kb_mul64(b, 2u, &c, err);
            if (st == KV_BLOCK_OK) st = kb_mul64(c, (uint64_t)valid_len, &len, err);
            break;
        }
        case KV_LAYOUT_V_INT8: {
            uint64_t k = 0, v = 0, per_pos = 0;
            st = kb_mul64((uint64_t)layout->n_kv, (uint64_t)layout->head_dim, &k, err);
            if (st == KV_BLOCK_OK) st = kb_mul64(k, 2u, &k, err);
            if (st == KV_BLOCK_OK) st = kb_add64((uint64_t)layout->head_dim, 4u, &v, err);
            if (st == KV_BLOCK_OK) st = kb_mul64((uint64_t)layout->n_kv, v, &v, err);
            if (st == KV_BLOCK_OK) st = kb_add64(k, v, &per_pos, err);
            if (st == KV_BLOCK_OK) st = kb_mul64(per_pos, (uint64_t)valid_len, &len, err);
            break;
        }
        case KV_LAYOUT_TQ4: {
            if ((uint64_t)valid_len > (uint64_t)layout->tq_block_pos)
                return kb_fail(err, KV_BLOCK_ERR_SPAN, "valid_len > tq_block_pos");
            uint64_t unit = 0, a = 0;
            st = kb_add64((uint64_t)layout->head_dim / 2u, 4u, &unit, err);
            if (st == KV_BLOCK_OK) st = kb_mul64((uint64_t)layout->tq_sides, (uint64_t)layout->n_kv, &a, err);
            if (st == KV_BLOCK_OK) st = kb_mul64(a, (uint64_t)layout->tq_block_pos, &a, err);
            if (st == KV_BLOCK_OK) st = kb_mul64(a, unit, &a, err);
            if (st == KV_BLOCK_OK) st = kb_add64(a, (uint64_t)layout->tq_table_bytes, &len, err);
            break;
        }
        case KV_LAYOUT_RECURRENT: {
            uint64_t conv = 0, state = 0, carry = 0;
            st = kb_align256_u64((uint64_t)layout->conv_bytes, &conv, err);
            if (st == KV_BLOCK_OK) st = kb_align256_u64((uint64_t)layout->state_bytes, &state, err);
            if (st == KV_BLOCK_OK) st = kb_align256_u64((uint64_t)layout->carry_bytes, &carry, err);
            if (st == KV_BLOCK_OK) st = kb_add64(conv, state, &conv, err);
            if (st == KV_BLOCK_OK) st = kb_add64(conv, carry, &len, err);
            break;
        }
        default:
            return kb_fail(err, KV_BLOCK_ERR_UNSUPPORTED_LAYOUT, "unknown layout family");
    }
    if (st != KV_BLOCK_OK) return st; // the failing helper already wrote the reason
    *out_len = len;
    return KV_BLOCK_OK;
}

// shared fail-closed value rules (§2), identical for serialize and parse. theta is checked through the
// stored bits: serialize passes a copy with rope_theta_bits = theta_bits(rope_theta), parse the decoded bits.
static int kv_block_header_validate(const KvBlockHeader* h, char* err) {
    if (h->flags != 0) return kb_fail(err, KV_BLOCK_ERR_FLAGS, "flags must be 0");
    if (h->format_version != KV_BLOCK_VERSION) return kb_fail(err, KV_BLOCK_ERR_VERSION, "format_version must be 1");
    if (h->kv_dtype > KV_DTYPE_I8) return kb_fail(err, KV_BLOCK_ERR_DTYPE, "unknown kv_dtype");
    if (h->layer_kind > KV_LAYER_CONV) return kb_fail(err, KV_BLOCK_ERR_KIND, "unknown layer_kind");
    if (h->kv_format > KV_FORMAT_RECURRENT) return kb_fail(err, KV_BLOCK_ERR_FORMAT, "unknown kv_format");
    if ((uint32_t)h->n_layers < 1u || (uint32_t)h->n_layers > KV_COMPAT_MAX_LAYERS)
        return kb_fail(err, KV_BLOCK_ERR_BOUNDS, "n_layers outside 1..KV_COMPAT_MAX_LAYERS");
    if ((uint32_t)h->layer >= (uint32_t)h->n_layers) return kb_fail(err, KV_BLOCK_ERR_BOUNDS, "layer >= n_layers");
    if (h->n_heads == 0 || h->n_kv == 0 || h->head_dim == 0)
        return kb_fail(err, KV_BLOCK_ERR_BOUNDS, "n_heads, n_kv and head_dim must be nonzero");
    if ((uint32_t)h->n_layers < 64 && (h->full_mask >> h->n_layers) != 0)
        return kb_fail(err, KV_BLOCK_ERR_MASK, "full_mask has bits at or above n_layers");
    if (h->pos_first > h->pos_last) return kb_fail(err, KV_BLOCK_ERR_SPAN, "pos_first > pos_last");
    uint64_t span = (uint64_t)h->pos_last - (uint64_t)h->pos_first + 1u;   // u64: never wraps (§2)
    if ((uint64_t)h->valid_len > span) return kb_fail(err, KV_BLOCK_ERR_SPAN, "valid_len > pos span");
    if (!theta_canonical(h->rope_theta_bits)) return kb_fail(err, KV_BLOCK_ERR_THETA, "rope_theta not a normal positive f64");
    return KV_BLOCK_OK;
}

int kv_block_header_serialize(const KvBlockHeader* in, uint8_t out[KV_BLOCK_HEADER_SIZE]) {
    if (!in || !out) return KV_BLOCK_ERR_ARG;

    // rope_theta is authoritative on serialize: derive the stored bits, then validate EVERYTHING before
    // the first output byte — on any failure nothing is written (fail closed)
    KvBlockHeader v = *in;
    v.rope_theta_bits = theta_bits(in->rope_theta);
    int rc = kv_block_header_validate(&v, NULL);
    if (rc != KV_BLOCK_OK) return rc;

    memcpy(out, KV_BLOCK_MAGIC, 4);
    uint8_t* p = out + 4;
    p = kb_put_u16(p, v.format_version);
    *p++ = v.kv_dtype;
    *p++ = v.layer_kind;
    p = kb_put_u32(p, v.layer);
    p = kb_put_u16(p, v.n_layers);
    p = kb_put_u16(p, v.n_heads);
    p = kb_put_u16(p, v.n_kv);
    p = kb_put_u16(p, v.head_dim);
    p = kb_put_u64(p, v.full_mask);
    p = kb_put_u32(p, v.pos_first);
    p = kb_put_u32(p, v.pos_last);
    p = kb_put_u32(p, v.valid_len);
    p = kb_put_u64(p, v.body_len);
    p = kb_put_u64(p, v.rope_theta_bits);   // f64 as its stored IEEE-754 bits (§2 offset 48)
    *p++ = v.rope_kind;
    *p++ = v.kv_format;
    p = kb_put_u32(p, v.flags);
    const uint8_t* digests[9] = { v.weights_sha, v.tokenizer_sha, v.template_sha, v.rope_scaling_sha,
                                  v.adapter_bin_sha, v.adapter_plan_sha, v.identity_sha,
                                  v.prefix_id_sha, v.body_sha };
    for (int i = 0; i < 9; i++) {           // §2 offsets 62..350, in the exact table order
        memcpy(p, digests[i], SHA256_DIGEST);
        p += SHA256_DIGEST;
    }
    // header_sha256 covers exactly bytes [0,350), computed once all of them are in place (§2)
    sha256(out, KB_FIELD_END, out + KB_FIELD_END);
    return KV_BLOCK_OK;
}

int kv_block_header_parse(const uint8_t in[KV_BLOCK_HEADER_SIZE], size_t len, KvBlockHeader* out, char err[128]) {
    if (!in || !out) return kb_fail(err, KV_BLOCK_ERR_ARG, "null header pointer");
    memset(out, 0, sizeof(*out));           // fail-closed default: zeroed unless every check passes
    if (len != KV_BLOCK_HEADER_SIZE) return kb_fail(err, KV_BLOCK_ERR_SIZE, "len != KV_BLOCK_HEADER_SIZE");
    if (memcmp(in, KV_BLOCK_MAGIC, 4) != 0) return kb_fail(err, KV_BLOCK_ERR_MAGIC, "bad magic");

    // the stored checksum is verified before any field is trusted (§2)
    uint8_t sum[SHA256_DIGEST];
    sha256(in, KB_FIELD_END, sum);
    if (memcmp(sum, in + KB_FIELD_END, SHA256_DIGEST) != 0)
        return kb_fail(err, KV_BLOCK_ERR_CHECKSUM, "header_sha256 mismatch");

    // decode in the exact §2 offset order with explicit little-endian shifts; local until fully validated
    KvBlockHeader h;
    memset(&h, 0, sizeof(h));
    const uint8_t* p = in + 4;
    p = kb_get_u16(p, &h.format_version);
    h.kv_dtype = *p++;
    h.layer_kind = *p++;
    p = kb_get_u32(p, &h.layer);
    p = kb_get_u16(p, &h.n_layers);
    p = kb_get_u16(p, &h.n_heads);
    p = kb_get_u16(p, &h.n_kv);
    p = kb_get_u16(p, &h.head_dim);
    p = kb_get_u64(p, &h.full_mask);
    p = kb_get_u32(p, &h.pos_first);
    p = kb_get_u32(p, &h.pos_last);
    p = kb_get_u32(p, &h.valid_len);
    p = kb_get_u64(p, &h.body_len);
    p = kb_get_u64(p, &h.rope_theta_bits);  // stored bits are authoritative; host value derives from them
    h.rope_theta = theta_double(h.rope_theta_bits);
    h.rope_kind = *p++;
    h.kv_format = *p++;
    p = kb_get_u32(p, &h.flags);
    uint8_t* digests[9] = { h.weights_sha, h.tokenizer_sha, h.template_sha, h.rope_scaling_sha,
                            h.adapter_bin_sha, h.adapter_plan_sha, h.identity_sha,
                            h.prefix_id_sha, h.body_sha };
    for (int i = 0; i < 9; i++) {           // §2 offsets 62..350, in the exact table order
        memcpy(digests[i], p, SHA256_DIGEST);
        p += SHA256_DIGEST;
    }
    memcpy(h.header_sha, in + KB_FIELD_END, SHA256_DIGEST);

    int rc = kv_block_header_validate(&h, err);   // writes the reason into err (NULL-safe) on failure
    if (rc != KV_BLOCK_OK) return rc;             // out was never touched: still all zeroes
    *out = h;
    if (err) err[0] = 0;
    return KV_BLOCK_OK;
}

int kv_prefix_id(const uint8_t identity_sha[SHA256_DIGEST], const uint8_t parent_prefix_sha[SHA256_DIGEST],
                 const uint32_t* token_ids, const uint32_t* positions, size_t count, uint8_t out[SHA256_DIGEST]) {
    if (!identity_sha || !parent_prefix_sha || !token_ids || !positions || !out || count == 0)
        return KV_BLOCK_ERR_ARG;

    // segment digest streams the exact u32LE token ids and positions (no host-endianness dependence)
    uint8_t seg[SHA256_DIGEST];
    Sha256 c;
    sha256_init(&c);
    for (size_t i = 0; i < count; i++) {
        uint8_t b[4] = { (uint8_t)token_ids[i], (uint8_t)(token_ids[i] >> 8),
                         (uint8_t)(token_ids[i] >> 16), (uint8_t)(token_ids[i] >> 24) };
        sha256_update(&c, b, 4);
    }
    for (size_t i = 0; i < count; i++) {
        uint8_t b[4] = { (uint8_t)positions[i], (uint8_t)(positions[i] >> 8),
                         (uint8_t)(positions[i] >> 16), (uint8_t)(positions[i] >> 24) };
        sha256_update(&c, b, 4);
    }
    sha256_final(&c, seg);

    // level-2 identity (§3): sha256(identity || parent_prefix || segment digest); root parent = 0^32
    sha256_init(&c);
    sha256_update(&c, identity_sha, SHA256_DIGEST);
    sha256_update(&c, parent_prefix_sha, SHA256_DIGEST);
    sha256_update(&c, seg, SHA256_DIGEST);
    sha256_final(&c, out);
    return KV_BLOCK_OK;
}

// PR-07a1.2b: full one-shot block validation (P1-03 §2/§3/§12). Fail-closed order: arguments, trusted-view
// integrity, header normalization, level-1 identity, every duplicated field, optional level-2 prefix chain,
// per-layer layout, body length vs backend capacity, body checksum. err may be NULL; on failure err says why.
int kv_block_validate(const KvBlockHeader* header, const uint8_t* body, size_t body_len,
                      const KvCompatView* trusted_compat, const uint8_t* expected_prefix_sha,
                      uint64_t backend_cap, char err[128]) {
    if (err) err[0] = 0;
    if (!header || !trusted_compat)
        return kb_fail(err, KV_BLOCK_ERR_ARG, "null header or trusted compat view");

    // the trusted view must be a fully validated parse result (identity is written only on full success)
    if (trusted_compat->format_version != KV_COMPAT_VERSION)
        return kb_fail(err, KV_BLOCK_ERR_ARG, "trusted compat view format_version invalid");
    if (trusted_compat->n_layers < 1u || trusted_compat->n_layers > KV_COMPAT_MAX_LAYERS)
        return kb_fail(err, KV_BLOCK_ERR_ARG, "trusted compat view n_layers invalid");
    if (!trusted_compat->weights_sha || !trusted_compat->tokenizer_sha || !trusted_compat->template_sha ||
        !trusted_compat->rope_scaling_sha || !trusted_compat->adapter_bin_sha ||
        !trusted_compat->adapter_plan_sha)
        return kb_fail(err, KV_BLOCK_ERR_ARG, "trusted compat view missing a digest pointer");
    static const uint8_t zero_sha[SHA256_DIGEST] = {0};
    if (memcmp(trusted_compat->identity, zero_sha, SHA256_DIGEST) == 0)
        return kb_fail(err, KV_BLOCK_ERR_COMPAT_MISMATCH, "trusted compat identity is all zeroes");

    // normalize the header in a local copy: on build the stored bits may be absent (derive from rope_theta)
    KvBlockHeader tmp = *header;
    if (tmp.rope_theta_bits == 0u) {
        tmp.rope_theta_bits = theta_bits(tmp.rope_theta);
    } else if (tmp.rope_theta != 0.0 && theta_bits(tmp.rope_theta) != tmp.rope_theta_bits) {
        return kb_fail(err, KV_BLOCK_ERR_THETA, "rope_theta disagrees with rope_theta_bits");
    }
    int st = kv_block_header_validate(&tmp, err);   // bounds/span/full_mask/theta (NULL-safe err)
    if (st != KV_BLOCK_OK) return st;

    // level-1 identity (§3): the header must bind exactly the trusted record digest
    if (memcmp(tmp.identity_sha, trusted_compat->identity, SHA256_DIGEST) != 0)
        return kb_fail(err, KV_BLOCK_ERR_IDENTITY, "identity_sha != trusted compat identity");

    // every duplicated field must agree, so a forged header cannot ride a stolen identity
    if (memcmp(tmp.weights_sha, trusted_compat->weights_sha, SHA256_DIGEST) != 0 ||
        memcmp(tmp.tokenizer_sha, trusted_compat->tokenizer_sha, SHA256_DIGEST) != 0 ||
        memcmp(tmp.template_sha, trusted_compat->template_sha, SHA256_DIGEST) != 0 ||
        memcmp(tmp.rope_scaling_sha, trusted_compat->rope_scaling_sha, SHA256_DIGEST) != 0 ||
        memcmp(tmp.adapter_bin_sha, trusted_compat->adapter_bin_sha, SHA256_DIGEST) != 0 ||
        memcmp(tmp.adapter_plan_sha, trusted_compat->adapter_plan_sha, SHA256_DIGEST) != 0)
        return kb_fail(err, KV_BLOCK_ERR_COMPAT_MISMATCH, "header digest disagrees with trusted compat view");
    if ((uint32_t)tmp.n_layers != trusted_compat->n_layers || tmp.full_mask != trusted_compat->full_mask ||
        tmp.rope_kind != trusted_compat->rope_kind ||
        tmp.rope_theta_bits != trusted_compat->rope_theta_bits ||
        tmp.layer_kind != trusted_compat->layer_kind[tmp.layer])
        return kb_fail(err, KV_BLOCK_ERR_COMPAT_MISMATCH, "header scalar disagrees with trusted compat view");
    if ((((tmp.full_mask >> tmp.layer) & 1u) != 0u) != (tmp.layer_kind == KV_LAYER_FULL))
        return kb_fail(err, KV_BLOCK_ERR_COMPAT_MISMATCH, "full_mask bit and layer_kind disagree");

    // optional level-2 prefix chain check (§3)
    if (expected_prefix_sha && memcmp(tmp.prefix_id_sha, expected_prefix_sha, SHA256_DIGEST) != 0)
        return kb_fail(err, KV_BLOCK_ERR_PREFIX, "prefix_id_sha != expected prefix digest");

    // the layer's 44B layout record from the trusted record is authoritative for the body shape
    const KvCompatBytes* desc = &trusted_compat->layer_desc[tmp.layer];
    KvLayerLayout layout;
    st = kv_layer_layout_decode(desc->p, (size_t)desc->n, &layout, err);
    if (st != KV_BLOCK_OK) return st;
    if (layout.kv_dtype != tmp.kv_dtype || layout.kv_format != tmp.kv_format)
        return kb_fail(err, KV_BLOCK_ERR_COMPAT_MISMATCH, "layout dtype/format disagrees with header");
    if (layout.family == KV_LAYOUT_DENSE || layout.family == KV_LAYOUT_V_INT8 || layout.family == KV_LAYOUT_TQ4) {
        if (layout.n_heads != tmp.n_heads || layout.n_kv != tmp.n_kv || layout.head_dim != tmp.head_dim)
            return kb_fail(err, KV_BLOCK_ERR_COMPAT_MISMATCH, "layout geometry disagrees with header");
    } else if (layout.family == KV_LAYOUT_RECURRENT) {
        // recurrent layouts may leave geometry at 0: every nonzero field must still match the header
        if (layout.n_heads != 0 && layout.n_heads != tmp.n_heads)
            return kb_fail(err, KV_BLOCK_ERR_COMPAT_MISMATCH, "layout n_heads disagrees with header");
        if (layout.n_kv != 0 && layout.n_kv != tmp.n_kv)
            return kb_fail(err, KV_BLOCK_ERR_COMPAT_MISMATCH, "layout n_kv disagrees with header");
        if (layout.head_dim != 0 && layout.head_dim != tmp.head_dim)
            return kb_fail(err, KV_BLOCK_ERR_COMPAT_MISMATCH, "layout head_dim disagrees with header");
    }

    // body length: closed formula from layout + layer_kind + valid_len, then backend capacity
    uint64_t expected_len = 0;
    st = kv_block_expected_body_len(&layout, tmp.layer_kind, tmp.valid_len, &expected_len, err);
    if (st != KV_BLOCK_OK) return st;
    if (tmp.body_len != expected_len || (uint64_t)body_len != expected_len)
        return kb_fail(err, KV_BLOCK_ERR_BODY_LEN, "body_len != expected body length");
    if (expected_len > backend_cap)
        return kb_fail(err, KV_BLOCK_ERR_CAP, "body exceeds backend capacity");

    // body checksum (§2): body_sha covers exactly body_len bytes
    if (body) {
        uint8_t body_sum[SHA256_DIGEST];
        sha256(body, body_len, body_sum);
        if (memcmp(body_sum, tmp.body_sha, SHA256_DIGEST) != 0)
            return kb_fail(err, KV_BLOCK_ERR_BODY_CHECKSUM, "body_sha256 mismatch");
    }
    if (err) err[0] = 0;
    return KV_BLOCK_OK;
}
