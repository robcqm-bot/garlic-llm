// LoRA adapters, parts 1 and 2 of the hot-swap (see lora.h).
#include "lora.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "sha256.h"

// The matrices the engine materializes (engine.c's layer order: wgu, wdown; the mixers wo / wqkv for full
// attention, w_in / wout for the DeltaNet). They are addressed by row ranges: wgu is the fused gate|up of
// 2 x inter rows (gate is [0, inter), up is [inter, 2 x inter)), and the fused wqkv / w_in count as one matrix
// each — an adapter covers all of their rows or the importer has already said no.
static const char* const MODULES[] = {"wgu", "wdown", "wo", "wout", "wqkv", "w_in"};

static int module_ok(const char* module) {
    for (size_t i = 0; i < sizeof(MODULES) / sizeof(MODULES[0]); i++)
        if (!strcmp(module, MODULES[i])) return 1;
    return 0;
}

// the rows a module may address, derived from the pinned fingerprint (UINT32_MAX: not derivable here — the
// importer enforces those as the full range, and PR-04 binds them against the engine's tensors)
static uint32_t module_rows(const char* module, const LoraModelInfo* model) {
    if (!strcmp(module, "wgu")) return 2 * model->inter;
    if (!strcmp(module, "wdown") || !strcmp(module, "wo") || !strcmp(module, "wout")) return model->hidden;
    return UINT32_MAX;
}

// a JSON string field copied into a fixed buffer (the raw text, escapes resolved by the reader)
static int str_field(const JNode* pool, int obj, const char* key, char* dst, size_t cap, Sb* out, char* error,
                     size_t ec) {
    int n = json_get(pool, obj, key);
    if (n < 0 || pool[n].type != J_STR) {
        snprintf(error, ec, "the manifest has no %s", key);
        return -1;
    }
    sb_init(out);
    json_str_sb(pool, n, out);
    if (out->oom || out->n >= cap) {
        sb_free(out);
        snprintf(error, ec, "the manifest's %s is too long", key);
        return -1;
    }
    if (out->n) memcpy(dst, out->p, out->n);
    dst[out->n] = 0;
    sb_free(out);
    return 0;
}

static int int_field(const JNode* pool, int obj, const char* key, long* v, char* error, size_t ec) {
    int n = json_get(pool, obj, key);
    if (n < 0 || pool[n].type != J_NUM) {
        snprintf(error, ec, "the manifest has no %s", key);
        return -1;
    }
    double num = pool[n].num;
    if (!isfinite(num) || num < 0 || num > 1e9 || num != (double)(long)num) {   // (a whole number within long's reach, or no)
        snprintf(error, ec, "the manifest's %s is not a whole number in range", key);
        return -1;
    }
    *v = (long)num;
    return 0;
}

