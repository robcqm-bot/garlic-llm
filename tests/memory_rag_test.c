/*
 * memory_rag_test.c - Portable C99 host tests for PR-11 (P2-01 + P2-02):
 * per-user isolated persistent memory, hybrid RAG search, GMDB v1 codec.
 *
 * All large stores/buffers are static globals (never on Windows 1 MB stack).
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "memory_rag.h"

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        g_checks++;                                                            \
        if (!(cond)) {                                                         \
            g_failed++;                                                        \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
        }                                                                      \
    } while (0)

static MemStore g_st;
static MemStore g_st2;
static uint8_t g_blob[65536];
static uint8_t g_blob2[65536];

static MemCaller make_caller(const char* principal, int auth)
{
    MemCaller c;
    memset(&c, 0, sizeof(c));
    if (principal != NULL) {
        size_t len = strlen(principal);
        if (len >= sizeof(c.principal)) {
            len = sizeof(c.principal) - 1u;
        }
        memcpy(c.principal, principal, len);
    }
    c.authenticated = auth;
    return c;
}

static void make_axis_vec(float out[MEM_EMBED_DIM], size_t axis, float val)
{
    memset(out, 0, sizeof(float) * MEM_EMBED_DIM);
    if (axis < MEM_EMBED_DIM) {
        out[axis] = val;
    }
}

static int is_all_zero(const void* p, size_t n)
{
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0u; i < n; i++) {
        if (b[i] != 0u) {
            return 0;
        }
    }
    return 1;
}

static void wr_u32_le(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wr_u64_le(uint8_t* p, uint64_t v)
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

static void reseal_sha256(uint8_t* blob, size_t total_len)
{
    sha256(blob, total_len - SHA256_DIGEST, blob + total_len - SHA256_DIGEST);
}

static int seed_sentinel(MemCaller* out_owner, uint64_t* out_id)
{
    MemCaller alice = make_caller("alice", 1);
    MemPutReq req;
    memset(&req, 0, sizeof(req));
    req.key = "sentinel";
    req.text = "keep-intact-on-corrupt";
    req.text_len = strlen(req.text);
    req.is_private = 1;
    if (mem_store_init(&g_st2) != MEM_OK) {
        return -1;
    }
    if (mem_put(&g_st2, &alice, &req, 500u, out_id) != MEM_OK) {
        return -1;
    }
    *out_owner = alice;
    return 0;
}

static void verify_sentinel_intact(const MemCaller* alice, uint64_t sid)
{
    MemEntry got;
    CHECK(g_st2.initialized == 1);
    CHECK(g_st2.active_count == 1u);
    CHECK(mem_get(&g_st2, alice, sid, 501u, 0, &got) == MEM_OK);
    CHECK(strcmp(got.key, "sentinel") == 0);
    CHECK(strcmp(got.text, "keep-intact-on-corrupt") == 0);
}

/* ---- 1. status strings, auth and validation ---- */

