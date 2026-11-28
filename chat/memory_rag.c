/*
 * memory_rag.c - Per-user isolated persistent memory store, Wave 5 Track 1
 * (P2-01 + P2-02 step 1.2): base CRUD, principal isolation and TTL expiry.
 *
 * Strict C99, no malloc, no OS dependencies. Suitable for -Wall -Wextra -Werror.
 *
 * Key semantics: MemPutReq::key may be NULL or empty (anonymous entry). Only
 * a non-empty key enables upsert matching on (owner, key).
 */
#include "memory_rag.h"

#include <limits.h>
#include <math.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Status names                                                        */
/* ------------------------------------------------------------------ */

const char* mem_status_str(int status)
{
    switch (status) {
    case MEM_OK:            return "ok";
    case MEM_ERR_ARG:       return "err_arg";
    case MEM_ERR_AUTH:      return "err_auth";
    case MEM_ERR_NOT_FOUND: return "err_not_found";
    case MEM_ERR_FULL:      return "err_full";
    case MEM_ERR_BOUNDS:    return "err_bounds";
    case MEM_ERR_CORRUPT:   return "err_corrupt";
    default:                return "err_unknown_status";
    }
}

/* ------------------------------------------------------------------ */
/* Internal helpers                                                    */
/* ------------------------------------------------------------------ */

/* Identifier charset [a-zA-Z0-9._:@-]; never '*', '/', '\\', ' ' or "..". */
static int valid_ident(const char* s, size_t max_buf, int allow_empty)
{
    size_t len = 0u;

    if (s == NULL) {
        return allow_empty != 0;
    }
    while (len < max_buf && s[len] != '\0') {
        len++;
    }
    if (len == max_buf) {
        return 0; /* not NUL-terminated within max_buf */
    }
    if (len == 0u) {
        return allow_empty != 0;
    }
    for (size_t i = 0u; i < len; i++) {
        const char c = s[i];
        const int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                       (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                       c == ':' || c == '@' || c == '-';
        if (!ok) {
            return 0;
        }
        if (c == '.' && i > 0u && s[i - 1u] == '.') {
            return 0;
        }
    }
    return 1;
}

static int check_caller(const MemCaller* caller)
{
    if (caller == NULL || !caller->authenticated ||
        !valid_ident(caller->principal, MEM_MAX_PRINCIPAL, 0)) {
        return 0;
    }
    return 1;
}

static int valid_finite_vec(const float* v, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        if (!isfinite(v[i])) {
            return 0;
        }
    }
    return 1;
}

static int entry_expired(const MemEntry* e, uint64_t now_ms)
{
    return e->expires_ms > 0u && now_ms >= e->expires_ms;
}

static void clear_slot(MemEntry* e)
{
    memset(e, 0, sizeof(*e));
}

/* Zero the slot then fill it from a validated put request. */
static void fill_entry(MemEntry* e, uint64_t id, const MemCaller* caller,
                       const MemPutReq* req, size_t key_len,
                       uint64_t now_ms, uint64_t exp)
{
    clear_slot(e);
    e->id = id;
    memcpy(e->owner, caller->principal, sizeof(e->owner));
    if (key_len > 0u) {
        memcpy(e->key, req->key, key_len);
    }
    memcpy(e->text, req->text, req->text_len);
    e->text[req->text_len] = '\0';
    e->text_len = (uint16_t)req->text_len;
    e->is_private = (req->is_private != 0);
    e->created_ms = now_ms;
    e->updated_ms = now_ms;
    e->expires_ms = exp;
    e->has_embed = (req->embed != NULL);
    if (e->has_embed) {
        memcpy(e->embed, req->embed, sizeof(e->embed));
    }
    e->active = 1;
}

/* ------------------------------------------------------------------ */
/* Store lifecycle                                                     */
/* ------------------------------------------------------------------ */

int mem_store_init(MemStore* st)
{
    if (st == NULL) {
        return MEM_ERR_ARG;
    }
    memset(st, 0, sizeof(*st));
    st->next_id = 1u;
    st->initialized = 1;
    return MEM_OK;
}

/* ------------------------------------------------------------------ */
/* CRUD with isolation and TTL                                         */
/* ------------------------------------------------------------------ */