int lora_manifest_parse(LoraManifest* m, const char* json, size_t json_len, JNode* pool, int max) {
    memset(m, 0, sizeof(*m));
    int root = json_parse(json, json_len, pool, max);
    if (root < 0 || pool[root].type != J_OBJ) {
        snprintf(m->error, sizeof(m->error), "%s", "the manifest is not a JSON object");
        return -1;
    }
    Sb tmp;
    if (str_field(pool, root, "name", m->name, sizeof(m->name), &tmp, m->error, sizeof(m->error))) return -1;
    if (str_field(pool, root, "base", m->base, sizeof(m->base), &tmp, m->error, sizeof(m->error))) return -1;
    if (str_field(pool, root, "tokenizer", m->tokenizer, sizeof(m->tokenizer), &tmp, m->error, sizeof(m->error)))
        return -1;
    if (str_field(pool, root, "chat_template", m->chat_template, sizeof(m->chat_template), &tmp, m->error,
                  sizeof(m->error)))
        return -1;
    long size = 0;
    if (int_field(pool, root, "size_bytes", &size, m->error, sizeof(m->error)) || size <= 0 ||
        (uint64_t)size > LORA_MAX_BIN) {
        snprintf(m->error, sizeof(m->error), "%s", "the manifest's size_bytes is missing or out of range");
        return -1;
    }
    m->size_bytes = (uint64_t)size;
    if (str_field(pool, root, "sha256", m->sha256, sizeof(m->sha256), &tmp, m->error, sizeof(m->error))) return -1;
    if (strlen(m->sha256) != 64) {
        snprintf(m->error, sizeof(m->error), "%s", "the manifest's sha256 is not 64 hex characters");
        return -1;
    }
    for (int i = 0; i < 64; i++) {
        char c = m->sha256[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            snprintf(m->error, sizeof(m->error), "%s", "the manifest's sha256 is not lowercase hex");
            return -1;
        }
    }
    // the fingerprint: every field must be there and over zero
    int fp = json_get(pool, root, "fingerprint");
    if (fp < 0 || pool[fp].type != J_OBJ) {
        snprintf(m->error, sizeof(m->error), "%s", "the manifest has no fingerprint");
        return -1;
    }
    if (str_field(pool, fp, "arch", m->fingerprint.arch, sizeof(m->fingerprint.arch), &tmp, m->error,
                  sizeof(m->error)))
        return -1;
    static const struct {
        const char* key;
        size_t off;
    } dims[] = {
        {"layers", offsetof(LoraModelInfo, layers)},         {"hidden", offsetof(LoraModelInfo, hidden)},
        {"inter", offsetof(LoraModelInfo, inter)},           {"heads", offsetof(LoraModelInfo, heads)},
        {"kv_heads", offsetof(LoraModelInfo, kv_heads)},     {"head_dim", offsetof(LoraModelInfo, head_dim)},
        {"vocab", offsetof(LoraModelInfo, vocab)},           {"rope_dim", offsetof(LoraModelInfo, rope_dim)},
    };
    for (size_t i = 0; i < sizeof(dims) / sizeof(dims[0]); i++) {
        long v = 0;
        if (int_field(pool, fp, dims[i].key, &v, m->error, sizeof(m->error)) || v <= 0 || v > 1 << 20) {
            snprintf(m->error, sizeof(m->error), "%s", "the fingerprint's fields must be positive numbers");
            return -1;
        }
        *(uint32_t*)((char*)&m->fingerprint + dims[i].off) = (uint32_t)v;
    }
    // the targets
    int targets = json_get(pool, root, "targets");
    if (targets < 0 || pool[targets].type != J_ARR || pool[targets].count == 0 ||
        pool[targets].count > LORA_MAX_TARGETS) {
        snprintf(m->error, sizeof(m->error), "%s", "the manifest's targets are missing or too many");
        return -1;
    }
    for (int c = pool[targets].first, i = 0; c >= 0; c = pool[c].next, i++) {
        if (pool[c].type != J_OBJ) {
            snprintf(m->error, sizeof(m->error), "%s", "a target is not an object");
            return -1;
        }
        LoraTarget* t = &m->target[i];
        if (str_field(pool, c, "module", t->module, sizeof(t->module), &tmp, m->error, sizeof(m->error))) return -1;
        if (!module_ok(t->module)) {
            snprintf(m->error, sizeof(m->error), "the module '%s' is not one Garlic materializes", t->module);
            return -1;
        }
        long r0 = 0, r1 = 0, rank = 0;
        if (int_field(pool, c, "row0", &r0, m->error, sizeof(m->error)) ||
            int_field(pool, c, "row1", &r1, m->error, sizeof(m->error)) ||
            int_field(pool, c, "rank", &rank, m->error, sizeof(m->error)))
            return -1;
        if (r0 < 0 || r1 <= r0 || rank < 1 || rank > LORA_MAX_RANK) {
            snprintf(m->error, sizeof(m->error), "%s", "a target's rows or rank are out of range");
            return -1;
        }
        for (int j = 0; j < m->ntargets; j++)
            if (!strcmp(m->target[j].module, t->module)) {
                snprintf(m->error, sizeof(m->error), "the module '%s' is targeted twice", t->module);
                return -1;
            }
        t->row0 = (uint32_t)r0;
        t->row1 = (uint32_t)r1;
        t->rank = (int)rank;
        m->ntargets++;
    }
    return 0;
}

