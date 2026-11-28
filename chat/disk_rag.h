/*
 * disk_rag.h - Portable C99 verified read-only disk-backed BM25 RAG engine (.grag v1).
 *
 * Strict C99, zero per-query malloc, SHA-256 verified on open.
 * Suitable for PS4 Orbis OS and Windows/Linux host tests (-Wall -Wextra -Werror).
 */
#ifndef CHAT_DISK_RAG_H
#define CHAT_DISK_RAG_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define DRAG_MAGIC_0 'G'
#define DRAG_MAGIC_1 'R'
#define DRAG_MAGIC_2 'A'
#define DRAG_MAGIC_3 'G'
#define DRAG_VERSION 1u
#define DRAG_HEADER_SIZE 64u
#define DRAG_RECORD_SIZE 128u
#define DRAG_MAX_DOCS 2048u
#define DRAG_MAX_ID 32u
#define DRAG_MAX_TOPIC 24u
#define DRAG_MAX_TITLE 48u
#define DRAG_MAX_TEXT 1200u
#define DRAG_SNIPPET_MAX 512u
#define DRAG_MAX_QUERY_TERMS 16u
#define DRAG_MAX_FILE_BYTES (16u * 1024u * 1024u)

typedef enum DragStatus {
    DRAG_OK = 0,
    DRAG_ERR_ARG = -1,
    DRAG_ERR_IO = -2,
    DRAG_ERR_FORMAT = -3,
    DRAG_ERR_HASH = -4,
    DRAG_ERR_BOUNDS = -5,
    DRAG_ERR_NOT_OPEN = -6
} DragStatus;

typedef struct DragRecord {
    char id[DRAG_MAX_ID];
    char topic[DRAG_MAX_TOPIC];
    char title[DRAG_MAX_TITLE];
    uint32_t text_off;
    uint32_t text_len;
    uint32_t token_count;
} DragRecord;

typedef struct DragHit {
    char id[DRAG_MAX_ID];
    char topic[DRAG_MAX_TOPIC];
    char title[DRAG_MAX_TITLE];
    uint32_t score_x1000;
    char text[DRAG_SNIPPET_MAX];
} DragHit;

typedef struct DiskRag {
    FILE* fp;
    uint32_t doc_count;
    uint32_t payload_offset;
    uint64_t total_bytes;
    char path[256];
    char sha256_hex[65];
    DragRecord* records;
    int initialized;
} DiskRag;

/** Zero-initialize a DiskRag handle before drag_open(). */
void drag_init_struct(DiskRag* dr);

/** Open and SHA-256 verify a .grag v1 pack file. */
int drag_open(DiskRag* dr, const char* path);

/** Release record table and close underlying file handle. */
void drag_close(DiskRag* dr);

/** Query the disk-backed pack with BM25 ranking (zero per-query malloc). */
int drag_query(const DiskRag* dr,
               const char* query,
               const char* opt_topic,
               DragHit* hits,
               size_t max_hits,
               size_t* out_count);

/** Human-readable status string. */
const char* drag_status_str(int rc);

#endif
