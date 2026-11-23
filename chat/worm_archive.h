/*
 * worm_archive.h - Portable P3-03 WORM hash-chained and HMAC-SHA256 signed archive codec.
 *
 * Strict C99, zero dynamic allocation. Never retains the raw HMAC key inside WormArchive.
 */

#ifndef CHAT_WORM_ARCHIVE_H
#define CHAT_WORM_ARCHIVE_H

#include <stddef.h>
#include <stdint.h>

#include "sha256.h"

#define WORM_MAGIC         0x4D525747u /* "GWRM" LE */
#define WORM_VERSION       1u
#define WORM_HEADER_SIZE   88u
#define WORM_MAX_ENTRIES   32u
#define WORM_MAX_PRINCIPAL 48u
#define WORM_MAX_KIND      32u
#define WORM_MAX_PAYLOAD   256u
#define WORM_KEY_MIN       16u
#define WORM_KEY_MAX       64u
#define WORM_MAX_BLOB      16384u

typedef enum WormStatus {
    WORM_OK = 0,
    WORM_ERR_ARG = -1,
    WORM_ERR_SEALED = -2,
    WORM_ERR_FULL = -3,
    WORM_ERR_BOUNDS = -4,
    WORM_ERR_CLOCK = -5,
    WORM_ERR_AUTH = -6,
    WORM_ERR_CORRUPT = -7
} WormStatus;

typedef struct WormEntry {
    uint32_t seq;
    uint64_t ts_ms;
    char principal[WORM_MAX_PRINCIPAL];
    char kind[WORM_MAX_KIND];
    uint16_t payload_len;
    uint8_t payload[WORM_MAX_PAYLOAD];
    uint8_t prev_hash[SHA256_DIGEST];
    uint8_t entry_hash[SHA256_DIGEST];
    uint8_t entry_mac[SHA256_DIGEST];
} WormEntry;

typedef struct WormArchive {
    WormEntry entries[WORM_MAX_ENTRIES];
    uint32_t count;
    int sealed;
    int has_clock;
    uint64_t last_ms;
    uint8_t chain_head[SHA256_DIGEST];
    uint8_t seal_mac[SHA256_DIGEST];
    int initialized;
} WormArchive;

const char* worm_status_str(int status);
int worm_hmac_sha256(const uint8_t* key, size_t key_len,
                     const uint8_t* msg, size_t msg_len,
                     uint8_t out[SHA256_DIGEST]);
int worm_init(WormArchive* w);
int worm_append(WormArchive* w, uint64_t ts_ms, const char* principal,
                const char* kind, const void* payload, size_t payload_len,
                const uint8_t* key, size_t key_len);
int worm_seal(WormArchive* w, const uint8_t* key, size_t key_len);
int worm_verify(const WormArchive* w, const uint8_t* key, size_t key_len);
int worm_serialize(const WormArchive* w, uint8_t* out_buf, size_t out_cap,
                   size_t* out_len);
int worm_deserialize(WormArchive* w, const uint8_t* buf, size_t buf_len,
                     const uint8_t* key, size_t key_len);

#endif /* CHAT_WORM_ARCHIVE_H */
