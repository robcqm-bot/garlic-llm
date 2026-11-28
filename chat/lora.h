// LoRA adapters (P1-01). Part 1 (PR-03): manifests, compatibility against the loaded model, and the registry that
// stages an adapter into memory it reserves before committing. Part 2 (PR-04): the arena that recycles that memory
// (the engine's bump cannot free, and the backlog's 100-cycle criterion demands reuse), the atomic activation at a
// generation boundary (publish one pointer; a running generation keeps the adapter it began with, through a
// refcount), the plan that binds a staged adapter to the engine's real tensors, and the CPU reference delta the
// GPU kernel mirrors. The decision core still takes strings and bytes only — the model is never in it (as the
// firewall): the engine side of the plan is a flat view the console fills, so all of this stays tested on Windows
// and Linux (tests/lora_test.c).
//
// An adapter is the pair the owner copies to /data (like the API key): name.lora.json (the manifest) and
// name.lora.bin (the weights). pc/import_lora.py writes both from a PEFT adapter and stamps the model
// fingerprint; the engine re-checks the fingerprint field by field before reserving anything, because the same
// adapter file name says nothing about the weights inside (the backlog's "falsa compatibilidad").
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
#define LORA_MAX_LAYERS 64         // the plan's bound (the 9B has 32; the budget is cheap insurance)
#define LORA_PLAN_SLOTS 6          // per layer: one slot per matrix class the delta may touch
#define LORA_ARENA_BLOCKS 64       // free-list bound: 8 live stages and their split remainders fit with room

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

typedef enum { LORA_ABSENT = 0, LORA_LOADING, LORA_READY, LORA_FAILED, LORA_ACTIVE, LORA_RETIRING } LoraState;

// one block of the delta for one layer and one matrix class: where the layer's (A, B) pair sits inside the staged
// .bin and the rows of the output it covers. tidx is the engine tensor the delta lands on (0 is never a weight
// tensor: the embedding holds index 0), so the engine's dispatch sites look the plan up by what they just used.
typedef struct {
    uint32_t tidx, off;         // UINT32_MAX off: this layer has no block for the class (that layer stays base)
    uint32_t y0, y1;            // rows of y the delta covers (the whole matrix: the importer only writes whole)
    uint32_t rank, d_in;        // A is rank x d_in fp16, B is (y1-y0) x rank fp16 in block-diagonal, right after
} LoraPlanSlot;

// what a generation runs with, built once at activation and frozen from then on: the generation captured this
// pointer, so nothing may write it while its refcount is up
typedef struct LoraPlan {
    const uint8_t* mem;                          // the staged .bin (the slots' off are relative to it)
    LoraPlanSlot slot[LORA_MAX_LAYERS][LORA_PLAN_SLOTS];
    uint32_t layers;
    char name[LORA_MAX_NAME];
} LoraPlan;

// the recycling allocator over one block the console carved out of Garlic once at start-up (the engine's bump has
// no free; the backlog's 100 cycles of load/activate/unload demand reuse). Blocks are 256-aligned and sized, as
// the engine's own allocations are.
typedef struct {
    uint8_t* base;
    uint64_t size;
    struct {
        uint64_t off, bytes;
        int free;
    } block[LORA_ARENA_BLOCKS];
    int nblocks;
    uint64_t used, high_water;
} LoraArena;

typedef struct {
    LoraState state;
    LoraManifest manifest;
    void* mem;                  // the staged .bin (reserved through the allocator; the plan reads it)
    uint64_t reserved;          // what the registry charged for it
    char reason[LORA_REASON];   // why LORA_FAILED
    int refs;                   // generations running with this adapter (retiring memory frees at zero)
    LoraPlan plan;              // valid once LORA_ACTIVE; frozen: a generation reads it without a lock
} LoraEntry;

