// PR-07a2 step 1.5a (part 1/2) — registry mock harness + H2 auth/isolation + H6 refcounts/COW.
// Tests only the public surface in chat/kvcache_registry.h (lines 1-177); H5/H8/H10 later.
#include <stdio.h>
#include <string.h>

#include "kvcache_registry.h"
#include "kvcache.h"
#include "sha256.h"

static int g_fails;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_fails++; \
        } \
    } while (0)

// ---- compact mocks ---------------------------------------------------------

typedef struct MockLease {
    int fail_acquire;
    int gpu_pending;
    int acquire_count;
    int release_count;
} MockLease;

typedef struct MockFree {
    char ids[32][KV_REG_MAX_ID];
    uint32_t counts[32];
    size_t n_unique;
    uint32_t total_frees;
    int double_free_detected;
} MockFree;

// KvReg weighs ~580 KB: never on the stack, always this single static global.
static KvReg g_reg;
static MockLease g_lease_mock;
static MockFree g_free_mock;

static int mock_acquire(void* ctx) {
    MockLease* m = (MockLease*)ctx;
    m->acquire_count++;
    return m->fail_acquire ? -1 : 0;
}

static void mock_release(void* ctx) {
    ((MockLease*)ctx)->release_count++;
}

static int mock_gpu_pending(void* ctx) {
    return ((MockLease*)ctx)->gpu_pending;
}

static void mock_on_free(void* ctx, const char* block_id, uint64_t bytes) {
    MockFree* m = (MockFree*)ctx;
    size_t i;
    (void)bytes;
    for (i = 0; i < m->n_unique && i < 32u; i++) {
        if (strncmp(m->ids[i], block_id, KV_REG_MAX_ID) == 0) {
            m->counts[i]++;
            if (m->counts[i] > 1u) {
                m->double_free_detected = 1;
            }
            m->total_frees++;
            return;
        }
    }
    if (m->n_unique < 32u) {
        size_t j = 0;
        while (block_id[j] != 0 && j + 1u < (size_t)KV_REG_MAX_ID) {
            m->ids[m->n_unique][j] = block_id[j];
            j++;
        }
        m->ids[m->n_unique][j] = 0;
        m->counts[m->n_unique] = 1;
        m->n_unique++;
        m->total_frees++;
    }
}