int mem_put(MemStore* st, const MemCaller* caller, const MemPutReq* req,
            uint64_t now_ms, uint64_t* out_id)
{
    uint64_t exp = 0u;
    size_t key_len = 0u;
    size_t free_slot = (size_t)MEM_MAX_ENTRIES;
    int upsert = 0;

    if (st == NULL || !st->initialized || req == NULL || now_ms < st->last_ms) {
        return MEM_ERR_ARG;
    }
    if (!check_caller(caller)) {
        return MEM_ERR_AUTH;
    }
    /* Text payload: non-empty, bounded, without embedded NUL. */
    if (req->text == NULL || req->text_len == 0u) {
        return MEM_ERR_ARG;
    }
    if (req->text_len >= (size_t)MEM_MAX_TEXT) {
        return MEM_ERR_BOUNDS;
    }
    for (size_t i = 0u; i < req->text_len; i++) {
        if (req->text[i] == '\0') {
            return MEM_ERR_ARG;
        }
    }
    /* Key: NULL/empty allowed (no upsert); non-empty must be a bounded ident. */
    if (req->key != NULL && req->key[0] != '\0') {
        while (key_len < (size_t)MEM_MAX_KEY && req->key[key_len] != '\0') {
            key_len++;
        }
        if (key_len >= (size_t)MEM_MAX_KEY) {
            return MEM_ERR_BOUNDS;
        }
        if (!valid_ident(req->key, (size_t)MEM_MAX_KEY, 0)) {
            return MEM_ERR_ARG;
        }
    }
    /* Embedding: either absent (NULL + dim 0) or a full finite vector. */
    if (req->embed != NULL) {
        if (req->embed_dim != (size_t)MEM_EMBED_DIM ||
            !valid_finite_vec(req->embed, req->embed_dim)) {
            return MEM_ERR_ARG;
        }
    } else if (req->embed_dim != 0u) {
        return MEM_ERR_ARG;
    }
    /* TTL: 0 = never expires; otherwise reject overflow. */
    if (req->ttl_ms > 0u) {
        if (now_ms > UINT64_MAX - req->ttl_ms) {
            return MEM_ERR_BOUNDS;
        }
        exp = now_ms + req->ttl_ms;
    }

    /* All preconditions met: reclaim expired slots first. */
    for (size_t i = 0u; i < (size_t)MEM_MAX_ENTRIES; i++) {
        MemEntry* e = &st->entries[i];
        if (e->active && entry_expired(e, now_ms)) {
            clear_slot(e);
            st->active_count--;
        }
    }
    /* Upsert path: live non-expired slot with same (owner, key). */
    if (key_len > 0u) {
        for (size_t i = 0u; i < (size_t)MEM_MAX_ENTRIES && !upsert; i++) {
            MemEntry* e = &st->entries[i];
            if (!e->active || entry_expired(e, now_ms)) {
                continue;
            }
            if (strcmp(e->owner, caller->principal) != 0 ||
                strcmp(e->key, req->key) != 0) {
                continue;
            }
            const uint64_t keep_id = e->id;
            const uint64_t keep_created = e->created_ms;
            fill_entry(e, keep_id, caller, req, key_len, now_ms, exp);
            e->created_ms = keep_created;
            st->last_ms = now_ms;
            st->generation++;
            if (out_id != NULL) {
                *out_id = keep_id;
            }
            return MEM_OK;
        }
    }
    /* Fresh insert: first free slot; FULL leaves last_ms/next_id untouched. */
    for (size_t i = 0u; i < (size_t)MEM_MAX_ENTRIES; i++) {
        if (!st->entries[i].active) {
            free_slot = i;
            break;
        }
    }
    if (free_slot == (size_t)MEM_MAX_ENTRIES) {
        return MEM_ERR_FULL;
    }
    fill_entry(&st->entries[free_slot], st->next_id++, caller, req, key_len,
               now_ms, exp);
    st->active_count++;
    st->last_ms = now_ms;
    st->generation++;
    if (out_id != NULL) {
        *out_id = st->entries[free_slot].id;
    }
    return MEM_OK;
}

