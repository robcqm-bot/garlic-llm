/*
 * time_travel.c - Portable C99 Time Travel snapshots and COW branching over
 * P1-03 KvReg for P2-08 (PR-17). Zero malloc, strict atomic pin rollback.
 */
#include "time_travel.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

const char* tt_status_str(int status)
{
    switch (status) {
    case TT_OK:               return "ok";
    case TT_ERR_ARG:          return "err_arg";
    case TT_ERR_AUTH:         return "err_auth";
    case TT_ERR_NOT_FOUND:    return "err_not_found";
    case TT_ERR_FULL:         return "err_full";
    case TT_ERR_INCOMPAT:     return "err_incompat";
    case TT_ERR_KV:           return "err_kv";
    case TT_ERR_HAS_CHILDREN: return "err_has_children";
    default:                  return "err_unknown_status";
    }
}

static void set_err(char err[128], const char* msg)
{
    if (err != NULL) {
        if (msg != NULL) {
            snprintf(err, 128u, "%s", msg);
        } else {
            err[0] = '\0';
        }
    }
}

static int valid_ident(const char* s, size_t max_buf)
{
    size_t len = 0u;
    if (s == NULL) return 0;
    while (len < max_buf && s[len] != '\0') len++;
    if (len == 0u || len >= max_buf) return 0;
    for (size_t i = 0u; i < len; i++) {
        char c = s[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                 c == ':' || c == '@' || c == '-';
        if (!ok) return 0;
        if (c == '.' && i > 0u && s[i - 1u] == '.') return 0;
    }
    return 1;
}

static int valid_caller(const KvRegCaller* caller)
{
    return caller != NULL && caller->authenticated != 0 &&
           valid_ident(caller->principal, KV_REG_MAX_PRINCIPAL) &&
           valid_ident(caller->session, KV_REG_MAX_SESSION);
}

static int valid_version(const TtModelVersion* v)
{
    if (v == NULL) return 0;
    if (!valid_ident(v->model_id, TT_MAX_VER_STR)) return 0;
    if (!valid_ident(v->tokenizer_id, TT_MAX_VER_STR)) return 0;
    if (!valid_ident(v->arch, sizeof(v->arch))) return 0;
    return 1;
}

static int versions_match(const TtModelVersion* a, const TtModelVersion* b)
{
    return strcmp(a->model_id, b->model_id) == 0 &&
           strcmp(a->tokenizer_id, b->tokenizer_id) == 0 &&
           strcmp(a->arch, b->arch) == 0 &&
           a->weights_crc32 == b->weights_crc32 &&
           a->quant_mode == b->quant_mode;
}

static int valid_sampler(const TtSamplerState* sp)
{
    if (sp == NULL) return 0;
    if (!isfinite(sp->temperature) || sp->temperature < 0.0f) return 0;
    if (!isfinite(sp->top_p) || sp->top_p < 0.0f || sp->top_p > 1.0f) return 0;
    if (sp->trace_len > TT_MAX_TRACE_TOKENS) return 0;
    return 1;
}

static TtSnapshot* find_free_slot(TtStore* st)
{
    for (size_t i = 0u; i < TT_MAX_SNAPSHOTS; i++) {
        if (!st->snaps[i].active) return &st->snaps[i];
    }
    return NULL;
}

static const TtSnapshot* find_snap_const(const TtStore* st, uint64_t id)
{
    if (id == 0u) return NULL;
    for (size_t i = 0u; i < TT_MAX_SNAPSHOTS; i++) {
        if (st->snaps[i].active && st->snaps[i].id == id) return &st->snaps[i];
    }
    return NULL;
}

static TtSnapshot* find_snap_mut(TtStore* st, uint64_t id)
{
    if (id == 0u) return NULL;
    for (size_t i = 0u; i < TT_MAX_SNAPSHOTS; i++) {
        if (st->snaps[i].active && st->snaps[i].id == id) return &st->snaps[i];
    }
    return NULL;
}

static int acquire_block_pins(KvReg* reg, const KvRegCaller* caller,
                              const char block_ids[][KV_REG_MAX_ID],
                              size_t count, char err[128])
{
    size_t k = 0u;
    for (k = 0u; k < count; k++) {
        int rc = kv_reg_add_durable_ref(reg, caller, block_ids[k], err);
        if (rc != KV_REG_OK) {
            for (size_t j = 0u; j < k; j++) {
                char dummy[128];
                (void)kv_reg_release_durable_ref(reg, caller, block_ids[j], dummy);
            }
            return TT_ERR_KV;
        }
    }
    return TT_OK;
}

int tt_init(TtStore* st, KvReg* reg)
{
    if (st == NULL || reg == NULL) {
        return TT_ERR_ARG;
    }
    memset(st, 0, sizeof(*st));
    st->reg = reg;
    st->next_id = 1u;
    st->initialized = 1;
    return TT_OK;
}

int tt_create_snapshot(TtStore* st, const KvRegCaller* caller,
                       const TtCreateReq* req, uint64_t now_ms,
                       uint64_t* out_snap_id, char err[128])
{
    TtSnapshot* slot;
    char tmp_blocks[TT_MAX_BLOCKS_PER_SNAP][KV_REG_MAX_ID];
    char kv_err[128];

    set_err(err, NULL);
    if (out_snap_id != NULL) *out_snap_id = 0u;

    if (st == NULL || !st->initialized || req == NULL ||
        now_ms < st->last_ms || !valid_ident(req->label, TT_MAX_LABEL) ||
        !valid_version(req->version) || !valid_sampler(req->sampler) ||
        req->recurrent_state_sha == NULL || req->block_ids == NULL ||
        req->block_count == 0u || req->block_count > TT_MAX_BLOCKS_PER_SNAP) {
        set_err(err, "invalid create snapshot arguments");
        return TT_ERR_ARG;
    }
    if (!valid_caller(caller)) {
        set_err(err, "caller not authenticated or principal invalid");
        return TT_ERR_AUTH;
    }
    memset(tmp_blocks, 0, sizeof(tmp_blocks));
    for (size_t i = 0u; i < req->block_count; i++) {
        if (!valid_ident(req->block_ids[i], KV_REG_MAX_ID)) {
            set_err(err, "invalid block id in snapshot request");
            return TT_ERR_ARG;
        }
        for (size_t j = 0u; j < i; j++) {
            if (strcmp(tmp_blocks[j], req->block_ids[i]) == 0) {
                set_err(err, "duplicate block id in snapshot request");
                return TT_ERR_ARG;
            }
        }
        snprintf(tmp_blocks[i], sizeof(tmp_blocks[i]), "%s", req->block_ids[i]);
    }
    if (req->parent_id != 0u) {
        const TtSnapshot* parent = find_snap_const(st, req->parent_id);
        if (parent == NULL || strcmp(parent->owner, caller->principal) != 0) {
            set_err(err, "parent snapshot not found");
            return TT_ERR_NOT_FOUND;
        }
    }
    slot = find_free_slot(st);
    if (slot == NULL) {
        set_err(err, "snapshot store full");
        return TT_ERR_FULL;
    }
    if (acquire_block_pins(st->reg, caller,
                           (const char (*)[KV_REG_MAX_ID])tmp_blocks,
                           req->block_count, kv_err) != TT_OK) {
        set_err(err, kv_err[0] ? kv_err : "failed to pin KV blocks");
        return TT_ERR_KV;
    }

    memset(slot, 0, sizeof(*slot));
    slot->id = st->next_id++;
    slot->parent_id = req->parent_id;
    snprintf(slot->owner, sizeof(slot->owner), "%s", caller->principal);
    snprintf(slot->label, sizeof(slot->label), "%s", req->label);
    slot->version = *req->version;
    slot->sampler = *req->sampler;
    memcpy(slot->recurrent_state_sha, req->recurrent_state_sha, SHA256_DIGEST);
    slot->block_count = req->block_count;
    for (size_t i = 0u; i < req->block_count; i++) {
        memcpy(slot->block_ids[i], tmp_blocks[i], KV_REG_MAX_ID);
    }
    slot->created_ms = now_ms;
    slot->active = 1;
    st->active_count++;
    st->last_ms = now_ms;
    if (out_snap_id != NULL) *out_snap_id = slot->id;
    return TT_OK;
}

int tt_restore_snapshot(const TtStore* st, const KvRegCaller* caller,
                        uint64_t snap_id, const TtModelVersion* current_version,
                        TtSnapshot* out_snap, char err[128])
{
    const TtSnapshot* snap;
    set_err(err, NULL);
    if (out_snap != NULL) {
        memset(out_snap, 0, sizeof(*out_snap));
    }
    if (st == NULL || !st->initialized || snap_id == 0u ||
        !valid_version(current_version) || out_snap == NULL) {
        set_err(err, "invalid restore arguments");
        return TT_ERR_ARG;
    }
    if (!valid_caller(caller)) {
        set_err(err, "caller not authenticated");
        return TT_ERR_AUTH;
    }
    snap = find_snap_const(st, snap_id);
    if (snap == NULL || strcmp(snap->owner, caller->principal) != 0) {
        set_err(err, "snapshot not found");
        return TT_ERR_NOT_FOUND;
    }
    if (!versions_match(&snap->version, current_version)) {
        set_err(err, "model/tokenizer version incompatible with snapshot");
        return TT_ERR_INCOMPAT;
    }
    for (size_t i = 0u; i < snap->block_count; i++) {
        if (kv_reg_block_is_pinned(st->reg, snap->block_ids[i]) == 0) {
            set_err(err, "snapshot KV block missing or unpinned");
            return TT_ERR_KV;
        }
    }
    *out_snap = *snap;
    return TT_OK;
}

int tt_branch_snapshot(TtStore* st, const KvRegCaller* caller,
                       const TtBranchReq* req,
                       const TtModelVersion* current_version, uint64_t now_ms,
                       uint64_t* out_branch_id, char err[128])
{
    const TtSnapshot* parent;
    TtSnapshot* slot;
    char child_blocks[TT_MAX_BLOCKS_PER_SNAP][KV_REG_MAX_ID];
    uint8_t new_prefix[SHA256_DIGEST];
    char kv_err[128];

    set_err(err, NULL);
    if (out_branch_id != NULL) *out_branch_id = 0u;

    if (st == NULL || !st->initialized || req == NULL ||
        req->parent_snap_id == 0u || now_ms < st->last_ms ||
        !valid_ident(req->branch_label, TT_MAX_LABEL) ||
        !valid_ident(req->new_block_id, KV_REG_MAX_ID) ||
        !valid_version(current_version) ||
        req->parent_prefix_sha == NULL || req->token_ids == NULL ||
        req->positions == NULL) {
        set_err(err, "invalid branch arguments");
        return TT_ERR_ARG;
    }
    if (req->new_sampler != NULL && !valid_sampler(req->new_sampler)) {
        set_err(err, "invalid sampler state in branch request");
        return TT_ERR_ARG;
    }
    if (!valid_caller(caller)) {
        set_err(err, "caller not authenticated");
        return TT_ERR_AUTH;
    }
    parent = find_snap_const(st, req->parent_snap_id);
    if (parent == NULL || strcmp(parent->owner, caller->principal) != 0) {
        set_err(err, "parent snapshot not found");
        return TT_ERR_NOT_FOUND;
    }
    if (!versions_match(&parent->version, current_version)) {
        set_err(err, "model/tokenizer version incompatible with branch");
        return TT_ERR_INCOMPAT;
    }
    if (req->replace_block_index >= parent->block_count) {
        set_err(err, "replace_block_index out of range");
        return TT_ERR_ARG;
    }
    slot = find_free_slot(st);
    if (slot == NULL) {
        set_err(err, "snapshot store full");
        return TT_ERR_FULL;
    }
    memset(child_blocks, 0, sizeof(child_blocks));
    for (size_t i = 0u; i < parent->block_count; i++) {
        if (i == req->replace_block_index) {
            snprintf(child_blocks[i], sizeof(child_blocks[i]), "%s",
                     req->new_block_id);
        } else {
            if (strcmp(parent->block_ids[i], req->new_block_id) == 0) {
                set_err(err, "new_block_id collides with sibling block");
                return TT_ERR_ARG;
            }
            memcpy(child_blocks[i], parent->block_ids[i], KV_REG_MAX_ID);
        }
    }

    if (kv_reg_cow_fork_tail(st->reg, caller,
                             parent->block_ids[req->replace_block_index],
                             req->new_block_id, req->fork_pos,
                             req->parent_prefix_sha, req->token_ids,
                             req->positions, req->token_count,
                             new_prefix, kv_err) != KV_REG_OK) {
        set_err(err, kv_err[0] ? kv_err : "KV COW fork failed");
        return TT_ERR_KV;
    }
    if (acquire_block_pins(st->reg, caller,
                           (const char (*)[KV_REG_MAX_ID])child_blocks,
                           parent->block_count, kv_err) != TT_OK) {
        set_err(err, kv_err[0] ? kv_err : "failed to pin branched KV blocks");
        return TT_ERR_KV;
    }

    memset(slot, 0, sizeof(*slot));
    slot->id = st->next_id++;
    slot->parent_id = parent->id;
    snprintf(slot->owner, sizeof(slot->owner), "%s", caller->principal);
    snprintf(slot->label, sizeof(slot->label), "%s", req->branch_label);
    slot->version = parent->version;
    slot->sampler = (req->new_sampler != NULL) ? *req->new_sampler
                                               : parent->sampler;
    memcpy(slot->recurrent_state_sha, new_prefix, SHA256_DIGEST);
    slot->block_count = parent->block_count;
    for (size_t i = 0u; i < parent->block_count; i++) {
        memcpy(slot->block_ids[i], child_blocks[i], KV_REG_MAX_ID);
    }
    slot->created_ms = now_ms;
    slot->active = 1;
    st->active_count++;
    st->last_ms = now_ms;
    if (out_branch_id != NULL) *out_branch_id = slot->id;
    return TT_OK;
}

int tt_delete_snapshot(TtStore* st, const KvRegCaller* caller, uint64_t snap_id,
                       int refuse_if_parent, uint64_t now_ms, char err[128])
{
    TtSnapshot* snap;
    char kv_err[128];

    set_err(err, NULL);
    if (st == NULL || !st->initialized || snap_id == 0u ||
        now_ms < st->last_ms) {
        set_err(err, "invalid delete arguments");
        return TT_ERR_ARG;
    }
    if (!valid_caller(caller)) {
        set_err(err, "caller not authenticated");
        return TT_ERR_AUTH;
    }
    snap = find_snap_mut(st, snap_id);
    if (snap == NULL || strcmp(snap->owner, caller->principal) != 0) {
        set_err(err, "snapshot not found");
        return TT_ERR_NOT_FOUND;
    }
    if (refuse_if_parent != 0) {
        for (size_t i = 0u; i < TT_MAX_SNAPSHOTS; i++) {
            if (st->snaps[i].active && st->snaps[i].parent_id == snap_id) {
                set_err(err, "snapshot still has branched children");
                return TT_ERR_HAS_CHILDREN;
            }
        }
    }
    for (size_t i = 0u; i < snap->block_count; i++) {
        if (kv_reg_release_durable_ref(st->reg, caller, snap->block_ids[i],
                                       kv_err) != KV_REG_OK) {
            set_err(err, kv_err[0] ? kv_err : "failed to release durable ref");
            return TT_ERR_KV;
        }
    }
    memset(snap, 0, sizeof(*snap));
    st->active_count--;
    st->last_ms = now_ms;
    return TT_OK;
}

int tt_list_principal(const TtStore* st, const KvRegCaller* caller,
                      uint64_t* out_ids, size_t max_ids, size_t* out_count)
{
    size_t n = 0u;
    if (out_count != NULL) *out_count = 0u;
    if (out_ids != NULL && max_ids > 0u) {
        memset(out_ids, 0, max_ids * sizeof(*out_ids));
    }
    if (st == NULL || !st->initialized || out_ids == NULL || out_count == NULL ||
        max_ids == 0u) {
        return TT_ERR_ARG;
    }
    if (!valid_caller(caller)) {
        return TT_ERR_AUTH;
    }
    for (size_t i = 0u; i < TT_MAX_SNAPSHOTS && n < max_ids; i++) {
        if (st->snaps[i].active &&
            strcmp(st->snaps[i].owner, caller->principal) == 0) {
            out_ids[n++] = st->snaps[i].id;
        }
    }
    *out_count = n;
    return TT_OK;
}
