/*
 * time_travel_test.c - Portable C99 host tests for PR-17 (P2-08 Time Travel)
 * integrated against the real KvReg registry.
 */
#include <stdio.h>
#include <string.h>

#include "time_travel.h"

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

static KvReg g_reg;
static TtStore g_tt;

typedef struct MockOpsCtx {
    int gpu_pending;
    uint32_t freed_calls;
} MockOpsCtx;

static MockOpsCtx g_ops_ctx;

static int mock_acquire(void* ctx) { (void)ctx; return 0; }
static void mock_release(void* ctx) { (void)ctx; }
static int mock_gpu_pending(void* ctx) { return ((MockOpsCtx*)ctx)->gpu_pending; }
static void mock_on_free(void* ctx, const char* id, uint64_t bytes)
{
    (void)id;
    (void)bytes;
    ((MockOpsCtx*)ctx)->freed_calls++;
}

static KvRegCaller make_caller(const char* principal, const char* session, int auth)
{
    KvRegCaller c;
    memset(&c, 0, sizeof(c));
    snprintf(c.principal, sizeof(c.principal), "%s", principal);
    snprintf(c.session, sizeof(c.session), "%s", session);
    c.authenticated = auth;
    return c;
}

static TtModelVersion make_ver(const char* mid, uint32_t crc)
{
    TtModelVersion v;
    memset(&v, 0, sizeof(v));
    snprintf(v.model_id, sizeof(v.model_id), "%s", mid);
    snprintf(v.tokenizer_id, sizeof(v.tokenizer_id), "qwen3-tok-v1");
    snprintf(v.arch, sizeof(v.arch), "PMQ5");
    v.weights_crc32 = crc;
    v.quant_mode = 4u;
    return v;
}

static TtSamplerState make_sampler(uint64_t seed, uint32_t pos)
{
    TtSamplerState s;
    memset(&s, 0, sizeof(s));
    s.rng_seed = seed;
    s.step_index = 4u;
    s.temperature = 0.7f;
    s.top_p = 0.9f;
    s.top_k = 40u;
    s.prompt_pos = pos;
    s.trace_tokens[0] = 101u;
    s.trace_tokens[1] = 202u;
    s.trace_len = 2u;
    return s;
}

static int insert_kv_block(const KvRegCaller* caller, const char* id,
                           uint32_t pos_first, uint32_t pos_last,
                           uint32_t bpp, uint8_t fill_byte)
{
    KvRegBlockIn in;
    static uint8_t payload[256];
    static uint8_t id_sha[SHA256_DIGEST];
    static uint8_t pre_sha[SHA256_DIGEST];
    char err[128];

    memset(&in, 0, sizeof(in));
    memset(payload, fill_byte, sizeof(payload));
    sha256(id, strlen(id), id_sha);
    memset(pre_sha, 0x22, sizeof(pre_sha));
    uint32_t valid_len = pos_last - pos_first + 1u;
    uint64_t bytes = (uint64_t)valid_len * (uint64_t)bpp;
    in.block_id = id;
    in.identity_sha = id_sha;
    in.prefix_id_sha = pre_sha;
    in.layer = 0u;
    in.pos_first = pos_first;
    in.pos_last = pos_last;
    in.valid_len = valid_len;
    in.bytes_per_pos = bpp;
    in.bytes = bytes;
    in.is_private = 1u;
    in.payload = payload;
    in.payload_len = (size_t)bytes;
    return kv_reg_insert(&g_reg, caller, &in, err);
}

static void init_env(uint64_t budget)
{
    KvRegLeaseOps lease;
    KvRegFreeOps free_ops;
    memset(&g_ops_ctx, 0, sizeof(g_ops_ctx));
    lease.ctx = &g_ops_ctx;
    lease.acquire = mock_acquire;
    lease.release = mock_release;
    lease.gpu_pending = mock_gpu_pending;
    free_ops.ctx = &g_ops_ctx;
    free_ops.on_free = mock_on_free;
    CHECK(kv_reg_init(&g_reg, budget, &lease, &free_ops) == KV_REG_OK);
    CHECK(tt_init(&g_tt, &g_reg) == TT_OK);
}

