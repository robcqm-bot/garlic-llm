/* gameplay_index.c - Portable P3-02 gate-guarded gameplay index. */
#include "gameplay_index.h"

#include <string.h>

static char lower_ascii(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static int valid_ident(const char* s, size_t max_buf)
{
    size_t n = 0u;
    if (!s) { return 0; }
    while (s[n] != '\0') {
        char c = s[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' ||
              c == ':' || c == '@' || c == '-')) {
            return 0;
        }
        n++;
        if (n >= max_buf) { return 0; }
    }
    return n > 0u;
}

static int contains_ci(const char* hay, const char* needle)
{
    size_t hlen, nlen;
    if (!needle || needle[0] == '\0') { return 1; }
    hlen = strlen(hay);
    nlen = strlen(needle);
    if (nlen > hlen) { return 0; }
    for (size_t i = 0u; i + nlen <= hlen; i++) {
        size_t j = 0u;
        while (j < nlen && lower_ascii(hay[i + j]) == lower_ascii(needle[j])) {
            j++;
        }
        if (j == nlen) { return 1; }
    }
    return 0;
}

static int insert_entry(GameplayIndex* g, const char* principal,
                        const char* title_id, const char* tag,
                        const char* summary, uint64_t ts_ms, int is_live,
                        int is_private, uint64_t* out_id)
{
    size_t slen, tlen, klen, plen;
    GidxEntry* slot = NULL;

    if (out_id) { *out_id = 0u; }
    if (!g || !g->initialized || !valid_ident(principal, GIDX_MAX_PRINCIPAL) ||
        !valid_ident(title_id, GIDX_MAX_TITLE) ||
        !valid_ident(tag, GIDX_MAX_TAG) || !summary) {
        return GIDX_ERR_ARG;
    }
    slen = strlen(summary);
    if (slen == 0u) { return GIDX_ERR_ARG; }
    if (slen >= GIDX_MAX_TEXT) { return GIDX_ERR_BOUNDS; }
    if (g->has_clock && ts_ms < g->last_ms) { return GIDX_ERR_CLOCK; }

    for (uint32_t i = 0u; i < GIDX_MAX_ENTRIES; i++) {
        if (!g->entries[i].active) {
            slot = &g->entries[i];
            break;
        }
    }
    if (!slot) { return GIDX_ERR_FULL; }

    memset(slot, 0, sizeof(*slot));
    plen = strlen(principal);
    tlen = strlen(title_id);
    klen = strlen(tag);
    slot->id = g->next_id++;
    memcpy(slot->owner, principal, plen);
    memcpy(slot->title_id, title_id, tlen);
    memcpy(slot->tag, tag, klen);
    memcpy(slot->summary, summary, slen);
    slot->ts_ms = ts_ms;
    slot->is_live_capture = is_live ? 1 : 0;
    slot->is_private = is_private ? 1 : 0;
    slot->active = 1;

    g->count++;
    g->has_clock = 1;
    g->last_ms = ts_ms;
    if (out_id) { *out_id = slot->id; }
    return GIDX_OK;
}

const char* gidx_status_str(int status)
{
    switch (status) {
        case GIDX_OK:               return "ok";
        case GIDX_ERR_ARG:          return "err-arg";
        case GIDX_ERR_CAPTURE_GATE: return "err-capture-gate";
        case GIDX_ERR_AUTH:         return "err-auth";
        case GIDX_ERR_NOT_FOUND:    return "err-not-found";
        case GIDX_ERR_FULL:         return "err-full";
        case GIDX_ERR_BOUNDS:       return "err-bounds";
        case GIDX_ERR_CLOCK:        return "err-clock";
        default:                    return "unknown-status";
    }
}

int gidx_init(GameplayIndex* g, int capture_route_verified)
{
    if (!g) { return GIDX_ERR_ARG; }
    memset(g, 0, sizeof(*g));
    g->next_id = 1u;
    g->capture_route_verified = capture_route_verified ? 1 : 0;
    g->initialized = 1;
    return GIDX_OK;
}

