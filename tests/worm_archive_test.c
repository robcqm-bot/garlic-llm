/* tests/worm_archive_test.c - Host tests for P3-03 WORM archive + RFC 4231 HMAC-SHA256. */
#include <stdio.h>
#include <string.h>

#include "worm_archive.h"

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failed++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* Never place WormArchive (~15 KB) or big blob buffers on Windows 1 MB stack. */
static WormArchive g_w;
static WormArchive g_w2;
static uint8_t g_blob[WORM_MAX_BLOB];

static void test_hmac_rfc4231_vectors(void)
{
    /* RFC 4231 Test Case 1 */
    uint8_t key1[20];
    static const uint8_t msg1[] = "Hi There";
    static const uint8_t exp1[32] = {
        0xb0,0x34,0x4c,0x61,0xd8,0xdb,0x38,0x53,0x5c,0xa8,0xaf,0xce,0xaf,0x0b,0xf1,0x2b,
        0x88,0x1d,0xc2,0x00,0xc9,0x83,0x3d,0xa7,0x26,0xe9,0x37,0x6c,0x2e,0x32,0xcf,0xf7
    };
    /* RFC 4231 Test Case 2 */
    static const uint8_t key2[] = "Jefe";
    static const uint8_t msg2[] = "what do ya want for nothing?";
    static const uint8_t exp2[32] = {
        0x5b,0xdc,0xc1,0x46,0xbf,0x60,0x75,0x4e,0x6a,0x04,0x24,0x26,0x08,0x95,0x75,0xc7,
        0x5a,0x00,0x3f,0x08,0x9d,0x27,0x39,0x83,0x9d,0xec,0x58,0xb9,0x64,0xec,0x38,0x43
    };
    uint8_t got[32];

    memset(key1, 0x0b, sizeof(key1));
    CHECK(worm_hmac_sha256(key1, sizeof(key1), msg1, 8u, got) == WORM_OK);
    CHECK(memcmp(got, exp1, 32u) == 0);

    CHECK(worm_hmac_sha256(key2, 4u, msg2, 28u, got) == WORM_OK);
    CHECK(memcmp(got, exp2, 32u) == 0);
}

static void test_append_seal_and_tamper(void)
{
    static const uint8_t key_ok[24] = "worm_archive_master_k1!";
    static const uint8_t key_bad[24] = "wrong_archive_master_k!";
    static const uint8_t key_short[8] = "short_k";
    uint8_t zero32[32];
    size_t blob_len = 0u;
    int s;
    uint32_t i;

    for (s = 0; s >= -7; s--) {
        CHECK(strcmp(worm_status_str(s), "unknown-status") != 0);
    }
    CHECK(strcmp(worm_status_str(-99), "unknown-status") == 0);

    memset(zero32, 0, sizeof(zero32));
    CHECK(worm_init(NULL) == WORM_ERR_ARG);
    CHECK(worm_init(&g_w) == WORM_OK);

    CHECK(worm_append(&g_w, 100u, "alice", "audit", "ok", 2u, key_short, sizeof(key_short)) == WORM_ERR_ARG);
    CHECK(worm_append(&g_w, 100u, "a*b", "audit", "ok", 2u, key_ok, sizeof(key_ok)) == WORM_ERR_ARG);
    CHECK(worm_append(&g_w, 100u, "alice", "audit", "rec1", 4u, key_ok, sizeof(key_ok)) == WORM_OK);
    CHECK(worm_append(&g_w, 99u, "alice", "audit", "rec2", 4u, key_ok, sizeof(key_ok)) == WORM_ERR_CLOCK);
    CHECK(worm_append(&g_w, 105u, "alice", "checkpoint", "rec2", 4u, key_ok, sizeof(key_ok)) == WORM_OK);

    CHECK(memcmp(g_w.entries[0].prev_hash, zero32, 32u) == 0);
    CHECK(memcmp(g_w.entries[1].prev_hash, g_w.entries[0].entry_hash, 32u) == 0);
    CHECK(worm_verify(&g_w, key_ok, sizeof(key_ok)) == WORM_OK);
    CHECK(worm_verify(&g_w, key_bad, sizeof(key_bad)) == WORM_ERR_AUTH);

    /* Sealing freezes archive */
    CHECK(worm_seal(&g_w, key_bad, sizeof(key_bad)) == WORM_ERR_AUTH);
    CHECK(g_w.sealed == 0);
    CHECK(worm_seal(&g_w, key_ok, sizeof(key_ok)) == WORM_OK);
    CHECK(g_w.sealed == 1);
    CHECK(worm_seal(&g_w, key_ok, sizeof(key_ok)) == WORM_ERR_SEALED);
    CHECK(worm_append(&g_w, 200u, "alice", "audit", "rec3", 4u, key_ok, sizeof(key_ok)) == WORM_ERR_SEALED);
    CHECK(worm_verify(&g_w, key_ok, sizeof(key_ok)) == WORM_OK);

    /* Serialize & deserialize roundtrip */
    CHECK(worm_serialize(&g_w, g_blob, 10u, &blob_len) == WORM_ERR_BOUNDS);
    CHECK(worm_serialize(&g_w, g_blob, sizeof(g_blob), &blob_len) == WORM_OK);
    CHECK(blob_len > WORM_HEADER_SIZE);
    CHECK(worm_deserialize(&g_w2, g_blob, blob_len, key_ok, sizeof(key_ok)) == WORM_OK);
    CHECK(g_w2.count == 2u && g_w2.sealed == 1);
    CHECK(worm_deserialize(&g_w2, g_blob, blob_len, key_bad, sizeof(key_bad)) == WORM_ERR_AUTH);
    CHECK(worm_deserialize(&g_w2, g_blob, blob_len - 1u, key_ok, sizeof(key_ok)) == WORM_ERR_CORRUPT);

    /* Bit flip in serialized blob must be rejected */
    g_blob[blob_len - 10u] ^= 0x01u;
    CHECK(worm_deserialize(&g_w2, g_blob, blob_len, key_ok, sizeof(key_ok)) != WORM_OK);

    /* Full capacity check */
    CHECK(worm_init(&g_w) == WORM_OK);
    for (i = 0u; i < WORM_MAX_ENTRIES; i++) {
        CHECK(worm_append(&g_w, 1000u + i, "bob", "ev", "x", 1u, key_ok, sizeof(key_ok)) == WORM_OK);
    }
    CHECK(worm_append(&g_w, 2000u, "bob", "ev", "y", 1u, key_ok, sizeof(key_ok)) == WORM_ERR_FULL);
}

int main(void)
{
    test_hmac_rfc4231_vectors();
    test_append_seal_and_tamper();
    printf("worm_archive_test: %d checks, %d failed\n", g_checks, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