int mem_get(const MemStore* st, const MemCaller* caller, uint64_t id,
            uint64_t now_ms, int include_shared, MemEntry* out)
{
    /* Zero the output first so failures never leak stale bytes. */
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (st == NULL || !st->initialized || out == NULL || id == 0u) {
        return MEM_ERR_ARG;
    }
    if (!check_caller(caller)) {
        return MEM_ERR_AUTH;
    }
    for (size_t i = 0u; i < (size_t)MEM_MAX_ENTRIES; i++) {
        const MemEntry* e = &st->entries[i];
        if (!e->active || e->id != id) {
            continue;
        }
        if (entry_expired(e, now_ms)) {
            return MEM_ERR_NOT_FOUND;
        }
        /* Foreign entries are only visible when shared AND requested. */
        if (strcmp(e->owner, caller->principal) != 0 &&
            (e->is_private != 0 || include_shared == 0)) {
            return MEM_ERR_NOT_FOUND;
        }
        *out = *e;
        return MEM_OK;
    }
    return MEM_ERR_NOT_FOUND;
}

int mem_delete(MemStore* st, const MemCaller* caller, uint64_t id, uint64_t now_ms)
{
    if (st == NULL || !st->initialized || id == 0u || now_ms < st->last_ms) {
        return MEM_ERR_ARG;
    }
    if (!check_caller(caller)) {
        return MEM_ERR_AUTH;
    }
    for (size_t i = 0u; i < (size_t)MEM_MAX_ENTRIES; i++) {
        MemEntry* e = &st->entries[i];
        if (!e->active || e->id != id) {
            continue;
        }
        /* Only the owner may delete; foreign entries look non-existent. */
        if (strcmp(e->owner, caller->principal) != 0) {
            return MEM_ERR_NOT_FOUND;
        }
        clear_slot(e);
        st->active_count--;
        st->generation++;
        st->last_ms = now_ms;
        return MEM_OK;
    }
    return MEM_ERR_NOT_FOUND;
}

int mem_purge_principal(MemStore* st, const MemCaller* caller,
                        uint64_t now_ms, uint32_t* out_purged)
{
    uint32_t purged = 0u;

    if (out_purged != NULL) {
        *out_purged = 0u;
    }
    if (st == NULL || !st->initialized || now_ms < st->last_ms) {
        return MEM_ERR_ARG;
    }
    if (!check_caller(caller)) {
        return MEM_ERR_AUTH;
    }
    for (size_t i = 0u; i < (size_t)MEM_MAX_ENTRIES; i++) {
        MemEntry* e = &st->entries[i];
        if (e->active && strcmp(e->owner, caller->principal) == 0) {
            clear_slot(e);
            st->active_count--;
            purged++;
        }
    }
    if (purged > 0u) {
        st->generation++;
    }
    st->last_ms = now_ms;
    if (out_purged != NULL) {
        *out_purged = purged;
    }
    return MEM_OK;
}

int mem_gc_expired(MemStore* st, uint64_t now_ms, uint32_t* out_reclaimed)
{
    uint32_t reclaimed = 0u;

    if (out_reclaimed != NULL) {
        *out_reclaimed = 0u;
    }
    if (st == NULL || !st->initialized || now_ms < st->last_ms) {
        return MEM_ERR_ARG;
    }
    for (size_t i = 0u; i < (size_t)MEM_MAX_ENTRIES; i++) {
        MemEntry* e = &st->entries[i];
        if (e->active && entry_expired(e, now_ms)) {
            clear_slot(e);
            st->active_count--;
            reclaimed++;
        }
    }
    if (reclaimed > 0u) {
        st->generation++;
    }
    st->last_ms = now_ms;
    if (out_reclaimed != NULL) {
        *out_reclaimed = reclaimed;
    }
    return MEM_OK;
}

/* ------------------------------------------------------------------ */
/* Hybrid local search (P2-02 step 1.2b)                               */
/* ------------------------------------------------------------------ */

#define MEM_MAX_QUERY_TOKENS 32u
#define MEM_MAX_TOKEN_LEN 47u

/* Fold ASCII uppercase to lowercase; other bytes untouched. */
static char tok_lower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c - 'A' + 'a');
    }
    return c;
}

static int tok_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

/*
 * Extract the next lexical token from s starting at *pos: a contiguous run
 * of [a-z0-9] (letters folded to lowercase), truncated to 47 characters,
 * valid only when at least 2 characters long. Returns 1 with tok (>= 48
 * bytes) NUL-terminated, or 0 at end of input.
 */
