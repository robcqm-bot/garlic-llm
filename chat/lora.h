// LoRA adapters (P1-01), part 1 of the hot-swap (PR-03): manifests, compatibility against the loaded model, and
// the registry that stages an adapter into memory it reserves before committing. The atomic activation, the
// refcount and the kernel-side delta are PR-04; nothing here touches the inference path. The decision core takes
// strings and bytes only — the model is never in it (as the firewall). No console calls and no allocation of its
// own: the staging memory comes from an allocator the console wires (the engine's Garlic bump), and manifests are
// parsed with the project's JSON reader into a pool the caller gives. Everything here is tested on Windows and
// Linux (tests/lora_test.c).
//
// An adapter is the pair the owner copies to /data (like the API key): name.lora.json (the manifest) and
// name.lora.bin (the weights). pc/import_lora.py writes both from a PEFT adapter and stamps the model
// fingerprint; the engine re-checks the fingerprint field by field before reserving anything, because the same
// adapter file name says nothing about the weights inside (the backlog's "falsa compatibilidad").
#ifndef CHAT_LORA_H
#define CHAT_LORA_H

#include <stddef.h>
#include <stdint.h>

#include "api_proto.h"   // Sb, JNode, json_parse

#define LORA_MAX_TARGETS 32
#define LORA_MAX_MODULE 24
#define LORA_MAX_NAME 64
#define LORA_MAX_RANK 64
#define LORA_MAX_ENTRIES 8
#define LORA_REASON 96
#define LORA_MAX_BIN (64u << 20)   // the staging refuses anything bigger without looking at it

// what the loaded model is (main.c fills it from the Engine; the manifest's fingerprint must equal it field by
// field for the adapter to be compatible)
typedef struct {
    char arch[8];               // "PMQ5"
    uint32_t layers, hidden, inter, heads, kv_heads, head_dim, vocab, rope_dim;
} LoraModelInfo;

// one adapted matrix, in Garlic terms; row0/row1 are the rows of the matrix the adapter touches (the whole
// matrix unless the adapter came from a fused one, like Garlic's q|k|v)
typedef struct {
    char module[LORA_MAX_MODULE];   // wgu (the fused gate|up, 2 x inter rows), wdown, wo, wout, wqkv, w_in
    uint32_t row0, row1;            // the rows of the matrix the adapter touches (a fused matrix is addressed
                                    // by row ranges: gate is [0, inter), up is [inter, 2 x inter))
    int rank;
} LoraTarget;

typedef struct {
    char name[LORA_MAX_NAME];       // the manifest's name, also the .bin/.json pair's base name
    char base[LORA_MAX_NAME];       // the HF repo the adapter was trained on
    LoraModelInfo fingerprint;
    char tokenizer[LORA_MAX_NAME];
    char chat_template[LORA_MAX_NAME];
    uint64_t size_bytes;            // what the .bin must weigh (and what staging reserves, rounded up)
    char sha256[65];                // of the .bin's bytes, lowercase hex
    LoraTarget target[LORA_MAX_TARGETS];
    int ntargets;
    char error[LORA_REASON];
} LoraManifest;

typedef enum { LORA_ABSENT = 0, LORA_LOADING, LORA_READY, LORA_FAILED } LoraState;

typedef struct {
    LoraState state;
    LoraManifest manifest;
    void* mem;                  // the staged .bin (reserved through the allocator; PR-04 reads it)
    uint64_t reserved;          // what the registry charged for it
    char reason[LORA_REASON];   // why LORA_FAILED
} LoraEntry;

typedef struct {
    LoraEntry entry[LORA_MAX_ENTRIES];
    int n;
    uint64_t budget;            // bytes the registry may reserve in total
    uint64_t used;
    void* (*alloc_fn)(void* user, uint64_t bytes);   // NULL: validation only, nothing becomes resident
    void* user;
    char error[LORA_REASON];
} LoraRegistry;

// Parses the manifest JSON (json_len bytes: the buffer does not need a terminator — read_all gives exactly
// n bytes). Returns 0; -1 with m->error set on malformed JSON, missing fields, a target whose module is not one
// of the six, rank out of 1..LORA_MAX_RANK, or a sha256 that is not 64 hex characters.
int lora_manifest_parse(LoraManifest* m, const char* json, size_t json_len, JNode* pool, int max);
// The compatibility check: the manifest's fingerprint against the loaded model (arch and every dimension), the
// modules against the supported set, the rank against LORA_MAX_RANK, and the row bounds that the fingerprint
// derives (wgu is 2 x inter; wdown, wo and wout are hidden; wqkv and w_in are checked for structure only in
// this part — PR-04 binds them to the engine's real tensors). Returns 0; -1 with the reason.
int lora_check(const LoraManifest* m, const LoraModelInfo* model, char* reason, size_t cap);
// Validates and stages one adapter: manifest, compatibility, the .bin (length, magic, version, sha256), then the
// memory. Returns the entry now LORA_READY (memory reserved through the allocator, charged against the budget),
// or NULL with reg->error set and nothing reserved. name is the pair's base name (no extension).
const LoraEntry* lora_stage(LoraRegistry* reg, const LoraModelInfo* model, const char* name, const char* manifest_json,
                            size_t manifest_len, JNode* pool, int max, const uint8_t* bin, uint64_t bin_len);
// alloc_fn NULL is allowed for validation-only registries: lora_stage then refuses with "no allocator" instead
// of reserving (the design's staging test uses a simulated one; main.c wires the engine's).
void lora_registry_init(LoraRegistry* reg, uint64_t budget, void* (*alloc_fn)(void* user, uint64_t bytes), void* user);

#endif
