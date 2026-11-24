// real-sized payloads, ownership and bounded L1 allocation over the real registry.
#include "kvcache_registry.h"
#include "time_travel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)
static KvReg reg;
static TtStore snapshots;
static struct { int acquired, released, pending, allocs, frees, fail_alloc, nonzero_free; size_t live, peak; } ctx;
static uint8_t identity[32] = {1}, prefix[32] = {2};
static KvRegCaller alice = {"alice", "chat", 1}, bob = {"bob", "chat", 1};
static uint32_t tokens[4096], positions[4096];
static int acquire(void* c) { (void)c; ctx.acquired++; return 0; }
static void release(void* c) { (void)c; ctx.released++; }
static int pending(void* c) { (void)c; return ctx.pending; }
static void* allocate(void* c, size_t n) {
    void* p; (void)c; ctx.allocs++;
    if (ctx.fail_alloc) return NULL;
    p = malloc(n);
    if (p) { ctx.live += n; if (ctx.live > ctx.peak) ctx.peak = ctx.live; memset(p, 0xCD, n); }
    return p;
}
static void dispose(void* c, void* p, size_t n) {
    (void)c;
    for (size_t i = 0; i < n; i++) if (((uint8_t*)p)[i]) { ctx.nonzero_free++; break; }
    ctx.frees++; CHECK(ctx.live >= n); ctx.live -= n; free(p);
}
static KvRegStorageOps storage = {NULL, allocate, dispose};
static void setup(uint64_t logical, uint64_t l1, size_t cap) {
    KvRegLeaseOps lease = {NULL, acquire, release, pending};
    CHECK(ctx.live == 0);
    memset(&ctx, 0, sizeof ctx);
    CHECK(!kv_reg_init(&reg, logical, &lease, NULL));
    CHECK(!kv_reg_set_storage(&reg, &storage, l1, cap, NULL));
}
static KvRegBlockIn block(const char* id, uint8_t* data, size_t n, uint32_t bpp, uint32_t refs) {
    KvRegBlockIn in; memset(&in, 0, sizeof in);
    in.block_id = id; in.identity_sha = identity; in.prefix_id_sha = prefix;
    in.valid_len = bpp ? (uint32_t)(n/bpp) : 4096; in.pos_last = in.valid_len-1;
    in.bytes_per_pos = bpp; in.bytes = n; in.payload = data; in.payload_len = n;
    in.initial_durable_refs = refs; in.is_private = refs == 0;
    return in;
}
static void read_equal(const char* id, const uint8_t* expected, size_t n, uint8_t* out, size_t cap) {
    size_t got = 99;
    CHECK(!kv_reg_open_read(&reg, &alice, "alice", id, out, cap, &got, NULL));
    CHECK(got == n && !memcmp(out, expected, n));
}
static void real_tq_size_and_deferred_release(uint8_t* data, uint8_t* out, size_t n) {
    KvRegBlockIn in; size_t got; uint32_t ev, fr;
    setup(2*n, n, n); memset(data, 0x31, n);
    in = block("tq", data, n, 0, 1);
    CHECK(!kv_reg_insert(&reg, &alice, &in, NULL));
    CHECK(reg.payload_used_bytes == n && ctx.allocs == 1 && ctx.live == n);
    CHECK(kv_reg_set_storage(&reg, &storage, 2*n, n, NULL) == KV_REG_ERR_IMMUTABLE);
    read_equal("tq", data, n, out, n);
    data[0] = 0x99;
    CHECK(!kv_reg_open_read(&reg, &alice, "alice", "tq", out, n, &got, NULL));
    CHECK(out[0] == 0x31); // input ownership was copied, never borrowed
    memset(out, 0x5A, n); got = 99;
    CHECK(kv_reg_open_read(&reg, &bob, "bob", "tq", out, n, &got, NULL) == KV_REG_ERR_AUTH);
    CHECK(got == 0 && out[0] == 0x5A && out[n-1] == 0x5A);
    CHECK(kv_reg_cow_fork_tail(&reg, &alice, "tq", "opaque-child", 2048, prefix,
                               tokens, positions, 2048, identity, NULL) == KV_REG_ERR_COW_SPLIT);
    CHECK(!kv_reg_evict_to_budget(&reg, 0, &ev, &fr, NULL));
    CHECK(reg.used_bytes == 0 && reg.payload_used_bytes == n && ctx.frees == 0);
    in.block_id = "next";
    CHECK(kv_reg_insert(&reg, &alice, &in, NULL) == KV_REG_ERR_BUDGET);
    CHECK(ctx.allocs == 1);
    CHECK(!kv_reg_release_durable_ref(&reg, &alice, "tq", NULL));
    CHECK(ctx.frees == 1 && reg.payload_used_bytes == 0 && ctx.live == 0);
    in.initial_durable_refs = 0;
    CHECK(!kv_reg_insert(&reg, &alice, &in, NULL));
    CHECK(!kv_reg_drop_block(&reg, &alice, "next", NULL));
    CHECK(ctx.live == 0 && ctx.nonzero_free == 0 && ctx.frees == 2);
    CHECK(ctx.acquired == ctx.released);
}
static void allocation_failure_preserves_previous(uint8_t* data, uint8_t* out, size_t n) {
    KvRegBlockIn in;
    setup(n, 2*n, n); memset(data, 0x41, n);
    in = block("before", data, n, 0, 0);
    CHECK(!kv_reg_insert(&reg, &alice, &in, NULL));
    ctx.fail_alloc = 1; in.block_id = "after";
    CHECK(kv_reg_insert(&reg, &alice, &in, NULL) == KV_REG_ERR_BUDGET);
    CHECK(reg.used_bytes == n && reg.payload_used_bytes == n && ctx.frees == 0);
    read_equal("before", data, n, out, n);
    ctx.pending = 1;
    CHECK(kv_reg_set_storage(&reg, &storage, 2*n, n, NULL) == KV_REG_ERR_GPU_PENDING);
    CHECK(kv_reg_write_inplace(&reg, &alice, "before", data, n, NULL) == KV_REG_ERR_GPU_PENDING);
    CHECK(ctx.live == n && ctx.frees == 0);
    ctx.pending = 0; ctx.fail_alloc = 0;
    CHECK(!kv_reg_drop_block(&reg, &alice, "before", NULL));
    CHECK(ctx.live == 0 && ctx.nonzero_free == 0 && ctx.acquired == ctx.released);
}
static void replacement_allocation_failure_is_atomic(uint8_t* data, uint8_t* out) {
    size_t n = 8192;
    setup(65536, 49152, 32768); memset(data, 0x51, 32768);
    KvRegBlockIn in = block("private", data, n, 0, 0);
    CHECK(!kv_reg_insert(&reg, &alice, &in, NULL));
    ctx.fail_alloc = 1;
    CHECK(kv_reg_write_inplace(&reg, &alice, "private", data, 2*n, NULL) == KV_REG_ERR_BUDGET);
    CHECK(ctx.live == n && reg.payload_used_bytes == n && ctx.frees == 0);
    read_equal("private", data, n, out, 32768);
    ctx.fail_alloc = 0;
    CHECK(!kv_reg_write_inplace(&reg, &alice, "private", data, 2*n, NULL));
    CHECK(ctx.peak == 3*n && ctx.live == 2*n && ctx.frees == 1);
    read_equal("private", data, 2*n, out, 32768);
    CHECK(!kv_reg_drop_block(&reg, &alice, "private", NULL));
    CHECK(!ctx.live && !reg.payload_used_bytes && !ctx.nonzero_free);
}
static void external_cow_and_peak_budget(uint8_t* data, uint8_t* out) {
    const size_t n = 16384; uint8_t new_prefix[32];
    setup(65536, 32768, 32768); memset(data, 0x21, 32768);
    KvRegBlockIn in = block("parent", data, n, 4, 1);
    CHECK(!kv_reg_insert(&reg, &alice, &in, NULL));
    CHECK(!kv_reg_cow_fork_tail(&reg, &alice, "parent", "child", 2048, prefix,
                                tokens, positions, 2048, new_prefix, NULL));
    CHECK(reg.payload_used_bytes == 24576 && ctx.peak == 24576);
    read_equal("child", data, 8192, out, 32768);
    memset(data, 0x44, 32768);
    CHECK(!kv_reg_write_inplace(&reg, &alice, "child", data, 8192, NULL));
    CHECK(ctx.allocs == 2); read_equal("child", data, 8192, out, 32768);
    CHECK(kv_reg_write_inplace(&reg, &alice, "child", data, 20000, NULL) == KV_REG_ERR_BUDGET);
    CHECK(ctx.allocs == 2 && reg.payload_used_bytes == 24576);
    read_equal("child", data, 8192, out, 32768);
    CHECK(!kv_reg_write_inplace(&reg, &alice, "child", data, 8, NULL));
    CHECK(reg.payload_used_bytes == n && ctx.frees == 1);
    read_equal("child", data, 8, out, 32768);
    memset(data, 0x21, n); read_equal("parent", data, n, out, 32768);
    CHECK(!kv_reg_drop_block(&reg, &alice, "child", NULL));
    CHECK(!kv_reg_release_durable_ref(&reg, &alice, "parent", NULL));
    CHECK(!kv_reg_drop_block(&reg, &alice, "parent", NULL));
    CHECK(ctx.live == 0 && ctx.nonzero_free == 0 && ctx.acquired == ctx.released);
}
static void full_registry_releases_unpublished_allocation(uint8_t* data, size_t n) {
    char id[32]; uint32_t dropped, freed;
    setup(2*n, 2*n, n);
    for (unsigned i = 0; i < KV_REG_MAX_BLOCKS; i++) {
        snprintf(id, sizeof id, "slot-%u", i);
        KvRegBlockIn in = block(id, data, 1, 1, 0);
        CHECK(!kv_reg_insert(&reg, &alice, &in, NULL));
    }
    KvRegBlockIn in = block("overflow", data, n, 0, 0);
    CHECK(kv_reg_insert(&reg, &alice, &in, NULL) == KV_REG_ERR_FULL);
    CHECK(ctx.allocs == 1 && ctx.frees == 1 && ctx.live == 0 && reg.payload_used_bytes == 0);
    CHECK(reg.used_bytes == KV_REG_MAX_BLOCKS);
    CHECK(!kv_reg_delete_principal(&reg, &alice, "alice", &dropped, &freed, NULL));
    CHECK(dropped == KV_REG_MAX_BLOCKS && ctx.nonzero_free == 0);
}
static void snapshot_reference_owns_real_payload(uint8_t* data, uint8_t* out, size_t n) {
    TtModelVersion version = {"model", "tokenizer", "PMQ5", 123, 1};
    TtSamplerState sampler = {0}; TtSnapshot restored; TtCreateReq req = {0};
    uint64_t id = 0; const char* ids[] = {"real-body"};
    setup(2*n, 2*n, n); memset(data, 0x71, n);
    KvRegBlockIn in = block("real-body", data, n, 0, 0);
    CHECK(!kv_reg_insert(&reg, &alice, &in, NULL));
    CHECK(!tt_init(&snapshots, &reg));
    sampler.rng_seed = 17; sampler.top_p = 1; sampler.prompt_pos = 4096;
    req.label = "large-body"; req.version = &version; req.sampler = &sampler;
    req.recurrent_state_sha = identity; req.block_ids = ids; req.block_count = 1;
    CHECK(!tt_create_snapshot(&snapshots, &alice, &req, 1, &id, NULL));
    CHECK(!tt_restore_snapshot(&snapshots, &alice, id, &version, &restored, NULL));
    CHECK(restored.sampler.rng_seed == 17 && restored.block_count == 1);
    CHECK(tt_restore_snapshot(&snapshots, &bob, id, &version, &restored, NULL) != TT_OK);
    CHECK(kv_reg_write_inplace(&reg, &alice, "real-body", data, n, NULL) == KV_REG_ERR_IMMUTABLE);
    read_equal("real-body", data, n, out, n);
    CHECK(!tt_delete_snapshot(&snapshots, &alice, id, 1, 2, NULL));
    CHECK(ctx.live == n && ctx.frees == 0);
    CHECK(!kv_reg_drop_block(&reg, &alice, "real-body", NULL));
    CHECK(!ctx.live && ctx.frees == 1 && !ctx.nonzero_free);
}
int main(void) {
    KvLayerLayout layout = {0}; uint64_t body = 0;
    layout.version = 1; layout.family = KV_LAYOUT_TQ4; layout.kv_dtype = KV_DTYPE_TQ4;
    layout.kv_format = KV_FORMAT_TQ_TABLE; layout.n_heads = 16; layout.n_kv = 4; layout.head_dim = 256;
    layout.tq_block_pos = 8192; layout.tq_sides = 2; layout.tq_table_bytes = 160;
    CHECK(!kv_block_expected_body_len(&layout, KV_LAYER_FULL, 8192, &body, NULL));
    CHECK(body == 8650912);
    uint8_t* data = malloc((size_t)body); uint8_t* out = malloc((size_t)body);
    if (!data || !out) { free(data); free(out); return 2; }
    for (unsigned i = 0; i < 4096; i++) { tokens[i] = i+1; positions[i] = i; }
    real_tq_size_and_deferred_release(data, out, (size_t)body);
    allocation_failure_preserves_previous(data, out, (size_t)body);
    replacement_allocation_failure_is_atomic(data, out);
    external_cow_and_peak_budget(data, out);
    full_registry_releases_unpublished_allocation(data, (size_t)body);
    snapshot_reference_owns_real_payload(data, out, (size_t)body);
    free(data); free(out);
    printf("%d checks, %d failed; real TQ body %llu bytes\n", checks, failed, (unsigned long long)body);
    return failed != 0;
}
