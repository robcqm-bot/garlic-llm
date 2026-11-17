// LoRA adapters, part 1 of the hot-swap (see lora.h).
#include "lora.h"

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
    memcpy(dst, out->p, out->n);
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
    if (num != (double)(long long)num || num < 0 || num > 1e9) {   // (a whole number within long's reach, or no)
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
    if (int_field(pool, root, "size_bytes", &size, m->error, sizeof(m->error)) || size <= 0 || size > LORA_MAX_BIN) {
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

void lora_registry_init(LoraRegistry* reg, uint64_t budget, void* (*alloc_fn)(void* user, uint64_t bytes),
                        void* user) {
    memset(reg, 0, sizeof(*reg));
    reg->budget = budget;
    reg->alloc_fn = alloc_fn;
    reg->user = user;
}

// the staged .bin's header: LORA magic, version 1, target count, layer count — 16 bytes, then the weights
#define LORA_HEADER 16

static const char* bin_problem(const uint8_t* bin, uint64_t len, const LoraManifest* m) {
    static char problem[80];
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
    if (reg->n == LORA_MAX_ENTRIES) {
        snprintf(reg->error, sizeof(reg->error), "%s", "the registry is full");
        return NULL;
    }
    for (int i = 0; i < reg->n; i++)
        if (!strcmp(reg->entry[i].manifest.name, name)) {
            snprintf(reg->error, sizeof(reg->error), "%s", "an adapter with this name is already staged");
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
    LoraEntry* e = &reg->entry[reg->n++];
    memset(e, 0, sizeof(*e));
    e->state = LORA_READY;
    e->manifest = m;
    e->mem = mem;
    e->reserved = reserve;
    return e;
}