int lora_check(const LoraManifest* m, const LoraModelInfo* model, char* reason_buf, size_t cap) {
    static const struct {
        const char* key;
        size_t off;
    } dims[] = {
        {"layers", offsetof(LoraModelInfo, layers)},         {"hidden", offsetof(LoraModelInfo, hidden)},
        {"inter", offsetof(LoraModelInfo, inter)},           {"heads", offsetof(LoraModelInfo, heads)},
        {"kv_heads", offsetof(LoraModelInfo, kv_heads)},     {"head_dim", offsetof(LoraModelInfo, head_dim)},
        {"vocab", offsetof(LoraModelInfo, vocab)},           {"rope_dim", offsetof(LoraModelInfo, rope_dim)},
    };
    if (strcmp(m->fingerprint.arch, model->arch)) {
        snprintf(reason_buf, cap, "the adapter is for arch '%s', not '%s'", m->fingerprint.arch, model->arch);
        return -1;
    }
    for (size_t i = 0; i < sizeof(dims) / sizeof(dims[0]); i++) {
        uint32_t want = *(const uint32_t*)((const char*)&m->fingerprint + dims[i].off);
        uint32_t have = *(const uint32_t*)((const char*)model + dims[i].off);
        if (want != have) {
            snprintf(reason_buf, cap, "fingerprint mismatch on %s: adapter %u, model %u", dims[i].key, want, have);
            return -1;
        }
    }
    for (int i = 0; i < m->ntargets; i++) {
        const LoraTarget* t = &m->target[i];
        if (!module_ok(t->module)) {
            snprintf(reason_buf, cap, "the module '%s' is not one Garlic materializes", t->module);
            return -1;
        }
        if (t->rank < 1 || t->rank > LORA_MAX_RANK) {
            snprintf(reason_buf, cap, "the rank %d is out of range", t->rank);
            return -1;
        }
        uint32_t rows = module_rows(t->module, model);
        if (rows != UINT32_MAX && t->row1 > rows) {
            snprintf(reason_buf, cap, "the %s target's rows %u..%u are past the matrix's %u", t->module, t->row0,
                     t->row1, rows);
            return -1;
        }
    }
    return 0;
}

// the adapter's name is also a file name (the pair the owner copies to /data) and a JSON string: it comes from
// the API's activation request or from a directory scan, so it gets a strict alphabet. Anything else refused
// here cannot become a path ("../" tricks) nor break the emitters later.
int lora_name_ok(const char* name) {
    if (!name || !name[0]) return 0;
    for (const char* p = name; *p; p++) {
        char c = *p;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                 c == '.';
        if (!ok) return 0;
    }
    if (name[0] == '.') return 0;   // (hidden/dot entries and, with two of them, the traversal itself)
    if (strstr(name, "..")) return 0;
    return 1;
}

void lora_registry_init(LoraRegistry* reg, uint64_t budget, void* (*alloc_fn)(void* user, uint64_t bytes),
                        void (*free_fn)(void* user, void* p, uint64_t bytes), void* user) {
    memset(reg, 0, sizeof(*reg));
    reg->budget = budget;
    reg->policy_budget = budget;
    reg->alloc_fn = alloc_fn;
    reg->free_fn = free_fn;
    reg->user = user;
}

// the staged .bin's header: LORA magic, version 1, target count, layer count — 16 bytes, then the weights
#define LORA_HEADER 16

static const char* bin_problem(const uint8_t* bin, uint64_t len, const LoraManifest* m) {
    if (len != m->size_bytes) return "the .bin's size is not what the manifest declares";
    if (len < LORA_HEADER || memcmp(bin, "LORA", 4)) return "the .bin does not start with the LORA magic";
    uint32_t version = 0, nt = 0, nl = 0;
    memcpy(&version, bin + 4, 4);
    memcpy(&nt, bin + 8, 4);
    memcpy(&nl, bin + 12, 4);
    if (version != 2) return "the .bin's version is not 2";
    if (nt != (uint32_t)m->ntargets || nl != m->fingerprint.layers)
        return "the .bin's target or layer count disagrees with the manifest";
    return NULL;
}