static void copy_str(char* dst, size_t cap, const char* src) {
    size_t i = 0;
    if (src != NULL) {
        while (src[i] != 0 && i + 1u < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = 0;
}

static void reg_test_reset(uint64_t budget) {
    KvRegLeaseOps lease;
    KvRegFreeOps free_ops;
    memset(&g_lease_mock, 0, sizeof g_lease_mock);
    memset(&g_free_mock, 0, sizeof g_free_mock);
    memset(&g_reg, 0, sizeof g_reg);
    lease.ctx = &g_lease_mock;
    lease.acquire = mock_acquire;
    lease.release = mock_release;
    lease.gpu_pending = mock_gpu_pending;
    free_ops.ctx = &g_free_mock;
    free_ops.on_free = mock_on_free;
    CHECK(kv_reg_init(&g_reg, budget, &lease, &free_ops) == KV_REG_OK);
}

static void mk_caller(KvRegCaller* c, const char* p, const char* s, int auth) {
    memset(c, 0, sizeof *c);
    copy_str(c->principal, KV_REG_MAX_PRINCIPAL, p);
    copy_str(c->session, KV_REG_MAX_SESSION, s);
    c->authenticated = auth;
}

static void fill_block_in(KvRegBlockIn* in, const char* id, const uint8_t* ident, const uint8_t* prefix,
                          uint32_t pos_first, uint32_t pos_last, uint32_t valid_len, uint32_t bpp,
                          uint32_t pins, uint32_t refs, int is_private, const uint8_t* payload,
                          size_t payload_len) {
    memset(in, 0, sizeof *in);
    in->block_id = id;
    in->identity_sha = ident;
    in->prefix_id_sha = prefix;
    in->layer = 0;
    in->pos_first = pos_first;
    in->pos_last = pos_last;
    in->valid_len = valid_len;
    in->bytes_per_pos = bpp;
    in->bytes = (uint64_t)valid_len * (uint64_t)bpp;
    in->initial_live_pins = pins;
    in->initial_durable_refs = refs;
    in->is_private = (uint8_t)(is_private ? 1 : 0);
    in->payload = payload;
    in->payload_len = payload_len;
}

static int buf_is_5a(const uint8_t* b, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        if (b[i] != 0x5A) {
            return 0;
        }
    }
    return 1;
}

// ---- H5-adjacent sanity: status strings ------------------------------------

static void test_status_str(void) {
    const char* strs[14];
    const char* unk;
    int i, j;
    unk = kv_reg_status_str(-99);
    CHECK(unk != NULL);
    for (i = 0; i <= 13; i++) {
        strs[i] = kv_reg_status_str(-i);
        CHECK(strs[i] != NULL);
        CHECK(strcmp(strs[i], unk) != 0);
        for (j = 0; j < i; j++) {
            CHECK(strcmp(strs[i], strs[j]) != 0);
        }
    }
    CHECK(kv_reg_status_str(-14) != NULL);
    CHECK(strcmp(kv_reg_status_str(-14), unk) == 0);
}

// ---- H2: auth gate + namespace isolation -----------------------------------

static void test_h2_auth_and_isolation(void) {
    static const uint8_t ident[SHA256_DIGEST] = {0x21};
    static const uint8_t prefz[SHA256_DIGEST] = {0};
    static const uint8_t secret[16] = "A-SECRET-PAYLOAD";
    static const uint8_t bob_payload[16] = "B-BOB-KEEPS-THIS";
    KvRegCaller alice, bob, anon, empty_p, insecure;
    KvRegBlockIn in;
    char err[128];
    char ids[4][KV_REG_MAX_ID];
    uint8_t out[64];
    size_t out_len, cnt;
    uint32_t dropped, freed;
    int rc;

    reg_test_reset(1u << 20);
    mk_caller(&alice, "alice", "sess-a1", 1);
    mk_caller(&bob, "bob", "sess-b1", 1);
    mk_caller(&anon, "anon", "sess-x", 0);
    mk_caller(&empty_p, "", "sess-e", 1);
    mk_caller(&insecure, "..", "sess-i", 1);
    memset(err, 0, sizeof err);

    // unauthenticated / empty / insecure principals: auth refused on all four verbs.
    {
        KvRegCaller* bad[3];
        int k;
        bad[0] = &anon;
        bad[1] = &empty_p;
        bad[2] = &insecure;
        for (k = 0; k < 3; k++) {
            fill_block_in(&in, "blk-a", ident, prefz, 0, 3, 4, 4, 0, 0, 1, secret, 16);
            rc = kv_reg_insert(&g_reg, bad[k], &in, err);
            CHECK(rc == KV_REG_ERR_AUTH);

            memset(out, 0x5A, sizeof out);
            out_len = 99;
            rc = kv_reg_open_read(&g_reg, bad[k], "alice", "blk-a", out, sizeof out, &out_len, err);
            CHECK(rc == KV_REG_ERR_AUTH);
            CHECK(out_len == 0);
            CHECK(buf_is_5a(out, sizeof out));

            cnt = 99;
            rc = kv_reg_list_namespace(&g_reg, bad[k], "alice", ids, 4, &cnt, err);
            CHECK(rc == KV_REG_ERR_AUTH);

            dropped = 99;
            freed = 99;
            rc = kv_reg_delete_principal(&g_reg, bad[k], "alice", &dropped, &freed, err);
            CHECK(rc == KV_REG_ERR_AUTH);
        }
    }

    // alice inserts her private block.
    fill_block_in(&in, "blk-a", ident, prefz, 0, 3, 4, 4, 0, 0, 1, secret, 16);
    rc = kv_reg_insert(&g_reg, &alice, &in, err);
    CHECK(rc == KV_REG_OK);

    // bob may not read blk-a, no matter what meta principal he claims (spoof attempt included).
    {
        const char* claims[3];
        int k;
        claims[0] = NULL;
        claims[1] = "bob";
        claims[2] = "alice";
        for (k = 0; k < 3; k++) {
            memset(out, 0x5A, sizeof out);
            out_len = 99;
            rc = kv_reg_open_read(&g_reg, &bob, claims[k], "blk-a", out, sizeof out, &out_len, err);
            CHECK(rc == KV_REG_ERR_AUTH);
            CHECK(out_len == 0);
            CHECK(buf_is_5a(out, sizeof out));
        }
        // even the owner cannot spoof somebody else's meta principal.
        memset(out, 0x5A, sizeof out);
        out_len = 99;
        rc = kv_reg_open_read(&g_reg, &alice, "bob", "blk-a", out, sizeof out, &out_len, err);
        CHECK(rc == KV_REG_ERR_AUTH);
        CHECK(out_len == 0);
        CHECK(buf_is_5a(out, sizeof out));
    }

    // alice reads her own block: NULL claim and self claim both serve exact bytes.
    memset(out, 0x5A, sizeof out);
    out_len = 99;
    rc = kv_reg_open_read(&g_reg, &alice, NULL, "blk-a", out, sizeof out, &out_len, err);
    CHECK(rc == KV_REG_OK);
    CHECK(out_len == 16);
    CHECK(memcmp(out, secret, 16) == 0);
    out_len = 99;
    rc = kv_reg_open_read(&g_reg, &alice, "alice", "blk-a", out, sizeof out, &out_len, err);
    CHECK(rc == KV_REG_OK);
    CHECK(out_len == 16);
    CHECK(memcmp(out, secret, 16) == 0);

    // bob cannot administrate alice's namespace...
    cnt = 99;
    rc = kv_reg_list_namespace(&g_reg, &bob, "alice", ids, 4, &cnt, err);
    CHECK(rc == KV_REG_ERR_AUTH);
    dropped = 99;
    freed = 99;
    rc = kv_reg_delete_principal(&g_reg, &bob, "alice", &dropped, &freed, err);
    CHECK(rc == KV_REG_ERR_AUTH);

    // ...and alice's wipe leaves bob's data alone.
    fill_block_in(&in, "blk-b", ident, prefz, 0, 3, 4, 4, 0, 0, 1, bob_payload, 16);
    rc = kv_reg_insert(&g_reg, &bob, &in, err);
    CHECK(rc == KV_REG_OK);

    dropped = 0;
    freed = 0;
    rc = kv_reg_delete_principal(&g_reg, &alice, "alice", &dropped, &freed, err);
    CHECK(rc == KV_REG_OK);
    CHECK(dropped >= 1u);

    out_len = 99;
    rc = kv_reg_open_read(&g_reg, &alice, "alice", "blk-a", out, sizeof out, &out_len, err);
    CHECK(rc == KV_REG_ERR_NOT_FOUND);

    memset(out, 0x5A, sizeof out);
    out_len = 99;
    rc = kv_reg_open_read(&g_reg, &bob, "bob", "blk-b", out, sizeof out, &out_len, err);
    CHECK(rc == KV_REG_OK);
    CHECK(out_len == 16);
    CHECK(memcmp(out, bob_payload, 16) == 0);
}

// ---- H6: refcounts, late free, COW tail fork --------------------------------

static void test_h6_refcounts_and_cow(void) {
    static const uint8_t ident1[SHA256_DIGEST] = {0x31};
    static const uint8_t cow_ident[SHA256_DIGEST] = {0x42};
    static const uint8_t prefz[SHA256_DIGEST] = {0};
    static const uint8_t b1_orig[16] = "B1-ORIGINAL-BYTS";
    static const uint8_t b1_new[16] = "B1-REWRITTEN-BYT";
    static const uint8_t b2_payload[16] = "B2-LATE-FREE-BLK";
    static const uint8_t b3_payload[16] = "B3-ACTIVE-ZEROP";
    KvRegCaller alice, alice2;
    KvRegBlockIn in;
    char err[128];
    uint8_t out[64];
    size_t out_len;
    int rc;
    uint8_t src_payload[32];
    uint32_t tokens[5];
    uint32_t positions[5];
    uint8_t expected_pref[SHA256_DIGEST];
    uint8_t got_pref[SHA256_DIGEST];
    uint8_t child_new[20];
    int i;

    reg_test_reset(1u << 20);
    mk_caller(&alice, "alice", "sess-a1", 1);
    mk_caller(&alice2, "alice", "sess-a2", 1);
    memset(err, 0, sizeof err);

    // private block with a single exclusive live pin: owner may rewrite in place.
    fill_block_in(&in, "b1", ident1, prefz, 0, 3, 4, 4, 1, 0, 1, b1_orig, 16);
    rc = kv_reg_insert(&g_reg, &alice, &in, err);
    CHECK(rc == KV_REG_OK);
    CHECK(kv_reg_block_is_pinned(&g_reg, "b1") == 1);

    rc = kv_reg_write_inplace(&g_reg, &alice, "b1", b1_new, 16, err);
    CHECK(rc == KV_REG_OK);
    out_len = 99;
    rc = kv_reg_open_read(&g_reg, &alice, "alice", "b1", out, sizeof out, &out_len, err);
    CHECK(rc == KV_REG_OK);
    CHECK(out_len == 16);
    CHECK(memcmp(out, b1_new, 16) == 0);

    // a second live pin (other session, same principal) kills the exclusive-write window.
    rc = kv_reg_pin_live(&g_reg, &alice2, "b1", err);
    CHECK(rc == KV_REG_OK);
    rc = kv_reg_write_inplace(&g_reg, &alice, "b1", b1_orig, 16, err);
    CHECK(rc == KV_REG_ERR_IMMUTABLE);

    // durable ref makes the block shared; even with zero live pins it stays immutable.
    rc = kv_reg_add_durable_ref(&g_reg, &alice, "b1", err);
    CHECK(rc == KV_REG_OK);
    CHECK(kv_reg_block_is_pinned(&g_reg, "b1") == 1);
    rc = kv_reg_unpin_live(&g_reg, &alice, "b1", err);
    CHECK(rc == KV_REG_OK);
    rc = kv_reg_unpin_live(&g_reg, &alice2, "b1", err);
    CHECK(rc == KV_REG_OK);
    rc = kv_reg_write_inplace(&g_reg, &alice, "b1", b1_orig, 16, err);
    CHECK(rc == KV_REG_ERR_IMMUTABLE);
    CHECK(kv_reg_block_is_pinned(&g_reg, "b1") == 1); // durable ref still holds

    // H6 late-free: pin+ref block refuses drop, then frees exactly once on the last release.
    fill_block_in(&in, "b2", ident1, prefz, 0, 3, 4, 4, 1, 1, 1, b2_payload, 16);
    rc = kv_reg_insert(&g_reg, &alice, &in, err);
    CHECK(rc == KV_REG_OK);
    CHECK(kv_reg_block_is_pinned(&g_reg, "b2") == 1);

    rc = kv_reg_drop_block(&g_reg, &alice, "b2", err);
    (void)rc; // pinned+referenced drop may be refused or deferred; only the free contract is asserted
    CHECK(g_free_mock.total_frees == 0u);
    CHECK(g_free_mock.double_free_detected == 0);

    rc = kv_reg_unpin_live(&g_reg, &alice, "b2", err);
    CHECK(rc == KV_REG_OK);
    CHECK(g_free_mock.total_frees == 0u);
    CHECK(kv_reg_block_is_pinned(&g_reg, "b2") == 1); // durable ref remains

    rc = kv_reg_release_durable_ref(&g_reg, &alice, "b2", err);
    CHECK(rc == KV_REG_OK);
    CHECK(g_free_mock.total_frees == 1u);
    CHECK(g_free_mock.double_free_detected == 0);
    CHECK(kv_reg_block_is_pinned(&g_reg, "b2") == 0);
    out_len = 99;
    rc = kv_reg_open_read(&g_reg, &alice, "alice", "b2", out, sizeof out, &out_len, err);
    CHECK(rc == KV_REG_ERR_NOT_FOUND);

    // replaying unpin/release on the destroyed block: NOT_FOUND, no extra free callback.
    rc = kv_reg_unpin_live(&g_reg, &alice, "b2", err);
    CHECK(rc == KV_REG_ERR_NOT_FOUND);
    rc = kv_reg_release_durable_ref(&g_reg, &alice, "b2", err);
    CHECK(rc == KV_REG_ERR_NOT_FOUND);
    CHECK(g_free_mock.total_frees == 1u);
    CHECK(g_free_mock.double_free_detected == 0);

    // underflow on a live block with zero pins and zero durable refs.
    fill_block_in(&in, "b3", ident1, prefz, 0, 3, 4, 4, 0, 0, 1, b3_payload, 16);
    rc = kv_reg_insert(&g_reg, &alice, &in, err);
    CHECK(rc == KV_REG_OK);
    CHECK(kv_reg_block_is_pinned(&g_reg, "b3") == 0);
    rc = kv_reg_unpin_live(&g_reg, &alice, "b3", err);
    CHECK(rc == KV_REG_ERR_REF_UNDERFLOW);
    rc = kv_reg_release_durable_ref(&g_reg, &alice, "b3", err);
    CHECK(rc == KV_REG_ERR_REF_UNDERFLOW);
    CHECK(g_free_mock.total_frees == 1u);
    CHECK(g_free_mock.double_free_detected == 0);

    // COW tail fork over a shared src: [0..4] of 8 positions, 5 tokens appended.
    for (i = 0; i < 32; i++) {
        src_payload[i] = (uint8_t)(i + 1);
    }
    for (i = 0; i < 5; i++) {
        tokens[i] = (uint32_t)(101 + i);
        positions[i] = (uint32_t)i;
    }
    fill_block_in(&in, "blk-src", cow_ident, prefz, 0, 7, 8, 4, 0, 0, 0, src_payload, 32);
    rc = kv_reg_insert(&g_reg, &alice, &in, err);
    CHECK(rc == KV_REG_OK);

    rc = kv_prefix_id(cow_ident, prefz, tokens, positions, 5, expected_pref);
    CHECK(rc == 0);

    rc = kv_reg_cow_fork_tail(&g_reg, &alice, "blk-src", "blk-cow", 5, prefz, tokens, positions, 5,
                              got_pref, err);
    CHECK(rc == KV_REG_OK);
    CHECK(memcmp(got_pref, expected_pref, SHA256_DIGEST) == 0);

    // child serves the duplicated prefix bytes and accepts owner writes (private).
    memset(out, 0x5A, sizeof out);
    out_len = 99;
    rc = kv_reg_open_read(&g_reg, &alice, "alice", "blk-cow", out, sizeof out, &out_len, err);
    CHECK(rc == KV_REG_OK);
    CHECK(out_len == 20);
    CHECK(memcmp(out, src_payload, 20) == 0);

    for (i = 0; i < 20; i++) {
        child_new[i] = (uint8_t)('C' + i);
    }
    rc = kv_reg_write_inplace(&g_reg, &alice, "blk-cow", child_new, 20, err);
    CHECK(rc == KV_REG_OK);
    out_len = 99;
    rc = kv_reg_open_read(&g_reg, &alice, "alice", "blk-cow", out, sizeof out, &out_len, err);
    CHECK(rc == KV_REG_OK);
    CHECK(out_len == 20);
    CHECK(memcmp(out, child_new, 20) == 0);

    // src is untouched by the fork and by the child rewrite.
    out_len = 99;
    rc = kv_reg_open_read(&g_reg, &alice, "alice", "blk-src", out, sizeof out, &out_len, err);
    CHECK(rc == KV_REG_OK);
    CHECK(out_len == 32);
    CHECK(memcmp(out, src_payload, 32) == 0);

    // malformed forks: empty tail, out-of-range fork_pos, token count mismatch.
    rc = kv_reg_cow_fork_tail(&g_reg, &alice, "blk-src", "blk-x", 0, prefz, tokens, positions, 5,
                              got_pref, err);
    CHECK(rc == KV_REG_ERR_COW_SPLIT);
    rc = kv_reg_cow_fork_tail(&g_reg, &alice, "blk-src", "blk-x", 8, prefz, tokens, positions, 5,
                              got_pref, err);
    CHECK(rc == KV_REG_ERR_COW_SPLIT);
    rc = kv_reg_cow_fork_tail(&g_reg, &alice, "blk-src", "blk-x", 5, prefz, tokens, positions, 4,
                              got_pref, err);
    CHECK(rc == KV_REG_ERR_COW_SPLIT);
}

// ---- PR-07a2 step 1.5b (part 2/2): H5 LRU pressure, H8 lease/gpu_pending, H10 lending ----

static void test_h5_lru_eviction_pressure(void) {
    KvRegCaller c;
    KvRegBlockIn in;
    uint8_t ident[SHA256_DIGEST];
    uint8_t pref[SHA256_DIGEST];
    uint8_t payload[16];
    uint8_t out[64];
    size_t out_len = 0;
    uint32_t ev = 0;
    uint32_t fr = 0;
    char err[128];

    reg_test_reset(100u);
    mk_caller(&c, "alice", "sess-1", 1);
    memset(ident, 0xA1, sizeof ident);
    memset(pref, 0xB2, sizeof pref);
    memset(payload, 0x5A, sizeof payload);

    // b1 40B unpinned + b2 40B pinned + b3 20B unpinned durable => used_bytes == 100.
    fill_block_in(&in, "b1", ident, pref, 0u, 9u, 10u, 4u, 0u, 0u, 0, payload, sizeof payload);
    CHECK(kv_reg_insert(&g_reg, &c, &in, err) == KV_REG_OK);
    fill_block_in(&in, "b2", ident, pref, 10u, 19u, 10u, 4u, 1u, 0u, 0, payload, sizeof payload);
    CHECK(kv_reg_insert(&g_reg, &c, &in, err) == KV_REG_OK);
    fill_block_in(&in, "b3", ident, pref, 20u, 24u, 5u, 4u, 0u, 1u, 0, payload, sizeof payload);
    CHECK(kv_reg_insert(&g_reg, &c, &in, err) == KV_REG_OK);
    CHECK(g_reg.used_bytes == 100u);

    // touch b1 so b3 becomes the oldest unpinned LRU block.
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "b1", out, sizeof out, &out_len, err) == KV_REG_OK);

    // evict to 80B: only b3 qualifies, and its durable ref defers the free.
    CHECK(kv_reg_evict_to_budget(&g_reg, 80u, &ev, &fr, err) == KV_REG_OK);
    CHECK(ev == 1u);
    CHECK(fr == 0u);
    CHECK(g_reg.used_bytes == 80u);
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "b2", out, sizeof out, &out_len, err) == KV_REG_OK);

    // the deferred free lands once the durable ref is released.
    CHECK(kv_reg_release_durable_ref(&g_reg, &c, "b3", err) == KV_REG_OK);
    CHECK(g_free_mock.total_frees == 1u);
    CHECK(g_free_mock.double_free_detected == 0);

    // inserting pinned b4 (50B) auto-evicts unpinned b1 (40B); pinned b2 stays readable.
    fill_block_in(&in, "b4", ident, pref, 30u, 39u, 10u, 5u, 1u, 0u, 0, payload, sizeof payload);
    CHECK(kv_reg_insert(&g_reg, &c, &in, err) == KV_REG_OK);
    CHECK(g_reg.used_bytes == 90u);
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "b2", out, sizeof out, &out_len, err) == KV_REG_OK);
    CHECK(out_len == 16u && buf_is_5a(out, out_len));

    // pinned saturation: nothing evictable left, both insert and forced eviction refuse.
    fill_block_in(&in, "b5", ident, pref, 40u, 44u, 5u, 4u, 0u, 0u, 0, payload, sizeof payload);
    CHECK(kv_reg_insert(&g_reg, &c, &in, err) == KV_REG_ERR_BUDGET);
    CHECK(kv_reg_evict_to_budget(&g_reg, 0u, &ev, &fr, err) == KV_REG_ERR_BUDGET);
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "b2", out, sizeof out, &out_len, err) == KV_REG_OK);
    CHECK(out_len == 16u && buf_is_5a(out, out_len));
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "b4", out, sizeof out, &out_len, err) == KV_REG_OK);
    CHECK(out_len == 16u && buf_is_5a(out, out_len));
}