static void test_status_auth_and_validation(void)
{
    const int codes[7] = {
        MEM_OK, MEM_ERR_ARG, MEM_ERR_AUTH, MEM_ERR_NOT_FOUND,
        MEM_ERR_FULL, MEM_ERR_BOUNDS, MEM_ERR_CORRUPT
    };
    const char* strs[7];
    const char* unknown = mem_status_str(-99);
    MemCaller alice = make_caller("alice", 1);
    MemCaller unauth = make_caller("alice", 0);
    MemCaller bad_empty = make_caller("", 1);
    MemCaller bad_star = make_caller("alice*", 1);
    MemCaller bad_space = make_caller("al ice", 1);
    MemCaller bad_slash = make_caller("a/b", 1);
    MemCaller bad_bslash = make_caller("a\\b", 1);
    MemCaller bad_dots = make_caller("a..b", 1);
    MemCaller bad_len;
    MemPutReq req;
    float vec[MEM_EMBED_DIM];
    float nan_val = 0.0f;
    float inf_val = 0.0f;
    uint32_t nan_bits = 0x7FC00000u;
    uint32_t inf_bits = 0x7F800000u;
    char big_text[MEM_MAX_TEXT + 4u];
    char big_key[MEM_MAX_KEY + 4u];
    uint64_t id = 0u;

    CHECK(unknown != NULL);
    for (int i = 0; i < 7; i++) {
        strs[i] = mem_status_str(codes[i]);
        CHECK(strs[i] != NULL);
        CHECK(strcmp(strs[i], unknown) != 0);
    }
    for (int i = 0; i < 7; i++) {
        for (int j = i + 1; j < 7; j++) {
            CHECK(strcmp(strs[i], strs[j]) != 0);
        }
    }

    CHECK(mem_store_init(NULL) == MEM_ERR_ARG);
    CHECK(mem_store_init(&g_st) == MEM_OK);
    CHECK(g_st.initialized == 1);
    CHECK(g_st.next_id == 1u);
    CHECK(g_st.active_count == 0u);

    /* Advance last_ms to 100 via a valid write first. */
    memset(&req, 0, sizeof(req));
    req.key = "k0";
    req.text = "hello";
    req.text_len = 5u;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_OK);
    CHECK(id == 1u);

    /* Auth rejections. */
    memset(&bad_len, 0, sizeof(bad_len));
    memset(bad_len.principal, 'a', sizeof(bad_len.principal)); /* not NUL-terminated */
    bad_len.authenticated = 1;
    CHECK(mem_put(&g_st, NULL, &req, 100u, &id) == MEM_ERR_AUTH);
    CHECK(mem_put(&g_st, &unauth, &req, 100u, &id) == MEM_ERR_AUTH);
    CHECK(mem_put(&g_st, &bad_empty, &req, 100u, &id) == MEM_ERR_AUTH);
    CHECK(mem_put(&g_st, &bad_star, &req, 100u, &id) == MEM_ERR_AUTH);
    CHECK(mem_put(&g_st, &bad_space, &req, 100u, &id) == MEM_ERR_AUTH);
    CHECK(mem_put(&g_st, &bad_slash, &req, 100u, &id) == MEM_ERR_AUTH);
    CHECK(mem_put(&g_st, &bad_bslash, &req, 100u, &id) == MEM_ERR_AUTH);
    CHECK(mem_put(&g_st, &bad_dots, &req, 100u, &id) == MEM_ERR_AUTH);
    CHECK(mem_put(&g_st, &bad_len, &req, 100u, &id) == MEM_ERR_AUTH);

    /* Backwards clock rejects without mutating state. */
    CHECK(mem_put(&g_st, &alice, &req, 99u, &id) == MEM_ERR_ARG);
    CHECK(g_st.last_ms == 100u);
    CHECK(g_st.active_count == 1u);

    /* Text validation. */
    req.text = NULL;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_ERR_ARG);
    req.text = "";
    req.text_len = 0u;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_ERR_ARG);
    memset(big_text, 'x', MEM_MAX_TEXT);
    big_text[MEM_MAX_TEXT] = '\0';
    req.text = big_text;
    req.text_len = MEM_MAX_TEXT;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_ERR_BOUNDS);
    {
        const char emb_nul[5] = { 'a', 'b', '\0', 'c', 'd' };
        req.text = emb_nul;
        req.text_len = 5u;
        CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_ERR_ARG);
    }

    /* Key validation. */
    req.text = "valid";
    req.text_len = 5u;
    req.key = "bad*key";
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_ERR_ARG);
    req.key = "bad..key";
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_ERR_ARG);
    memset(big_key, 'k', MEM_MAX_KEY);
    big_key[MEM_MAX_KEY] = '\0';
    req.key = big_key;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_ERR_BOUNDS);

    /* Embedding and TTL validation. */
    req.key = "k1";
    req.embed = NULL;
    req.embed_dim = 4u;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_ERR_ARG);
    make_axis_vec(vec, 0u, 1.0f);
    req.embed = vec;
    req.embed_dim = MEM_EMBED_DIM - 1u;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_ERR_ARG);
    memcpy(&nan_val, &nan_bits, 4u);
    memcpy(&inf_val, &inf_bits, 4u);
    vec[3] = nan_val;
    req.embed_dim = MEM_EMBED_DIM;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_ERR_ARG);
    vec[3] = inf_val;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_ERR_ARG);

    req.embed = NULL;
    req.embed_dim = 0u;
    req.ttl_ms = UINT64_MAX - 50u;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id) == MEM_ERR_BOUNDS);
    CHECK(g_st.active_count == 1u);
}

