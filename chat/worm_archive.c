/* worm_archive.c - Portable P3-03 WORM hash-chained and HMAC-SHA256 signed archive codec. */
#include "worm_archive.h"

#include <string.h>

static void wipe_bytes(void* p, size_t n)
{
    volatile uint8_t* v = (volatile uint8_t*)p;
    for (size_t i = 0; i < n; i++) { v[i] = 0u; }
}

static void put_u16_le(uint8_t* p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_u32_le(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_u64_le(uint8_t* p, uint64_t v)
{
    for (size_t i = 0; i < 8u; i++) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

static uint16_t get_u16_le(const uint8_t* p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_u32_le(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t get_u64_le(const uint8_t* p)
{
    uint64_t v = 0u;
    for (size_t i = 0; i < 8u; i++) {
        v |= ((uint64_t)p[i]) << (8u * i);
    }
    return v;
}

static int ct_eq32(const uint8_t a[SHA256_DIGEST], const uint8_t b[SHA256_DIGEST])
{
    uint8_t diff = 0u;
    for (size_t i = 0; i < SHA256_DIGEST; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0u;
}

static int valid_ident(const char* s, size_t max_buf)
{
    size_t n = 0;
    if (!s) { return 0; }
    while (s[n] != '\0') {
        char c = s[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' ||
              c == ':' || c == '@' || c == '-')) {
            return 0;
        }
        n++;
        if (n >= max_buf) { return 0; }
    }
    if (n == 0u) { return 0; }
    for (size_t i = 1u; i < n; i++) {
        if (s[i] == '.' && s[i - 1u] == '.') { return 0; }
    }
    return 1;
}

static int valid_ident_buf(const char* buf, size_t len, size_t max_buf)
{
    if (!buf || len == 0u || len >= max_buf) { return 0; }
    for (size_t i = 0; i < len; i++) {
        char c = buf[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' ||
              c == ':' || c == '@' || c == '-')) {
            return 0;
        }
        if (i > 0u && c == '.' && buf[i - 1u] == '.') { return 0; }
    }
    return 1;
}

static int valid_signing_key(const uint8_t* key, size_t key_len)
{
    return key != NULL && key_len >= WORM_KEY_MIN && key_len <= WORM_KEY_MAX;
}

static void compute_entry_hash(const WormEntry* e, uint8_t out[SHA256_DIGEST])
{
    Sha256 s;
    uint8_t tmp[8];
    size_t p_len = strlen(e->principal);
    size_t k_len = strlen(e->kind);

    sha256_init(&s);
    put_u32_le(tmp, e->seq);
    sha256_update(&s, tmp, 4u);
    put_u64_le(tmp, e->ts_ms);
    sha256_update(&s, tmp, 8u);
    tmp[0] = (uint8_t)p_len;
    sha256_update(&s, tmp, 1u);
    sha256_update(&s, e->principal, p_len);
    tmp[0] = (uint8_t)k_len;
    sha256_update(&s, tmp, 1u);
    sha256_update(&s, e->kind, k_len);
    put_u16_le(tmp, e->payload_len);
    sha256_update(&s, tmp, 2u);
    if (e->payload_len > 0u) {
        sha256_update(&s, e->payload, e->payload_len);
    }
    sha256_update(&s, e->prev_hash, SHA256_DIGEST);
    sha256_final(&s, out);
}

static int compute_seal_mac(const WormArchive* w, const uint8_t* key,
                            size_t key_len, uint8_t out[SHA256_DIGEST])
{
    static const uint8_t tag[9] = {'G','W','R','M','-','S','E','A','L'};
    uint8_t msg[53];
    memcpy(msg, tag, 9u);
    put_u32_le(msg + 9u, w->count);
    put_u64_le(msg + 13u, w->last_ms);
    memcpy(msg + 21u, w->chain_head, SHA256_DIGEST);
    return worm_hmac_sha256(key, key_len, msg, sizeof(msg), out);
}

const char* worm_status_str(int status)
{
    switch (status) {
        case WORM_OK:          return "ok";
        case WORM_ERR_ARG:     return "err-arg";
        case WORM_ERR_SEALED:  return "err-sealed";
        case WORM_ERR_FULL:    return "err-full";
        case WORM_ERR_BOUNDS:  return "err-bounds";
        case WORM_ERR_CLOCK:   return "err-clock";
        case WORM_ERR_AUTH:    return "err-auth";
        case WORM_ERR_CORRUPT: return "err-corrupt";
        default:               return "unknown-status";
    }
}

int worm_hmac_sha256(const uint8_t* key, size_t key_len,
                     const uint8_t* msg, size_t msg_len,
                     uint8_t out[SHA256_DIGEST])
{
    uint8_t kbuf[64];
    uint8_t ipad[64];
    uint8_t opad[64];
    uint8_t inner[SHA256_DIGEST];
    Sha256 s;

    if (!out || (!key && key_len > 0u) || (!msg && msg_len > 0u)) {
        return WORM_ERR_ARG;
    }
    memset(kbuf, 0, sizeof(kbuf));
    if (key_len > sizeof(kbuf)) {
        sha256(key, key_len, kbuf);
    } else if (key_len > 0u) {
        memcpy(kbuf, key, key_len);
    }
    for (size_t i = 0; i < sizeof(kbuf); i++) {
        ipad[i] = (uint8_t)(kbuf[i] ^ 0x36u);
        opad[i] = (uint8_t)(kbuf[i] ^ 0x5Cu);
    }
    sha256_init(&s);
    sha256_update(&s, ipad, sizeof(ipad));
    if (msg_len > 0u) { sha256_update(&s, msg, msg_len); }
    sha256_final(&s, inner);

    sha256_init(&s);
    sha256_update(&s, opad, sizeof(opad));
    sha256_update(&s, inner, sizeof(inner));
    sha256_final(&s, out);

    wipe_bytes(kbuf, sizeof(kbuf));
    wipe_bytes(ipad, sizeof(ipad));
    wipe_bytes(opad, sizeof(opad));
    wipe_bytes(inner, sizeof(inner));
    return WORM_OK;
}

int worm_init(WormArchive* w)
{
    if (!w) { return WORM_ERR_ARG; }
    memset(w, 0, sizeof(*w));
    w->initialized = 1;
    return WORM_OK;
}

int worm_append(WormArchive* w, uint64_t ts_ms, const char* principal,
                const char* kind, const void* payload, size_t payload_len,
                const uint8_t* key, size_t key_len)
{
    WormEntry* e;
    size_t p_len, k_len;

    if (!w || !w->initialized || !valid_signing_key(key, key_len)) {
        return WORM_ERR_ARG;
    }
    if (w->sealed) { return WORM_ERR_SEALED; }
    if (!valid_ident(principal, WORM_MAX_PRINCIPAL) ||
        !valid_ident(kind, WORM_MAX_KIND)) {
        return WORM_ERR_ARG;
    }
    if (payload_len > WORM_MAX_PAYLOAD) { return WORM_ERR_BOUNDS; }
    if (payload_len > 0u && !payload) { return WORM_ERR_ARG; }
    if (w->has_clock && ts_ms < w->last_ms) { return WORM_ERR_CLOCK; }
    if (w->count >= WORM_MAX_ENTRIES) { return WORM_ERR_FULL; }

    e = &w->entries[w->count];
    memset(e, 0, sizeof(*e));
    e->seq = w->count + 1u;
    e->ts_ms = ts_ms;
    p_len = strlen(principal);
    k_len = strlen(kind);
    memcpy(e->principal, principal, p_len);
    memcpy(e->kind, kind, k_len);
    e->payload_len = (uint16_t)payload_len;
    if (payload_len > 0u) { memcpy(e->payload, payload, payload_len); }
    memcpy(e->prev_hash, w->chain_head, SHA256_DIGEST);

    compute_entry_hash(e, e->entry_hash);
    if (worm_hmac_sha256(key, key_len, e->entry_hash, SHA256_DIGEST,
                         e->entry_mac) != WORM_OK) {
        memset(e, 0, sizeof(*e));
        return WORM_ERR_ARG;
    }

    memcpy(w->chain_head, e->entry_hash, SHA256_DIGEST);
    w->count++;
    w->has_clock = 1;
    w->last_ms = ts_ms;
    return WORM_OK;
}

int worm_verify(const WormArchive* w, const uint8_t* key, size_t key_len)
{
    uint8_t prev[SHA256_DIGEST];
    uint64_t prev_ts = 0u;

    if (!w || !w->initialized || !valid_signing_key(key, key_len)) {
        return WORM_ERR_ARG;
    }
    if (w->count > WORM_MAX_ENTRIES) { return WORM_ERR_CORRUPT; }

    memset(prev, 0, sizeof(prev));
    for (uint32_t i = 0; i < w->count; i++) {
        const WormEntry* e = &w->entries[i];
        uint8_t h[SHA256_DIGEST];
        uint8_t mac[SHA256_DIGEST];

        if (e->seq != i + 1u || e->payload_len > WORM_MAX_PAYLOAD) {
            return WORM_ERR_CORRUPT;
        }
        if (i > 0u && e->ts_ms < prev_ts) { return WORM_ERR_CORRUPT; }
        if (!valid_ident(e->principal, WORM_MAX_PRINCIPAL) ||
            !valid_ident(e->kind, WORM_MAX_KIND)) {
            return WORM_ERR_CORRUPT;
        }
        if (!ct_eq32(e->prev_hash, prev)) { return WORM_ERR_CORRUPT; }

        compute_entry_hash(e, h);
        if (!ct_eq32(e->entry_hash, h)) { return WORM_ERR_CORRUPT; }

        if (worm_hmac_sha256(key, key_len, h, SHA256_DIGEST, mac) != WORM_OK) {
            return WORM_ERR_ARG;
        }
        if (!ct_eq32(e->entry_mac, mac)) { return WORM_ERR_AUTH; }

        memcpy(prev, e->entry_hash, SHA256_DIGEST);
        prev_ts = e->ts_ms;
    }

    if (!ct_eq32(w->chain_head, prev)) { return WORM_ERR_CORRUPT; }
    if (w->count > 0u && (!w->has_clock || w->last_ms < prev_ts)) {
        return WORM_ERR_CORRUPT;
    }
    if (w->sealed) {
        uint8_t expected_seal[SHA256_DIGEST];
        if (compute_seal_mac(w, key, key_len, expected_seal) != WORM_OK) {
            return WORM_ERR_ARG;
        }
        if (!ct_eq32(w->seal_mac, expected_seal)) { return WORM_ERR_AUTH; }
    }
    return WORM_OK;
}

int worm_seal(WormArchive* w, const uint8_t* key, size_t key_len)
{
    int rc;
    if (!w || !w->initialized || !valid_signing_key(key, key_len)) {
        return WORM_ERR_ARG;
    }
    if (w->sealed) { return WORM_ERR_SEALED; }
    rc = worm_verify(w, key, key_len);
    if (rc != WORM_OK) { return rc; }
    if (compute_seal_mac(w, key, key_len, w->seal_mac) != WORM_OK) {
        return WORM_ERR_ARG;
    }
    w->sealed = 1;
    return WORM_OK;
}

int worm_serialize(const WormArchive* w, uint8_t* out_buf, size_t out_cap,
                   size_t* out_len)
{
    size_t need = WORM_HEADER_SIZE;
    size_t off = WORM_HEADER_SIZE;

    if (out_len) { *out_len = 0u; }
    if (!w || !w->initialized || !out_buf || !out_len) { return WORM_ERR_ARG; }
    if (w->count > WORM_MAX_ENTRIES) { return WORM_ERR_CORRUPT; }

    for (uint32_t i = 0; i < w->count; i++) {
        const WormEntry* e = &w->entries[i];
        size_t p_len = strlen(e->principal);
        size_t k_len = strlen(e->kind);
        if (e->payload_len > WORM_MAX_PAYLOAD || p_len == 0u || k_len == 0u) {
            return WORM_ERR_CORRUPT;
        }
        need += 16u + p_len + k_len + (size_t)e->payload_len + 96u;
    }
    if (need > out_cap) { return WORM_ERR_BOUNDS; }

    put_u32_le(out_buf + 0u, WORM_MAGIC);
    put_u32_le(out_buf + 4u, WORM_VERSION);
    put_u32_le(out_buf + 8u, w->count);
    put_u32_le(out_buf + 12u, w->sealed ? 1u : 0u);
    put_u64_le(out_buf + 16u, w->last_ms);
    memcpy(out_buf + 24u, w->chain_head, SHA256_DIGEST);
    memcpy(out_buf + 56u, w->seal_mac, SHA256_DIGEST);

    for (uint32_t i = 0; i < w->count; i++) {
        const WormEntry* e = &w->entries[i];
        size_t p_len = strlen(e->principal);
        size_t k_len = strlen(e->kind);

        put_u32_le(out_buf + off, e->seq);
        off += 4u;
        put_u64_le(out_buf + off, e->ts_ms);
        off += 8u;
        out_buf[off++] = (uint8_t)p_len;
        memcpy(out_buf + off, e->principal, p_len);
        off += p_len;
        out_buf[off++] = (uint8_t)k_len;
        memcpy(out_buf + off, e->kind, k_len);
        off += k_len;
        put_u16_le(out_buf + off, e->payload_len);
        off += 2u;
        if (e->payload_len > 0u) {
            memcpy(out_buf + off, e->payload, e->payload_len);
            off += e->payload_len;
        }
        memcpy(out_buf + off, e->prev_hash, SHA256_DIGEST);
        off += SHA256_DIGEST;
        memcpy(out_buf + off, e->entry_hash, SHA256_DIGEST);
        off += SHA256_DIGEST;
        memcpy(out_buf + off, e->entry_mac, SHA256_DIGEST);
        off += SHA256_DIGEST;
    }

    *out_len = off;
    return WORM_OK;
}

int worm_deserialize(WormArchive* w, const uint8_t* buf, size_t buf_len,
                     const uint8_t* key, size_t key_len)
{
    WormArchive tmp;
    uint32_t count, sealed_flag;
    size_t off = WORM_HEADER_SIZE;
    int rc;

    if (!w || !buf || !valid_signing_key(key, key_len)) { return WORM_ERR_ARG; }
    if (buf_len < WORM_HEADER_SIZE) { return WORM_ERR_CORRUPT; }
    if (get_u32_le(buf + 0u) != WORM_MAGIC ||
        get_u32_le(buf + 4u) != WORM_VERSION) {
        return WORM_ERR_CORRUPT;
    }
    count = get_u32_le(buf + 8u);
    sealed_flag = get_u32_le(buf + 12u);
    if (count > WORM_MAX_ENTRIES || (sealed_flag != 0u && sealed_flag != 1u)) {
        return WORM_ERR_CORRUPT;
    }

    (void)worm_init(&tmp);
    tmp.count = count;
    tmp.sealed = (int)sealed_flag;
    tmp.last_ms = get_u64_le(buf + 16u);
    tmp.has_clock = (count > 0u || tmp.last_ms > 0u) ? 1 : 0;
    memcpy(tmp.chain_head, buf + 24u, SHA256_DIGEST);
    memcpy(tmp.seal_mac, buf + 56u, SHA256_DIGEST);

    for (uint32_t i = 0; i < count; i++) {
        WormEntry* e = &tmp.entries[i];
        size_t p_len, k_len;
        uint16_t plen;

        if (off + 14u > buf_len) { return WORM_ERR_CORRUPT; }
        e->seq = get_u32_le(buf + off);
        off += 4u;
        e->ts_ms = get_u64_le(buf + off);
        off += 8u;
        p_len = buf[off++];
        // (bounds before content: the identifier check reads p_len bytes, so the length must fit first)
        if (off + p_len + 1u > buf_len ||
            !valid_ident_buf((const char*)(buf + off), p_len, WORM_MAX_PRINCIPAL)) {
            return WORM_ERR_CORRUPT;
        }
        memcpy(e->principal, buf + off, p_len);
        e->principal[p_len] = '\0';
        off += p_len;

        k_len = buf[off++];
        if (off + k_len + 2u > buf_len ||
            !valid_ident_buf((const char*)(buf + off), k_len, WORM_MAX_KIND)) {
            return WORM_ERR_CORRUPT;
        }
        memcpy(e->kind, buf + off, k_len);
        e->kind[k_len] = '\0';
        off += k_len;

        plen = get_u16_le(buf + off);
        off += 2u;
        if (plen > WORM_MAX_PAYLOAD || off + (size_t)plen + 96u > buf_len) {
            return WORM_ERR_CORRUPT;
        }
        e->payload_len = plen;
        if (plen > 0u) {
            memcpy(e->payload, buf + off, plen);
            off += plen;
        }
        memcpy(e->prev_hash, buf + off, SHA256_DIGEST);
        off += SHA256_DIGEST;
        memcpy(e->entry_hash, buf + off, SHA256_DIGEST);
        off += SHA256_DIGEST;
        memcpy(e->entry_mac, buf + off, SHA256_DIGEST);
        off += SHA256_DIGEST;
    }

    if (off != buf_len) { return WORM_ERR_CORRUPT; }
    rc = worm_verify(&tmp, key, key_len);
    if (rc != WORM_OK) { return rc; }

    memcpy(w, &tmp, sizeof(tmp));
    return WORM_OK;
}