int gidx_set_capture_verified(GameplayIndex* g, int verified)
{
    if (!g || !g->initialized) { return GIDX_ERR_ARG; }
    g->capture_route_verified = verified ? 1 : 0;
    return GIDX_OK;
}

int gidx_record_offline(GameplayIndex* g, const char* principal,
                        const char* title_id, const char* tag,
                        const char* summary, uint64_t ts_ms, int is_private,
                        uint64_t* out_id)
{
    return insert_entry(g, principal, title_id, tag, summary, ts_ms, 0,
                        is_private, out_id);
}

int gidx_ingest_live_capture(GameplayIndex* g, const char* principal,
                             const char* title_id, const char* tag,
                             const char* summary, uint64_t ts_ms, int is_private,
                             uint64_t* out_id)
{
    if (!g || !g->initialized) { return GIDX_ERR_ARG; }
    if (!g->capture_route_verified) {
        if (out_id) { *out_id = 0u; }
        return GIDX_ERR_CAPTURE_GATE;
    }
    return insert_entry(g, principal, title_id, tag, summary, ts_ms, 1,
                        is_private, out_id);
}

int gidx_query(const GameplayIndex* g, const GidxQuery* q, GidxEntry* out_hits,
               size_t* out_count)
{
    size_t n = 0u;
    if (out_count) { *out_count = 0u; }
    if (!g || !g->initialized || !q || !out_count ||
        !valid_ident(q->principal, GIDX_MAX_PRINCIPAL)) {
        return GIDX_ERR_ARG;
    }
    if (q->max_hits > 0u && !out_hits) { return GIDX_ERR_ARG; }

    for (uint32_t i = 0u; i < GIDX_MAX_ENTRIES; i++) {
        const GidxEntry* e = &g->entries[i];
        int same_owner;
        if (!e->active) { continue; }
        same_owner = strcmp(e->owner, q->principal) == 0;
        if (!same_owner && (e->is_private || !q->include_shared)) { continue; }
        if (e->ts_ms < q->from_ms) { continue; }
        if (q->to_ms > 0u && e->ts_ms > q->to_ms) { continue; }
        if (q->opt_title_id && q->opt_title_id[0] != '\0' &&
            strcmp(e->title_id, q->opt_title_id) != 0) {
            continue;
        }
        if (q->opt_tag && q->opt_tag[0] != '\0' &&
            strcmp(e->tag, q->opt_tag) != 0) {
            continue;
        }
        if (!contains_ci(e->summary, q->opt_text)) { continue; }

        if (n < q->max_hits) {
            size_t pos = n;
            while (pos > 0u && out_hits[pos - 1u].ts_ms < e->ts_ms) {
                out_hits[pos] = out_hits[pos - 1u];
                pos--;
            }
            out_hits[pos] = *e;
            n++;
        } else if (q->max_hits > 0u &&
                   e->ts_ms > out_hits[q->max_hits - 1u].ts_ms) {
            size_t pos = q->max_hits - 1u;
            while (pos > 0u && out_hits[pos - 1u].ts_ms < e->ts_ms) {
                out_hits[pos] = out_hits[pos - 1u];
                pos--;
            }
            out_hits[pos] = *e;
        }
    }

    *out_count = n;
    return GIDX_OK;
}

int gidx_delete(GameplayIndex* g, const char* principal, uint64_t id)
{
    if (!g || !g->initialized || id == 0u ||
        !valid_ident(principal, GIDX_MAX_PRINCIPAL)) {
        return GIDX_ERR_ARG;
    }
    for (uint32_t i = 0u; i < GIDX_MAX_ENTRIES; i++) {
        GidxEntry* e = &g->entries[i];
        if (e->active && e->id == id) {
            if (strcmp(e->owner, principal) != 0) { return GIDX_ERR_AUTH; }
            memset(e, 0, sizeof(*e));
            g->count--;
            return GIDX_OK;
        }
    }
    return GIDX_ERR_NOT_FOUND;
}