/* ---- 2. CRUD, upsert, TTL expiry and strict cross-user isolation ---- */

static void test_crud_upsert_ttl_and_isolation(void)
{
    MemCaller alice = make_caller("alice", 1);
    MemCaller bob = make_caller("bob", 1);
    MemPutReq req;
    MemEntry out;
    uint64_t id_anon1 = 0u, id_anon2 = 0u, id_up = 0u, id_up2 = 0u;
    uint64_t id_bob = 0u, id_sh = 0u, id_ttl = 0u, gen_before = 0u;
    uint32_t reclaimed = 0u, purged = 0u;

    CHECK(mem_store_init(&g_st) == MEM_OK);

    /* Anonymous entries (NULL and "") never upsert; each creates a new id. */
    memset(&req, 0, sizeof(req));
    req.key = NULL;
    req.text = "anon null";
    req.text_len = strlen(req.text);
    req.is_private = 1;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id_anon1) == MEM_OK);
    req.key = "";
    req.text = "anon empty";
    req.text_len = strlen(req.text);
    CHECK(mem_put(&g_st, &alice, &req, 101u, &id_anon2) == MEM_OK);
    CHECK(id_anon1 != id_anon2);

    /* Keyed upsert preserves id and created_ms, updates fields & bumps generation. */
    req.key = "pref";
    req.text = "v1";
    req.text_len = 2u;
    req.is_private = 1;
    CHECK(mem_put(&g_st, &alice, &req, 200u, &id_up) == MEM_OK);
    gen_before = g_st.generation;
    req.text = "v2-updated";
    req.text_len = strlen(req.text);
    req.is_private = 0;
    CHECK(mem_put(&g_st, &alice, &req, 250u, &id_up2) == MEM_OK);
    CHECK(id_up2 == id_up);
    CHECK(g_st.generation == gen_before + 1u);
    CHECK(mem_get(&g_st, &alice, id_up, 250u, 0, &out) == MEM_OK);
    CHECK(out.created_ms == 200u);
    CHECK(out.updated_ms == 250u);
    CHECK(out.is_private == 0);
    CHECK(strcmp(out.text, "v2-updated") == 0);

    /* Distinct principals sharing the same key never collide. */
    req.key = "pref";
    req.text = "bob-pref";
    req.text_len = strlen(req.text);
    req.is_private = 1;
    CHECK(mem_put(&g_st, &bob, &req, 260u, &id_bob) == MEM_OK);
    CHECK(id_bob != id_up);

    /* Alice creates another private entry and one shared entry. */
    req.key = "secret";
    req.text = "alice-secret-token";
    req.text_len = strlen(req.text);
    req.is_private = 1;
    CHECK(mem_put(&g_st, &alice, &req, 270u, &id_sh) == MEM_OK);

    /* Strict mem_get isolation: pre-fill out with 0xAA, verify MEM_ERR_NOT_FOUND + zeroed out. */
    memset(&out, 0xAA, sizeof(out));
    CHECK(mem_get(&g_st, &bob, id_sh, 270u, 0, &out) == MEM_ERR_NOT_FOUND);
    CHECK(is_all_zero(&out, sizeof(out)));

    memset(&out, 0xAA, sizeof(out));
    CHECK(mem_get(&g_st, &bob, id_sh, 270u, 1, &out) == MEM_ERR_NOT_FOUND);
    CHECK(is_all_zero(&out, sizeof(out)));

    memset(&out, 0xAA, sizeof(out));
    CHECK(mem_get(&g_st, &bob, id_up, 270u, 0, &out) == MEM_ERR_NOT_FOUND);
    CHECK(is_all_zero(&out, sizeof(out)));

    memset(&out, 0xAA, sizeof(out));
    CHECK(mem_get(&g_st, &bob, 99999u, 270u, 1, &out) == MEM_ERR_NOT_FOUND);
    CHECK(is_all_zero(&out, sizeof(out)));

    /* Shared entry of alice IS readable by bob when include_shared=1. */
    CHECK(mem_get(&g_st, &bob, id_up, 270u, 1, &out) == MEM_OK);
    CHECK(strcmp(out.text, "v2-updated") == 0);

    /* TTL lifetime and mem_gc_expired. */
    req.key = "ephem";
    req.text = "short-lived";
    req.text_len = strlen(req.text);
    req.ttl_ms = 100u;
    CHECK(mem_put(&g_st, &alice, &req, 1000u, &id_ttl) == MEM_OK);
    CHECK(mem_get(&g_st, &alice, id_ttl, 1099u, 0, &out) == MEM_OK);
    memset(&out, 0xAA, sizeof(out));
    CHECK(mem_get(&g_st, &alice, id_ttl, 1100u, 0, &out) == MEM_ERR_NOT_FOUND);
    CHECK(is_all_zero(&out, sizeof(out)));
    gen_before = g_st.generation;
    CHECK(mem_gc_expired(&g_st, 1100u, &reclaimed) == MEM_OK);
    CHECK(reclaimed == 1u);
    CHECK(g_st.generation == gen_before + 1u);
    CHECK(mem_gc_expired(&g_st, 1101u, &reclaimed) == MEM_OK);
    CHECK(reclaimed == 0u);
    CHECK(g_st.generation == gen_before + 1u);

    /* Cross-user delete forbidden even for shared entry! */
    CHECK(mem_delete(&g_st, &bob, id_up, 1102u) == MEM_ERR_NOT_FOUND);
    CHECK(mem_get(&g_st, &alice, id_up, 1102u, 0, &out) == MEM_OK);

    /* Purge alice zeroes her slots in RAM while preserving bob untouched. */
    CHECK(mem_purge_principal(&g_st, &alice, 1103u, &purged) == MEM_OK);
    CHECK(purged == 4u);
    CHECK(g_st.active_count == 1u);
    for (size_t i = 0u; i < MEM_MAX_ENTRIES; i++) {
        if (!g_st.entries[i].active) {
            CHECK(is_all_zero(&g_st.entries[i], sizeof(g_st.entries[i])));
        } else {
            CHECK(strcmp(g_st.entries[i].owner, "bob") == 0);
        }
    }
    CHECK(mem_delete(&g_st, &bob, id_bob, 1104u) == MEM_OK);
    CHECK(g_st.active_count == 0u);

    /* Fill 64 slots, verify FULL preserves next_id/last_ms, then reclaim expired slot. */
    CHECK(mem_store_init(&g_st) == MEM_OK);
    req.key = NULL;
    req.text = "slot";
    req.text_len = 4u;
    req.is_private = 1;
    for (size_t i = 0u; i < MEM_MAX_ENTRIES; i++) {
        req.ttl_ms = (i == 0u) ? 500u : 0u; /* slot 0 expires at 4500 */
        CHECK(mem_put(&g_st, &alice, &req, 4000u, &id_ttl) == MEM_OK);
    }
    gen_before = g_st.next_id;
    req.ttl_ms = 0u;
    CHECK(mem_put(&g_st, &alice, &req, 4499u, &id_ttl) == MEM_ERR_FULL);
    CHECK(g_st.next_id == gen_before);
    CHECK(g_st.last_ms == 4000u);
    CHECK(mem_put(&g_st, &alice, &req, 4500u, &id_ttl) == MEM_OK);
    CHECK(g_st.active_count == MEM_MAX_ENTRIES);
}