const LoraEntry* lora_stage(LoraRegistry* reg, const LoraModelInfo* model, const char* name, const char* manifest_json,
                            size_t manifest_len, JNode* pool, int max, const uint8_t* bin, uint64_t bin_len) {
    reg->error[0] = 0;
    if (!lora_name_ok(name)) {
        snprintf(reg->error, sizeof(reg->error), "%s",
                 "the adapter's name has characters outside [A-Za-z0-9._-] (or a traversal)");
        return NULL;
    }
    // freed slots stay behind as ABSENT holes (compacting would move entries the active pointer and the running
    // generations hold), so the new stage takes the first hole; "full" means no hole and every slot live
    int hole = -1;
    for (int i = 0; i < reg->n; i++) {
        if (reg->entry[i].state == LORA_ABSENT) {
            if (hole < 0) hole = i;
            continue;
        }
        if (!strcmp(reg->entry[i].manifest.name, name)) {
            snprintf(reg->error, sizeof(reg->error), "%s", "an adapter with this name is already staged");
            return NULL;
        }
    }
    if (hole < 0 && reg->n >= LORA_MAX_ENTRIES) {
        snprintf(reg->error, sizeof(reg->error), "%s", "the registry is full");
        return NULL;
    }
    LoraManifest m;
    if (lora_manifest_parse(&m, manifest_json, manifest_len, pool, max)) {
        snprintf(reg->error, sizeof(reg->error), "%s", m.error);
        return NULL;
    }
    if (strcmp(m.name, name)) {   // (the manifest's name is the pair's identity: two files, one name, lies)
        snprintf(reg->error, sizeof(reg->error), "the manifest says its name is '%s', not '%s'", m.name, name);
        return NULL;
    }
    char why[LORA_REASON];
    if (lora_check(&m, model, why, sizeof(why))) {
        snprintf(reg->error, sizeof(reg->error), "%s", why);
        return NULL;
    }
    const char* problem = bin_problem(bin, bin_len, &m);
    if (problem) {
        snprintf(reg->error, sizeof(reg->error), "%s", problem);
        return NULL;
    }
    uint8_t digest[SHA256_DIGEST];
    char hex[65];
    sha256(bin, bin_len, digest);
    sha256_hex(digest, hex);
    if (strcmp(hex, m.sha256)) {
        snprintf(reg->error, sizeof(reg->error), "%s", "the .bin's sha256 does not match the manifest");
        return NULL;
    }
    uint64_t reserve = (m.size_bytes + 255) & ~255ull;   // (the engine's Garlic allocations round to 256)
    if (!reg->alloc_fn) {
        snprintf(reg->error, sizeof(reg->error), "%s", "no allocator: the adapter cannot become resident");
        return NULL;
    }
    if (reg->used + reserve > reg->budget) {
        snprintf(reg->error, sizeof(reg->error), "staging needs %llu bytes and the budget has %llu left",
                 (unsigned long long)reserve, (unsigned long long)(reg->budget - reg->used));
        return NULL;
    }
    void* mem = reg->alloc_fn(reg->user, reserve);
    if (!mem) {
        snprintf(reg->error, sizeof(reg->error), "%s", "the allocator refused the reservation");
        return NULL;
    }
    memcpy(mem, bin, bin_len);
    reg->used += reserve;
    LoraEntry* e = hole >= 0 ? &reg->entry[hole] : &reg->entry[reg->n++];
    memset(e, 0, sizeof(*e));
    e->state = LORA_READY;
    e->manifest = m;
    e->mem = mem;
    e->reserved = reserve;
    return e;
}

// ---- part 2 (PR-04): arena, activation, plan, reference delta ----

void lora_arena_init(LoraArena* a, void* base, uint64_t bytes) {
    memset(a, 0, sizeof(*a));
    a->base = (uint8_t*)base;
    a->size = bytes;
    if (bytes) {   // (one free block spanning the whole arena: allocations split it from the front)
        a->block[0].off = 0;
        a->block[0].bytes = bytes;
        a->block[0].free = 1;
        a->nblocks = 1;
    }
}