static int next_token(const char* s, size_t* pos, char* tok)
{
    size_t i = *pos;

    for (;;) {
        size_t len = 0u;
        while (s[i] != '\0' && tok_char(tok_lower(s[i])) == 0) {
            i++;
        }
        if (s[i] == '\0') {
            *pos = i;
            return 0;
        }
        while (s[i] != '\0' && tok_char(tok_lower(s[i])) != 0) {
            if (len < MEM_MAX_TOKEN_LEN) {
                tok[len] = tok_lower(s[i]);
                len++;
            }
            i++;
        }
        tok[len] = '\0';
        if (len >= 2u) {
            *pos = i;
            return 1;
        }
        /* Run too short to be a token: keep scanning. */
    }
}

/* Fraction of unique query tokens present verbatim in e->text or e->key. */
static float lexical_match_score(const char* q_text, const MemEntry* e)
{
    char qtok[MEM_MAX_QUERY_TOKENS][MEM_MAX_TOKEN_LEN + 1u];
    char tok[MEM_MAX_TOKEN_LEN + 1u];
    uint32_t matched_mask = 0u;
    size_t total_unique = 0u;
    size_t q_pos = 0u;
    size_t matched = 0u;

    while (total_unique < MEM_MAX_QUERY_TOKENS &&
           next_token(q_text, &q_pos, qtok[total_unique])) {
        int dup = 0;
        for (size_t j = 0u; j < total_unique && dup == 0; j++) {
            if (strcmp(qtok[j], qtok[total_unique]) == 0) {
                dup = 1;
            }
        }
        if (dup == 0) {
            total_unique++;
        }
    }
    if (total_unique == 0u) {
        return 0.0f;
    }
    for (int pass = 0; pass < 2; pass++) {
        const char* s = (pass == 0) ? e->text : e->key;
        size_t p = 0u;
        while (next_token(s, &p, tok)) {
            for (size_t j = 0u; j < total_unique; j++) {
                if ((matched_mask & (1u << j)) == 0u &&
                    strcmp(tok, qtok[j]) == 0) {
                    matched_mask |= (1u << j);
                    break;
                }
            }
        }
    }
    for (size_t j = 0u; j < total_unique; j++) {
        if ((matched_mask & (1u << j)) != 0u) {
            matched++;
        }
    }
    return (float)matched / (float)total_unique;
}

/* Cosine similarity over MEM_EMBED_DIM, clamped to [0,1]. */
static float cosine_dense_score(const float* a, const float* b)
{
    float dot = 0.0f;
    float na = 0.0f;
    float nb = 0.0f;
    float cos_val;

    for (size_t i = 0u; i < (size_t)MEM_EMBED_DIM; i++) {
        dot += a[i] * b[i];
        na += a[i] * a[i];
        nb += b[i] * b[i];
    }
    if (na <= 0.0f || nb <= 0.0f) {
        return 0.0f;
    }
    cos_val = dot / (sqrtf(na) * sqrtf(nb));
    if (!isfinite(cos_val) || cos_val < 0.0f) {
        return 0.0f;
    }
    if (cos_val > 1.0f) {
        return 1.0f;
    }
    return cos_val;
}

/* Deterministic rank: score desc, then updated_ms desc, then id asc. */
static int hit_before(const MemHit* a, const MemHit* b)
{
    if (a->score != b->score) {
        return a->score > b->score;
    }
    if (a->updated_ms != b->updated_ms) {
        return a->updated_ms > b->updated_ms;
    }
    return a->id < b->id;
}