/* ---- 3. hybrid search, alpha weighting, ties and visibility stats ---- */

static void test_hybrid_search_ranking_and_visibility(void)
{
    MemCaller alice = make_caller("alice", 1);
    MemCaller bob = make_caller("bob", 1);
    MemPutReq req;
    MemQuery q;
    MemHit hits[8];
    MemSearchStats stats;
    size_t count = 0u;
    float v_strong[MEM_EMBED_DIM], v_weak[MEM_EMBED_DIM], v_ortho[MEM_EMBED_DIM];
    uint64_t id_lex = 0u, id_den = 0u, id_t1 = 0u, id_t2 = 0u, id_t3 = 0u;

    CHECK(mem_store_init(&g_st) == MEM_OK);
    make_axis_vec(v_strong, 0u, 1.0f);
    memset(v_weak, 0, sizeof(v_weak));
    v_weak[0] = 0.1f;
    v_weak[1] = 0.995f;
    make_axis_vec(v_ortho, 2u, 1.0f);

    /* Entry A: strong lexical match (in text + key), weak cosine vs v_strong. */
    memset(&req, 0, sizeof(req));
    req.key = "gpu_tuning";
    req.text = "PS4 Shader compiler cache";
    req.text_len = strlen(req.text);
    req.is_private = 0;
    req.embed = v_weak;
    req.embed_dim = MEM_EMBED_DIM;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id_lex) == MEM_OK);

    /* Entry B: weak lexical (0/2 tokens), exact cosine 1.0 with v_strong. */
    req.key = "dense_item";
    req.text = "unrelated embedding payload";
    req.text_len = strlen(req.text);
    req.is_private = 0;
    req.embed = v_strong;
    req.embed_dim = MEM_EMBED_DIM;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id_den) == MEM_OK);

    /* Entry C: orthogonal vector, no lexical overlap. */
    req.key = "ortho";
    req.text = "completely orthogonal vector";
    req.text_len = strlen(req.text);
    req.embed = v_ortho;
    CHECK(mem_put(&g_st, &alice, &req, 100u, NULL) == MEM_OK);

    /* Lexical-only: case-insensitive + key match + 1-char ignored. */
    memset(&q, 0, sizeof(q));
    q.text = "a SHADER tuning";
    q.embed = NULL;
    q.embed_dim = 0u;
    q.alpha = 0.0f;
    q.top_k = 4u;
    CHECK(mem_search(&g_st, &alice, &q, 100u, hits, 8u, &count, &stats) == MEM_OK);
    CHECK(count == 1u);
    CHECK(hits[0].id == id_lex);
    CHECK(fabsf(hits[0].lexical_score - 1.0f) < 1e-5f);
    CHECK(hits[0].dense_score == 0.0f);

    /* Query with only 1-char tokens returns MEM_OK and 0 hits. */
    q.text = "x y z";
    CHECK(mem_search(&g_st, &alice, &q, 100u, hits, 8u, &count, &stats) == MEM_OK);
    CHECK(count == 0u);

    /* Dense-only search: orthogonal excluded, exact match scores 1.0. */
    q.text = NULL;
    q.embed = v_strong;
    q.embed_dim = MEM_EMBED_DIM;
    q.alpha = 1.0f;
    CHECK(mem_search(&g_st, &alice, &q, 100u, hits, 8u, &count, &stats) == MEM_OK);
    CHECK(count == 2u);
    CHECK(hits[0].id == id_den);
    CHECK(fabsf(hits[0].dense_score - 1.0f) < 1e-5f);

    /* Hybrid alpha ranking: alpha=0.9 puts dense first, alpha=0.1 puts lexical first. */
    q.text = "shader compiler";
    q.embed = v_strong;
    q.embed_dim = MEM_EMBED_DIM;
    q.alpha = 0.9f;
    CHECK(mem_search(&g_st, &alice, &q, 100u, hits, 8u, &count, &stats) == MEM_OK);
    CHECK(count == 2u);
    CHECK(hits[0].id == id_den);
    CHECK(hits[1].id == id_lex);

    q.alpha = 0.1f;
    CHECK(mem_search(&g_st, &alice, &q, 100u, hits, 8u, &count, &stats) == MEM_OK);
    CHECK(count == 2u);
    CHECK(hits[0].id == id_lex);
    CHECK(hits[1].id == id_den);

    /* Visibility & stats: alice private + shared + expired + bob own tiebreaks. */
    CHECK(mem_store_init(&g_st) == MEM_OK);
    memset(&req, 0, sizeof(req));
    req.key = "apriv";
    req.text = "zebra common";
    req.text_len = strlen(req.text);
    req.is_private = 1;
    CHECK(mem_put(&g_st, &alice, &req, 100u, NULL) == MEM_OK);

    req.key = "ashare";
    req.text = "zebra common";
    req.text_len = strlen(req.text);
    req.is_private = 0;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id_t1) == MEM_OK);

    req.key = "b1";
    req.text = "zebra common";
    req.text_len = strlen(req.text);
    req.is_private = 1;
    req.ttl_ms = 0u;
    CHECK(mem_put(&g_st, &bob, &req, 200u, &id_t2) == MEM_OK);

    req.key = "b2";
    CHECK(mem_put(&g_st, &bob, &req, 200u, &id_t3) == MEM_OK);

    /* Put aexp AFTER bob's t=200 puts so it stays in entries until search at t=300. */
    req.key = "aexp";
    req.text = "zebra expired";
    req.text_len = strlen(req.text);
    req.is_private = 0;
    req.ttl_ms = 50u;
    CHECK(mem_put(&g_st, &alice, &req, 250u, NULL) == MEM_OK);

    /* include_shared = 0: alice private & alice shared both isolated_skipped=2. */
    memset(&q, 0, sizeof(q));
    q.text = "zebra";
    q.include_shared = 0;
    q.top_k = 4u;
    CHECK(mem_search(&g_st, &bob, &q, 300u, hits, 8u, &count, &stats) == MEM_OK);
    CHECK(stats.expired_skipped == 1u);
    CHECK(stats.isolated_skipped == 2u);
    CHECK(stats.candidates_scanned == 2u);
    CHECK(stats.hits_returned == 2u);
    CHECK(hits[0].id == id_t2 && hits[1].id == id_t3); /* equal updated_ms -> id asc */

    /* include_shared = 1: alice private stays isolated (isolated_skipped=1); top_k=2 truncates. */
    q.include_shared = 1;
    q.top_k = 2u;
    CHECK(mem_search(&g_st, &bob, &q, 300u, hits, 8u, &count, &stats) == MEM_OK);
    CHECK(stats.expired_skipped == 1u);
    CHECK(stats.isolated_skipped == 1u);
    CHECK(stats.candidates_scanned == 3u);
    CHECK(stats.hits_returned == 2u);
    CHECK(hits[0].id == id_t2 && hits[1].id == id_t3); /* updated_ms 200 ahead of 100 */

    q.top_k = 4u;
    CHECK(mem_search(&g_st, &bob, &q, 300u, hits, 8u, &count, &stats) == MEM_OK);
    CHECK(count == 3u);
    CHECK(hits[2].id == id_t1);
}

