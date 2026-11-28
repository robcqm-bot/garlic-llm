/*
 * memory_rag.h - Portable C99 header for per-user isolated persistent memory
 * and local hybrid RAG (lexical + dense), Wave 5 Track 1 (P2-01 + P2-02 step 1.1).
 *
 * Strict C99, no malloc, no OS dependencies. Suitable for -Wall -Wextra -Werror.
 */
#ifndef CHAT_MEMORY_RAG_H
#define CHAT_MEMORY_RAG_H

#include <stddef.h>
#include <stdint.h>

#include "sha256.h"

/* ------------------------------------------------------------------ */
/* Capacity limits                                                     */
/* ------------------------------------------------------------------ */

/** Maximum number of entries in a memory store. */
#define MEM_MAX_ENTRIES 64u
/** Maximum length (incl. NUL) of a principal (user) identifier. */
#define MEM_MAX_PRINCIPAL 64u
/** Maximum length (incl. NUL) of an entry key. */
#define MEM_MAX_KEY 64u
/** Maximum length (incl. NUL) of entry text. */
#define MEM_MAX_TEXT 512u
/** Dimensionality of the local dense embedding vectors. */
#define MEM_EMBED_DIM 32u
/** Serialization magic: LE bytes 'G','M','D','B'. */
#define MEM_MAGIC 0x42444D47u
/** Serialization format version. */
#define MEM_VERSION 1u

/* ------------------------------------------------------------------ */
/* Status codes                                                        */
/* ------------------------------------------------------------------ */

/** Status codes returned by the memory API. */
typedef enum MemStatus {
    MEM_OK = 0,
    MEM_ERR_ARG = -1,      /**< Invalid argument (NULL pointer, empty key...). */
    MEM_ERR_AUTH = -2,     /**< Caller not authenticated or not the owner. */
    MEM_ERR_NOT_FOUND = -3 /**< Entry does not exist (or already expired). */
    ,
    MEM_ERR_FULL = -4,     /**< Store has no free slots. */
    MEM_ERR_BOUNDS = -5,   /**< Text/embed/key exceeds configured limits. */
    MEM_ERR_CORRUPT = -6   /**< Serialized blob failed validation. */
} MemStatus;

/* ------------------------------------------------------------------ */
/* Data structures                                                     */
/* ------------------------------------------------------------------ */

/** Identity of the caller requesting an operation. */
typedef struct MemCaller {
    char principal[MEM_MAX_PRINCIPAL]; /**< Principal (user) identifier. */
    int authenticated;                 /**< Non-zero if authenticated. */
} MemCaller;

/** One persistent memory entry. */
typedef struct MemEntry {
    uint64_t id;                       /**< Unique entry id. */
    char owner[MEM_MAX_PRINCIPAL];     /**< Owning principal. */
    char key[MEM_MAX_KEY];             /**< User-facing key. */
    char text[MEM_MAX_TEXT];           /**< Stored text payload. */
    uint16_t text_len;                 /**< Text length in bytes (excl. NUL). */
    int is_private;                    /**< Non-zero if not shareable. */
    uint64_t created_ms;               /**< Creation timestamp (ms). */
    uint64_t updated_ms;               /**< Last update timestamp (ms). */
    uint64_t expires_ms;               /**< Expiry timestamp (ms); 0 = never. */
    float embed[MEM_EMBED_DIM];        /**< Dense embedding vector. */
    int has_embed;                     /**< Non-zero if embed is valid. */
    int active;                        /**< Non-zero if slot is in use. */
} MemEntry;

/** Parameters for creating/updating an entry. */
typedef struct MemPutReq {
    const char* key;      /**< Entry key; may be NULL or empty. Only when non-empty enables upsert by (owner, key). */
    const char* text;     /**< Text payload (required). */
    size_t text_len;      /**< Payload length in bytes. */
    int is_private;       /**< Non-zero for a private entry. */
    uint64_t ttl_ms;      /**< Time-to-live in ms; 0 = no expiry. */
    const float* embed;   /**< Optional dense embedding; may be NULL. */
    size_t embed_dim;     /**< Embedding dimension when embed != NULL. */
} MemPutReq;