static void test_h8_lease_and_gpu_pending(void) {
    KvRegCaller c;
    KvRegBlockIn in;
    uint8_t ident[SHA256_DIGEST];
    uint8_t pref[SHA256_DIGEST];
    uint8_t payload[16];
    uint8_t data[16];
    uint8_t out[64];
    uint8_t got_pref[SHA256_DIGEST];
    size_t out_len = 0;
    uint32_t ev = 0;
    uint32_t fr = 0;
    uint32_t rid = 0;
    uint32_t rid2 = 0;
    uint32_t dr = 0;
    uint32_t db = 0;
    uint32_t tokens[2];
    uint32_t positions[2];
    KvLendLayout l1;
    char err[128];

    memset(&l1, 0, sizeof l1);
    l1.tq = 1u;
    l1.tq_split = 2u;
    l1.lend_ctx = 100u;
    l1.kv_split = 4096u;
    tokens[0] = 11u;
    tokens[1] = 12u;
    positions[0] = 10u;
    positions[1] = 11u;

    reg_test_reset(4096u);
    mk_caller(&c, "alice", "sess-1", 1);
    memset(ident, 0xC3, sizeof ident);
    memset(pref, 0xD4, sizeof pref);
    memset(payload, 0x5A, sizeof payload);
    memset(data, 0x77, sizeof data);

    // one clean block + one registered lend range [0,10).
    fill_block_in(&in, "b-base", ident, pref, 0u, 9u, 10u, 1u, 0u, 0u, 0, payload, sizeof payload);
    CHECK(kv_reg_insert(&g_reg, &c, &in, err) == KV_REG_OK);
    CHECK(kv_reg_lend_register(&g_reg, &l1, 0u, 10u, &rid, err) == KV_REG_OK);
    g_lease_mock.acquire_count = 0;
    g_lease_mock.release_count = 0;

    // fail_acquire: refused before any state touch, and a failed acquire never releases.
    g_lease_mock.fail_acquire = 1;
    fill_block_in(&in, "b-x", ident, pref, 20u, 29u, 10u, 1u, 0u, 0u, 0, payload, sizeof payload);
    CHECK(kv_reg_insert(&g_reg, &c, &in, err) == KV_REG_ERR_LEASE);
    CHECK(g_lease_mock.release_count == 0);
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "b-base", out, sizeof out, &out_len, err) == KV_REG_ERR_LEASE);
    CHECK(g_lease_mock.release_count == 0);
    CHECK(kv_reg_drop_block(&g_reg, &c, "b-base", err) == KV_REG_ERR_LEASE);
    CHECK(g_lease_mock.release_count == 0);
    CHECK(kv_reg_evict_to_budget(&g_reg, 0u, &ev, &fr, err) == KV_REG_ERR_LEASE);
    CHECK(g_lease_mock.release_count == 0);
    CHECK(kv_reg_cow_fork_tail(&g_reg, &c, "b-base", "b-y", 10u, pref, tokens, positions, 2u, got_pref, err) == KV_REG_ERR_LEASE);
    CHECK(g_lease_mock.release_count == 0);

    // gpu_pending: all 14 entry points refuse with a balanced lease (acquire == release).
    g_lease_mock.fail_acquire = 0;
    g_lease_mock.gpu_pending = 1;
    g_lease_mock.acquire_count = 0;
    g_lease_mock.release_count = 0;
    fill_block_in(&in, "b-x", ident, pref, 20u, 29u, 10u, 1u, 0u, 0u, 0, payload, sizeof payload);
    CHECK(kv_reg_insert(&g_reg, &c, &in, err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "b-base", out, sizeof out, &out_len, err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_write_inplace(&g_reg, &c, "b-base", data, sizeof data, err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_pin_live(&g_reg, &c, "b-base", err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_unpin_live(&g_reg, &c, "b-base", err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_add_durable_ref(&g_reg, &c, "b-base", err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_release_durable_ref(&g_reg, &c, "b-base", err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_drop_block(&g_reg, &c, "b-base", err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_evict_to_budget(&g_reg, 0u, &ev, &fr, err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_cow_fork_tail(&g_reg, &c, "b-base", "b-y", 10u, pref, tokens, positions, 2u, got_pref, err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_lend_register(&g_reg, &l1, 20u, 30u, &rid2, err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_lend_return(&g_reg, rid, err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_notify_overlap_write(&g_reg, &l1, 0u, 10u, 1, &dr, &db, err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
    CHECK(kv_reg_lend_release_verified(&g_reg, rid, 1, err) == KV_REG_ERR_GPU_PENDING);
    CHECK(g_lease_mock.acquire_count == g_lease_mock.release_count);
}

static void test_h10_lend_return_overlap(void) {
    KvRegCaller c;
    KvRegBlockIn in;
    uint8_t ident[SHA256_DIGEST];
    uint8_t pref_lo[SHA256_DIGEST];
    uint8_t pref_hi[SHA256_DIGEST];
    uint8_t payload[16];
    uint8_t out[64];
    size_t out_len = 0;
    uint32_t r1 = 0;
    uint32_t r2 = 0;
    uint32_t dr = 0;
    uint32_t db = 0;
    KvLendLayout l1;
    KvLendLayout l2;
    char err[128];

    memset(&l1, 0, sizeof l1);
    l1.tq = 1u;
    l1.tq_split = 2u;
    l1.lend_ctx = 100u;
    l1.kv_split = 4096u;
    memset(&l2, 0, sizeof l2);
    l2.tq = 0u;
    l2.tq_split = 2u;
    l2.lend_ctx = 100u;
    l2.kv_split = 4096u;

    reg_test_reset(4096u);
    mk_caller(&c, "alice", "sess-1", 1);
    memset(ident, 0xE5, sizeof ident);
    memset(pref_lo, 0xF6, sizeof pref_lo);
    memset(pref_hi, 0x07, sizeof pref_hi);
    memset(payload, 0x5A, sizeof payload);

    fill_block_in(&in, "blk-lo", ident, pref_lo, 0u, 99u, 100u, 1u, 0u, 0u, 0, payload, sizeof payload);
    CHECK(kv_reg_insert(&g_reg, &c, &in, err) == KV_REG_OK);
    fill_block_in(&in, "blk-hi", ident, pref_hi, 100u, 199u, 100u, 1u, 0u, 0u, 0, payload, sizeof payload);
    CHECK(kv_reg_insert(&g_reg, &c, &in, err) == KV_REG_OK);

    CHECK(kv_reg_lend_register(&g_reg, &l1, 100u, 200u, &r1, err) == KV_REG_OK);

    // returning the lend never changes block validity.
    CHECK(kv_reg_lend_return(&g_reg, r1, err) == KV_REG_OK);
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "blk-hi", out, sizeof out, &out_len, err) == KV_REG_OK);
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "blk-lo", out, sizeof out, &out_len, err) == KV_REG_OK);

    // bounded write disjoint from the lend range: nothing marked dirty.
    dr = 0u;
    db = 0u;
    CHECK(kv_reg_notify_overlap_write(&g_reg, &l1, 0u, 100u, 1, &dr, &db, err) == KV_REG_OK);
    CHECK(dr == 0u && db == 0u);
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "blk-hi", out, sizeof out, &out_len, err) == KV_REG_OK);

    // same positions under a different layout: no overlap accounted.
    dr = 0u;
    db = 0u;
    CHECK(kv_reg_notify_overlap_write(&g_reg, &l2, 100u, 200u, 1, &dr, &db, err) == KV_REG_OK);
    CHECK(dr == 0u && db == 0u);

    // bounded write overlapping the lend: range and touched block go dirty.
    dr = 0u;
    db = 0u;
    CHECK(kv_reg_notify_overlap_write(&g_reg, &l1, 120u, 160u, 1, &dr, &db, err) == KV_REG_OK);
    CHECK(dr == 1u && db == 1u);
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "blk-hi", out, sizeof out, &out_len, err) == KV_REG_ERR_DIRTY);
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "blk-lo", out, sizeof out, &out_len, err) == KV_REG_OK);

    // release without verified rebuild is refused; verified release succeeds.
    CHECK(kv_reg_lend_release_verified(&g_reg, r1, 0, err) == KV_REG_ERR_ARG);
    CHECK(kv_reg_lend_release_verified(&g_reg, r1, 1, err) == KV_REG_OK);

    // r2 cannot be released while still outstanding, verified or not.
    CHECK(kv_reg_lend_register(&g_reg, &l1, 0u, 100u, &r2, err) == KV_REG_OK);
    CHECK(kv_reg_lend_release_verified(&g_reg, r2, 1, err) == KV_REG_ERR_ARG);

    // conservative unbounded write: active lend + touched block go dirty.
    dr = 0u;
    db = 0u;
    CHECK(kv_reg_notify_overlap_write(&g_reg, &l1, 0u, 100u, 0, &dr, &db, err) == KV_REG_OK);
    CHECK(dr >= 1u && db >= 1u);
    CHECK(kv_reg_open_read(&g_reg, &c, "alice", "blk-lo", out, sizeof out, &out_len, err) == KV_REG_ERR_DIRTY);

    // return then verified release closes the lend cleanly.
    CHECK(kv_reg_lend_return(&g_reg, r2, err) == KV_REG_OK);
    CHECK(kv_reg_lend_release_verified(&g_reg, r2, 1, err) == KV_REG_OK);
}

int main(void) {
    test_status_str();
    test_h2_auth_and_isolation();
    test_h6_refcounts_and_cow();
    test_h5_lru_eviction_pressure();
    test_h8_lease_and_gpu_pending();
    test_h10_lend_return_overlap();
    printf("kvcache_registry_test: %d check(s) failed\n", g_fails);
    return g_fails ? 1 : 0;
}