// the engine's allocations round to 256 and so does everything here: block offsets are sums of rounded sizes, so
// every block starts 256-aligned whatever the base's own alignment is
static uint64_t round256(uint64_t v) { return (v + 255) & ~255ull; }

void* lora_arena_alloc(LoraArena* a, uint64_t bytes) {
    uint64_t need = round256(bytes);
    if (!need || need > a->size) return NULL;
    for (int i = 0; i < a->nblocks; i++) {
        if (!a->block[i].free || a->block[i].bytes < need) continue;
        uint64_t rest = a->block[i].bytes - need;
        if (rest >= 256 && a->nblocks < LORA_ARENA_BLOCKS) {   // split: the front is taken, the tail stays free
            if (need < a->size / 4 && a->block[i].off > 0 && a->block[i].off + a->block[i].bytes == a->size) {
                // Place small adapters at the high end of the tail block so [0..rest) stays contiguous for large blocks.
                uint64_t alloc_off = a->block[i].off + rest;
                a->block[i].bytes = rest;
                a->block[a->nblocks].off = alloc_off;
                a->block[a->nblocks].bytes = need;
                a->block[a->nblocks].free = 0;
                a->nblocks++;
                a->used += need;
                if (a->used > a->high_water) a->high_water = a->used;
                return a->base + alloc_off;
            }
            a->block[a->nblocks].off = a->block[i].off + need;
            a->block[a->nblocks].bytes = rest;
            a->block[a->nblocks].free = 1;
            a->nblocks++;
            a->block[i].bytes = need;
        }
        a->block[i].free = 0;
        a->used += a->block[i].bytes;
        if (a->used > a->high_water) a->high_water = a->used;
        return a->base + a->block[i].off;
    }
    return NULL;   // nothing fits, or the block table is full (a caller bug: more live blocks than entries)
}

void lora_arena_free(LoraArena* a, void* p) {
    if (!p) return;
    // the block is found by building each block's address from the base (always in-bounds arithmetic) and
    // comparing: subtracting the caller's pointer from the base would be undefined for a foreign pointer (and
    // the build traps exactly there — the foreign-free no-op is a real case, not an excuse)
    int me = -1;
    for (int i = 0; i < a->nblocks; i++)
        if (!a->block[i].free && a->base + a->block[i].off == (uint8_t*)p) {
            me = i;
            break;
        }
    if (me < 0) return;   // never taken from here: the caller's bug, ignored (a double free stays a no-op)
    a->block[me].free = 1;
    a->used -= a->block[me].bytes;
    // coalesce with the address neighbours, both sides (blocks are appended out of order as they split, so
    // adjacency is by offset, not by position in the table)
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < a->nblocks; i++) {
            if (i == me || !a->block[i].free) continue;
            if (a->block[i].off + a->block[i].bytes == a->block[me].off) {   // i ends where me starts: me folds in
                a->block[i].bytes += a->block[me].bytes;
                a->block[me].free = 0;
                a->block[me].bytes = 0;
                me = i;
            } else if (a->block[me].off + a->block[me].bytes == a->block[i].off) {   // i starts where me ends
                a->block[me].bytes += a->block[i].bytes;
                a->block[i].free = 0;
                a->block[i].bytes = 0;
            }
        }
    // the folded blocks are dead entries (free, zero bytes): sweep them out, or the 100 cycles would fill the
    // table and refuse allocations that genuinely fit
    int out = 0;
    for (int i = 0; i < a->nblocks; i++)
        if (a->block[i].free || a->block[i].bytes) a->block[out++] = a->block[i];
    a->nblocks = out;
}

// fp16 little-endian -> float, the exact expansion engine.c does for its f16i weights (zero and subnormals
// included; the importer refuses non-finite values, but the decode never assumes it)
static float half(const uint8_t* p) {
    uint32_t h = p[0] | ((uint32_t)p[1] << 8);
    uint32_t sign = h & 0x8000u, exp = (h >> 10) & 0x1fu, man = h & 0x3ffu;
    if (!exp) {
        float v = (float)man * 5.9604644775390625e-8f;   // 2^-24
        return sign ? -v : v;
    }
    uint32_t bits = (sign << 16) | ((exp + 112u) << 23) | (man << 13);
    float out;
    memcpy(&out, &bits, sizeof(out));
    return out;
}

