// immutable manifests and BEGIN/COMMIT journal over a capability-checked FS.
// metadata stays bounded; large block verification uses optional range reads.
#ifndef CHAT_KVCACHE_JOURNAL_H
#define CHAT_KVCACHE_JOURNAL_H

#include <stddef.h>
#include <stdint.h>

#include "sha256.h"

// metadata/list bounds; block readback never allocates its full payload size.
#define KV_JOURNAL_MAX_ID 96u
#define KV_JOURNAL_MAX_PRINCIPAL 64u
#define KV_JOURNAL_MAX_SESSION 64u
#define KV_MANIFEST_MAX_BLOCKS 64u
#define KV_JOURNAL_MAX_LIST 128u
#define KV_JOURNAL_MAX_FILE 65536u
#define KV_JOURNAL_BLOCK_CHUNK 16384u
#define KV_JOURNAL_MAX_RECORDS 65536u

typedef enum {
    KV_JOURNAL_OK = 0,
    KV_JOURNAL_ERR_ARG = -1,
    KV_JOURNAL_ERR_FS_CAPS = -2,
    KV_JOURNAL_ERR_IO = -3,
    KV_JOURNAL_ERR_LEASE = -4,
    KV_JOURNAL_ERR_GPU_PENDING = -5,
    KV_JOURNAL_ERR_CORRUPT = -6,
    KV_JOURNAL_ERR_NOT_FOUND = -7,
    KV_JOURNAL_ERR_BOUNDS = -8,
    KV_JOURNAL_ERR_AUTH = -9,
    KV_JOURNAL_ERR_BLOCK_HASH = -10
} KvJournalStatus;

const char* kv_journal_status_str(int status);

// Capacidades del backend FS (§7): reemplazo atomico dentro de un directorio,
// fsync de contenido de archivo y fsync de entrada de directorio. Ninguna se
// asume: sale del probe medido del backend.
typedef struct {
    int atomic_rename;
    int file_fsync;
    int dir_fsync;
} KvFsCaps;

// FS inyectable, rutas siempre relativas al raiz del journal.
// Contrato de read_file: 0 = OK, 1 = archivo no existe, < 0 = error I/O.
// Resto de callbacks: 0 = OK, != 0 = error.
typedef struct {
    void* ctx;
    int (*probe)(void* ctx, KvFsCaps* out);
    int (*read_file)(void* ctx, const char* relpath, uint8_t* buf, size_t cap, size_t* out_len);
    int (*write_file)(void* ctx, const char* relpath, const uint8_t* data, size_t len, int append);
    int (*fsync_file)(void* ctx, const char* relpath);
    int (*rename_atomic)(void* ctx, const char* src, const char* dst);
    int (*fsync_dir)(void* ctx, const char* reldir);
    int (*remove_file)(void* ctx, const char* relpath);
    int (*list_dir)(void* ctx, const char* reldir, char names[][KV_JOURNAL_MAX_ID], size_t max_names, size_t* out_count);
    // optional pair: an explicit per-block byte cap and bounded range reader.
    // read_range: 0 success (0 bytes = EOF, short reads may continue), 1 absent,
    // <0 I/O failure. offset is absolute; out_len must never exceed cap. files
    // are immutable under the caller's lease. both fields zero selects legacy
    // whole-file readback, whose block limit remains KV_JOURNAL_MAX_FILE.
    uint64_t max_block_bytes;
    int (*read_range)(void* ctx, const char* relpath, uint64_t offset,
                      uint8_t* buf, size_t cap, size_t* out_len);
    // optional bounded journal scan policy (both zero keeps legacy 64 KiB).
    // both nonzero require read_range; records <= KV_JOURNAL_MAX_RECORDS.
    // record count also bounds BEGIN tracking; reaching either cap refuses append.
    uint64_t max_journal_bytes;
    uint32_t max_journal_records;
} KvFsOps;

// Lease (§5/§7): exclusion y quiescencia para publicar/GC; gpu_pending inhibe
// liberacion de buffers en vuelo durante la recuperacion.
typedef struct {
    void* ctx;
    int (*acquire)(void* ctx);
    void (*release)(void* ctx);
    int (*gpu_pending)(void* ctx);
    int (*block_is_pinned)(void* ctx, const char* block_id);
} KvLeaseOps;

// Manifiesto inmutable versionado: se escribe una vez (fsync archivo + dir) y
// jamas se reescribe. manifest_sha es el sha256 del cuerpo serializado.
typedef struct {
    uint16_t format_version;    // siempre 1
    uint64_t seq;
    char manifest_id[KV_JOURNAL_MAX_ID];
    char parent_id[KV_JOURNAL_MAX_ID];      // vacio solo en el manifest raiz
    char principal[KV_JOURNAL_MAX_PRINCIPAL];
    char session[KV_JOURNAL_MAX_SESSION];
    uint32_t position;
    uint8_t identity_sha[SHA256_DIGEST];
    uint8_t sampler_sha[SHA256_DIGEST];
    uint32_t block_count;
    char block_ids[KV_MANIFEST_MAX_BLOCKS][KV_JOURNAL_MAX_ID];
    uint8_t block_shas[KV_MANIFEST_MAX_BLOCKS][SHA256_DIGEST];
    uint8_t manifest_sha[SHA256_DIGEST];
} KvManifest;

// Record del journal append-only (§7): longitud + tipo BEGIN/COMMIT + manifest
// id + sha256 propio. No es el mecanismo de publicacion.
#define KV_JOURNAL_REC_BEGIN 1u
#define KV_JOURNAL_REC_COMMIT 2u

typedef struct {
    uint8_t type;
    uint64_t seq;
    char manifest_id[KV_JOURNAL_MAX_ID];
} KvJournalRecord;

// Resultado de la recuperacion idempotente (§7).
typedef struct {
    int has_current;
    KvManifest current;
    uint32_t valid_journal_records;
    uint32_t repaired_commits;
    uint32_t orphaned_begins;
} KvJournalRecovery;

// --- Codecs (implementados en parte 1, kvcache_journal.c) ---
// Serialize/encode validan todo antes de escribir: ERR_ARG si args nulos o IDs
// inseguros, ERR_BOUNDS si cap no alcanza. Parse/decode validan checksum y
// campos: ERR_CORRUPT si magic/version/truncado/bytes sobrantes invalidos;
// parse limpia out en fallo.

int kv_manifest_serialize(const KvManifest* m, uint8_t* out, size_t cap, size_t* out_len);
int kv_manifest_parse(const uint8_t* in, size_t len, KvManifest* out, char err[128]);
int kv_journal_record_encode(const KvJournalRecord* r, uint8_t* out, size_t cap, size_t* out_len);
int kv_journal_record_decode(const uint8_t* in, size_t len, KvJournalRecord* out, size_t* consumed);

// publication/recovery/GC; every successful acquire is released on all paths.

int kv_journal_publish(const KvFsOps* fs, const KvLeaseOps* lease, const KvManifest* m, const uint8_t* const* block_bytes, const size_t* block_lens, char err[128]);
int kv_journal_recover(const KvFsOps* fs, const KvLeaseOps* lease, KvJournalRecovery* out, char err[128]);
int kv_journal_gc_orphans(const KvFsOps* fs, const KvLeaseOps* lease, uint32_t max_ancestors, uint32_t* removed_manifests, uint32_t* removed_blocks, char err[128]);

#endif