static void test_pin_rollback_and_version_compat(void)
{
    KvRegCaller alice = make_caller("alice", "s1", 1);
    KvRegCaller bob = make_caller("bob", "s2", 1);
    TtModelVersion v1 = make_ver("qwen-9b", 0x11223344u);
    TtModelVersion v2 = make_ver("qwen-9b", 0x99999999u);
    TtSamplerState sp = make_sampler(42u, 10u);
    uint8_t rec_sha[SHA256_DIGEST];
    const char* bad_blocks[2] = { "b1", "missing_blk" };
    const char* good_blocks[1] = { "b1" };
    TtCreateReq req;
    TtSnapshot out;
    uint64_t sid = 0u;
    char err[128];
    const char* unk = tt_status_str(-99);

    for (int code = 0; code >= -7; code--) {
        CHECK(strcmp(tt_status_str(code), unk) != 0);
    }

    init_env(4096u);
    memset(rec_sha, 0x33, sizeof(rec_sha));
    CHECK(insert_kv_block(&alice, "b1", 0u, 3u, 16u, 0xA1u) == KV_REG_OK);

    /* Atomic rollback: b1 pinned, missing_blk fails -> b1 durable_refs returns to 0! */
    memset(&req, 0, sizeof(req));
    req.label = "snap0";
    req.version = &v1;
    req.sampler = &sp;
    req.recurrent_state_sha = rec_sha;
    req.block_ids = bad_blocks;
    req.block_count = 2u;
    CHECK(tt_create_snapshot(&g_tt, &alice, &req, 100u, &sid, err) == TT_ERR_KV);
    CHECK(kv_reg_block_is_pinned(&g_reg, "b1") == 0);
    CHECK(g_tt.active_count == 0u);

    /* Successful snapshot pins b1 against write-inplace (immutable) and defers physical free on eviction. */
    req.block_ids = good_blocks;
    req.block_count = 1u;
    CHECK(tt_create_snapshot(&g_tt, &alice, &req, 200u, &sid, err) == TT_OK);
    CHECK(kv_reg_block_is_pinned(&g_reg, "b1") == 1);
    {
        uint8_t patch[4] = { 1u, 2u, 3u, 4u };
        uint32_t evicted = 0u, freed = 0u;
        CHECK(kv_reg_write_inplace(&g_reg, &alice, "b1", patch, 4u, err) == KV_REG_ERR_IMMUTABLE);
        CHECK(kv_reg_evict_to_budget(&g_reg, 0u, &evicted, &freed, err) == KV_REG_OK);
        CHECK(evicted == 1u && freed == 0u && g_ops_ctx.freed_calls == 0u);
        CHECK(kv_reg_block_is_pinned(&g_reg, "b1") == 1);
    }

    /* GPU pending stops snapshot creation before mutating, without clobbering sid. */
    g_ops_ctx.gpu_pending = 1;
    {
        uint64_t sid_fail = 999u;
        CHECK(tt_create_snapshot(&g_tt, &alice, &req, 210u, &sid_fail, err) == TT_ERR_KV);
        CHECK(sid_fail == 0u);
    }
    g_ops_ctx.gpu_pending = 0;

    /* Version mismatch refuses restore with TT_ERR_INCOMPAT and zeros out_snap. */
    memset(&out, 0xAA, sizeof(out));
    CHECK(tt_restore_snapshot(&g_tt, &alice, sid, &v2, &out, err) == TT_ERR_INCOMPAT);
    CHECK(out.active == 0 && out.owner[0] == '\0');

    /* Cross-user restore denied identically to not-found + zeroes out_snap. */
    memset(&out, 0xAA, sizeof(out));
    CHECK(tt_restore_snapshot(&g_tt, &bob, sid, &v1, &out, err) == TT_ERR_NOT_FOUND);
    CHECK(out.active == 0 && out.owner[0] == '\0');

    /* Valid restore preserves sampler trace and recurrent digest. */
    CHECK(tt_restore_snapshot(&g_tt, &alice, sid, &v1, &out, err) == TT_OK);
    CHECK(out.sampler.rng_seed == 42u && out.sampler.trace_tokens[1] == 202u);

    /* Deleting the snapshot releases durable_refs and triggers deferred physical free. */
    CHECK(tt_delete_snapshot(&g_tt, &alice, sid, 1, 220u, err) == TT_OK);
    CHECK(g_ops_ctx.freed_calls == 1u);
}

