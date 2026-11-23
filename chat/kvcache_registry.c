// PR-07a2 step 1.2 — KV block registry core (part 1 of 3): base helpers plus the nucleus
// (status_str, init, insert with LRU/budget, open_read H2 anti-spoof, write_inplace H8
// immutability, list_namespace, delete_principal, block_is_pinned). Refs/COW and lend/overlap
// land in the next two micro-dispatches. C99, allocation-free.
#include <stdio.h>
#include <string.h>

#include "kvcache_registry.h"

// ---- internal helpers ------------------------------------------------------

static void reg_set_err(char err[128], const char* msg) {
    if (err != NULL) {
        snprintf(err, 128, "%s", msg);
    }
}

static void reg_clear_err(char err[128]) {
    if (err != NULL) {
        err[0] = 0;
    }
}

// 1 when s is non-NULL, non-empty, shorter than max_buf and free of path separators
// ('/' and '\\') and traversal fragments ("." / ".."); 0 otherwise.
static int reg_safe_id(const char* s, size_t max_buf) {
    size_t len;
    size_t i;
    if (s == NULL || s[0] == 0) {
        return 0;
    }
    len = strlen(s);
    if (len >= max_buf) {
        return 0;
    }
    for (i = 0; i < len; i++) {
        if (s[i] == '/' || s[i] == '\\') {
            return 0;
        }
    }
    if (strcmp(s, ".") == 0 || strcmp(s, "..") == 0) {
        return 0;
    }
    return 1;
}

// 0 when the caller is authenticated with a sane principal; error status otherwise.
static int reg_auth_caller(const KvRegCaller* caller, char err[128]) {
    if (caller == NULL) {
        return KV_REG_ERR_ARG;
    }
    if (caller->authenticated == 0 || reg_safe_id(caller->principal, KV_REG_MAX_PRINCIPAL) == 0) {
        reg_set_err(err, "caller not authenticated or principal invalid");
        return KV_REG_ERR_AUTH;
    }
    return KV_REG_OK;
}

// Active slot (in_use, not evicted) whose block_id matches exactly; NULL when absent.
// Evicted slots still draining live_pins/durable_refs are invisible here; the unpin and
// release_durable paths use a slot lookup that includes evicted blocks instead.
static KvRegBlock* reg_find_block(const KvReg* reg, const char* block_id) {
    uint32_t i;
    for (i = 0; i < KV_REG_MAX_BLOCKS; i++) {
        const KvRegBlock* b = &reg->blocks[i];
        if (b->in_use != 0 && b->evicted == 0 && strcmp(b->block_id, block_id) == 0) {
            return (KvRegBlock*)b;
        }
    }
    return NULL;
}

// Slot lookup that also sees evicted/dropped blocks still draining live_pins/durable_refs,
// so a late unpin or durable release can trigger the deferred reg_physical_free exactly once.
static KvRegBlock* reg_find_any_slot(KvReg* reg, const char* block_id) {
    uint32_t i;
    for (i = 0; i < KV_REG_MAX_BLOCKS; i++) {
        KvRegBlock* b = &reg->blocks[i];
        if (b->in_use != 0 && strcmp(b->block_id, block_id) == 0) {
            return b;
        }
    }
    return NULL;
}

// Bracket every serving/mutating call with acquire/release and refuse to serve while the
// GPU still holds the layout (H10). On success the caller must reg_lease_end on every path.
static int reg_lease_begin(KvReg* reg, char err[128]) {
    if (reg->lease.acquire == NULL || reg->lease.release == NULL || reg->lease.gpu_pending == NULL) {
        reg_set_err(err, "lease ops not configured");
        return KV_REG_ERR_ARG;
    }
    if (reg->lease.acquire(reg->lease.ctx) != 0) {
        reg_set_err(err, "lease acquire failed");
        return KV_REG_ERR_LEASE;
    }
    if (reg->lease.gpu_pending(reg->lease.ctx) != 0) {
        reg->lease.release(reg->lease.ctx);
        reg_set_err(err, "gpu pending: serving must wait");
        return KV_REG_ERR_GPU_PENDING;
    }
    return KV_REG_OK;
}

static void reg_lease_end(KvReg* reg) {
    reg->lease.release(reg->lease.ctx);
}

// Destroy a block whose pins and durable refs have drained: account bytes (only when not
// already evicted), clear the slot and invoke on_free exactly once with saved copies.
static void reg_physical_free(KvReg* reg, KvRegBlock* b) {
    char saved_id[KV_REG_MAX_ID];
    uint64_t saved_bytes;
    if (b->live_pins != 0u || b->durable_refs != 0u) {
        return;
    }
    if (b->evicted == 0u) {
        if (reg->used_bytes >= b->bytes) {
            reg->used_bytes -= b->bytes;
        } else {
            reg->used_bytes = 0u;
        }
    }
    memcpy(saved_id, b->block_id, sizeof saved_id);
    saved_bytes = b->bytes;
    b->in_use = 0u;
    memset(b->payload, 0, sizeof b->payload);
    b->payload_len = 0;
    if (reg->free_ops.on_free != NULL) {
        reg->free_ops.on_free(reg->free_ops.ctx, saved_id, saved_bytes);
    }
    memset(b, 0, sizeof *b);
}

