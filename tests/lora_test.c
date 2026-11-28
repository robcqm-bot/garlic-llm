// Host tests for chat/lora.c (LoRA manifests, compatibility, staging; arena, activation, plan, delta) and
// chat/sha256.c.
// Build and run: gcc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -I chat tests/lora_test.c chat/lora.c chat/sha256.c chat/api_proto.c -o build/lora_test && build/lora_test
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lora.h"
#include "sha256.h"

static int fails, checks;
#define CHECK(c)                                                              \
    do {                                                                      \
        checks++;                                                             \
        if (!(c)) {                                                           \
            fails++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);               \
        }                                                                     \
    } while (0)

// the model Garlic loads (the real dims of chat/assets_9b/model.idx)
static LoraModelInfo model(void) {
    LoraModelInfo m;
    strcpy(m.arch, "PMQ5");
    m.layers = 32;
    m.hidden = 4096;
    m.inter = 12288;
    m.heads = 16;
    m.kv_heads = 4;
    m.head_dim = 256;
    m.vocab = 248070;
    m.rope_dim = 128;
    return m;
}

static int contains(const char* hay, const char* needle) { return strstr(hay, needle) != NULL; }

static const char* hex64a = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

// a manifest JSON for parsing tests (a syntactically valid sha of 'a's; staging tests stamp their own)
static char manifest_json[2048];

static const char* manifest(int rank) {
    snprintf(manifest_json, sizeof(manifest_json),
             "{\"name\":\"test\",\"base\":\"Qwen/Qwen3.5-9B\","
             "\"fingerprint\":{\"arch\":\"PMQ5\",\"layers\":32,\"hidden\":4096,\"inter\":12288,\"heads\":16,"
             "\"kv_heads\":4,\"head_dim\":256,\"vocab\":248070,\"rope_dim\":128},"
             "\"tokenizer\":\"Qwen/Qwen3.5-9B\",\"chat_template\":\"qwen3.5\","
             "\"targets\":[{\"module\":\"wgu\",\"row0\":0,\"row1\":24576,\"rank\":%d},"
             "{\"module\":\"wqkv\",\"row0\":0,\"row1\":6144,\"rank\":%d}],"
             "\"size_bytes\":1024,\"sha256\":\"%s\"}",
             rank, rank, hex64a);
    return manifest_json;
}