// the classes, in the order the plan's slots and the view's idx/rows/cols use
static const char* const CLASSES[6] = {"wgu", "wdown", "wo", "wout", "wqkv", "w_in"};

static int class_of(const char* module) {
    for (int c = 0; c < 6; c++)
        if (!strcmp(module, CLASSES[c])) return c;
    return -1;
}

static int refuse(char* reason, size_t cap, const char* what) {
    snprintf(reason, cap, "%s", what);
    return -1;
}

static void lora_free_entry(LoraRegistry* reg, LoraEntry* e);   // (the activation frees a demoted, unused one)

int lora_activate(LoraRegistry* reg, const char* name, const LoraView* view, char* reason, size_t cap) {
    reason[0] = 0;
    LoraEntry* target = NULL;
    for (int i = 0; i < reg->n; i++)
        if (reg->entry[i].state != LORA_ABSENT && !strcmp(reg->entry[i].manifest.name, name)) {
            target = &reg->entry[i];
            break;
        }
    if (!target) return refuse(reason, cap, "no adapter staged under this name");
    if (target->state == LORA_ACTIVE) return 0;   // (idempotent: the request may be older than the frontier)
    if (target->state != LORA_READY && target->state != LORA_RETIRING)
        return refuse(reason, cap, "the adapter is not staged (ready)");
    // a retiring adapter whose generations still run serves them through its frozen plan: taking it back is only
    // a publish. The plan must not be rebuilt, still less rewritten, while refs > 0
    int frozen = target->state == LORA_RETIRING && target->refs > 0;
    LoraPlan plan;
    if (frozen) {
        plan = target->plan;
    } else {
        if (target->state != LORA_READY) return refuse(reason, cap, "the adapter is not staged (ready)");
        if (!view || !view->layers || view->layers > LORA_MAX_LAYERS)
            return refuse(reason, cap, "the engine view is empty or too deep");

        // the plan walks the staged .bin (its header was checked at staging) and binds every block to the tensor
        // the view names; any disagreement leaves the published state untouched: this all happens before the swap
        memset(&plan, 0, sizeof(plan));
        plan.mem = (const uint8_t*)target->mem;
        plan.layers = view->layers;
        snprintf(plan.name, sizeof(plan.name), "%s", target->manifest.name);
        for (uint32_t l = 0; l < plan.layers; l++)
        for (int c = 0; c < 6; c++) plan.slot[l][c].off = UINT32_MAX;
    const LoraManifest* m = &target->manifest;
    uint64_t off = LORA_HEADER;
    for (int t = 0; t < m->ntargets; t++) {
        char module[LORA_MAX_MODULE];
        uint32_t row0, row1, rank, nblocks;
        if (off + LORA_MAX_MODULE + 16 > m->size_bytes)
            return refuse(reason, cap, "the staged .bin ends inside a target header");
        memcpy(module, plan.mem + off, LORA_MAX_MODULE);
        module[LORA_MAX_MODULE - 1] = 0;
        memcpy(&row0, plan.mem + off + 24, 4);
        memcpy(&row1, plan.mem + off + 28, 4);
        memcpy(&rank, plan.mem + off + 32, 4);
        memcpy(&nblocks, plan.mem + off + 36, 4);
        if (strcmp(module, m->target[t].module) || row0 != m->target[t].row0 || row1 != m->target[t].row1 ||
            rank != (uint32_t)m->target[t].rank)
            return refuse(reason, cap, "the staged .bin's target disagrees with the manifest");
        int c = class_of(module);
        if (c < 0) return refuse(reason, cap, "the staged .bin names a module the plan does not know");
        if (view->idx[c] == UINT32_MAX) return refuse(reason, cap, "the model the view describes has no such matrix");
        if (!nblocks || nblocks > plan.layers) return refuse(reason, cap, "a target's layer count is empty or past the model");
        // Whole matrices include the PMQ5 output gate. Retain the old q|k|v-only range for existing pairs,
        // but never accept a partial gate or a view whose projection geometry disagrees with its fingerprint.
        uint32_t d_in = view->cols[c], want_rows = view->rows[c];
        if (c == 4) {   // (4 == CLASSES index of wqkv)
            uint64_t query_rows = (uint64_t)m->fingerprint.heads * m->fingerprint.head_dim;
            uint64_t qkv_rows = query_rows + 2ull * m->fingerprint.kv_heads * m->fingerprint.head_dim;
            int gated = !strcmp(m->fingerprint.arch, "PMQ5") && want_rows == qkv_rows + query_rows;
            if ((want_rows != qkv_rows && !gated) || row0 != 0 || (row1 != qkv_rows && row1 != want_rows))
                return refuse(reason, cap, "the wqkv target must cover exactly q|k|v or the full gated matrix");
        } else if (row0 != 0 || row1 != want_rows) {
            return refuse(reason, cap, "a target's rows are not the whole matrix as the importer writes them");
        }
        off += 40;
        for (uint32_t b = 0; b < nblocks; b++) {
            if (off + 4 > m->size_bytes) return refuse(reason, cap, "the staged .bin ends inside a layer block");
            uint32_t layer;
            memcpy(&layer, plan.mem + off, 4);
            if (layer >= plan.layers) return refuse(reason, cap, "a block names a layer the model does not have");
            if (plan.slot[layer][c].off != UINT32_MAX)
                return refuse(reason, cap, "a layer is covered twice for the same matrix");
            uint64_t bytes = 4 + (uint64_t)2 * rank * d_in + (uint64_t)2 * (row1 - row0) * rank;
            if (off + bytes > m->size_bytes) return refuse(reason, cap, "a block runs past the staged .bin's end");
            // this layer's own kind decides where the class lives in its block: displacing the first instance's
            // index across kinds would bind the delta to the wrong tensor (or to none) on hybrid models
            uint8_t toff = (view->full_mask >> layer) & 1 ? view->off_full[c] : view->off_delta[c];
            if (toff == 0) return refuse(reason, cap, "the model's layer kind has no such matrix");
            LoraPlanSlot* s = &plan.slot[layer][c];
            s->tidx = view->layer_base[layer] + toff;
            s->off = (uint32_t)(off + 4);
            s->y0 = row0;
            s->y1 = row1;
            s->rank = rank;
            s->d_in = d_in;
            off += bytes;
        }
    }
    if (off != m->size_bytes) return refuse(reason, cap, "the staged .bin's blocks do not end where its size says");
    }

    // published: the plan is good (or frozen and already serving), so a retiring target can serve again, and the
    // old active retires -- its generations hold it by refs and it frees at its last generation's end, or right
    // away if none runs. The frozen path never writes the plan: a generation is reading it
    if (reg->active && reg->active != target) {
        LoraEntry* old = (LoraEntry*)reg->active;
        old->state = LORA_RETIRING;
        if (old->refs == 0) lora_free_entry(reg, old);
    }
    if (!frozen) {
        if (target->state == LORA_RETIRING) target->state = LORA_READY;
        target->plan = plan;
    }
    target->state = LORA_ACTIVE;
    reg->active = target;
    return 0;
}