// Evict the least-recently-touched clean unpinned active block. Returns 0 when no candidate
// exists; 1 after marking it evicted (bytes accounted) and freeing it when unreferenced.
static int reg_evict_one_lru(KvReg* reg, uint32_t* out_evicted, uint32_t* out_freed) {
    KvRegBlock* victim = NULL;
    uint32_t i;
    for (i = 0; i < KV_REG_MAX_BLOCKS; i++) {
        KvRegBlock* b = &reg->blocks[i];
        if (b->in_use == 0 || b->evicted != 0 || b->live_pins != 0u) {
            continue;
        }
        if (victim == NULL || b->last_touch_tick < victim->last_touch_tick) {
            victim = b;
        }
    }
    if (victim == NULL) {
        return 0;
    }
    victim->evicted = 1u;
    if (reg->used_bytes >= victim->bytes) {
        reg->used_bytes -= victim->bytes;
    } else {
        reg->used_bytes = 0u;
    }
    if (out_evicted != NULL) {
        (*out_evicted)++;
    }
    if (victim->durable_refs == 0u) {
        reg_physical_free(reg, victim);
        if (out_freed != NULL) {
            (*out_freed)++;
        }
    }
    return 1;
}

// ---- public API ------------------------------------------------------------

const char* kv_reg_status_str(int status) {
    switch (status) {
    case KV_REG_OK:
        return "ok";
    case KV_REG_ERR_ARG:
        return "invalid argument";
    case KV_REG_ERR_AUTH:
        return "auth denied";
    case KV_REG_ERR_NOT_FOUND:
        return "block not found";
    case KV_REG_ERR_EXISTS:
        return "block already exists";
    case KV_REG_ERR_FULL:
        return "registry full";
    case KV_REG_ERR_BUDGET:
        return "byte budget exceeded";
    case KV_REG_ERR_LEASE:
        return "lease acquire failed";
    case KV_REG_ERR_GPU_PENDING:
        return "gpu pending";
    case KV_REG_ERR_IMMUTABLE:
        return "block immutable";
    case KV_REG_ERR_DIRTY:
        return "block dirty";
    case KV_REG_ERR_REF_UNDERFLOW:
        return "refcount underflow";
    case KV_REG_ERR_COW_SPLIT:
        return "cow split failed";
    case KV_REG_ERR_OVERFLOW:
        return "overflow";
    default:
        return "unknown status";
    }
}

int kv_reg_init(KvReg* reg, uint64_t budget_bytes, const KvRegLeaseOps* lease, const KvRegFreeOps* free_ops) {
    if (reg == NULL || lease == NULL || lease->acquire == NULL || lease->release == NULL ||
        lease->gpu_pending == NULL) {
        return KV_REG_ERR_ARG;
    }
    memset(reg, 0, sizeof *reg);
    reg->budget_bytes = budget_bytes;
    reg->lease = *lease;
    if (free_ops != NULL) {
        reg->free_ops = *free_ops;
    }
    reg->next_lend_id = 1u;
    return KV_REG_OK;
}