static void test_sha256(void) {
    uint8_t d[SHA256_DIGEST];
    char hex[65];
    // the standard vectors (FIPS 180-4 examples)
    sha256("", 0, d);
    sha256_hex(d, hex);
    CHECK(!strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    sha256("abc", 3, d);
    sha256_hex(d, hex);
    CHECK(!strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    // the buffering around block edges: a one-shot digest must equal the same bytes fed in odd-sized pieces
    char big[200];
    memset(big, 'x', sizeof(big));
    uint8_t d2[SHA256_DIGEST];
    sha256(big, sizeof(big), d);
    Sha256 s;
    sha256_init(&s);
    sha256_update(&s, big, 55);      // (55: the first pad lands exactly at the block boundary)
    sha256_update(&s, big + 55, 64); // (a whole block after a partial one)
    sha256_update(&s, big + 119, sizeof(big) - 119);
    sha256_final(&s, d2);
    CHECK(!memcmp(d, d2, SHA256_DIGEST));
    // and across the second boundary, where padding needs a fresh block of its own
    sha256(big, 119, d);
    sha256_init(&s);
    sha256_update(&s, big, 118);
    sha256_update(&s, big + 118, 1);
    sha256_final(&s, d2);
    CHECK(!memcmp(d, d2, SHA256_DIGEST));
}

static void test_manifest(void) {
    LoraManifest m;
    JNode pool[API_MAX_NODES];
    CHECK(lora_manifest_parse(&m, manifest(16), strlen(manifest(16)), pool, API_MAX_NODES) == 0);
    CHECK(!strcmp(m.name, "test") && !strcmp(m.base, "Qwen/Qwen3.5-9B"));
    CHECK(m.fingerprint.layers == 32 && m.fingerprint.hidden == 4096 && m.fingerprint.vocab == 248070);
    CHECK(m.ntargets == 2 && !strcmp(m.target[0].module, "wgu") && m.target[1].row1 == 6144);
    CHECK(m.size_bytes == 1024 && strlen(m.sha256) == 64);

    // broken manifests, each refused with a reason
    const char* bad[] = {
        "not json at all",
        "{\"name\":\"x\"}",
        "{\"name\":\"x\",\"base\":\"b\",\"tokenizer\":\"t\",\"chat_template\":\"c\",\"size_bytes\":-1,"
        "\"sha256\":\"\",\"fingerprint\":{},\"targets\":[]}",
        "{\"name\":\"x\",\"base\":\"b\",\"tokenizer\":\"t\",\"chat_template\":\"c\",\"size_bytes\":10,"
        "\"sha256\":\"ZZ\",\"fingerprint\":{},\"targets\":[]}",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(lora_manifest_parse(&m, bad[i], strlen(bad[i]), pool, API_MAX_NODES) == -1 && m.error[0]);

    // a module Garlic does not materialize, a rank over the ceiling, and rows that do not make sense
    char lmhead[2048];
    snprintf(lmhead, sizeof(lmhead),
             "{\"name\":\"x\",\"base\":\"b\",\"tokenizer\":\"t\",\"chat_template\":\"c\",\"size_bytes\":10,"
             "\"sha256\":\"%s\",\"fingerprint\":{\"arch\":\"PMQ5\",\"layers\":32,\"hidden\":4096,\"inter\":12288,"
             "\"heads\":16,\"kv_heads\":4,\"head_dim\":256,\"vocab\":248070,\"rope_dim\":128},"
             "\"targets\":[{\"module\":\"lm_head\",\"row0\":0,\"row1\":1,\"rank\":1}]}",
             hex64a);
    CHECK(lora_manifest_parse(&m, lmhead, strlen(lmhead), pool, API_MAX_NODES) == -1 && contains(m.error, "not one Garlic"));
    CHECK(lora_manifest_parse(&m, manifest(65), strlen(manifest(65)), pool, API_MAX_NODES) == -1 && contains(m.error, "out of range"));
    CHECK(lora_manifest_parse(&m, manifest(0), strlen(manifest(0)), pool, API_MAX_NODES) == -1 && contains(m.error, "out of range"));
    char rows[2048];
    snprintf(rows, sizeof(rows),
             "{\"name\":\"x\",\"base\":\"b\",\"tokenizer\":\"t\",\"chat_template\":\"c\",\"size_bytes\":1024,"
             "\"sha256\":\"%s\",\"fingerprint\":{\"arch\":\"PMQ5\",\"layers\":32,\"hidden\":4096,\"inter\":12288,"
             "\"heads\":16,\"kv_heads\":4,\"head_dim\":256,\"vocab\":248070,\"rope_dim\":128},"
             "\"targets\":[{\"module\":\"wgu\",\"row0\":7000,\"row1\":700,\"rank\":16}]}",
             hex64a);
    CHECK(lora_manifest_parse(&m, rows, strlen(rows), pool, API_MAX_NODES) == -1 && contains(m.error, "out of range"));
}

// ---- staging -------------------------------------------------------------------------------------------------------

static uint64_t alloc_calls, alloc_bytes, alloc_fail_after = (uint64_t)-1;

static void* sim_alloc(void* user, uint64_t bytes) {
    (void)user;
    if (alloc_calls == alloc_fail_after) return NULL;
    alloc_calls++;
    alloc_bytes += bytes;
    return malloc(bytes);   // (the simulated Garlic memory: real bytes, so the copy is checked by ASan)
}

static void sim_free(void* user, void* p, uint64_t bytes) {
    (void)user;
    (void)bytes;
    free(p);
}

// builds a fake .bin (header + 0xA5s), then a manifest JSON that stamps its true size and sha256
static char* stage_json_n(uint64_t bin_len, const char* name, const char* module, int rank, uint32_t layers) {
    static char json[2048];
    uint8_t* bin = malloc(bin_len);
    memset(bin, 0xA5, bin_len);
    memcpy(bin, "LORA", 4);
    uint32_t v = 2, nt = 1, nl = layers;
    memcpy(bin + 4, &v, 4);
    memcpy(bin + 8, &nt, 4);
    memcpy(bin + 12, &nl, 4);
    uint8_t d[SHA256_DIGEST];
    sha256(bin, bin_len, d);
    char hex[65];
    sha256_hex(d, hex);
    free(bin);
    snprintf(json, sizeof(json),
             "{\"name\":\"%s\",\"base\":\"Qwen/Qwen3.5-9B\","
             "\"fingerprint\":{\"arch\":\"PMQ5\",\"layers\":%u,\"hidden\":4096,\"inter\":12288,\"heads\":16,"
             "\"kv_heads\":4,\"head_dim\":256,\"vocab\":248070,\"rope_dim\":128},"
             "\"tokenizer\":\"Qwen/Qwen3.5-9B\",\"chat_template\":\"qwen3.5\","
             "\"targets\":[{\"module\":\"%s\",\"row0\":0,\"row1\":12288,\"rank\":%d}],"
             "\"size_bytes\":%llu,\"sha256\":\"%s\"}",
             name, layers, module, rank, (unsigned long long)bin_len, hex);
    return json;
}

static char* stage_json(uint64_t bin_len, const char* module, int rank, uint32_t layers) {
    return stage_json_n(bin_len, "staged", module, rank, layers);
}

static uint8_t* stage_bin(uint64_t bin_len, uint32_t layers) {
    uint8_t* bin = malloc(bin_len);
    memset(bin, 0xA5, bin_len);
    memcpy(bin, "LORA", 4);
    uint32_t v = 2, nt = 1, nl = layers;
    memcpy(bin + 4, &v, 4);
    memcpy(bin + 8, &nt, 4);
    memcpy(bin + 12, &nl, 4);
    return bin;
}

static void test_staging(void) {
    LoraRegistry reg;
    LoraModelInfo mi = model();
    JNode pool[API_MAX_NODES];
    lora_registry_init(&reg, 4 << 20, sim_alloc, sim_free, NULL);

    // (audit 2026-11-17: the name doubles as a file name and a JSON string, and it arrives from the API or a
    // directory scan -- the strict alphabet is the door, pinned here)
    CHECK(lora_name_ok("mi-lora_v2.1"));
    CHECK(!lora_name_ok("../etc/passwd") && !lora_name_ok("a/b") && !lora_name_ok("a\\b"));
    CHECK(!lora_name_ok(".hidden") && !lora_name_ok("a..b") && !lora_name_ok("") && !lora_name_ok(NULL));
    CHECK(!lora_name_ok("con espacio") && !lora_name_ok("comilla\"x"));

    // a valid adapter becomes READY, the reservation is charged, and the bytes were copied
    uint64_t bin_len = 1024;
    uint8_t* bin = stage_bin(bin_len, 32);
    const char* json = stage_json(bin_len, "wgu", 16, 32);
    alloc_calls = alloc_bytes = 0;
    const LoraEntry* e = lora_stage(&reg, &mi, "staged", json, strlen(json), pool, API_MAX_NODES, bin, bin_len);
    CHECK(e && e->state == LORA_READY && e->reserved == ((bin_len + 255) & ~255ull));
    CHECK(alloc_calls == 1 && alloc_bytes == e->reserved);
    CHECK(e->mem && !memcmp(e->mem, bin, bin_len));
    CHECK(reg.used == e->reserved && reg.n == 1);
    // the same name again is refused without a second reservation
    CHECK(lora_stage(&reg, &mi, "staged", json, strlen(json), pool, API_MAX_NODES, bin, bin_len) == NULL);
    CHECK(reg.used == e->reserved && alloc_calls == 1 && contains(reg.error, "already staged"));
    free(bin);

    // a fingerprint that differs in one field is refused before any memory is touched
    LoraModelInfo other = model();
    other.vocab = 151936;   // (the untrimmed vocab: exactly the "same name, other config" trap)
    uint64_t before = reg.used;
    json = stage_json_n(1024, "other", "wgu", 16, 32);
    uint8_t* obin = stage_bin(1024, 32);
    CHECK(lora_stage(&reg, &other, "other", json, strlen(json), pool, API_MAX_NODES, obin, 1024) == NULL);
    free(obin);
    CHECK(reg.used == before && alloc_calls == 1 && contains(reg.error, "vocab"));

    // a corrupted .bin (the digest no longer matches the manifest) is refused, nothing reserved
    bin = stage_bin(1024, 32);
    bin[500] ^= 0xFF;
    json = stage_json_n(1024, "corrupt", "wgu", 16, 32);
    CHECK(lora_stage(&reg, &mi, "corrupt", json, strlen(json), pool, API_MAX_NODES, bin, 1024) == NULL);
    CHECK(contains(reg.error, "sha256") && reg.used == before);
    // a truncated .bin (the size does not match the manifest) is refused the same way
    json = stage_json_n(1024, "trunc", "wgu", 16, 32);
    CHECK(lora_stage(&reg, &mi, "trunc", json, strlen(json), pool, API_MAX_NODES, bin, 1023) == NULL);
    CHECK(contains(reg.error, "size is not what") && reg.used == before);
    // a wrong version in the header is refused
    bin[5] = 7;
    json = stage_json_n(1024, "ver", "wgu", 16, 32);
    CHECK(lora_stage(&reg, &mi, "ver", json, strlen(json), pool, API_MAX_NODES, bin, 1024) == NULL);
    CHECK(contains(reg.error, "version") && reg.used == before);
    free(bin);

    // the budget: staging more than what is left refuses with the numbers in the reason
    LoraRegistry small;
    lora_registry_init(&small, 512, sim_alloc, sim_free, NULL);
    alloc_calls = alloc_bytes = 0;
    json = stage_json(1024, "wgu", 16, 32);
    uint8_t* sbin = stage_bin(1024, 32);
    CHECK(lora_stage(&small, &mi, "staged", json, strlen(json), pool, API_MAX_NODES, sbin, 1024) == NULL);
    free(sbin);
    CHECK(contains(small.error, "budget has 512 left") && small.used == 0);

    // an allocator that refuses leaves nothing reserved
    LoraRegistry fail;
    lora_registry_init(&fail, 4 << 20, sim_alloc, sim_free, NULL);
    alloc_fail_after = 0;   // (the first call fails)
    alloc_calls = 0;
    const char* sj = stage_json(1024, "wgu", 16, 32);
    CHECK(lora_stage(&fail, &mi, "staged", sj, strlen(sj), pool, API_MAX_NODES, stage_bin(1024, 32),
                     1024) == NULL);
    CHECK(contains(fail.error, "allocator refused") && fail.used == 0 && fail.n == 0);
    alloc_fail_after = (uint64_t)-1;

    // a registry without an allocator (validation-only mode) stages nothing, on purpose
    LoraRegistry va;
    lora_registry_init(&va, 4 << 20, NULL, NULL, NULL);
    const char* sj2 = stage_json(1024, "wgu", 16, 32);
    CHECK(lora_stage(&va, &mi, "staged", sj2, strlen(sj2), pool, API_MAX_NODES, stage_bin(1024, 32),
                     1024) == NULL);
    CHECK(contains(va.error, "no allocator"));
}

// ---- part 2: arena, activation, plan, reference delta ---------------------------------------------------------------

// float -> fp16 for the fixtures (the test values are dyadic halves, so the truncation is exact)
static void put_half(uint8_t* p, float v) {
    uint32_t x;
    memcpy(&x, &v, 4);
    if (v == 0.0f) {
        p[0] = p[1] = 0;
        return;
    }
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t e = (int32_t)((x >> 23) & 0xffu) - 127 + 15;
    uint16_t h = (uint16_t)(sign | ((uint32_t)e << 10) | ((x >> 13) & 0x3ffu));
    p[0] = (uint8_t)(h & 0xff);
    p[1] = (uint8_t)(h >> 8);
}

// the engine the activation tests plan against: 2 full-attention layers, only the tensor indices and shapes the
// fixtures touch. The rows/cols are the view's truth (on the console main.c fills them from the Engine; here the
// fixtures say what small matrices the "model" has), so the numeric tests use tiny honest ones.
static LoraView make_view(uint32_t wgu_rows, uint32_t wgu_cols, uint32_t wdown_rows, uint32_t wdown_cols) {
    static const uint32_t base[3] = {0, 8, 16};   // (8 tensors per layer; only the stride matters to the plan)
    LoraView v;
    memset(&v, 0, sizeof(v));
    v.layers = 2;
    v.layer_base = base;
    v.full_mask = 0x3;   // (both layers full attention: the DeltaNet offsets stay 0 = class absent there)
    static const uint8_t off_full[6] = {6, 7, 5, 0, 4, 0};   // wgu, wdown, wo, -, wqkv, -
    memcpy(v.off_full, off_full, sizeof(off_full));
    uint32_t* idx = v.idx;
    idx[0] = 6;    // wgu
    idx[1] = 7;    // wdown
    idx[2] = 5;    // wo
    idx[3] = UINT32_MAX;   // wout (a full-attention-only view: no DeltaNet matrices)
    idx[4] = 4;    // wqkv
    idx[5] = UINT32_MAX;   // w_in
    uint32_t* rows = v.rows;
    uint32_t* cols = v.cols;
    rows[0] = wgu_rows;
    cols[0] = wgu_cols;
    rows[1] = wdown_rows;
    cols[1] = wdown_cols;
    rows[2] = 4096;
    cols[2] = 4096;
    rows[4] = 10240;   // q|k|v|gate: 6144 + 4096 of gate (the 9B's projection)
    cols[4] = 4096;
    return v;
}

// the 9B-sized view for the plan-binding tests, and the small honest ones for the numeric tests
static LoraView view_full(void) { return make_view(24576, 4096, 4096, 12288); }
static LoraView view_wdown6(void) { return make_view(24576, 4096, 6, 4); }
static LoraView view_wgu8(void) { return make_view(8, 3, 6, 4); }

// one target of a fixture adapter: rows and rank, how many leading layers carry a block, and the matrix's d_in
typedef struct {
    const char* module;
    uint32_t row0, row1;
    int rank;
    uint32_t d_in;
    int nblocks;
} FixtureTarget;

// builds the .bin (A and B all zero; the numeric tests overwrite them) and the manifest that stamps its true size
// and digest; overflow of the static buffers is a test bug, so the callers keep the fixtures small
static char* fixture(const char* name, const FixtureTarget* ts, int nts, uint32_t layers, uint8_t** bin_out,
                     uint64_t* len_out) {
    static uint8_t bin[1 << 20];
    static char json[4096];
    uint64_t off = 16;
    memcpy(bin, "LORA", 4);
    uint32_t v2 = 2, nl = layers;
    memcpy(bin + 4, &v2, 4);
    memcpy(bin + 8, &nts, 4);
    memcpy(bin + 12, &nl, 4);
    char targets[2048] = "";
    for (int t = 0; t < nts; t++) {
        uint64_t block =
            4 + (uint64_t)2 * ts[t].rank * ts[t].d_in + (uint64_t)2 * (ts[t].row1 - ts[t].row0) * ts[t].rank;
        memset(bin + off, 0, 24);
        snprintf((char*)(bin + off), 24, "%s", ts[t].module);
        memcpy(bin + off + 24, &ts[t].row0, 4);
        memcpy(bin + off + 28, &ts[t].row1, 4);
        uint32_t r = (uint32_t)ts[t].rank;
        memcpy(bin + off + 32, &r, 4);
        memcpy(bin + off + 36, &ts[t].nblocks, 4);
        off += 40;
        for (int l = 0; l < ts[t].nblocks; l++) {
            memcpy(bin + off, &l, 4);
            memset(bin + off + 4, 0, (size_t)(block - 4));
            off += block;
        }
        char one[256];
        snprintf(one, sizeof(one), "%s{\"module\":\"%s\",\"row0\":%u,\"row1\":%u,\"rank\":%d}", t ? "," : "",
                 ts[t].module, ts[t].row0, ts[t].row1, ts[t].rank);
        strcat(targets, one);
    }
    uint8_t d[SHA256_DIGEST];
    char hex[65];
    sha256(bin, off, d);
    sha256_hex(d, hex);
    snprintf(json, sizeof(json),
             "{\"name\":\"%s\",\"base\":\"Qwen/Qwen3.5-9B\","
             "\"fingerprint\":{\"arch\":\"PMQ5\",\"layers\":%u,\"hidden\":4096,\"inter\":12288,\"heads\":16,"
             "\"kv_heads\":4,\"head_dim\":256,\"vocab\":248070,\"rope_dim\":128},"
             "\"tokenizer\":\"Qwen/Qwen3.5-9B\",\"chat_template\":\"qwen3.5\","
             "\"targets\":[%s],\"size_bytes\":%llu,\"sha256\":\"%s\"}",
             name, layers, targets, (unsigned long long)off, hex);
    *bin_out = bin;
    *len_out = off;
    return json;
}

// stages a fixture with the registry's own allocator and returns its entry (NULL with the registry's reason)
static const LoraEntry* put(LoraRegistry* reg, const LoraModelInfo* mi, const char* name, const FixtureTarget* ts,
                            int nts, uint32_t layers) {
    static JNode pool[API_MAX_NODES];
    uint8_t* bin;
    uint64_t len;
    char* json = fixture(name, ts, nts, layers, &bin, &len);
    return lora_stage(reg, mi, name, json, strlen(json), pool, API_MAX_NODES, bin, len);
}

static void test_arena(void) {
    static uint8_t back[4096] __attribute__((aligned(256)));
    LoraArena a;
    lora_arena_init(&a, back, sizeof(back));
    CHECK(a.used == 0 && a.high_water == 0 && a.nblocks == 1);

    void* p1 = lora_arena_alloc(&a, 1024);
    CHECK(p1 == back && (uintptr_t)p1 % 256 == 0 && a.used == 1024);
    void* p2 = lora_arena_alloc(&a, 2048);
    CHECK(p2 == back + 1024 && a.used == 3072);
    CHECK(lora_arena_alloc(&a, 2048) == NULL);   // (1024 free < 2048: an honest no, nothing charged)
    CHECK(a.used == 3072 && a.high_water == 3072);

    lora_arena_free(&a, p1);
    CHECK(a.used == 2048);
    lora_arena_free(&a, p2);
    CHECK(a.used == 0 && a.nblocks == 1);   // (the three blocks coalesced back into the one big free block)
    void* p3 = lora_arena_alloc(&a, 1024);
    CHECK(p3 == back);   // (first fit reused the same front block)
    lora_arena_free(&a, p3);

    // a split leaves the tail free and 256-aligned; taking the rest exactly empties the arena
    void* head = lora_arena_alloc(&a, 256);
    CHECK(head == back && a.nblocks == 2 && a.used == 256);
    void* tail = lora_arena_alloc(&a, 3840);
    CHECK(tail == back + 256 && a.used == 4096 && a.high_water == 4096);
    lora_arena_free(&a, head);
    lora_arena_free(&a, tail);
    CHECK(a.used == 0 && a.nblocks == 1);

    // foreign and double frees are no-ops (the foreign pointer comes from another object: forming one past
    // `back` would itself be undefined, and the build traps exactly there)
    static uint8_t foreign[64];
    lora_arena_free(&a, foreign);
    lora_arena_free(&a, NULL);
    void* p4 = lora_arena_alloc(&a, 512);
    lora_arena_free(&a, p4);
    uint64_t used_now = a.used;
    lora_arena_free(&a, p4);
    CHECK(a.used == used_now && a.used == 0);

    // the neighbour-preservation pattern: whatever one block writes must survive its neighbour's full lifecycle
    void* na = lora_arena_alloc(&a, 1024);
    void* nb = lora_arena_alloc(&a, 1024);
    memset(na, 0x11, 1024);
    memset(nb, 0x22, 1024);
    lora_arena_free(&a, na);
    void* nc = lora_arena_alloc(&a, 1024);
    memset(nc, 0x33, 1024);
    int ok = 1;
    for (int i = 0; i < 1024; i++) ok &= ((uint8_t*)nb)[i] == 0x22;
    CHECK(ok && nc == na);
    lora_arena_free(&a, nb);
    lora_arena_free(&a, nc);
    CHECK(a.used == 0 && a.high_water == 4096);   // (the head+tail phase peaked at the whole arena)
}

// Reproduces the measured PS4 1.49 external fragmentation sequence (12.50 -> 0.16 -> 6.25 -> 0.16 -> 12.50 MiB)
// and proves dual-ended tail placement prevents midpoint pinning across 25 direct-swap cycles.
static void test_arena_dual_ended_ring(void) {
    static uint8_t back16[16u << 20] __attribute__((aligned(256)));
    LoraArena a;
    lora_arena_init(&a, back16, sizeof(back16));
    const uint64_t big = 13107456ull;    // chart-qa-real
    const uint64_t small = 164096ull;    // qwen35-9b-terse
    const uint64_t mid = 6553856ull;     // chaincheck-judge

    void* cur = lora_arena_alloc(&a, big);
    CHECK(cur == back16);
    for (int cyc = 0; cyc < 25; cyc++) {
        void* p_s1 = lora_arena_alloc(&a, small);
        CHECK(p_s1 != NULL && (uint8_t*)p_s1 > back16 + big);
        lora_arena_free(&a, cur);

        void* p_m = lora_arena_alloc(&a, mid);
        CHECK(p_m == back16);
        lora_arena_free(&a, p_s1);

        void* p_s2 = lora_arena_alloc(&a, small);
        CHECK(p_s2 != NULL && (uint8_t*)p_s2 >= back16 + sizeof(back16) - small);
        lora_arena_free(&a, p_m);

        cur = lora_arena_alloc(&a, big);
        CHECK(cur == back16);
        lora_arena_free(&a, p_s2);
    }
    lora_arena_free(&a, cur);
    CHECK(a.used == 0 && a.nblocks == 1 && a.high_water == big + small);
}

// the registry of the activation tests: a real arena underneath (the same path the console wires)
static LoraArena act_arena;

static void* arena_alloc(void* user, uint64_t bytes) { return lora_arena_alloc((LoraArena*)user, bytes); }
static void arena_free(void* user, void* p, uint64_t bytes) {
    (void)bytes;
    lora_arena_free((LoraArena*)user, p);
}

static void test_activation(void) {
    static uint8_t back[8 << 20] __attribute__((aligned(256)));
    LoraRegistry reg;
    LoraModelInfo mi = model();
    lora_arena_init(&act_arena, back, sizeof(back));
    lora_registry_init(&reg, sizeof(back), arena_alloc, arena_free, &act_arena);
    LoraView v = view_full();
    char reason[LORA_REASON];

    // nothing active: generations run the base model
    CHECK(lora_generation_begin(&reg) == NULL);
    lora_generation_end(&reg);   // (an end without a begin is a no-op)
    CHECK(reg.gen == NULL);

    FixtureTarget g = {"wgu", 0, 24576, 4, 4096, 2};
    FixtureTarget d = {"wdown", 0, 4096, 4, 12288, 2};
    const LoraEntry* alpha = put(&reg, &mi, "alpha", &g, 1, 32);
    const LoraEntry* beta = put(&reg, &mi, "beta", &d, 1, 32);
    CHECK(alpha && beta && alpha->state == LORA_READY && beta->state == LORA_READY);
    uint64_t both = reg.used;
    CHECK(both > 0);

    CHECK(lora_activate(&reg, "nope", &v, reason, sizeof(reason)) == -1 && contains(reason, "no adapter"));
    CHECK(lora_activate(&reg, "alpha", &v, reason, sizeof(reason)) == 0 && reg.active == alpha);
    CHECK(alpha->state == LORA_ACTIVE && beta->state == LORA_READY);

    // a generation retains; ending releases
    const LoraPlan* plan = lora_generation_begin(&reg);
    CHECK(plan && !strcmp(plan->name, "alpha") && alpha->refs == 1 && reg.gen == alpha);
    const LoraPlan* again = lora_generation_begin(&reg);   // (a second begin hands the same frozen plan)
    CHECK(again == plan && alpha->refs == 1);
    lora_generation_end(&reg);
    lora_generation_end(&reg);   // (the second end is a no-op)
    CHECK(alpha->refs == 0 && reg.gen == NULL && reg.used == both);

    // the swap at the frontier: a generation that began with alpha keeps alpha while beta activates; with no
    // generation running, the demoted adapter frees at once
    const LoraPlan* gen = lora_generation_begin(&reg);
    CHECK(gen && gen == &alpha->plan);
    CHECK(lora_activate(&reg, "beta", &v, reason, sizeof(reason)) == 0 && reg.active == beta);
    CHECK(alpha->state == LORA_RETIRING && alpha->refs == 1 && alpha->mem != NULL);
    CHECK(plan == &alpha->plan);   // (the frozen plan is untouched while the generation runs)
    lora_generation_end(&reg);     // (alpha's last generation ends: its memory goes back to the arena)
    CHECK(alpha->state == LORA_ABSENT && alpha->mem == NULL && alpha->refs == 0);
    CHECK(reg.used == beta->reserved && beta->state == LORA_ACTIVE);
    CHECK(lora_generation_begin(&reg) == &beta->plan);
    lora_generation_end(&reg);

    // activating the already-active name is a no-op; deactivating frees at once when nothing runs
    CHECK(lora_activate(&reg, "beta", &v, reason, sizeof(reason)) == 0 && reg.active == beta);
    CHECK(lora_deactivate(&reg, reason, sizeof(reason)) == 0);
    CHECK(beta->state == LORA_ABSENT && reg.active == NULL && reg.used == 0 && act_arena.used == 0);
    CHECK(lora_deactivate(&reg, reason, sizeof(reason)) == -1 && contains(reason, "no adapter is active"));

    // a failed activation leaves the active adapter intact (the design's fallback); a failed stage too
    alpha = put(&reg, &mi, "alpha", &g, 1, 32);   // (the freed hole takes the same name back)
    CHECK(alpha && lora_activate(&reg, "alpha", &v, reason, sizeof(reason)) == 0);
    beta = put(&reg, &mi, "beta", &d, 1, 32);
    CHECK(beta && beta->state == LORA_READY);
    LoraView broken = view_full();
    broken.layers = 0;
    CHECK(lora_activate(&reg, "beta", &broken, reason, sizeof(reason)) == -1 && contains(reason, "view"));
    CHECK(reg.active == alpha && alpha->state == LORA_ACTIVE);
    static JNode pool[API_MAX_NODES];
    uint8_t* big = malloc(10u << 20);   // (over the arena's and the registry's budget: refused before any copy)
    memset(big, 0xA5, 10u << 20);
    memcpy(big, "LORA", 4);
    uint32_t v2 = 2, one = 1;
    memcpy(big + 4, &v2, 4);
    memcpy(big + 8, &one, 4);
    memcpy(big + 12, &mi.layers, 4);
    char* j = stage_json_n(10u << 20, "huge", "wgu", 4, 32);
    CHECK(lora_stage(&reg, &mi, "huge", j, strlen(j), pool, API_MAX_NODES, big, 10u << 20) == NULL);
    CHECK(reg.active == alpha && contains(reg.error, "budget"));
    free(big);

    // deactivation during a generation is deferred; the retiring memory frees when that generation ends.
    // Activating beta first frees alpha at once: no generation was running with it
    CHECK(lora_activate(&reg, "beta", &v, reason, sizeof(reason)) == 0);
    CHECK(alpha->state == LORA_ABSENT && reg.used == beta->reserved);
    gen = lora_generation_begin(&reg);
    CHECK(gen == &beta->plan && beta->refs == 1);
    CHECK(lora_deactivate(&reg, reason, sizeof(reason)) == 0);
    CHECK(beta->state == LORA_RETIRING && beta->mem != NULL && reg.used == beta->reserved);
    lora_generation_end(&reg);
    CHECK(beta->state == LORA_ABSENT && reg.used == 0 && reg.active == NULL);
    alpha = put(&reg, &mi, "alpha", &g, 1, 32);   // (the hole takes the name back)
    CHECK(alpha && lora_activate(&reg, "alpha", &v, reason, sizeof(reason)) == 0 && alpha->state == LORA_ACTIVE);

    // the frozen-plan rule: reactivating a retiring adapter whose generation is still running publishes its plan
    // as-is -- the running generation must not see its plan move or change under it
    const LoraEntry* gamma = put(&reg, &mi, "gamma", &d, 1, 32);
    CHECK(gamma && gamma->state == LORA_READY);
    gen = lora_generation_begin(&reg);   // (alpha runs: refs 1)
    CHECK(gen == &alpha->plan && alpha->refs == 1);
    CHECK(lora_activate(&reg, "gamma", &v, reason, sizeof(reason)) == 0);   // (alpha retires, holding its refs)
    CHECK(alpha->state == LORA_RETIRING && alpha->refs == 1 && reg.active == gamma);
    const LoraPlan* frozen = gen;
    CHECK(lora_activate(&reg, "alpha", &v, reason, sizeof(reason)) == 0);   // (the swap back mid-generation)
    CHECK(reg.active == alpha && alpha->state == LORA_ACTIVE && gen == frozen && gen == &alpha->plan);
    CHECK(gamma->state == LORA_ABSENT);   // (demoted with nothing running: freed at once)
    CHECK(alpha->refs == 1);              // (the running generation never noticed any of it)
    lora_generation_end(&reg);
    CHECK(alpha->refs == 0 && alpha->state == LORA_ACTIVE);
    CHECK(lora_deactivate(&reg, reason, sizeof(reason)) == 0 && reg.used == 0 && reg.freed >= 2);

    // a registry with no way to free refuses deactivation instead of leaking silently
    LoraRegistry leak;
    lora_registry_init(&leak, 4 << 20, sim_alloc, NULL, NULL);
    const LoraEntry* solo = put(&leak, &mi, "solo", &g, 1, 32);
    CHECK(solo && lora_activate(&leak, "solo", &v, reason, sizeof(reason)) == 0);
    CHECK(lora_deactivate(&leak, reason, sizeof(reason)) == -1 && contains(reason, "no way to free"));
}

static void test_plan(void) {
    static uint8_t back[8 << 20] __attribute__((aligned(256)));
    LoraRegistry reg;
    LoraModelInfo mi = model();
    lora_arena_init(&act_arena, back, sizeof(back));
    lora_registry_init(&reg, sizeof(back), arena_alloc, arena_free, &act_arena);
    LoraView v = view_full();
    char reason[LORA_REASON];

    // the slots bind each covered layer to the tensor the view names, with the layer's block offset
    FixtureTarget g = {"wgu", 0, 24576, 4, 4096, 2};
    const LoraEntry* a = put(&reg, &mi, "plan", &g, 1, 32);
    CHECK(a && lora_activate(&reg, "plan", &v, reason, sizeof(reason)) == 0);
    const LoraPlan* p = lora_generation_begin(&reg);
    CHECK(p && !strcmp(p->name, "plan") && p->layers == 2);
    const LoraPlanSlot* s0 = lora_plan_slot(p, 0, 6);
    const LoraPlanSlot* s1 = lora_plan_slot(p, 1, 6 + 8);   // (layer 1's wgu sits 8 tensors further)
    CHECK(s0 && s0->tidx == 6 && s0->y0 == 0 && s0->y1 == 24576 && s0->rank == 4 && s0->d_in == 4096);
    CHECK(s1 && s1->tidx == 14);
    CHECK(s0->off == 60 && s1->off == 60 + 229380);   // (16 header + 40 target + 4 layer word; one block of
                                                      // 4 + 2*4*4096 + 2*24576*4 between them)
    CHECK(lora_plan_slot(p, 0, 7) == NULL);           // (wdown is not in this adapter)
    CHECK(lora_plan_slot(p, 2, 6) == NULL);           // (past the plan's layers)
    lora_generation_end(&reg);
    CHECK(lora_deactivate(&reg, reason, sizeof(reason)) == 0);

    // wqkv: legacy q|k|v and the whole gated projection are accepted; partial gates are refused.
    FixtureTarget qok = {"wqkv", 0, 6144, 4, 4096, 1};
    const LoraEntry* q = put(&reg, &mi, "qkvok", &qok, 1, 32);
    CHECK(q && lora_activate(&reg, "qkvok", &v, reason, sizeof(reason)) == 0);
    p = lora_generation_begin(&reg);
    const LoraPlanSlot* qs = lora_plan_slot(p, 0, 4);
    CHECK(qs && qs->y1 == 6144 && qs->d_in == 4096);
    lora_generation_end(&reg);
    CHECK(lora_deactivate(&reg, reason, sizeof(reason)) == 0);
    FixtureTarget qfull = {"wqkv", 0, 10240, 4, 4096, 1};
    const LoraEntry* qf = put(&reg, &mi, "qkvfull", &qfull, 1, 32);
    LoraView wrong_geometry=v; wrong_geometry.rows[4]=10239;
    CHECK(qf && lora_activate(&reg, "qkvfull", &wrong_geometry, reason, sizeof(reason)) == -1);
    CHECK(reg.active == NULL);
    CHECK(lora_activate(&reg, "qkvfull", &v, reason, sizeof(reason)) == 0);
    p = lora_generation_begin(&reg); qs = lora_plan_slot(p, 0, 4);
    CHECK(qs && qs->y1 == 10240);
    lora_generation_end(&reg);
    CHECK(lora_deactivate(&reg, reason, sizeof(reason)) == 0);
    FixtureTarget qbad = {"wqkv", 0, 10239, 4, 4096, 1};
    const LoraEntry* qb = put(&reg, &mi, "qkvbad", &qbad, 1, 32);
    CHECK(qb && lora_activate(&reg, "qkvbad", &v, reason, sizeof(reason)) == -1 &&
           contains(reason, "exactly q|k|v"));

    // partial rows (a target that is not the whole matrix) stage but never activate
    FixtureTarget partial = {"wgu", 0, 12288, 4, 4096, 1};
    const LoraEntry* pr = put(&reg, &mi, "partial", &partial, 1, 32);
    CHECK(pr && lora_activate(&reg, "partial", &v, reason, sizeof(reason)) == -1 &&
           contains(reason, "not the whole matrix"));

    // a class the view lacks (w_in against full-attention-only layers) refuses
    FixtureTarget wi = {"w_in", 0, 8192, 4, 4096, 1};
    const LoraEntry* w = put(&reg, &mi, "win", &wi, 1, 32);
    CHECK(w && lora_activate(&reg, "win", &v, reason, sizeof(reason)) == -1 && contains(reason, "no such matrix"));

    // a .bin whose target header disagrees with the manifest dies at the plan, not at the frontier
    static JNode pool[API_MAX_NODES];
    uint8_t* bin;
    uint64_t len;
    char* j = fixture("liar", &g, 1, 32, &bin, &len);   // (the manifest says rank 4; the .bin below says 8)
    uint32_t r8 = 8;
    memcpy(bin + 16 + 32, &r8, 4);
    uint8_t dg[SHA256_DIGEST];
    char hx[65];
    sha256(bin, len, dg);
    sha256_hex(dg, hx);
    char* cut = strstr(j, "\"sha256\":\"");
    memcpy(cut + 10, hx, 64);   // (re-stamp the digest so the lie survives staging, only to die at the plan)
    const LoraEntry* liar = lora_stage(&reg, &mi, "liar", j, strlen(j), pool, API_MAX_NODES, bin, len);
    CHECK(liar && lora_activate(&reg, "liar", &v, reason, sizeof(reason)) == -1 && contains(reason, "disagrees"));
    CHECK(reg.active == NULL);   // (every refusal above left nothing published)
}

static void test_delta_ref(void) {
    static uint8_t back[1 << 20] __attribute__((aligned(256)));
    LoraRegistry reg;
    LoraModelInfo mi = model();
    lora_arena_init(&act_arena, back, sizeof(back));
    lora_registry_init(&reg, sizeof(back), arena_alloc, arena_free, &act_arena);
    char reason[LORA_REASON];
    float x[4] = {2.0f, 3.0f, 5.0f, 7.0f};

    // a wdown of 6 rows, rank 2, d_in 4: A's rows pick x's coordinates, B spreads them over the output
    FixtureTarget d = {"wdown", 0, 6, 2, 4, 1};
    const LoraEntry* e = put(&reg, &mi, "num", &d, 1, 32);
    LoraView vn = view_wdown6();
    CHECK(e && lora_activate(&reg, "num", &vn, reason, sizeof(reason)) == 0);
    const LoraPlan* p = lora_generation_begin(&reg);
    const LoraPlanSlot* s = lora_plan_slot(p, 0, 7);
    CHECK(s && s->rank == 2 && s->d_in == 4 && s->y0 == 0 && s->y1 == 6);
    uint8_t* A = (uint8_t*)e->mem + s->off;
    uint8_t* B = A + 2 * 2 * 4;
    put_half(A + 0, 1.0f);   // A row 0 picks x[0]; A row 1 picks x[1]; the rest stays zero from the fixture
    put_half(A + 10, 1.0f);
    for (int i = 0; i < 6; i++) {
        put_half(B + (size_t)i * 2 * 2 + 0, (float)i * 0.5f);   // B[i][0] = i/2
        put_half(B + (size_t)i * 2 * 2 + 2, 1.0f);              // B[i][1] = 1
    }
    float y[6] = {0};
    lora_delta_ref(p, 0, 7, x, y);
    int ok = 1;
    for (int i = 0; i < 6; i++) ok &= y[i] == 2.0f * (float)i * 0.5f + 3.0f * 1.0f;   // (i + 3, exact)
    CHECK(ok && y[0] == 3.0f && y[5] == 8.0f);
    float y2[6] = {0};
    lora_delta_ref(p, 0, 7, x, y2);
    CHECK(!memcmp(y, y2, sizeof(y)));   // (deterministic)
    lora_generation_end(&reg);
    CHECK(lora_deactivate(&reg, reason, sizeof(reason)) == 0);

    // the fused block-diagonal: each member's B lives in its own rank-wide column block, so no delta leaks
    // across members (the auditor's s003 finding, pinned as math)
    FixtureTarget fu = {"wgu", 0, 8, 4, 3, 1};   // (two members of rank 2 fused: rows 0..4 gate, 4..8 up)
    e = put(&reg, &mi, "fused", &fu, 1, 32);
    LoraView vf = view_wgu8();
    CHECK(e && lora_activate(&reg, "fused", &vf, reason, sizeof(reason)) == 0);
    p = lora_generation_begin(&reg);
    s = lora_plan_slot(p, 0, 6);
    CHECK(s && s->rank == 4 && s->d_in == 3 && s->y1 == 8);
    A = (uint8_t*)e->mem + s->off;
    B = A + 2 * 4 * 3;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 3; c++) put_half(A + 2 * (r * 3 + c), r == c ? 1.0f : 0.0f);   // A picks x[r]
    memset(B, 0, 8 * 4 * 2);
    put_half(B + 0, 1.0f);                // member 0: row 0 takes its dot 0 only
    put_half(B + 2 * (4 * 4 + 2), 1.0f);  // member 1: row 4 takes its dot 2 only (column block 2..4)
    float xf[3] = {1.0f, 2.0f, 4.0f};
    float yf[8] = {0};
    lora_delta_ref(p, 0, 6, xf, yf);
    CHECK(yf[0] == 1.0f && yf[1] == 0.0f && yf[2] == 0.0f && yf[3] == 0.0f);
    CHECK(yf[4] == 4.0f && yf[5] == 0.0f && yf[6] == 0.0f && yf[7] == 0.0f);
    lora_generation_end(&reg);
    CHECK(lora_deactivate(&reg, reason, sizeof(reason)) == 0);

    // the scale is already in B (the importer multiplied alpha/r): the reference must not re-scale
    e = put(&reg, &mi, "scaled", &d, 1, 32);
    CHECK(e && lora_activate(&reg, "scaled", &vn, reason, sizeof(reason)) == 0);
    p = lora_generation_begin(&reg);
    s = lora_plan_slot(p, 0, 7);
    A = (uint8_t*)e->mem + s->off;
    B = A + 2 * 2 * 4;
    put_half(A + 0, 1.0f);   // only row 0 of A picks x[0]
    for (int i = 0; i < 6; i++) {
        put_half(B + (size_t)i * 2 * 2 + 0, 2.0f);
        put_half(B + (size_t)i * 2 * 2 + 2, 0.0f);
    }
    float ys[6] = {0};
    lora_delta_ref(p, 0, 7, x, ys);
    CHECK(ys[0] == 4.0f && ys[3] == 4.0f && ys[5] == 4.0f);   // (2 * x[0], exactly once per row)
    lora_generation_end(&reg);
}

static void test_cycles(void) {
    static uint8_t back[4 << 20] __attribute__((aligned(256)));
    LoraRegistry reg;
    LoraModelInfo mi = model();
    lora_arena_init(&act_arena, back, sizeof(back));
    lora_registry_init(&reg, sizeof(back), arena_alloc, arena_free, &act_arena);
    LoraView v = view_full();
    char reason[LORA_REASON];

    // the backlog's acceptance criterion: 100 cycles of load/activate/run/unload without crash, corruption or
    // memory growth. Here the arena's high-water is the honest witness; the console repeats it on hardware.
    FixtureTarget g = {"wgu", 0, 24576, 4, 4096, 2};
    uint64_t after_first = 0;
    int done = 0;
    for (int i = 0; i < 100; i++) {
        const LoraEntry* e = put(&reg, &mi, "cycle", &g, 1, 32);
        if (!e) break;
        if (lora_activate(&reg, "cycle", &v, reason, sizeof(reason))) break;
        const LoraPlan* p = lora_generation_begin(&reg);
        if (!p) break;
        static float x[4096], y[24576];
        memset(x, 0, sizeof(x));
        memset(y, 0, sizeof(y));
        lora_delta_ref(p, (uint32_t)(i % 2), (uint32_t)(i % 2 ? 14 : 6), x, y);
        lora_generation_end(&reg);
        if (lora_deactivate(&reg, reason, sizeof(reason))) break;
        done++;
        if (done == 1) after_first = act_arena.high_water;
        if (reg.used != 0 || act_arena.used != 0) break;
    }
    CHECK(done == 100);   // (the loop may not end early: every one of the 100 cycles ran whole)
    CHECK(reg.used == 0 && act_arena.used == 0 && act_arena.nblocks <= 4);
    CHECK(after_first > 0 && act_arena.high_water == after_first);   // (the peak the FIRST cycle needed is the
                                                                     // peak 99 more cycles needed: flat)
    CHECK(reg.n == 1);   // (the freed hole was reused every cycle: one slot serves all 100 loads)

    // two names alternating: one slot and a flat high-water across 50 more cycles
    FixtureTarget d = {"wdown", 0, 4096, 4, 12288, 2};
    uint64_t peak2 = act_arena.high_water;
    done = 0;
    for (int i = 0; i < 50; i++) {
        const char* nm = i % 2 ? "even" : "odd";
        const LoraEntry* e = put(&reg, &mi, nm, i % 2 ? &d : &g, 1, 32);
        if (!e) break;
        if (lora_activate(&reg, nm, &v, reason, sizeof(reason))) break;
        lora_generation_begin(&reg);
        lora_generation_end(&reg);
        if (lora_deactivate(&reg, reason, sizeof(reason))) break;
        done++;
    }
    CHECK(done == 50 && reg.n == 1 && act_arena.used == 0);   // (each name frees before the next stages, so one
                                                              // slot alternates between the two names)
    CHECK(act_arena.high_water == peak2);   // (not one byte more than the first hundred cycles needed)
    CHECK(lora_deactivate(&reg, reason, sizeof(reason)) == -1);   // (nothing left active after the loops)
}



static void test_manifest_numeric_bounds(void) {
    char text[4096]; LoraManifest m; JNode pool[API_MAX_NODES];
    const char* values[]={"1e30","1e999","-1","0.5"};
    for(int i=0;i<4;i++) {
        const char* original=manifest(4); const char* at=strstr(original,"\"hidden\":4096"); CHECK(at!=NULL); if(!at) continue;
        snprintf(text,sizeof(text),"%.*s\"hidden\":%s%s",(int)(at-original),original,values[i],at+13);
        CHECK(lora_manifest_parse(&m,text,strlen(text),pool,API_MAX_NODES)!=0);
    }
    const char* original=manifest(4); const char* at=strstr(original,"\"name\":"); CHECK(at!=NULL);
    if(at) {
        const char* end=strchr(at+8,'"');
        if(end) { snprintf(text,sizeof(text),"%.*s\"name\":\"\"%s",(int)(at-original),original,end+1);
            CHECK(lora_manifest_parse(&m,text,strlen(text),pool,API_MAX_NODES)==0 && !m.name[0]); }
    }
}
static void test_registry_serializer(void) {
    LoraRegistry reg; lora_registry_init(&reg,16u<<20,NULL,NULL,NULL); reg.n=3;
    reg.budget=0; // backing allocation failed, but preserve the requested policy
    for(int i=0;i<3;i++) { reg.entry[i].state=LORA_READY; snprintf(reg.entry[i].manifest.name,LORA_MAX_NAME,"adapter%d",i); }
    Sb s; sb_init(&s); lora_registry_json(&s,&reg,42); JNode nodes[256];
    int root=json_parse(s.p,s.n,nodes,256); CHECK(root>=0);
    if(root>=0) { int entries=json_get(nodes,root,"entries"); CHECK(entries>=0 && nodes[entries].count==3); }
    if(root>=0) {
        int budget=json_get(nodes,root,"budget"),policy=json_get(nodes,root,"policy_budget");
        CHECK(budget>=0 && nodes[budget].num==0);
        CHECK(policy>=0 && nodes[policy].num==16u<<20);
    }
    sb_free(&s);
}

static uint16_t f32_to_f16_host(float v) {
    if (v == 0.0f) return 0u;
    uint32_t u;
    memcpy(&u, &v, 4);
    uint32_t sign = (u >> 16) & 0x8000u;
    int exp = (int)((u >> 23) & 0xffu) - 127 + 15;
    uint32_t frac = (u >> 13) & 0x3ffu;
    if (exp <= 0) return (uint16_t)sign;
    if (exp >= 31) return (uint16_t)(sign | 0x7c00u);
    return (uint16_t)(sign | ((uint32_t)exp << 10) | frac);
}

static float f16_to_f32_host(uint16_t h) {
    uint32_t sign = ((uint32_t)h & 0x8000u) << 16;
    uint32_t exp = (h >> 10) & 0x1fu;
    uint32_t man = h & 0x3ffu;
    uint32_t bits;
    if (exp == 0u) {
        if (man == 0u) {
            bits = sign;
        } else {
            int e = 127 - 14;
            while ((man & 0x400u) == 0u) { man <<= 1; e--; }
            bits = sign | ((uint32_t)e << 23) | ((man & 0x3ffu) << 13);
        }
    } else if (exp == 31u) {
        bits = sign | 0x7f800000u | (man << 13);
    } else {
        bits = sign | ((exp + 127u - 15u) << 23) | (man << 13);
    }
    float out;
    memcpy(&out, &bits, 4);
    return out;
}

static void sim_lora_a_b(const uint16_t* ab, const float* x, float* y, uint32_t rank, uint32_t d_in,
                         uint32_t y0, uint32_t rows, uint32_t y_stride, uint32_t n) {
    static float dots[8 * LORA_MAX_RANK];
    for (uint32_t g = 0; g < n * rank; g++) {
        uint32_t row = g / rank;
        uint32_t r = g - row * rank;
        float red[256];
        const float* xr = x + (size_t)row * d_in;
        const uint16_t* a = ab + (size_t)r * d_in;
        for (uint32_t lid = 0; lid < 256u; lid++) {
            float acc = 0.0f;
            for (uint32_t c = lid; c < d_in; c += 256u) acc += f16_to_f32_host(a[c]) * xr[c];
            red[lid] = acc;
        }
        for (uint32_t s = 128u; s > 0u; s >>= 1)
            for (uint32_t lid = 0; lid < s; lid++) red[lid] += red[lid + s];
        dots[(size_t)row * rank + r] = red[0];
    }
    uint32_t blocks = (rows + 255u) >> 8;
    for (uint32_t g = 0; g < n * blocks; g++) {
        uint32_t row = g / blocks;
        uint32_t blk = g - row * blocks;
        float ld[LORA_MAX_RANK];
        for (uint32_t r = 0; r < rank; r++) ld[r] = dots[(size_t)row * rank + r];
        for (uint32_t lid = 0; lid < 256u; lid++) {
            uint32_t i = blk * 256u + lid;
            if (i < rows) {
                const uint16_t* brow = ab + (size_t)rank * d_in + (size_t)i * rank;
                float acc = 0.0f;
                for (uint32_t r = 0; r < rank; r++) acc += f16_to_f32_host(brow[r]) * ld[r];
                y[(size_t)row * y_stride + y0 + i] += acc;
            }
        }
    }
}

static void test_lora_ab_split_sim(void) {
    struct Case { uint32_t r, d_in, y0, rows, y_stride, n; } cases[] = {
        {1u, 513u, 17u, 257u, 0u, 1u},
        {16u, 300u, 17u, 700u, 728u, 3u},
        {64u, 128u, 17u, 512u, 540u, 4u},
    };
    static uint16_t ab[LORA_MAX_RANK * 513u + 700u * LORA_MAX_RANK];
    static float x[4u * 513u], y_ref[4u * 740u], y_sim[4u * 740u];
    LoraPlan* plan = calloc(1, sizeof(*plan));
    CHECK(plan != NULL);
    if (!plan) return;
    for (size_t ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++) {
        struct Case c = cases[ci];
        uint32_t span = c.y0 + c.rows + 11u;
        uint32_t stride = c.y_stride ? c.y_stride : span;
        for (uint32_t l = 0; l < LORA_MAX_LAYERS; l++)
            for (int k = 0; k < LORA_PLAN_SLOTS; k++) plan->slot[l][k].off = UINT32_MAX;
        plan->layers = 1u;
        plan->mem = (const uint8_t*)ab;
        plan->slot[0][0] = (LoraPlanSlot){
            .tidx = 6u, .off = 0u, .y0 = c.y0, .y1 = c.y0 + c.rows, .rank = c.r, .d_in = c.d_in};
        for (uint32_t i = 0; i < c.r * c.d_in + c.rows * c.r; i++) {
            float v = (float)(((int)((i * 7u + ci) % 19u) - 9)) * 0.03125f;
            ab[i] = f32_to_f16_host(v);
        }
        for (uint32_t i = 0; i < c.n * c.d_in; i++)
            x[i] = (float)(((int)((i * 11u + 3u) % 23u) - 11)) * 0.0625f;
        for (uint32_t i = 0; i < c.n * stride; i++)
            y_ref[i] = y_sim[i] = (float)((int)(i % 13u) - 6) * 0.125f;
        for (uint32_t row = 0; row < c.n; row++)
            lora_delta_ref(plan, 0u, 6u, x + (size_t)row * c.d_in, y_ref + (size_t)row * stride);
        sim_lora_a_b(ab, x, y_sim, c.r, c.d_in, c.y0, c.rows, c.y_stride, c.n);
        double max_diff = 0.0;
        for (uint32_t row = 0; row < c.n; row++) {
            for (uint32_t j = 0; j < stride; j++) {
                float d = fabsf(y_ref[(size_t)row * stride + j] - y_sim[(size_t)row * stride + j]);
                if (j < c.y0 || j >= c.y0 + c.rows) CHECK(d == 0.0f);
                if (d > max_diff) max_diff = d;
            }
        }
        CHECK(max_diff < 1e-4);
    }
    free(plan);
}
int main(void) {
    test_lora_ab_split_sim();
    test_registry_serializer();
    test_manifest_numeric_bounds();
    setvbuf(stdout, NULL, _IONBF, 0);
    fprintf(stderr, "%s", "sha256\n");
    test_sha256();
    fprintf(stderr, "%s", "manifest\n");
    test_manifest();
    fprintf(stderr, "%s", "staging\n");
    test_staging();
    fprintf(stderr, "%s", "arena\n");
    test_arena();
    test_arena_dual_ended_ring();
    fprintf(stderr, "%s", "activation\n");
    test_activation();
    fprintf(stderr, "%s", "plan\n");
    test_plan();
    fprintf(stderr, "%s", "delta_ref\n");
    test_delta_ref();
    fprintf(stderr, "%s", "cycles\n");
    test_cycles();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