/* ---- 4. GMDB v1 serialization roundtrip and fail-closed corruption ---- */

static void test_snapshot_roundtrip_and_fail_closed_corruption(void)
{
    MemCaller alice = make_caller("alice", 1);
    MemCaller bob = make_caller("bob", 1);
    MemCaller sent_owner;
    MemPutReq req;
    MemEntry got;
    MemQuery q;
    MemHit h1[4], h2[4];
    size_t n1 = 0u, n2 = 0u, blob_len = 0u, blob2_len = 0u;
    uint64_t id_anon = 0u, id_del = 0u, id_emb = 0u, sid = 0u;
    float vec[MEM_EMBED_DIM];
    uint8_t corrupt[2048];
    size_t clen = 0u;

    CHECK(mem_store_init(&g_st) == MEM_OK);
    make_axis_vec(vec, 5u, 1.0f);

    memset(&req, 0, sizeof(req));
    req.key = NULL; /* anonymous entry */
    req.text = "anonymous galaxy note";
    req.text_len = strlen(req.text);
    req.is_private = 1;
    CHECK(mem_put(&g_st, &alice, &req, 100u, &id_anon) == MEM_OK);

    req.key = "to_delete";
    req.text = "temporary slot gap";
    req.text_len = strlen(req.text);
    CHECK(mem_put(&g_st, &alice, &req, 110u, &id_del) == MEM_OK);

    req.key = "vec_shared";
    req.text = "dense galaxy vector";
    req.text_len = strlen(req.text);
    req.is_private = 0;
    req.ttl_ms = 5000u;
    req.embed = vec;
    req.embed_dim = MEM_EMBED_DIM;
    CHECK(mem_put(&g_st, &bob, &req, 200u, &id_emb) == MEM_OK);

    CHECK(mem_delete(&g_st, &alice, id_del, 210u) == MEM_OK);

    blob_len = mem_snapshot_size(&g_st);
    CHECK(blob_len > 28u + 32u);
    CHECK(mem_serialize(&g_st, g_blob, blob_len - 1u, &n1) == MEM_ERR_BOUNDS);
    CHECK(mem_serialize(&g_st, g_blob, sizeof(g_blob), &n1) == MEM_OK);
    CHECK(n1 == blob_len);

    CHECK(mem_deserialize(&g_st2, g_blob, blob_len) == MEM_OK);
    CHECK(g_st2.active_count == g_st.active_count);
    CHECK(g_st2.next_id == g_st.next_id);
    CHECK(g_st2.generation == g_st.generation);
    CHECK(mem_get(&g_st2, &alice, id_anon, 210u, 0, &got) == MEM_OK);
    CHECK(got.key[0] == '\0' && strcmp(got.text, "anonymous galaxy note") == 0);
    CHECK(mem_get(&g_st2, &bob, id_emb, 210u, 0, &got) == MEM_OK);
    CHECK(got.has_embed == 1 && fabsf(got.embed[5] - 1.0f) < 1e-6f);

    memset(&q, 0, sizeof(q));
    q.text = "galaxy";
    q.embed = vec;
    q.embed_dim = MEM_EMBED_DIM;
    q.alpha = 0.5f;
    q.include_shared = 1;
    q.top_k = 4u;
    CHECK(mem_search(&g_st, &alice, &q, 210u, h1, 4u, &n1, NULL) == MEM_OK);
    CHECK(mem_search(&g_st2, &alice, &q, 210u, h2, 4u, &n2, NULL) == MEM_OK);
    CHECK(n1 == 2u && n1 == n2 && h1[0].id == h2[0].id && h1[1].id == h2[1].id);

    /* Re-serialize determinism: identical byte blob. */
    CHECK(mem_serialize(&g_st2, g_blob2, sizeof(g_blob2), &blob2_len) == MEM_OK);
    CHECK(blob2_len == blob_len);
    CHECK(memcmp(g_blob, g_blob2, blob_len) == 0);

    /* Fail-closed corruption tests: g_st2 has a sentinel that must survive. */
    CHECK(blob_len < sizeof(corrupt) - 16u);

    /* (a) Flipped payload byte without updating SHA-256. */
    CHECK(seed_sentinel(&sent_owner, &sid) == 0);
    memcpy(corrupt, g_blob, blob_len);
    corrupt[12] ^= 0x01u;
    CHECK(mem_deserialize(&g_st2, corrupt, blob_len) == MEM_ERR_CORRUPT);
    verify_sentinel_intact(&sent_owner, sid);

    /* (b) Bad magic + recomputed SHA-256. */
    CHECK(seed_sentinel(&sent_owner, &sid) == 0);
    memcpy(corrupt, g_blob, blob_len);
    wr_u32_le(corrupt + 0u, MEM_MAGIC ^ 1u);
    reseal_sha256(corrupt, blob_len);
    CHECK(mem_deserialize(&g_st2, corrupt, blob_len) == MEM_ERR_CORRUPT);
    verify_sentinel_intact(&sent_owner, sid);

    /* (c) Bad version + recomputed SHA-256. */
    CHECK(seed_sentinel(&sent_owner, &sid) == 0);
    memcpy(corrupt, g_blob, blob_len);
    wr_u32_le(corrupt + 4u, MEM_VERSION + 1u);
    reseal_sha256(corrupt, blob_len);
    CHECK(mem_deserialize(&g_st2, corrupt, blob_len) == MEM_ERR_CORRUPT);
    verify_sentinel_intact(&sent_owner, sid);

    /* (d1) Truncated blob. */
    CHECK(seed_sentinel(&sent_owner, &sid) == 0);
    CHECK(mem_deserialize(&g_st2, g_blob, blob_len - 1u) == MEM_ERR_CORRUPT);
    verify_sentinel_intact(&sent_owner, sid);

    /* (d2) Extra junk byte inside payload + recomputed SHA-256. */
    CHECK(seed_sentinel(&sent_owner, &sid) == 0);
    clen = blob_len - SHA256_DIGEST;
    memcpy(corrupt, g_blob, clen);
    corrupt[clen] = 0xAAu;
    reseal_sha256(corrupt, blob_len + 1u);
    CHECK(mem_deserialize(&g_st2, corrupt, blob_len + 1u) == MEM_ERR_CORRUPT);
    verify_sentinel_intact(&sent_owner, sid);

    /* (e) NaN float in record 1's embedding + recomputed SHA-256. */
    CHECK(seed_sentinel(&sent_owner, &sid) == 0);
    memcpy(corrupt, g_blob, blob_len);
    /* Embed for the last entry (id_emb) lies right before trailing 32B SHA-256. */
    wr_u32_le(corrupt + blob_len - SHA256_DIGEST - 4u, 0x7FC00000u);
    reseal_sha256(corrupt, blob_len);
    CHECK(mem_deserialize(&g_st2, corrupt, blob_len) == MEM_ERR_CORRUPT);
    verify_sentinel_intact(&sent_owner, sid);

    /* (f1) Duplicate record id (record 0 fixed size for id_anon: 40 + 5 owner + 0 key + 21 text = 66B). */
    CHECK(seed_sentinel(&sent_owner, &sid) == 0);
    memcpy(corrupt, g_blob, blob_len);
    wr_u64_le(corrupt + 28u + 66u, id_anon);
    reseal_sha256(corrupt, blob_len);
    CHECK(mem_deserialize(&g_st2, corrupt, blob_len) == MEM_ERR_CORRUPT);
    verify_sentinel_intact(&sent_owner, sid);

    /* (f2) Invalid owner character '*' + recomputed SHA-256 (record 0 owner starts at offset 28 + 40). */
    CHECK(seed_sentinel(&sent_owner, &sid) == 0);
    memcpy(corrupt, g_blob, blob_len);
    corrupt[28u + 40u] = (uint8_t)'*';
    reseal_sha256(corrupt, blob_len);
    CHECK(mem_deserialize(&g_st2, corrupt, blob_len) == MEM_ERR_CORRUPT);
    verify_sentinel_intact(&sent_owner, sid);
}

int main(void)
{
    printf("== memory_rag_test ==\n");
    test_status_auth_and_validation();
    printf("group 1: status/auth/validation\n");
    test_crud_upsert_ttl_and_isolation();
    printf("group 2: crud/upsert/ttl/isolation\n");
    test_hybrid_search_ranking_and_visibility();
    printf("group 3: hybrid search ranking/visibility\n");
    test_snapshot_roundtrip_and_fail_closed_corruption();
    printf("group 4: GMDB v1 snapshot & fail-closed corruption\n");
    printf("checks=%d failed=%d\n", g_checks, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
