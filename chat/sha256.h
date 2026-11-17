// SHA-256 (FIPS 180-4), portable and allocation-free: the adapter manifests carry the digest of their .bin, and
// the engine verifies it before staging (a corrupted adapter must never reach memory). No console calls here, so
// the same code is tested on Windows and Linux (tests/lora_test.c pins the standard vectors).
#ifndef CHAT_SHA256_H
#define CHAT_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define SHA256_DIGEST 32

typedef struct {
    uint32_t h[8];
    uint64_t len;               // bytes fed so far
    uint8_t buf[64];
    size_t buf_n;
} Sha256;

void sha256_init(Sha256* s);
void sha256_update(Sha256* s, const void* p, size_t n);
void sha256_final(Sha256* s, uint8_t out[SHA256_DIGEST]);
// one-shot helper: 32 bytes into out
void sha256(const void* p, size_t n, uint8_t out[SHA256_DIGEST]);
// the digest as the manifest writes it: 64 lowercase hex characters plus a terminator
void sha256_hex(const uint8_t digest[SHA256_DIGEST], char out[65]);

#endif
