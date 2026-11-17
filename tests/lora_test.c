// Host tests for chat/lora.c (LoRA manifests, compatibility, staging) and chat/sha256.c.
// Build and run: gcc -std=c99 -Wall -Wextra -g -fsanitize=address,undefined -I chat tests/lora_test.c chat/lora.c chat/sha256.c chat/api_proto.c -o build/lora_test && build/lora_test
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
    lora_registry_init(&reg, 4 << 20, sim_alloc, NULL);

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
    lora_registry_init(&small, 512, sim_alloc, NULL);
    alloc_calls = alloc_bytes = 0;
    json = stage_json(1024, "wgu", 16, 32);
    uint8_t* sbin = stage_bin(1024, 32);
    CHECK(lora_stage(&small, &mi, "staged", json, strlen(json), pool, API_MAX_NODES, sbin, 1024) == NULL);
    free(sbin);
    CHECK(contains(small.error, "budget has 512 left") && small.used == 0);

    // an allocator that refuses leaves nothing reserved
    LoraRegistry fail;
    lora_registry_init(&fail, 4 << 20, sim_alloc, NULL);
    alloc_fail_after = 0;   // (the first call fails)
    alloc_calls = 0;
    const char* sj = stage_json(1024, "wgu", 16, 32);
    CHECK(lora_stage(&fail, &mi, "staged", sj, strlen(sj), pool, API_MAX_NODES, stage_bin(1024, 32),
                     1024) == NULL);
    CHECK(contains(fail.error, "allocator refused") && fail.used == 0 && fail.n == 0);
    alloc_fail_after = (uint64_t)-1;

    // a registry without an allocator (validation-only mode) stages nothing, on purpose
    LoraRegistry va;
    lora_registry_init(&va, 4 << 20, NULL, NULL);
    const char* sj2 = stage_json(1024, "wgu", 16, 32);
    CHECK(lora_stage(&va, &mi, "staged", sj2, strlen(sj2), pool, API_MAX_NODES, stage_bin(1024, 32),
                     1024) == NULL);
    CHECK(contains(va.error, "no allocator"));
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    fprintf(stderr, "%s", "sha256\n");
    test_sha256();
    fprintf(stderr, "%s", "manifest\n");
    test_manifest();
    fprintf(stderr, "%s", "staging\n");
    test_staging();
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