int mem_search(const MemStore* st, const MemCaller* caller, const MemQuery* q,
               uint64_t now_ms, MemHit* out_hits, size_t out_cap,
               size_t* out_count, MemSearchStats* out_stats)
{
    MemSearchStats stats;
    MemHit tmp_hits[MEM_MAX_ENTRIES];
    size_t hit_n = 0u;
    size_t keep;
    int has_text;
    int has_embed;

    /* Failures never leak stale bytes: zero all outputs up front. */
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (out_stats != NULL) {
        memset(out_stats, 0, sizeof(*out_stats));
    }
    if (out_hits != NULL && out_cap > 0u) {
        memset(out_hits, 0, out_cap * sizeof(*out_hits));
    }
    memset(&stats, 0, sizeof(stats));

    if (st == NULL || !st->initialized || q == NULL || out_hits == NULL ||
        out_count == NULL || out_cap == 0u || q->top_k < 1u ||
        q->top_k > out_cap || !isfinite(q->alpha) || q->alpha < 0.0f ||
        q->alpha > 1.0f) {
        return MEM_ERR_ARG;
    }
    if (!check_caller(caller)) {
        return MEM_ERR_AUTH;
    }
    has_text = (q->text != NULL && q->text[0] != '\0');
    has_embed = (q->embed != NULL);
    if (has_text == 0 && has_embed == 0) {
        return MEM_ERR_ARG;
    }
    if (has_embed == 0 && q->embed_dim != 0u) {
        return MEM_ERR_ARG;
    }
    if (has_embed != 0 &&
        (q->embed_dim != (size_t)MEM_EMBED_DIM ||
         !valid_finite_vec(q->embed, (size_t)MEM_EMBED_DIM))) {
        return MEM_ERR_ARG;
    }

    for (size_t i = 0u; i < (size_t)MEM_MAX_ENTRIES; i++) {
        const MemEntry* e = &st->entries[i];
        float lex;
        float den;
        float score;

        if (e->active == 0) {
            continue;
        }
        if (entry_expired(e, now_ms)) {
            stats.expired_skipped++;
            continue;
        }
        if (strcmp(e->owner, caller->principal) != 0 &&
            (e->is_private != 0 || q->include_shared == 0)) {
            stats.isolated_skipped++;
            continue;
        }
        stats.candidates_scanned++;
        lex = (has_text != 0) ? lexical_match_score(q->text, e) : 0.0f;
        den = ((has_embed != 0 && e->has_embed != 0))
                  ? cosine_dense_score(q->embed, e->embed)
                  : 0.0f;
        /* q->alpha weights the dense component. */
        if (has_text != 0 && has_embed != 0) {
            score = q->alpha * den + (1.0f - q->alpha) * lex;
        } else if (has_embed != 0) {
            score = den;
        } else {
            score = lex;
        }
        if (score > 0.0f) {
            MemHit* h = &tmp_hits[hit_n];
            memset(h, 0, sizeof(*h));
            h->id = e->id;
            memcpy(h->owner, e->owner, sizeof(h->owner));
            memcpy(h->key, e->key, sizeof(h->key));
            h->score = score;
            h->lexical_score = lex;
            h->dense_score = den;
            h->updated_ms = e->updated_ms;
            h->is_private = e->is_private;
            hit_n++;
        }
    }

    /* Insertion sort: deterministic order under the tiebreakers. */
    for (size_t i = 1u; i < hit_n; i++) {
        MemHit cur = tmp_hits[i];
        size_t j = i;
        while (j > 0u && hit_before(&cur, &tmp_hits[j - 1u])) {
            tmp_hits[j] = tmp_hits[j - 1u];
            j--;
        }
        tmp_hits[j] = cur;
    }

    keep = (hit_n < q->top_k) ? hit_n : q->top_k;
    for (size_t i = 0u; i < keep; i++) {
        out_hits[i] = tmp_hits[i];
    }
    *out_count = keep;
    stats.hits_returned = (uint32_t)keep;
    if (out_stats != NULL) {
        *out_stats = stats;
    }
    return MEM_OK;
}

/* ------------------------------------------------------------------ */
/* GMDB v1 persistent binary codec (P2-01 step 1.2c)                   */
/*                                                                     */
/* Blob layout (all scalars little-endian):                            */
/*   [0 .. 28)   fixed header:                                         */
/*                 u32 magic, u32 version, u32 active_count,           */
/*                 u64 next_id, u64 generation                         */
/*   [28 .. P)   one record per active entry, sorted by id ascending:  */
/*                 u64 id, u8 is_private, u8 has_embed,                */
/*                 u16 owner_len, u16 key_len, u16 text_len,           */
/*                 u64 created_ms, u64 updated_ms, u64 expires_ms,     */
/*                 owner, key, text, optional embed (32 x f32)         */
/*   [P .. P+32) SHA-256 digest over [0 .. P)                          */
/* ------------------------------------------------------------------ */