static void test_cow_branching_and_delete_release(void)
{
    KvRegCaller alice = make_caller("alice", "s1", 1);
    TtModelVersion v1 = make_ver("qwen-9b", 0x11223344u);
    TtSamplerState sp_parent = make_sampler(7u, 5u);
    TtSamplerState sp_child = make_sampler(99u, 3u);
    uint8_t rec_sha[SHA256_DIGEST], par_pref[SHA256_DIGEST];
    const char* blocks[2] = { "sys_blk", "tail_blk" };
    uint32_t tok_ids[3] = { 11u, 12u, 13u };
    uint32_t pos_arr[3] = { 0u, 1u, 2u };
    TtCreateReq creq;
    TtBranchReq breq;
    TtSnapshot snap_restored;
    uint64_t sid_parent = 0u, sid_child = 0u;
    uint64_t list_ids[8];
    size_t list_n = 0u;
    char err[128];

    init_env(4096u);
    memset(rec_sha, 0x44, sizeof(rec_sha));
    memset(par_pref, 0x22, sizeof(par_pref));
    CHECK(insert_kv_block(&alice, "sys_blk", 0u, 3u, 16u, 0x11u) == KV_REG_OK);
    CHECK(insert_kv_block(&alice, "tail_blk", 0u, 4u, 16u, 0x22u) == KV_REG_OK);

    memset(&creq, 0, sizeof(creq));
    creq.label = "root";
    creq.version = &v1;
    creq.sampler = &sp_parent;
    creq.recurrent_state_sha = rec_sha;
    creq.block_ids = blocks;
    creq.block_count = 2u;
    CHECK(tt_create_snapshot(&g_tt, &alice, &creq, 100u, &sid_parent, err) == TT_OK);

    /* Branch at fork_pos=3 on tail_blk -> new COW block "fork_tail" pinned with sys_blk. */
    memset(&breq, 0, sizeof(breq));
    breq.parent_snap_id = sid_parent;
    breq.branch_label = "branch_a";
    breq.replace_block_index = 1u;
    breq.new_block_id = "fork_tail";
    breq.fork_pos = 3u;
    breq.parent_prefix_sha = par_pref;
    breq.token_ids = tok_ids;
    breq.positions = pos_arr;
    breq.token_count = 3u;
    breq.new_sampler = &sp_child;
    CHECK(tt_branch_snapshot(&g_tt, &alice, &breq, &v1, 200u, &sid_child, err) == TT_OK);
    CHECK(sid_child != sid_parent);
    CHECK(kv_reg_block_is_pinned(&g_reg, "fork_tail") == 1);

    /* Rewind: parent snapshot stays completely intact. */
    CHECK(tt_restore_snapshot(&g_tt, &alice, sid_parent, &v1, &snap_restored, err) == TT_OK);
    CHECK(strcmp(snap_restored.block_ids[1], "tail_blk") == 0);
    CHECK(snap_restored.sampler.rng_seed == 7u);

    CHECK(tt_restore_snapshot(&g_tt, &alice, sid_child, &v1, &snap_restored, err) == TT_OK);
    CHECK(strcmp(snap_restored.block_ids[0], "sys_blk") == 0);
    CHECK(strcmp(snap_restored.block_ids[1], "fork_tail") == 0);
    CHECK(snap_restored.parent_id == sid_parent);
    CHECK(snap_restored.sampler.rng_seed == 99u);

    /* Cannot delete parent while child exists if refuse_if_parent != 0. */
    CHECK(tt_delete_snapshot(&g_tt, &alice, sid_parent, 1, 250u, err) == TT_ERR_HAS_CHILDREN);
    CHECK(tt_delete_snapshot(&g_tt, &alice, sid_child, 1, 260u, err) == TT_OK);
    /* fork_tail now unpinned and immediately freed; sys_blk still pinned (drop defers on_free!). */
    CHECK(kv_reg_drop_block(&g_reg, &alice, "fork_tail", err) == KV_REG_OK);
    CHECK(g_ops_ctx.freed_calls == 1u);
    CHECK(kv_reg_drop_block(&g_reg, &alice, "sys_blk", err) == KV_REG_OK);
    CHECK(g_ops_ctx.freed_calls == 1u); /* still pinned by sid_parent! */

    /* Delete parent -> releases sys_blk deferred physical free (1->2), then drop tail_blk (2->3). */
    CHECK(tt_delete_snapshot(&g_tt, &alice, sid_parent, 1, 270u, err) == TT_OK);
    CHECK(g_ops_ctx.freed_calls == 2u);
    CHECK(kv_reg_drop_block(&g_reg, &alice, "tail_blk", err) == KV_REG_OK);
    CHECK(g_ops_ctx.freed_calls == 3u);
    CHECK(tt_list_principal(&g_tt, &alice, list_ids, 8u, &list_n) == TT_OK && list_n == 0u);
}

int main(void)
{
    printf("== time_travel_test ==\n");
    test_pin_rollback_and_version_compat();
    printf("group 1: durable pins/rollback/version compat\n");
    test_cow_branching_and_delete_release();
    printf("group 2: COW branching/rewind/delete release\n");
    printf("checks=%d failed=%d\n", g_checks, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