// the memory goes back to the allocator and the slot becomes a hole for the next stage of the same adapter (the
// 100 cycles). Only ever called with refs == 0: a generation holding a ref keeps the memory and the plan alive.
static void lora_free_entry(LoraRegistry* reg, LoraEntry* e) {
    if (reg->free_fn && e->mem) reg->free_fn(reg->user, e->mem, e->reserved);
    reg->used -= e->reserved;
    reg->freed++;
    memset(e, 0, sizeof(*e));   // state LORA_ABSENT: the hole stays, the name frees for a re-stage
}

int lora_deactivate(LoraRegistry* reg, char* reason, size_t cap) {
    reason[0] = 0;
    if (!reg->active) return refuse(reason, cap, "no adapter is active");
    if (!reg->free_fn) return refuse(reason, cap, "the registry has no way to free: deactivate is refused");
    LoraEntry* e = (LoraEntry*)reg->active;
    reg->active = NULL;
    e->state = LORA_RETIRING;
    if (e->refs == 0) lora_free_entry(reg, e);   // (nothing runs with it: straight back to the arena)
    return 0;
}

const LoraPlan* lora_generation_begin(LoraRegistry* reg) {
    if (reg->gen) return &reg->gen->plan;   // (a generation is already open: hand the same frozen plan again)
    if (!reg->active) return NULL;
    LoraEntry* e = (LoraEntry*)reg->active;
    e->refs++;
    reg->gen = e;
    return &e->plan;
}