#define MEM_DB_HEADER_SIZE 28u
#define MEM_DB_REC_FIXED 40u

static void wr_u16(uint8_t* p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_u32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wr_u64(uint8_t* p, uint64_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
    p[4] = (uint8_t)((v >> 32) & 0xFFu);
    p[5] = (uint8_t)((v >> 40) & 0xFFu);
    p[6] = (uint8_t)((v >> 48) & 0xFFu);
    p[7] = (uint8_t)((v >> 56) & 0xFFu);
}

static uint16_t rd_u16(const uint8_t* p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd_u64(const uint8_t* p)
{
    return (uint64_t)p[0] | ((uint64_t)p[1] << 8)
         | ((uint64_t)p[2] << 16) | ((uint64_t)p[3] << 24)
         | ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40)
         | ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
}

/* float <-> u32 via memcpy (no unaligned pointer casts, strict C99). */
static void wr_f32(uint8_t* p, float f)
{
    uint32_t bits = 0u;
    memcpy(&bits, &f, 4u);
    wr_u32(p, bits);
}

static float rd_f32(const uint8_t* p)
{
    uint32_t bits = rd_u32(p);
    float f = 0.0f;
    memcpy(&f, &bits, 4u);
    return f;
}

/* Encoded size of one entry: 40 fixed + strings + optional embed. */
static size_t rec_encoded_size(const MemEntry* e)
{
    return MEM_DB_REC_FIXED + strlen(e->owner) + strlen(e->key)
         + (size_t)e->text_len
         + ((e->has_embed != 0) ? (size_t)MEM_EMBED_DIM * 4u : 0u);
}

size_t mem_snapshot_size(const MemStore* st)
{
    size_t total = MEM_DB_HEADER_SIZE + (size_t)SHA256_DIGEST;

    if (st == NULL || st->initialized == 0 || st->active_count > MEM_MAX_ENTRIES) {
        return 0u;
    }
    for (size_t i = 0u; i < MEM_MAX_ENTRIES; i++) {
        if (st->entries[i].active != 0) {
            total += rec_encoded_size(&st->entries[i]);
        }
    }
    return total;
}

int mem_serialize(const MemStore* st, uint8_t* out, size_t cap, size_t* out_len)
{
    size_t order[MEM_MAX_ENTRIES]; /* active slot indices, sorted by id */
    size_t n = 0u;
    size_t needed = MEM_DB_HEADER_SIZE + (size_t)SHA256_DIGEST;
    size_t pos = MEM_DB_HEADER_SIZE;

    if (out_len != NULL) {
        *out_len = 0u;
    }
    if (st == NULL || st->initialized == 0 || out == NULL || out_len == NULL) {
        return MEM_ERR_ARG;
    }
    for (size_t i = 0u; i < MEM_MAX_ENTRIES; i++) {
        if (st->entries[i].active != 0) {
            order[n++] = i;
        }
    }
    if (n != (size_t)st->active_count || st->active_count > MEM_MAX_ENTRIES) {
        return MEM_ERR_ARG;
    }
    /* Deterministic order: ascending id (insertion sort, n <= 64). */
    for (size_t i = 1u; i < n; i++) {
        size_t tmp = order[i];
        size_t j = i;
        while (j > 0u && st->entries[order[j - 1u]].id > st->entries[tmp].id) {
            order[j] = order[j - 1u];
            j--;
        }
        order[j] = tmp;
    }
    for (size_t i = 0u; i < n; i++) {
        needed += rec_encoded_size(&st->entries[order[i]]);
    }
    if (cap < needed) {
        return MEM_ERR_BOUNDS;
    }

    wr_u32(out + 0u, MEM_MAGIC);
    wr_u32(out + 4u, MEM_VERSION);
    wr_u32(out + 8u, (uint32_t)n);
    wr_u64(out + 12u, st->next_id);
    wr_u64(out + 20u, st->generation);

    for (size_t i = 0u; i < n; i++) {
        const MemEntry* e = &st->entries[order[i]];
        size_t owner_len = strlen(e->owner);
        size_t key_len = strlen(e->key);

        wr_u64(out + pos, e->id);
        out[pos + 8u] = (e->is_private != 0) ? 1u : 0u;
        out[pos + 9u] = (e->has_embed != 0) ? 1u : 0u;
        wr_u16(out + pos + 10u, (uint16_t)owner_len);
        wr_u16(out + pos + 12u, (uint16_t)key_len);
        wr_u16(out + pos + 14u, e->text_len);
        wr_u64(out + pos + 16u, e->created_ms);
        wr_u64(out + pos + 24u, e->updated_ms);
        wr_u64(out + pos + 32u, e->expires_ms);
        memcpy(out + pos + MEM_DB_REC_FIXED, e->owner, owner_len);
        memcpy(out + pos + MEM_DB_REC_FIXED + owner_len, e->key, key_len);
        memcpy(out + pos + MEM_DB_REC_FIXED + owner_len + key_len,
               e->text, (size_t)e->text_len);
        pos += MEM_DB_REC_FIXED + owner_len + key_len + (size_t)e->text_len;
        if (e->has_embed != 0) {
            for (size_t k = 0u; k < MEM_EMBED_DIM; k++) {
                wr_f32(out + pos, e->embed[k]);
                pos += 4u;
            }
        }
    }

    sha256(out, pos, out + pos);
    *out_len = needed;
    return MEM_OK;
}

int mem_deserialize(MemStore* st, const uint8_t* buf, size_t len)
{
    uint8_t expected[SHA256_DIGEST];
    size_t payload_len = 0u;
    size_t pos = MEM_DB_HEADER_SIZE;
    uint64_t seen_ids[MEM_MAX_ENTRIES];
    uint32_t count = 0u;
    uint64_t next_id = 0u;
    uint64_t generation = 0u;
    uint64_t max_ms = 0u;
    uint8_t diff = 0u;

    if (st == NULL || buf == NULL) {
        return MEM_ERR_ARG;
    }
    if (len < MEM_DB_HEADER_SIZE + (size_t)SHA256_DIGEST) {
        return MEM_ERR_CORRUPT;
    }

    payload_len = len - (size_t)SHA256_DIGEST;
    sha256(buf, payload_len, expected);
    for (size_t i = 0u; i < (size_t)SHA256_DIGEST; i++) {
        diff |= (uint8_t)(expected[i] ^ buf[payload_len + i]);
    }
    if (diff != 0u) {
        return MEM_ERR_CORRUPT;
    }

    if (rd_u32(buf + 0u) != MEM_MAGIC || rd_u32(buf + 4u) != MEM_VERSION) {
        return MEM_ERR_CORRUPT;
    }
    count = rd_u32(buf + 8u);
    next_id = rd_u64(buf + 12u);
    generation = rd_u64(buf + 20u);
    if (count > MEM_MAX_ENTRIES || next_id == 0u) {
        return MEM_ERR_CORRUPT;
    }

    /* Pass 1: validate every record read-only; st untouched on failure. */
    for (uint32_t r = 0u; r < count; r++) {
        uint64_t id = 0u;
        uint8_t is_private = 0u;
        uint8_t has_embed = 0u;
        uint16_t owner_len = 0u;
        uint16_t key_len = 0u;
        uint16_t text_len = 0u;
        size_t var_bytes = 0u;
        char tmp_owner[MEM_MAX_PRINCIPAL];
        char tmp_key[MEM_MAX_KEY];

        if (payload_len - pos < MEM_DB_REC_FIXED) {
            return MEM_ERR_CORRUPT;
        }
        id = rd_u64(buf + pos);
        is_private = buf[pos + 8u];
        has_embed = buf[pos + 9u];
        owner_len = rd_u16(buf + pos + 10u);
        key_len = rd_u16(buf + pos + 12u);
        text_len = rd_u16(buf + pos + 14u);

        if (is_private > 1u || has_embed > 1u) {
            return MEM_ERR_CORRUPT;
        }
        if (id == 0u || id >= next_id) {
            return MEM_ERR_CORRUPT;
        }
        for (uint32_t j = 0u; j < r; j++) {
            if (seen_ids[j] == id) {
                return MEM_ERR_CORRUPT;
            }
        }
        seen_ids[r] = id;

        if (owner_len == 0u || owner_len > (MEM_MAX_PRINCIPAL - 1u)) {
            return MEM_ERR_CORRUPT;
        }
        if (key_len >= MEM_MAX_KEY) {
            return MEM_ERR_CORRUPT;
        }
        if (text_len == 0u || text_len > (MEM_MAX_TEXT - 1u)) {
            return MEM_ERR_CORRUPT;
        }
        var_bytes = (size_t)owner_len + (size_t)key_len + (size_t)text_len
                  + ((has_embed != 0u) ? (size_t)MEM_EMBED_DIM * 4u : 0u);
        if (var_bytes > (payload_len - pos) - MEM_DB_REC_FIXED) {
            return MEM_ERR_CORRUPT;
        }

        pos += MEM_DB_REC_FIXED;

        /* owner: no internal NUL, must be a valid identifier. */
        for (size_t k = 0u; k < (size_t)owner_len; k++) {
            if (buf[pos + k] == 0u) {
                return MEM_ERR_CORRUPT;
            }
        }
        memcpy(tmp_owner, buf + pos, (size_t)owner_len);
        tmp_owner[owner_len] = '\0';
        if (!valid_ident(tmp_owner, (size_t)owner_len + 1u, 0)) {
            return MEM_ERR_CORRUPT;
        }
        pos += owner_len;

        /* key: no internal NUL, must be a valid identifier. */
        for (size_t k = 0u; k < (size_t)key_len; k++) {
            if (buf[pos + k] == 0u) {
                return MEM_ERR_CORRUPT;
            }
        }
        memcpy(tmp_key, buf + pos, (size_t)key_len);
        tmp_key[key_len] = '\0';
        if (!valid_ident(tmp_key, (size_t)key_len + 1u, 1)) {
            return MEM_ERR_CORRUPT;
        }
        pos += key_len;

        /* text: no internal NUL. */
        for (size_t k = 0u; k < (size_t)text_len; k++) {
            if (buf[pos + k] == 0u) {
                return MEM_ERR_CORRUPT;
            }
        }
        pos += text_len;

        if (has_embed != 0u) {
            for (size_t k = 0u; k < MEM_EMBED_DIM; k++) {
                float f = rd_f32(buf + pos);
                if (!isfinite(f)) {
                    return MEM_ERR_CORRUPT;
                }
                pos += 4u;
            }
        }
    }
    if (pos != payload_len) {
        return MEM_ERR_CORRUPT;
    }

    /* Pass 2: every byte validated; reset st and populate it. */
    memset(st, 0, sizeof(*st));
    st->active_count = count;
    st->next_id = next_id;
    st->generation = generation;
    st->initialized = 1;
    pos = MEM_DB_HEADER_SIZE;
    for (uint32_t r = 0u; r < count; r++) {
        MemEntry* e = &st->entries[r];
        uint8_t is_private = buf[pos + 8u];
        uint8_t has_embed = buf[pos + 9u];
        uint16_t owner_len = rd_u16(buf + pos + 10u);
        uint16_t key_len = rd_u16(buf + pos + 12u);
        uint16_t text_len = rd_u16(buf + pos + 14u);

        e->id = rd_u64(buf + pos);
        e->is_private = (is_private != 0u) ? 1 : 0;
        e->has_embed = (has_embed != 0u) ? 1 : 0;
        e->created_ms = rd_u64(buf + pos + 16u);
        e->updated_ms = rd_u64(buf + pos + 24u);
        e->expires_ms = rd_u64(buf + pos + 32u);
        pos += MEM_DB_REC_FIXED;

        memcpy(e->owner, buf + pos, (size_t)owner_len);
        e->owner[owner_len] = '\0';
        pos += owner_len;
        memcpy(e->key, buf + pos, (size_t)key_len);
        e->key[key_len] = '\0';
        pos += key_len;
        memcpy(e->text, buf + pos, (size_t)text_len);
        e->text[text_len] = '\0';
        e->text_len = text_len;
        pos += text_len;

        if (has_embed != 0u) {
            for (size_t k = 0u; k < MEM_EMBED_DIM; k++) {
                e->embed[k] = rd_f32(buf + pos);
                pos += 4u;
            }
        }
        e->active = 1;

        {
            uint64_t m = (e->created_ms > e->updated_ms) ? e->created_ms
                                                         : e->updated_ms;
            if (m > max_ms) {
                max_ms = m;
            }
        }
    }
    st->last_ms = max_ms;
    return MEM_OK;
}