/** Hybrid retrieval query (lexical + dense). */
typedef struct MemQuery {
    const char* text;     /**< Lexical query text; may be NULL. */
    const float* embed;   /**< Dense query vector; may be NULL. */
    size_t embed_dim;     /**< Embedding dimension when embed != NULL. */
    float alpha;          /**< Dense weight in [0.0..1.0]: 1.0 = dense only, 0.0 = lexical only; hybrid = alpha*dense + (1-alpha)*lexical. */
    int include_shared;   /**< Non-zero to include other principals' shared entries. */
    size_t top_k;         /**< Maximum number of hits requested. */
} MemQuery;

/** One search result. */
typedef struct MemHit {
    uint64_t id;               /**< Matched entry id. */
    char owner[MEM_MAX_PRINCIPAL]; /**< Owner principal. */
    char key[MEM_MAX_KEY];     /**< Entry key. */
    float score;               /**< Final hybrid score. */
    float lexical_score;       /**< Lexical component [0,1]. */
    float dense_score;         /**< Dense (cosine) component, bounded to [0,1]. */
    uint64_t updated_ms;       /**< Entry last-update timestamp (ms). */
    int is_private;            /**< Non-zero if the hit is private. */
} MemHit;

/** Observability counters for a search call. */
typedef struct MemSearchStats {
    uint32_t candidates_scanned; /**< Active entries examined. */
    uint32_t expired_skipped;    /**< Active entries skipped as expired. */
    uint32_t isolated_skipped;   /**< Foreign private entries skipped. */
    uint32_t hits_returned;      /**< Hits written to the output array. */
} MemSearchStats;

/** In-memory persistent memory store (fixed capacity, no allocation). */
typedef struct MemStore {
    MemEntry entries[MEM_MAX_ENTRIES]; /**< Fixed-size slot array. */
    uint32_t active_count;             /**< Number of active slots. */
    uint64_t next_id;                  /**< Next id to assign. */
    uint64_t generation;               /**< Bumped on every mutation. */
    uint64_t last_ms;                  /**< Timestamp of last mutation. */
    int initialized;                   /**< Non-zero after mem_store_init. */
} MemStore;

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

/** @brief Return a short human-readable name for a MemStatus code. */
const char* mem_status_str(int status);

/** @brief Initialize a store to an empty, consistent state. @return MEM_OK or MEM_ERR_ARG. */
int mem_store_init(MemStore* st);

/** @brief Create or update an entry owned by the caller. On success writes *@p out_id. */
int mem_put(MemStore* st, const MemCaller* caller, const MemPutReq* req,
            uint64_t now_ms, uint64_t* out_id);

/** @brief Fetch one entry by id, enforcing ownership or shared visibility. */
int mem_get(const MemStore* st, const MemCaller* caller, uint64_t id,
            uint64_t now_ms, int include_shared, MemEntry* out);

/** @brief Delete one entry owned by the caller. */
int mem_delete(MemStore* st, const MemCaller* caller, uint64_t id, uint64_t now_ms);

/** @brief Delete all entries owned by the caller. On success writes the count. */
int mem_purge_principal(MemStore* st, const MemCaller* caller,
                        uint64_t now_ms, uint32_t* out_purged);

/** @brief Reclaim all expired slots store-wide. On success writes the count. */
int mem_gc_expired(MemStore* st, uint64_t now_ms, uint32_t* out_reclaimed);

/** @brief Hybrid (lexical+dense) search visible to the caller, ranked by score. */
int mem_search(const MemStore* st, const MemCaller* caller, const MemQuery* q,
               uint64_t now_ms, MemHit* out_hits, size_t out_cap,
               size_t* out_count, MemSearchStats* out_stats);

/** @brief Number of bytes mem_serialize needs for @p st (0 on invalid input). */
size_t mem_snapshot_size(const MemStore* st);

/** @brief Serialize the store into @p out (capacity @p cap); writes length. */
int mem_serialize(const MemStore* st, uint8_t* out, size_t cap, size_t* out_len);

/** @brief Validate and load a serialized blob into @p st, resetting it first. */
int mem_deserialize(MemStore* st, const uint8_t* buf, size_t len);

#endif /* CHAT_MEMORY_RAG_H */