void lora_generation_end(LoraRegistry* reg) {
    if (!reg->gen) return;
    LoraEntry* e = reg->gen;
    reg->gen = NULL;
    if (e->refs > 0) e->refs--;
    if (e->state == LORA_RETIRING && e->refs == 0) lora_free_entry(reg, e);
}

const LoraPlanSlot* lora_plan_slot(const LoraPlan* plan, uint32_t layer, uint32_t tidx) {
    if (!plan || layer >= plan->layers) return NULL;
    const LoraPlanSlot* s = plan->slot[layer];
    for (int c = 0; c < 6; c++)
        if (s[c].off != UINT32_MAX && s[c].tidx == tidx) return &s[c];
    return NULL;
}

void lora_delta_ref(const LoraPlan* plan, uint32_t layer, uint32_t tidx, const float* x, float* y) {
    const LoraPlanSlot* s = lora_plan_slot(plan, layer, tidx);
    if (!s) return;
    const uint8_t* a = plan->mem + s->off;
    const uint8_t* b = a + (uint64_t)2 * s->rank * s->d_in;
    float dots[LORA_MAX_RANK];
    for (uint32_t r = 0; r < s->rank; r++) {
        float acc = 0;
        for (uint32_t c = 0; c < s->d_in; c++) acc += half(a + 2 * ((uint64_t)r * s->d_in + c)) * x[c];
        dots[r] = acc;
    }
    for (uint32_t i = 0; i < s->y1 - s->y0; i++) {
        float acc = 0;
        for (uint32_t r = 0; r < s->rank; r++) acc += half(b + 2 * ((uint64_t)i * s->rank + r)) * dots[r];
        y[s->y0 + i] += acc;
    }
}

void lora_registry_json(Sb* out, const LoraRegistry* reg, uint64_t arena_high_water) {
    static const char* const state_names[] = {"absent", "loading", "ready", "failed", "active", "retiring"};
    sb_str(out, "{\"active\":");
    if (reg->active)
        sb_json_str(out, reg->active->manifest.name, strlen(reg->active->manifest.name));
    else
        sb_str(out, "null");
    sb_str(out, ",\"budget\":");
    sb_int(out, (long long)reg->budget);
    sb_str(out, ",\"policy_budget\":");
    sb_int(out, (long long)reg->policy_budget);
    sb_str(out, ",\"used\":");
    sb_int(out, (long long)reg->used);
    sb_str(out, ",\"arena_high_water\":");
    sb_int(out, (long long)arena_high_water);
    sb_str(out, ",\"entries\":[");
    int first = 1;
    for (int i = 0; i < reg->n; i++) {
        const LoraEntry* e = &reg->entry[i];
        if (e->state == LORA_ABSENT) continue;
        sb_str(out, first ? "{" : ",{");   // one object per entry
        first = 0;
        sb_json_str(out, "name", 4);
        sb_str(out, ":");
        sb_json_str(out, e->manifest.name, strlen(e->manifest.name));
        sb_str(out, ",\"state\":");
        sb_json_str(out, state_names[e->state], strlen(state_names[e->state]));
        sb_str(out, ",\"refs\":");
        sb_int(out, e->refs);
        sb_str(out, ",\"reserved\":");
        sb_int(out, (long long)e->reserved);
        sb_str(out, "}");
    }
    sb_str(out, "]}");
}