int kv_reg_insert(KvReg* reg, const KvRegCaller* caller, const KvRegBlockIn* in, char err[128]) {
    uint64_t span;
    uint32_t i;
    int slot = -1;
    int rc;
    KvRegBlock* b;

    reg_clear_err(err);
    if (reg == NULL || in == NULL) {
        reg_set_err(err, "registry or insert request is NULL");
        return KV_REG_ERR_ARG;
    }
    rc = reg_auth_caller(caller, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    if (reg_safe_id(in->block_id, KV_REG_MAX_ID) == 0) {
        reg_set_err(err, "invalid block id");
        return KV_REG_ERR_ARG;
    }
    if (in->identity_sha == NULL || in->prefix_id_sha == NULL) {
        reg_set_err(err, "missing identity or prefix digest");
        return KV_REG_ERR_ARG;
    }
    if (in->payload_len > KV_REG_MAX_PAYLOAD) {
        reg_set_err(err, "payload too large");
        return KV_REG_ERR_ARG;
    }
    if (in->payload_len != 0 && in->payload == NULL) {
        reg_set_err(err, "payload missing");
        return KV_REG_ERR_ARG;
    }
    if (in->pos_first > in->pos_last) {
        reg_set_err(err, "invalid position range");
        return KV_REG_ERR_ARG;
    }
    span = (uint64_t)in->pos_last - (uint64_t)in->pos_first + 1u;
    if ((uint64_t)in->valid_len > span) {
        reg_set_err(err, "valid_len exceeds position span");
        return KV_REG_ERR_ARG;
    }
    if (in->bytes_per_pos != 0u) {
        uint64_t need = (uint64_t)in->valid_len * (uint64_t)in->bytes_per_pos;
        if (need > in->bytes) {
            reg_set_err(err, "declared bytes smaller than valid geometry");
            return KV_REG_ERR_ARG;
        }
    }
    if (in->bytes > reg->budget_bytes) {
        reg_set_err(err, "block exceeds registry budget");
        return KV_REG_ERR_BUDGET;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    for (i = 0; i < KV_REG_MAX_BLOCKS; i++) {
        const KvRegBlock* s = &reg->blocks[i];
        if (s->in_use != 0 && strcmp(s->block_id, in->block_id) == 0) {
            reg_lease_end(reg);
            reg_set_err(err, "block id already exists");
            return KV_REG_ERR_EXISTS;
        }
    }
    while (reg->used_bytes > reg->budget_bytes - in->bytes) {
        if (reg_evict_one_lru(reg, NULL, NULL) == 0) {
            reg_lease_end(reg);
            reg_set_err(err, "budget exhausted and no evictable block");
            return KV_REG_ERR_BUDGET;
        }
    }
    for (i = 0; i < KV_REG_MAX_BLOCKS; i++) {
        if (reg->blocks[i].in_use == 0) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0) {
        reg_lease_end(reg);
        reg_set_err(err, "registry full");
        return KV_REG_ERR_FULL;
    }
    b = &reg->blocks[slot];
    memset(b, 0, sizeof *b);
    b->in_use = 1u;
    snprintf(b->block_id, sizeof b->block_id, "%s", in->block_id);
    snprintf(b->principal, sizeof b->principal, "%s", caller->principal);
    snprintf(b->session, sizeof b->session, "%s", caller->session);
    memcpy(b->identity_sha, in->identity_sha, SHA256_DIGEST);
    memcpy(b->prefix_id_sha, in->prefix_id_sha, SHA256_DIGEST);
    b->layer = in->layer;
    b->pos_first = in->pos_first;
    b->pos_last = in->pos_last;
    b->valid_len = in->valid_len;
    b->bytes_per_pos = in->bytes_per_pos;
    b->bytes = in->bytes;
    b->live_pins = in->initial_live_pins;
    b->durable_refs = in->initial_durable_refs;
    b->is_private = in->is_private;
    b->is_dirty = 0u;
    b->evicted = 0u;
    reg->tick++;
    b->last_touch_tick = reg->tick;
    if (in->payload_len != 0) {
        memcpy(b->payload, in->payload, in->payload_len);
    }
    b->payload_len = in->payload_len;
    reg->used_bytes += in->bytes;
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_open_read(KvReg* reg, const KvRegCaller* caller, const char* claimed_meta_principal, const char* block_id, uint8_t* out_buf, size_t cap, size_t* out_len, char err[128]) {
    KvRegBlock* b;
    int rc;

    if (out_len != NULL) {
        *out_len = 0;
    }
    reg_clear_err(err);
    if (reg == NULL || out_buf == NULL || out_len == NULL) {
        reg_set_err(err, "registry, output buffer or length pointer is NULL");
        return KV_REG_ERR_ARG;
    }
    rc = reg_auth_caller(caller, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    if (reg_safe_id(block_id, KV_REG_MAX_ID) == 0) {
        reg_set_err(err, "invalid block id");
        return KV_REG_ERR_ARG;
    }
    // H2 anti-spoof: a claimed metadata principal that differs from the authenticated caller
    // is rejected before any lookup, lease acquisition or buffer touch.
    if (claimed_meta_principal != NULL && claimed_meta_principal[0] != 0 &&
        strcmp(claimed_meta_principal, caller->principal) != 0) {
        reg_set_err(err, "claimed metadata principal does not match caller");
        return KV_REG_ERR_AUTH;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    b = reg_find_block(reg, block_id);
    if (b == NULL) {
        reg_lease_end(reg);
        reg_set_err(err, "block not found");
        return KV_REG_ERR_NOT_FOUND;
    }
    if (strcmp(b->principal, caller->principal) != 0) {
        reg_lease_end(reg);
        reg_set_err(err, "block belongs to another principal");
        return KV_REG_ERR_AUTH;
    }
    if (b->is_dirty != 0u) {
        reg_lease_end(reg);
        reg_set_err(err, "block is dirty");
        return KV_REG_ERR_DIRTY;
    }
    if (cap < b->payload_len) {
        reg_lease_end(reg);
        reg_set_err(err, "output buffer too small");
        return KV_REG_ERR_ARG;
    }
    if (b->payload_len != 0) {
        memcpy(out_buf, b->payload, b->payload_len);
    }
    *out_len = b->payload_len;
    reg->tick++;
    b->last_touch_tick = reg->tick;
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_write_inplace(KvReg* reg, const KvRegCaller* caller, const char* block_id, const uint8_t* data, size_t len, char err[128]) {
    KvRegBlock* b;
    int rc;

    reg_clear_err(err);
    if (reg == NULL) {
        reg_set_err(err, "registry is NULL");
        return KV_REG_ERR_ARG;
    }
    rc = reg_auth_caller(caller, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    if (reg_safe_id(block_id, KV_REG_MAX_ID) == 0) {
        reg_set_err(err, "invalid block id");
        return KV_REG_ERR_ARG;
    }
    if (len > KV_REG_MAX_PAYLOAD || (len != 0 && data == NULL)) {
        reg_set_err(err, "invalid write payload");
        return KV_REG_ERR_ARG;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    b = reg_find_block(reg, block_id);
    if (b == NULL) {
        reg_lease_end(reg);
        reg_set_err(err, "block not found");
        return KV_REG_ERR_NOT_FOUND;
    }
    if (strcmp(b->principal, caller->principal) != 0) {
        reg_lease_end(reg);
        reg_set_err(err, "block belongs to another principal");
        return KV_REG_ERR_AUTH;
    }
    // H8 immutability: only the private owner may write, and only while the block is not
    // shared (no durable refs, at most one live pin), not evicted and still clean.
    if (b->is_private == 0u || b->durable_refs > 0u || b->live_pins > 1u || b->evicted != 0u ||
        b->is_dirty != 0u) {
        reg_lease_end(reg);
        reg_set_err(err, "block is immutable in its current state");
        return KV_REG_ERR_IMMUTABLE;
    }
    if (len != 0) {
        memcpy(b->payload, data, len);
    }
    b->payload_len = len;
    reg->tick++;
    b->last_touch_tick = reg->tick;
    // In-place content bypasses the codec; the block stays clean and readable: is_dirty is
    // reserved for unbounded overlap collisions against active kv_hi lends (H10).
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_list_namespace(const KvReg* reg, const KvRegCaller* caller, const char* target_principal, char out_ids[][KV_REG_MAX_ID], size_t max_ids, size_t* out_count, char err[128]) {
    uint32_t i;
    size_t n = 0;
    int rc;

    if (out_count != NULL) {
        *out_count = 0;
    }
    reg_clear_err(err);
    if (reg == NULL || out_ids == NULL || out_count == NULL) {
        reg_set_err(err, "registry, output ids or count pointer is NULL");
        return KV_REG_ERR_ARG;
    }
    rc = reg_auth_caller(caller, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    if (target_principal == NULL || target_principal[0] == 0) {
        reg_set_err(err, "target principal missing");
        return KV_REG_ERR_ARG;
    }
    if (strcmp(target_principal, caller->principal) != 0) {
        reg_set_err(err, "listing is restricted to the caller's own principal");
        return KV_REG_ERR_AUTH;
    }
    for (i = 0; i < KV_REG_MAX_BLOCKS && n < max_ids; i++) {
        const KvRegBlock* b = &reg->blocks[i];
        if (b->in_use == 0 || b->evicted != 0 || strcmp(b->principal, caller->principal) != 0) {
            continue;
        }
        snprintf(out_ids[n], KV_REG_MAX_ID, "%s", b->block_id);
        n++;
    }
    *out_count = n;
    return KV_REG_OK;
}

int kv_reg_delete_principal(KvReg* reg, const KvRegCaller* caller, const char* target_principal, uint32_t* out_dropped, uint32_t* out_freed, char err[128]) {
    uint32_t i;
    uint32_t dropped = 0u;
    uint32_t freed = 0u;
    int rc;

    if (out_dropped != NULL) {
        *out_dropped = 0u;
    }
    if (out_freed != NULL) {
        *out_freed = 0u;
    }
    reg_clear_err(err);
    if (reg == NULL) {
        reg_set_err(err, "registry is NULL");
        return KV_REG_ERR_ARG;
    }
    rc = reg_auth_caller(caller, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    if (target_principal == NULL || target_principal[0] == 0) {
        reg_set_err(err, "target principal missing");
        return KV_REG_ERR_ARG;
    }
    if (strcmp(target_principal, caller->principal) != 0) {
        reg_set_err(err, "wipe is restricted to the caller's own principal");
        return KV_REG_ERR_AUTH;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    for (i = 0; i < KV_REG_MAX_BLOCKS; i++) {
        KvRegBlock* b = &reg->blocks[i];
        if (b->in_use == 0 || b->evicted != 0 || strcmp(b->principal, target_principal) != 0) {
            continue;
        }
        b->evicted = 1u;
        if (reg->used_bytes >= b->bytes) {
            reg->used_bytes -= b->bytes;
        } else {
            reg->used_bytes = 0u;
        }
        dropped++;
        if (b->live_pins == 0u && b->durable_refs == 0u) {
            reg_physical_free(reg, b);
            freed++;
        }
    }
    if (out_dropped != NULL) {
        *out_dropped = dropped;
    }
    if (out_freed != NULL) {
        *out_freed = freed;
    }
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_block_is_pinned(const KvReg* reg, const char* block_id) {
    const KvRegBlock* b = NULL;
    uint32_t i;
    if (reg == NULL || block_id == NULL) {
        return 0;
    }
    for (i = 0; i < KV_REG_MAX_BLOCKS; i++) {
        const KvRegBlock* s = &reg->blocks[i];
        if (s->in_use != 0 && strcmp(s->block_id, block_id) == 0) {
            b = s;
            break;
        }
    }
    return (b != NULL && (b->live_pins > 0u || b->durable_refs > 0u)) ? 1 : 0;
}

// ---- refs / eviction / COW (part 2 of 3) -----------------------------------

int kv_reg_pin_live(KvReg* reg, const KvRegCaller* caller, const char* block_id, char err[128]) {
    KvRegBlock* b;
    int rc;
    reg_clear_err(err);
    if (reg == NULL || block_id == NULL) {
        reg_set_err(err, "registry or block id pointer is NULL");
        return KV_REG_ERR_ARG;
    }
    rc = reg_auth_caller(caller, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    if (reg_safe_id(block_id, KV_REG_MAX_ID) == 0) {
        reg_set_err(err, "block id invalid");
        return KV_REG_ERR_ARG;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    b = reg_find_block(reg, block_id);
    if (b == NULL) {
        reg_lease_end(reg);
        reg_set_err(err, "block not found");
        return KV_REG_ERR_NOT_FOUND;
    }
    // Multiple generations/sessions of the same principal may share read access: only the
    // principal must match.
    if (strcmp(b->principal, caller->principal) != 0) {
        reg_lease_end(reg);
        reg_set_err(err, "block belongs to another principal");
        return KV_REG_ERR_AUTH;
    }
    if (b->live_pins == UINT32_MAX) {
        reg_lease_end(reg);
        reg_set_err(err, "live pin counter overflow");
        return KV_REG_ERR_OVERFLOW;
    }
    b->live_pins++;
    reg->tick++;
    b->last_touch_tick = reg->tick;
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_unpin_live(KvReg* reg, const KvRegCaller* caller, const char* block_id, char err[128]) {
    KvRegBlock* b;
    int rc;
    reg_clear_err(err);
    if (reg == NULL || block_id == NULL) {
        reg_set_err(err, "registry or block id pointer is NULL");
        return KV_REG_ERR_ARG;
    }
    rc = reg_auth_caller(caller, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    if (reg_safe_id(block_id, KV_REG_MAX_ID) == 0) {
        reg_set_err(err, "block id invalid");
        return KV_REG_ERR_ARG;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    b = reg_find_any_slot(reg, block_id);
    if (b == NULL) {
        reg_lease_end(reg);
        reg_set_err(err, "block not found");
        return KV_REG_ERR_NOT_FOUND;
    }
    if (strcmp(b->principal, caller->principal) != 0) {
        reg_lease_end(reg);
        reg_set_err(err, "block belongs to another principal");
        return KV_REG_ERR_AUTH;
    }
    if (b->live_pins == 0u) {
        reg_lease_end(reg);
        reg_set_err(err, "live pin underflow");
        return KV_REG_ERR_REF_UNDERFLOW;
    }
    b->live_pins--;
    if (b->evicted != 0u && b->live_pins == 0u && b->durable_refs == 0u) {
        reg_physical_free(reg, b);
    }
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_add_durable_ref(KvReg* reg, const KvRegCaller* caller, const char* block_id, char err[128]) {
    KvRegBlock* b;
    int rc;
    reg_clear_err(err);
    if (reg == NULL || block_id == NULL) {
        reg_set_err(err, "registry or block id pointer is NULL");
        return KV_REG_ERR_ARG;
    }
    rc = reg_auth_caller(caller, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    if (reg_safe_id(block_id, KV_REG_MAX_ID) == 0) {
        reg_set_err(err, "block id invalid");
        return KV_REG_ERR_ARG;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    b = reg_find_block(reg, block_id);
    if (b == NULL) {
        reg_lease_end(reg);
        reg_set_err(err, "block not found");
        return KV_REG_ERR_NOT_FOUND;
    }
    if (strcmp(b->principal, caller->principal) != 0) {
        reg_lease_end(reg);
        reg_set_err(err, "block belongs to another principal");
        return KV_REG_ERR_AUTH;
    }
    if (b->durable_refs == UINT32_MAX) {
        reg_lease_end(reg);
        reg_set_err(err, "durable ref counter overflow");
        return KV_REG_ERR_OVERFLOW;
    }
    b->durable_refs++;
    b->is_private = 0u;
    reg->tick++;
    b->last_touch_tick = reg->tick;
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_release_durable_ref(KvReg* reg, const KvRegCaller* caller, const char* block_id, char err[128]) {
    KvRegBlock* b;
    int rc;
    reg_clear_err(err);
    if (reg == NULL || block_id == NULL) {
        reg_set_err(err, "registry or block id pointer is NULL");
        return KV_REG_ERR_ARG;
    }
    rc = reg_auth_caller(caller, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    if (reg_safe_id(block_id, KV_REG_MAX_ID) == 0) {
        reg_set_err(err, "block id invalid");
        return KV_REG_ERR_ARG;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    b = reg_find_any_slot(reg, block_id);
    if (b == NULL) {
        reg_lease_end(reg);
        reg_set_err(err, "block not found");
        return KV_REG_ERR_NOT_FOUND;
    }
    if (strcmp(b->principal, caller->principal) != 0) {
        reg_lease_end(reg);
        reg_set_err(err, "block belongs to another principal");
        return KV_REG_ERR_AUTH;
    }
    if (b->durable_refs == 0u) {
        reg_lease_end(reg);
        reg_set_err(err, "durable ref underflow");
        return KV_REG_ERR_REF_UNDERFLOW;
    }
    b->durable_refs--;
    if (b->evicted != 0u && b->live_pins == 0u && b->durable_refs == 0u) {
        reg_physical_free(reg, b);
    }
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_drop_block(KvReg* reg, const KvRegCaller* caller, const char* block_id, char err[128]) {
    KvRegBlock* b;
    int rc;
    reg_clear_err(err);
    if (reg == NULL || block_id == NULL) {
        reg_set_err(err, "registry or block id pointer is NULL");
        return KV_REG_ERR_ARG;
    }
    rc = reg_auth_caller(caller, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    if (reg_safe_id(block_id, KV_REG_MAX_ID) == 0) {
        reg_set_err(err, "block id invalid");
        return KV_REG_ERR_ARG;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    b = reg_find_block(reg, block_id);
    if (b == NULL) {
        reg_lease_end(reg);
        reg_set_err(err, "block not found");
        return KV_REG_ERR_NOT_FOUND;
    }
    if (strcmp(b->principal, caller->principal) != 0) {
        reg_lease_end(reg);
        reg_set_err(err, "block belongs to another principal");
        return KV_REG_ERR_AUTH;
    }
    // Mark evicted and account bytes; reg_physical_free destroys immediately and invokes
    // on_free only when no live pins/durable refs remain, otherwise it is deferred until
    // the last unpin/release drains both counters.
    b->evicted = 1u;
    if (reg->used_bytes >= b->bytes) {
        reg->used_bytes -= b->bytes;
    } else {
        reg->used_bytes = 0u;
    }
    reg_physical_free(reg, b);
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_evict_to_budget(KvReg* reg, uint64_t target_bytes, uint32_t* out_evicted, uint32_t* out_freed, char err[128]) {
    uint32_t ev = 0u;
    uint32_t fr = 0u;
    int rc;
    if (out_evicted != NULL) {
        *out_evicted = 0u;
    }
    if (out_freed != NULL) {
        *out_freed = 0u;
    }
    reg_clear_err(err);
    if (reg == NULL) {
        reg_set_err(err, "registry is NULL");
        return KV_REG_ERR_ARG;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    while (reg->used_bytes > target_bytes) {
        if (reg_evict_one_lru(reg, &ev, &fr) == 0) {
            break;
        }
    }
    if (out_evicted != NULL) {
        *out_evicted = ev;
    }
    if (out_freed != NULL) {
        *out_freed = fr;
    }
    if (reg->used_bytes > target_bytes) {
        reg_lease_end(reg);
        reg_set_err(err, "budget target unreachable");
        return KV_REG_ERR_BUDGET;
    }
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_cow_fork_tail(KvReg* reg, const KvRegCaller* caller, const char* src_block_id, const char* new_block_id, uint32_t fork_pos, const uint8_t parent_prefix_sha[SHA256_DIGEST], const uint32_t* token_ids, const uint32_t* positions, size_t token_count, uint8_t out_new_prefix_sha[SHA256_DIGEST], char err[128]) {
    KvRegBlock* src;
    KvRegBlock* child;
    uint8_t new_prefix[SHA256_DIGEST];
    uint32_t valid_len_new;
    uint64_t cp;
    uint64_t new_bytes;
    size_t copy_len;
    uint32_t i;
    int rc;
    reg_clear_err(err);
    if (reg == NULL || src_block_id == NULL || new_block_id == NULL || parent_prefix_sha == NULL ||
        token_ids == NULL || positions == NULL || out_new_prefix_sha == NULL) {
        reg_set_err(err, "registry, ids, digests or token arrays pointer is NULL");
        return KV_REG_ERR_ARG;
    }
    rc = reg_auth_caller(caller, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    if (reg_safe_id(src_block_id, KV_REG_MAX_ID) == 0 || reg_safe_id(new_block_id, KV_REG_MAX_ID) == 0) {
        reg_set_err(err, "block id invalid");
        return KV_REG_ERR_ARG;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    for (i = 0; i < KV_REG_MAX_BLOCKS; i++) {
        const KvRegBlock* s = &reg->blocks[i];
        if (s->in_use != 0 && strcmp(s->block_id, new_block_id) == 0) {
            reg_lease_end(reg);
            reg_set_err(err, "new block id already exists");
            return KV_REG_ERR_EXISTS;
        }
    }
    src = reg_find_block(reg, src_block_id);
    if (src == NULL) {
        reg_lease_end(reg);
        reg_set_err(err, "source block not found");
        return KV_REG_ERR_NOT_FOUND;
    }
    if (strcmp(src->principal, caller->principal) != 0) {
        reg_lease_end(reg);
        reg_set_err(err, "block belongs to another principal");
        return KV_REG_ERR_AUTH;
    }
    if (src->is_dirty != 0u) {
        reg_lease_end(reg);
        reg_set_err(err, "source block is dirty");
        return KV_REG_ERR_DIRTY;
    }
    // Partial COW split rule: the fork tail starts strictly inside the parent range and
    // stays within its validated length.
    if (fork_pos <= src->pos_first || fork_pos > src->pos_last ||
        (fork_pos - src->pos_first) > src->valid_len) {
        reg_lease_end(reg);
        reg_set_err(err, "fork position outside splittable parent range");
        return KV_REG_ERR_COW_SPLIT;
    }
    valid_len_new = fork_pos - src->pos_first;
    if (valid_len_new == 0u || token_count != (size_t)valid_len_new) {
        reg_lease_end(reg);
        reg_set_err(err, "token count does not match fork tail length");
        return KV_REG_ERR_COW_SPLIT;
    }
    if (src->bytes_per_pos > 0u) {
        cp = (uint64_t)valid_len_new * (uint64_t)src->bytes_per_pos;
        if (cp > (uint64_t)src->payload_len || cp > (uint64_t)KV_REG_MAX_PAYLOAD || cp > src->bytes) {
            reg_lease_end(reg);
            reg_set_err(err, "fork tail exceeds parent payload bounds");
            return KV_REG_ERR_COW_SPLIT;
        }
        copy_len = (size_t)cp;
        new_bytes = cp;
    } else {
        cp = 0u;
        copy_len = src->payload_len;
        new_bytes = src->bytes;
    }
    if (kv_prefix_id(src->identity_sha, parent_prefix_sha, token_ids, positions, token_count, new_prefix) != KV_BLOCK_OK) {
        reg_lease_end(reg);
        reg_set_err(err, "prefix id computation failed");
        return KV_REG_ERR_COW_SPLIT;
    }
    if (new_bytes > reg->budget_bytes) {
        reg_lease_end(reg);
        reg_set_err(err, "fork exceeds registry budget");
        return KV_REG_ERR_BUDGET;
    }
    // H10 blindaje: pin src for the duration of the fork so reg_evict_one_lru can
    // never evict or free it while its payload is copied into the child.
    uint32_t saved_pins = src->live_pins;
    if (src->live_pins == 0u) {
        src->live_pins = 1u;
    }
    while (reg->used_bytes > reg->budget_bytes - new_bytes) {
        uint32_t ev = 0u;
        uint32_t fr = 0u;
        if (reg_evict_one_lru(reg, &ev, &fr) == 0) {
            break;
        }
    }
    if (reg->used_bytes > reg->budget_bytes - new_bytes) {
        src->live_pins = saved_pins;
        reg_lease_end(reg);
        reg_set_err(err, "registry over budget after eviction");
        return KV_REG_ERR_BUDGET;
    }
    child = NULL;
    for (i = 0; i < KV_REG_MAX_BLOCKS; i++) {
        if (reg->blocks[i].in_use == 0) {
            child = &reg->blocks[i];
            break;
        }
    }
    if (child == NULL) {
        src->live_pins = saved_pins;
        reg_lease_end(reg);
        reg_set_err(err, "registry is full");
        return KV_REG_ERR_FULL;
    }
    // Create the private child; the source block is never mutated (data, refs or payload).
    memset(child, 0, sizeof *child);
    child->in_use = 1u;
    snprintf(child->block_id, KV_REG_MAX_ID, "%s", new_block_id);
    snprintf(child->principal, KV_REG_MAX_PRINCIPAL, "%s", src->principal);
    snprintf(child->session, KV_REG_MAX_SESSION, "%s", src->session);
    memcpy(child->identity_sha, src->identity_sha, SHA256_DIGEST);
    memcpy(child->prefix_id_sha, new_prefix, SHA256_DIGEST);
    child->layer = src->layer;
    child->pos_first = src->pos_first;
    child->pos_last = fork_pos - 1u;
    child->valid_len = valid_len_new;
    child->bytes_per_pos = src->bytes_per_pos;
    child->bytes = new_bytes;
    child->live_pins = 0u;
    child->durable_refs = 0u;
    child->is_private = 1u;
    child->is_dirty = 0u;
    child->evicted = 0u;
    reg->tick++;
    child->last_touch_tick = reg->tick;
    memcpy(child->payload, src->payload, copy_len);
    child->payload_len = copy_len;
    reg->used_bytes += new_bytes;
    memcpy(out_new_prefix_sha, new_prefix, SHA256_DIGEST);
    src->live_pins = saved_pins;
    reg_lease_end(reg);
    return KV_REG_OK;
}

// ---- lend / overlap accounting (H10, part 3 of 3) ---------------------------

// Layout equality for lending (§5): two lends coincide only when every split fact matches.
static int reg_layout_eq(const KvLendLayout* a, const KvLendLayout* b) {
    return a->tq == b->tq && a->tq_split == b->tq_split &&
           a->lend_ctx == b->lend_ctx && a->kv_split == b->kv_split;
}

// Semi-open interval overlap: [a0,a1) intersects [b0,b1).
static int reg_ranges_overlap_u64(uint64_t a0, uint64_t a1, uint64_t b0, uint64_t b1) {
    return a0 < b1 && b0 < a1;
}

int kv_reg_lend_register(KvReg* reg, const KvLendLayout* layout, uint32_t pos_begin, uint32_t pos_end, uint32_t* out_range_id, char err[128]) {
    KvLendRange* r = NULL;
    uint32_t i;
    int rc;
    reg_clear_err(err);
    if (out_range_id != NULL) {
        *out_range_id = 0u;
    }
    if (reg == NULL || layout == NULL || out_range_id == NULL || pos_begin >= pos_end) {
        reg_set_err(err, "invalid argument");
        return KV_REG_ERR_ARG;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    for (i = 0; i < KV_REG_MAX_LEND_RANGES; i++) {
        if (reg->lends[i].in_use == 0) {
            r = &reg->lends[i];
            break;
        }
    }
    if (r == NULL) {
        reg_lease_end(reg);
        reg_set_err(err, "lend range table is full");
        return KV_REG_ERR_FULL;
    }
    r->id = reg->next_lend_id++;
    if (reg->next_lend_id == 0u) {
        reg->next_lend_id = 1u;
    }
    r->layout = *layout;
    r->pos_begin = pos_begin;
    r->pos_end = pos_end;
    r->in_use = 1u;
    r->active_lent = 1u;
    r->dirty = 0u;
    r->retained = 1u;
    *out_range_id = r->id;
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_lend_return(KvReg* reg, uint32_t range_id, char err[128]) {
    KvLendRange* r = NULL;
    uint32_t i;
    int rc;
    reg_clear_err(err);
    if (reg == NULL || range_id == 0u) {
        reg_set_err(err, "invalid argument");
        return KV_REG_ERR_ARG;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    for (i = 0; i < KV_REG_MAX_LEND_RANGES; i++) {
        if (reg->lends[i].in_use != 0 && reg->lends[i].id == range_id) {
            r = &reg->lends[i];
            break;
        }
    }
    if (r == NULL) {
        reg_lease_end(reg);
        reg_set_err(err, "lend range not found");
        return KV_REG_ERR_NOT_FOUND;
    }
    // §5/H10: returning by itself neither invalidates nor cleans content — only the
    // outstanding flag flips; dirty/retained and block is_dirty stay untouched.
    r->active_lent = 0u;
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_notify_overlap_write(KvReg* reg, const KvLendLayout* layout, uint32_t write_pos_begin, uint32_t write_pos_end, int overlap_provably_bounded, uint32_t* out_dirty_ranges, uint32_t* out_dirty_blocks, char err[128]) {
    uint32_t dirty_ranges = 0u;
    uint32_t dirty_blocks = 0u;
    uint32_t i;
    uint32_t j;
    int rc;
    if (out_dirty_ranges != NULL) {
        *out_dirty_ranges = 0u;
    }
    if (out_dirty_blocks != NULL) {
        *out_dirty_blocks = 0u;
    }
    reg_clear_err(err);
    if (reg == NULL || layout == NULL) {
        reg_set_err(err, "invalid argument");
        return KV_REG_ERR_ARG;
    }
    if (overlap_provably_bounded != 0 && write_pos_begin >= write_pos_end) {
        reg_set_err(err, "invalid argument");
        return KV_REG_ERR_ARG;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    for (i = 0; i < KV_REG_MAX_LEND_RANGES; i++) {
        KvLendRange* r = &reg->lends[i];
        if (r->in_use == 0 || r->retained == 0) {
            continue;
        }
        if (overlap_provably_bounded == 0) {
            // Conservative invalidation (§5): every retained range and every active
            // block overlapping it is marked dirty; content must be rebuilt before reuse.
            r->dirty = 1u;
            dirty_ranges++;
            for (j = 0; j < KV_REG_MAX_BLOCKS; j++) {
                KvRegBlock* b = &reg->blocks[j];
                if (b->in_use != 0 && b->evicted == 0 &&
                    reg_ranges_overlap_u64(b->pos_first, (uint64_t)b->pos_last + 1u, r->pos_begin, r->pos_end) &&
                    b->is_dirty == 0u) {
                    b->is_dirty = 1u;
                    dirty_blocks++;
                }
            }
            continue;
        }
        if (!(reg_layout_eq(&r->layout, layout) &&
              reg_ranges_overlap_u64(r->pos_begin, r->pos_end, write_pos_begin, write_pos_end))) {
            continue;
        }
        r->dirty = 1u;
        dirty_ranges++;
        for (j = 0; j < KV_REG_MAX_BLOCKS; j++) {
            KvRegBlock* b = &reg->blocks[j];
            if (b->in_use == 0 || b->evicted != 0) {
                continue;
            }
            if (reg_ranges_overlap_u64(b->pos_first, (uint64_t)b->pos_last + 1u, write_pos_begin, write_pos_end) &&
                reg_ranges_overlap_u64(b->pos_first, (uint64_t)b->pos_last + 1u, r->pos_begin, r->pos_end) &&
                b->is_dirty == 0u) {
                b->is_dirty = 1u;
                dirty_blocks++;
            }
        }
    }
    if (out_dirty_ranges != NULL) {
        *out_dirty_ranges = dirty_ranges;
    }
    if (out_dirty_blocks != NULL) {
        *out_dirty_blocks = dirty_blocks;
    }
    reg_lease_end(reg);
    return KV_REG_OK;
}

int kv_reg_lend_release_verified(KvReg* reg, uint32_t range_id, int content_rebuilt_verified, char err[128]) {
    KvLendRange* r = NULL;
    uint32_t i;
    int rc;
    reg_clear_err(err);
    if (reg == NULL || range_id == 0u || content_rebuilt_verified == 0) {
        reg_set_err(err, "invalid argument");
        return KV_REG_ERR_ARG;
    }
    rc = reg_lease_begin(reg, err);
    if (rc != KV_REG_OK) {
        return rc;
    }
    for (i = 0; i < KV_REG_MAX_LEND_RANGES; i++) {
        if (reg->lends[i].in_use != 0 && reg->lends[i].id == range_id) {
            r = &reg->lends[i];
            break;
        }
    }
    if (r == NULL) {
        reg_lease_end(reg);
        reg_set_err(err, "lend range not found");
        return KV_REG_ERR_NOT_FOUND;
    }
    if (r->active_lent != 0u) {
        reg_lease_end(reg);
        reg_set_err(err, "lend range still outstanding: return it first");
        return KV_REG_ERR_ARG;
    }
    memset(r, 0, sizeof *r);
    reg_lease_end(reg);
    return KV_REG_OK;
}