typedef struct {
    LoraEntry entry[LORA_MAX_ENTRIES];
    int n;
    uint64_t budget;            // effective bytes the registry may reserve in total
    uint64_t policy_budget;     // requested startup capacity, retained if the backing allocation fails
    uint64_t used;
    uint32_t freed;             // how many staged adapters have gone back to the allocator (figures)
    void* (*alloc_fn)(void* user, uint64_t bytes);   // NULL: validation only, nothing becomes resident
    void (*free_fn)(void* user, void* p, uint64_t bytes);   // NULL: deactivate refuses (no silent leak)
    void* user;
    const LoraEntry* active;    // what the next lora_generation_begin hands out (NULL: the base model alone)
    LoraEntry* gen;             // the entry the generation in flight began with (one at a time on this engine)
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
// of reserving (the design's staging test uses a simulated one; main.c wires the arena's). free_fn NULL keeps
// staging working but makes lora_deactivate refuse: without it the memory would leak silently, and the 100-cycle
// criterion is about honest reuse, not forgetting.
// The adapter's name doubles as a file name (the /data pair) and a JSON string, and it arrives from the API or a
// directory scan: lora_stage refuses anything outside [A-Za-z0-9._-], dot-leading or containing ".." (and so
// does this predicate, which the tests pin).
int lora_name_ok(const char* name);
void lora_registry_init(LoraRegistry* reg, uint64_t budget, void* (*alloc_fn)(void* user, uint64_t bytes),
                        void (*free_fn)(void* user, void* p, uint64_t bytes), void* user);

// ---- part 2 (PR-04): the arena, the activation, the plan and the reference delta ----

// The arena over a block the console owns (from engine_alloc, once). No allocation of its own: the block table is
// inside the struct.
void lora_arena_init(LoraArena* a, void* base, uint64_t bytes);
// First fit over the free blocks, splitting a block whose remainder is worth splitting (>= 256). 256-aligned.
// NULL when nothing fits or the block table is full (both leave a->used untouched).
void* lora_arena_alloc(LoraArena* a, uint64_t bytes);
// Gives a block back, coalescing with its free neighbours. p must come from this arena; foreign pointers are
// ignored (the caller logs them: freeing what was never taken is a bug in the caller, not here).
void lora_arena_free(LoraArena* a, void* p);

// The engine's tensors as the plan builder may see them without engine.h (main.c fills it straight from the
// Engine; the tests make small ones up). The two kinds of layers keep their matrices at different offsets inside
// their block (wgu is the 7th tensor of a full-attention layer but the 9th of a DeltaNet one), so the plan binds
// per layer kind: no index is ever displaced across kinds. idx[c] is UINT32_MAX when the loaded model has no such
// class at all; off_full[c] / off_delta[c] are the per-kind offsets, 0 where the class does not live.
typedef struct {
    uint32_t layers;
    const uint32_t* layer_base;   // layers entries: index in t[] of each layer's first tensor
    uint32_t full_mask;           // bit i: layer i is a full-attention layer
    uint32_t idx[6];              // by class (wgu, wdown, wo, wout, wqkv, w_in): the first instance anywhere
    uint32_t rows[6], cols[6];    // that instance's shape (uniform across layers of either kind)
    uint8_t off_full[6], off_delta[6];
} LoraView;

// Publishes the named staged adapter as the one the next generation uses, building its plan against the view.
// Atomic by construction: the plan is verified and built before anything is published, and the adapter a running
// generation began with keeps serving it (its refs hold the memory); any failure leaves the current state
// untouched (the design's fallback). Activating while another adapter is active is the hot-swap: the old one
// retires and frees when its last generation ends. Activating the already-active name is a no-op. Returns 0;
// -1 with reason (unknown name, not staged, or the plan does not fit the model the view describes).
int lora_activate(LoraRegistry* reg, const char* name, const LoraView* view, char* reason, size_t cap);
// Marks the active adapter for retirement: generations still running keep it (their refs hold the memory), and
// the memory is only given back when the last of them ends. Generations that begin after this run the base
// model. Returns 0; -1 with reason (nothing active, or no free_fn).
int lora_deactivate(LoraRegistry* reg, char* reason, size_t cap);
// The generation boundary. begin publishes the active adapter into the caller's hands (retaining it) and returns
// its plan, or NULL for the base model. end releases what begin retained and frees a retiring adapter whose last
// generation just finished. One generation at a time on this engine: begin while one is open is a caller bug and
// returns the previous plan again (harmless: it is frozen).
const LoraPlan* lora_generation_begin(LoraRegistry* reg);
void lora_generation_end(LoraRegistry* reg);

// The slot of a (layer, engine tensor) pair, or NULL when the plan has no delta there (the dispatch sites in
// engine.c call this per matvec; NULL means the base matvec alone).
const LoraPlanSlot* lora_plan_slot(const LoraPlan* plan, uint32_t layer, uint32_t tidx);

// The CPU reference of the GPU kernel's math, so the tests pin it and the console has a semantic oracle:
// y[y0..y1) += B * (A * x), A as rank x d_in fp16, B as (y1-y0) x rank fp16 (block-diagonal for fused sets, which
// is exactly why each member's delta lands only on its own rows), both accumulating in fp32. The alpha/rank
// scaling is NOT applied here: the importer multiplied it into B already (less work in the console).
void lora_delta_ref(const LoraPlan* plan, uint32_t layer, uint32_t tidx, const float* x, float* y);

// Snapshot serializer; the caller holds its registry lock.
void lora_registry_json(Sb* out, const LoraRegistry* reg, uint64_t arena_high_water);

#endif
