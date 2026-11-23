/*
 * gameplay_index.h - Portable P3-02 gate-guarded gameplay index.
 *
 * Strict C99, zero dynamic allocation. Enforces the fail-closed Experimento D
 * capture-route verification gate for live frame/clip ingestion while allowing
 * principal-isolated offline metadata indexing and timeline queries.
 */

#ifndef CHAT_GAMEPLAY_INDEX_H
#define CHAT_GAMEPLAY_INDEX_H

#include <stddef.h>
#include <stdint.h>

#define GIDX_MAX_ENTRIES   64u
#define GIDX_MAX_PRINCIPAL 48u
#define GIDX_MAX_TITLE     48u
#define GIDX_MAX_TAG       32u
#define GIDX_MAX_TEXT      192u

typedef enum GidxStatus {
    GIDX_OK = 0,
    GIDX_ERR_ARG = -1,
    GIDX_ERR_CAPTURE_GATE = -2,
    GIDX_ERR_AUTH = -3,
    GIDX_ERR_NOT_FOUND = -4,
    GIDX_ERR_FULL = -5,
    GIDX_ERR_BOUNDS = -6,
    GIDX_ERR_CLOCK = -7
} GidxStatus;

typedef struct GidxEntry {
    uint64_t id;
    char owner[GIDX_MAX_PRINCIPAL];
    char title_id[GIDX_MAX_TITLE];
    char tag[GIDX_MAX_TAG];
    char summary[GIDX_MAX_TEXT];
    uint64_t ts_ms;
    int is_live_capture;
    int is_private;
    int active;
} GidxEntry;

typedef struct GidxQuery {
    const char* principal;
    const char* opt_title_id;
    const char* opt_tag;
    const char* opt_text;
    uint64_t from_ms;
    uint64_t to_ms; /* 0 = unbounded */
    int include_shared;
    size_t max_hits;
} GidxQuery;

typedef struct GameplayIndex {
    GidxEntry entries[GIDX_MAX_ENTRIES];
    uint32_t count;
    uint64_t next_id;
    int has_clock;
    uint64_t last_ms;
    int capture_route_verified; /* Experimento D gate: default 0 */
    int initialized;
} GameplayIndex;

const char* gidx_status_str(int status);
int gidx_init(GameplayIndex* g, int capture_route_verified);
int gidx_set_capture_verified(GameplayIndex* g, int verified);
int gidx_record_offline(GameplayIndex* g, const char* principal,
                        const char* title_id, const char* tag,
                        const char* summary, uint64_t ts_ms, int is_private,
                        uint64_t* out_id);
int gidx_ingest_live_capture(GameplayIndex* g, const char* principal,
                             const char* title_id, const char* tag,
                             const char* summary, uint64_t ts_ms, int is_private,
                             uint64_t* out_id);
int gidx_query(const GameplayIndex* g, const GidxQuery* q, GidxEntry* out_hits,
               size_t* out_count);
int gidx_delete(GameplayIndex* g, const char* principal, uint64_t id);

#endif /* CHAT_GAMEPLAY_INDEX_H */
