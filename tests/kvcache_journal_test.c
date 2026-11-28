// Host tests for chat/kvcache_journal.c — PR-07a3 parte 2: codecs GVKM/GVKJ, guardas de
// publicacion (§7), matriz de recuperacion ante crashes (H7) y GC de huerfanos (H9), todo
// sobre un mock portable en memoria de KvFsOps/KvLeaseOps (contrato de callbacks segun
// chat/kvcache_journal.h: read_file 0/1/<0, write_file append, rename_atomic reemplaza dst,
// list_dir nombres base de "."/"manifests"/"blocks"). Los puntos de crash se inyectan por
// traza: cada escenario hace un dry-run sin inyeccion para capturar la secuencia exacta de
// ops de esa publicacion, restaura el estado y la repite con la op k fallando (la op que
// falla no muta nada y toda op posterior falla tambien: semantica de crash).
// Build+run (registrado en tests/run.py):
//   toolchain/zig/zig.exe cc -std=c99 -Wall -Wextra -Werror -g -I chat chat/kvcache_journal.c chat/sha256.c tests/kvcache_journal_test.c -o build/hardware-s060/kv-a3/kvcache_journal_test.exe
//   build/hardware-s060/kv-a3/kvcache_journal_test.exe
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kvcache_journal.h"
#include "sha256.h"

static int fails, checks;
#define CHECK(c)                                                                \
    do {                                                                        \
        checks++;                                                               \
        if (!(c)) {                                                             \
            fails++;                                                            \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                 \
        }                                                                       \
    } while (0)

// fatal prerequisite: a condition the following assertions RELY on (above all a clean
// publish/recover that seeds the state under test). Never skipped and never hidden: the
// run stops here with exit 2 after printing which prerequisite broke.
#define REQUIRE(c)                                                              \
    do {                                                                        \
        checks++;                                                               \
        if (!(c)) {                                                             \
            fails++;                                                            \
            printf("FATAL %s:%d: %s\n", __FILE__, __LINE__, #c);                \
            printf("%d checks, %d failed (fatal prerequisite, stopping)\n", checks, fails); \
            exit(2);                                                            \
        }                                                                       \
    } while (0)

// ---------------------------------------------------------------- mock FS ---
#define MOCK_MAX_FILES 48
#define MOCK_PATH_CAP 160
#define MOCK_TRACE_CAP 256
#define BLK_LEN 512u

typedef struct {
    char relpath[MOCK_PATH_CAP];
    uint8_t data[KV_JOURNAL_MAX_FILE];
    size_t len;
    int exists;
} MockFile;

typedef struct {
    char op[8];
    char path[MOCK_PATH_CAP];
    char path2[MOCK_PATH_CAP];
    int append;
} MockTraceOp;

typedef struct {
    MockFile files[MOCK_MAX_FILES];
    size_t nfiles;
    KvFsCaps caps;
    // contadores de ops
    size_t n_write, n_fsync_file, n_rename, n_fsync_dir, n_remove;
    // inyeccion de crash: las ops contadas [0..fail_after_ops) triunfan, la op
    // fail_after_ops (y todas las siguientes) fallan SIN mutar nada; -1 = apagado.
    // Ops contadas: write_file, fsync_file, rename_atomic, fsync_dir.
    long fail_after_ops;
    long op_count;
    // corrupcion de readback: tras la write_file numero N (1-based), se altera un byte
    // de lo ya almacenado (simula storage que corrompe despues del write); -1 = apagado.
    long corrupt_write_index;
    long write_count;
    // traza de ops exitosas (write/rename/fsyncf) para ubicar los puntos de crash §7
    MockTraceOp trace[MOCK_TRACE_CAP];
    size_t ntrace;
} MockFs;

static MockFs g_fs;
// ----------------------------------------------------------- mock lease ---
typedef struct {
    int fail_acquire;
    int acquire_count;
    int release_count;
    int gpu_pending;
    char pinned[8][KV_JOURNAL_MAX_ID];
    size_t n_pinned;
} MockLease;

static MockLease g_lease;

static int mock_lease_acquire(void* ctx) {
    MockLease* l = (MockLease*)ctx;
    l->acquire_count++;
    return l->fail_acquire ? 1 : 0;
}

static void mock_lease_release(void* ctx) {
    MockLease* l = (MockLease*)ctx;
    l->release_count++;
}

static int mock_lease_gpu_pending(void* ctx) {
    MockLease* l = (MockLease*)ctx;
    return l->gpu_pending;
}

static int mock_lease_is_pinned(void* ctx, const char* block_id) {
    MockLease* l = (MockLease*)ctx;
    for (size_t i = 0; i < l->n_pinned && i < 8; i++) {
        if (strcmp(l->pinned[i], block_id) == 0) return 1;
    }
    return 0;
}

// -------------------------------------------------------------- mock fs ---
static void mock_trace_add(const char* op, const char* p1, const char* p2, int append) {
    if (g_fs.ntrace >= MOCK_TRACE_CAP) return;
    MockTraceOp* t = &g_fs.trace[g_fs.ntrace++];
    snprintf(t->op, sizeof t->op, "%s", op);
    snprintf(t->path, sizeof t->path, "%s", p1 ? p1 : "");
    snprintf(t->path2, sizeof t->path2, "%s", p2 ? p2 : "");
    t->append = append;
}

// crash point: la op contada idx falla (sin mutar nada) si idx >= fail_after_ops;
// op_count avanza siempre, asi toda op posterior falla tambien.
static int mock_check_fail(void) {
    long idx = g_fs.op_count++;
    if (g_fs.fail_after_ops >= 0 && idx >= g_fs.fail_after_ops) return 1;
    return 0;
}

static int mock_find(const char* relpath) {
    for (size_t i = 0; i < g_fs.nfiles; i++) {
        if (g_fs.files[i].exists && strcmp(g_fs.files[i].relpath, relpath) == 0) return (int)i;
    }
    return -1;
}

static MockFile* mock_alloc(const char* relpath) {
    for (size_t i = 0; i < g_fs.nfiles; i++) {
        MockFile* f = &g_fs.files[i];
        if (f->exists && strcmp(f->relpath, relpath) == 0) return f;
    }
    MockFile* f = NULL;
    for (size_t i = 0; i < g_fs.nfiles; i++) {
        if (!g_fs.files[i].exists) {
            f = &g_fs.files[i];
            break;
        }
    }
    if (!f) {
        if (g_fs.nfiles >= MOCK_MAX_FILES) return NULL;
        f = &g_fs.files[g_fs.nfiles++];
    }
    memset(f->data, 0, sizeof f->data);
    f->len = 0;
    snprintf(f->relpath, sizeof f->relpath, "%s", relpath);
    f->exists = 1;
    return f;
}

static int mock_probe(void* ctx, KvFsCaps* out) {
    (void)ctx;
    if (!out) return -1;
    *out = g_fs.caps;
    return 0;
}

static int mock_read_file(void* ctx, const char* relpath, uint8_t* buf, size_t cap, size_t* out_len) {
    (void)ctx;
    if (!relpath || !buf || !out_len) return -1;
    int idx = mock_find(relpath);
    if (idx < 0) return 1;
    const MockFile* f = &g_fs.files[idx];
    if (f->len > cap) return -1;
    memcpy(buf, f->data, f->len);
    *out_len = f->len;
    return 0;
}

static int mock_write_file(void* ctx, const char* relpath, const uint8_t* data, size_t len, int append) {
    (void)ctx;
    if (mock_check_fail()) return 1;
    if (!relpath) return -1;
    MockFile* f = NULL;
    int idx = mock_find(relpath);
    if (idx >= 0) {
        f = &g_fs.files[idx];
    } else {
        f = mock_alloc(relpath);
        if (!f) return -1;
    }
    if (append == 0) {
        if (len > KV_JOURNAL_MAX_FILE) return -1;
        memset(f->data, 0, sizeof f->data);
        if (len > 0 && data) memcpy(f->data, data, len);
        f->len = len;
    } else {
        if (f->len + len > KV_JOURNAL_MAX_FILE) return -1;
        if (len > 0 && data) memcpy(f->data + f->len, data, len);
        f->len += len;
    }
    g_fs.n_write++;
    g_fs.write_count++;
    if (g_fs.corrupt_write_index > 0 && g_fs.write_count == g_fs.corrupt_write_index && f->len > 0) {
        f->data[0] ^= 0xffu;
    }
    mock_trace_add("write", relpath, NULL, append);
    return 0;
}

static int mock_fsync_file(void* ctx, const char* relpath) {
    (void)ctx;
    if (mock_check_fail()) return 1;
    mock_trace_add("fsyncf", relpath ? relpath : "", NULL, 0);
    g_fs.n_fsync_file++;
    return 0;
}

static int mock_fsync_dir(void* ctx, const char* reldir) {
    (void)ctx;
    if (mock_check_fail()) return 1;
    mock_trace_add("fsyncd", reldir ? reldir : "", NULL, 0);
    g_fs.n_fsync_dir++;
    return 0;
}

static int mock_rename_atomic(void* ctx, const char* src, const char* dst) {
    (void)ctx;
    if (mock_check_fail()) return 1;
    if (!src || !dst) return -1;
    int s = mock_find(src);
    if (s < 0) return -1;
    int d = mock_find(dst);
    MockFile* sf = &g_fs.files[s];
    if (d >= 0 && d != s) {
        MockFile* df = &g_fs.files[d];
        memset(df->data, 0, sizeof df->data);
        memcpy(df->data, sf->data, sf->len);
        df->len = sf->len;
        df->exists = 1;
        memset(sf->data, 0, sizeof sf->data);
        sf->len = 0;
        sf->exists = 0;
    } else {
        snprintf(sf->relpath, sizeof sf->relpath, "%s", dst);
    }
    g_fs.n_rename++;
    mock_trace_add("rename", src, dst, 0);
    return 0;
}

static int mock_remove_file(void* ctx, const char* relpath) {
    (void)ctx;
    if (!relpath) return -1;
    int idx = mock_find(relpath);
    if (idx < 0) return -1;
    g_fs.files[idx].exists = 0;
    g_fs.n_remove++;
    return 0;
}

static int mock_list_dir(void* ctx, const char* reldir, char names[][KV_JOURNAL_MAX_ID],
                         size_t max_names, size_t* out_count) {
    (void)ctx;
    if (!reldir || !names || !out_count || max_names == 0) return -1;
    const char* prefix = NULL;
    if (strcmp(reldir, ".") == 0 || strcmp(reldir, "") == 0) {
        prefix = "";
    } else if (strcmp(reldir, "manifests") == 0 || strcmp(reldir, "manifests/") == 0) {
        prefix = "manifests/";
    } else if (strcmp(reldir, "blocks") == 0 || strcmp(reldir, "blocks/") == 0) {
        prefix = "blocks/";
    } else {
        return -1;
    }
    size_t plen = strlen(prefix);
    size_t n = 0;
    for (size_t i = 0; i < g_fs.nfiles && n < max_names; i++) {
        const MockFile* f = &g_fs.files[i];
        if (!f->exists) continue;
        const char* base = NULL;
        if (plen == 0) {
            if (strchr(f->relpath, '/') == NULL) base = f->relpath;
        } else if (strncmp(f->relpath, prefix, plen) == 0) {
            base = f->relpath + plen;
        }
        if (base) {
            snprintf(names[n], KV_JOURNAL_MAX_ID, "%s", base);
            n++;
        }
    }
    *out_count = n;
    return 0;
}

// -------------------------------------------------------------- helpers ---
static void mock_reset(void) {
    memset(&g_fs, 0, sizeof g_fs);
    g_fs.caps = (KvFsCaps){1, 1, 1};
    g_fs.fail_after_ops = -1;
    g_fs.corrupt_write_index = -1;
    memset(&g_lease, 0, sizeof g_lease);
}

static KvFsOps mock_fs_ops(void) {
    KvFsOps o;
    memset(&o, 0, sizeof o);
    o.ctx = &g_fs;
    o.probe = mock_probe;
    o.read_file = mock_read_file;
    o.write_file = mock_write_file;
    o.fsync_file = mock_fsync_file;
    o.rename_atomic = mock_rename_atomic;
    o.fsync_dir = mock_fsync_dir;
    o.remove_file = mock_remove_file;
    o.list_dir = mock_list_dir;
    return o;
}

static KvLeaseOps mock_lease_ops(void) {
    KvLeaseOps o;
    memset(&o, 0, sizeof o);
    o.ctx = &g_lease;
    o.acquire = mock_lease_acquire;
    o.release = mock_lease_release;
    o.gpu_pending = mock_lease_gpu_pending;
    o.block_is_pinned = mock_lease_is_pinned;
    return o;
}

static void seed_manifest(KvManifest* m, uint64_t seq, const char* mid, const char* parent,
                          const char* b0_id, uint8_t b0_fill, uint8_t b0[BLK_LEN]) {
    memset(m, 0, sizeof *m);
    m->format_version = 1;
    m->seq = seq;
    snprintf(m->manifest_id, sizeof m->manifest_id, "%s", mid);
    if (parent && parent[0]) snprintf(m->parent_id, sizeof m->parent_id, "%s", parent);
    snprintf(m->principal, sizeof m->principal, "%s", "test-principal");
    snprintf(m->session, sizeof m->session, "%s", "test-session");
    memset(m->identity_sha, 0x11, SHA256_DIGEST);
    memset(m->sampler_sha, 0x22, SHA256_DIGEST);
    m->block_count = 1;
    snprintf(m->block_ids[0], sizeof m->block_ids[0], "%s", b0_id);
    memset(b0, b0_fill, BLK_LEN);
    sha256(b0, BLK_LEN, m->block_shas[0]);
}

// ------------------------------------------------------- harness smoke ---
static void test_harness_smoke(void) {
    mock_reset();
    KvFsOps fs = mock_fs_ops();
    KvLeaseOps lease = mock_lease_ops();

    uint8_t b0[BLK_LEN];
    KvManifest m1;
    seed_manifest(&m1, 1, "mf-smoke-0001", "", "blk-smoke-0001", 0xab, b0);

    const uint8_t* block_bytes[1] = {b0};
    size_t block_lens[1] = {BLK_LEN};
    char err[128];
    err[0] = '\0';

    int rc = kv_journal_publish(&fs, &lease, &m1, block_bytes, block_lens, err);
    CHECK(rc == KV_JOURNAL_OK);

    KvJournalRecovery rec;
    memset(&rec, 0, sizeof rec);
    rc = kv_journal_recover(&fs, &lease, &rec, err);
    CHECK(rc == KV_JOURNAL_OK);
    CHECK(rec.has_current == 1);
    CHECK(strcmp(rec.current.manifest_id, m1.manifest_id) == 0);
    CHECK(g_lease.acquire_count == g_lease.release_count);
}

// ----------------------------- parte 1b: status_str, codecs y rechazos ---
static void test_status_str_and_codecs(void) {
    uint8_t buf[KV_JOURNAL_MAX_FILE];
    uint8_t buf2[KV_JOURNAL_MAX_FILE];
    uint8_t b0[BLK_LEN];
    uint8_t b1[BLK_LEN];
    size_t len = 0;
    size_t need = 0;
    char perr[128];
    int rc;

    // status_str: -10..0 conocidos; -11 cae en el mismo fallback que -99
    const char* unknown = kv_journal_status_str(-99);
    CHECK(unknown != NULL);
    CHECK(unknown[0] != '\0');
    for (int s = -10; s <= 0; s++) {
        const char* str = kv_journal_status_str(s);
        CHECK(str != NULL);
        CHECK(str[0] != '\0');
        CHECK(strcmp(str, unknown) != 0);
    }
    CHECK(strcmp(kv_journal_status_str(-11), unknown) == 0);

    // roundtrip de manifiesto con 2 bloques
    KvManifest m;
    KvManifest m2;
    seed_manifest(&m, 5, "mf-rt-0001", "mf-parent-0001", "blk-rt-0001", 0x33, b0);
    m.position = 42;
    m.block_count = 2;
    snprintf(m.block_ids[1], sizeof m.block_ids[1], "%s", "blk-rt-0002");
    memset(b1, 0x77, BLK_LEN);
    sha256(b1, BLK_LEN, m.block_shas[1]);

    CHECK(kv_manifest_serialize(&m, buf, sizeof buf, &len) == KV_JOURNAL_OK);
    need = len;
    CHECK(need > 0);

    memset(&m2, 0, sizeof m2);
    CHECK(kv_manifest_parse(buf, len, &m2, perr) == KV_JOURNAL_OK);
    CHECK(m2.format_version == 1);
    CHECK(m2.seq == m.seq);
    CHECK(strcmp(m2.manifest_id, m.manifest_id) == 0);
    CHECK(strcmp(m2.parent_id, m.parent_id) == 0);
    CHECK(strcmp(m2.principal, m.principal) == 0);
    CHECK(strcmp(m2.session, m.session) == 0);
    CHECK(m2.position == m.position);
    CHECK(memcmp(m2.identity_sha, m.identity_sha, SHA256_DIGEST) == 0);
    CHECK(memcmp(m2.sampler_sha, m.sampler_sha, SHA256_DIGEST) == 0);
    CHECK(m2.block_count == 2);
    for (uint32_t i = 0; i < 2; i++) {
        CHECK(strcmp(m2.block_ids[i], m.block_ids[i]) == 0);
        CHECK(memcmp(m2.block_shas[i], m.block_shas[i], SHA256_DIGEST) == 0);
    }
    // manifest_sha: el serializador lo incrusta al final como sha256 del cuerpo;
    // el campo de origen queda en cero hasta serializar
    {
        uint8_t body_sha[SHA256_DIGEST];
        sha256(buf, len - SHA256_DIGEST, body_sha);
        CHECK(memcmp(m2.manifest_sha, body_sha, SHA256_DIGEST) == 0);
    }

    // rechazos serialize: args NULL
    CHECK(kv_manifest_serialize(NULL, buf, sizeof buf, &len) == KV_JOURNAL_ERR_ARG);
    CHECK(kv_manifest_serialize(&m, NULL, sizeof buf, &len) == KV_JOURNAL_ERR_ARG);
    CHECK(kv_manifest_serialize(&m, buf, sizeof buf, NULL) == KV_JOURNAL_ERR_ARG);

    // cap insuficiente
    CHECK(kv_manifest_serialize(&m, buf, need - 1, &len) == KV_JOURNAL_ERR_BOUNDS);

    // rechazos parse: out queda limpio en cada fallo
    {
        static const KvManifest k_zero;

        memcpy(buf2, buf, len);
        buf2[0] ^= 0xFF; // magic corrupto
        memset(&m2, 0xA5, sizeof m2);
        CHECK(kv_manifest_parse(buf2, len, &m2, perr) == KV_JOURNAL_ERR_CORRUPT);
        CHECK(memcmp(&m2, &k_zero, sizeof k_zero) == 0);

        memcpy(buf2, buf, len);
        buf2[4] = 0x02; // version != 1
        buf2[5] = 0x00;
        memset(&m2, 0xA5, sizeof m2);
        CHECK(kv_manifest_parse(buf2, len, &m2, perr) == KV_JOURNAL_ERR_CORRUPT);
        CHECK(memcmp(&m2, &k_zero, sizeof k_zero) == 0);

        memcpy(buf2, buf, len);
        buf2[len / 2] ^= 0x01; // flip de 1 byte dentro del buffer
        memset(&m2, 0xA5, sizeof m2);
        CHECK(kv_manifest_parse(buf2, len, &m2, perr) == KV_JOURNAL_ERR_CORRUPT);
        CHECK(memcmp(&m2, &k_zero, sizeof k_zero) == 0);

        memset(&m2, 0xA5, sizeof m2);
        CHECK(kv_manifest_parse(buf, len / 2, &m2, perr) == KV_JOURNAL_ERR_CORRUPT); // truncado
        CHECK(memcmp(&m2, &k_zero, sizeof k_zero) == 0);

        memcpy(buf2, buf, len);
        buf2[len] = 0x00; // byte sobrante al final
        memset(&m2, 0xA5, sizeof m2);
        CHECK(kv_manifest_parse(buf2, len + 1, &m2, perr) == KV_JOURNAL_ERR_CORRUPT);
        CHECK(memcmp(&m2, &k_zero, sizeof k_zero) == 0);
    }

    // seq == 0
    seed_manifest(&m, 0, "mf-seq0-0001", "", "blk-seq0-0001", 0x44, b0);
    rc = kv_manifest_serialize(&m, buf, sizeof buf, &len);
    CHECK(rc == KV_JOURNAL_ERR_ARG || rc == KV_JOURNAL_ERR_CORRUPT);

    // block_count fuera de rango
    seed_manifest(&m, 6, "mf-cap-0001", "", "blk-cap-0001", 0x55, b0);
    m.block_count = KV_MANIFEST_MAX_BLOCKS + 1;
    rc = kv_manifest_serialize(&m, buf, sizeof buf, &len);
    CHECK(rc == KV_JOURNAL_ERR_BOUNDS || rc == KV_JOURNAL_ERR_ARG);

    // IDs inseguros en manifest_id y block_id
    static const char* const bad_ids[] = {"", ".", "..", "a/b", "a\\b"};
    for (size_t i = 0; i < sizeof bad_ids / sizeof bad_ids[0]; i++) {
        seed_manifest(&m, 7, "mf-bad-0001", "", "blk-bad-0001", 0x66, b0);
        snprintf(m.manifest_id, sizeof m.manifest_id, "%s", bad_ids[i]);
        CHECK(kv_manifest_serialize(&m, buf, sizeof buf, &len) == KV_JOURNAL_ERR_ARG);

        seed_manifest(&m, 7, "mf-bad-0001", "", "blk-bad-0001", 0x66, b0);
        snprintf(m.block_ids[0], sizeof m.block_ids[0], "%s", bad_ids[i]);
        CHECK(kv_manifest_serialize(&m, buf, sizeof buf, &len) == KV_JOURNAL_ERR_ARG);
    }

    // parent_id: vacio valido para raiz; punto, doble punto y rutas fallan
    seed_manifest(&m, 8, "mf-root-0001", "", "blk-root-0001", 0x77, b0);
    CHECK(kv_manifest_serialize(&m, buf, sizeof buf, &len) == KV_JOURNAL_OK);
    static const char* const bad_parents[] = {".", "..", "a/b", "a\\b"};
    for (size_t i = 0; i < sizeof bad_parents / sizeof bad_parents[0]; i++) {
        seed_manifest(&m, 8, "mf-root-0001", bad_parents[i], "blk-root-0001", 0x77, b0);
        CHECK(kv_manifest_serialize(&m, buf, sizeof buf, &len) < 0);
    }

    // roundtrip de records BEGIN/COMMIT
    KvJournalRecord r1;
    KvJournalRecord r2;
    uint8_t rbuf[512];
    uint8_t rbuf2[512];
    size_t rlen = 0;
    size_t consumed = 0;

    memset(&r1, 0, sizeof r1);
    r1.type = KV_JOURNAL_REC_BEGIN;
    r1.seq = 7;
    snprintf(r1.manifest_id, sizeof r1.manifest_id, "%s", "mf-rec-0001");
    CHECK(kv_journal_record_encode(&r1, rbuf, sizeof rbuf, &rlen) == KV_JOURNAL_OK);
    memset(&r2, 0, sizeof r2);
    CHECK(kv_journal_record_decode(rbuf, rlen, &r2, &consumed) == KV_JOURNAL_OK);
    CHECK(r2.type == KV_JOURNAL_REC_BEGIN);
    CHECK(r2.seq == 7);
    CHECK(strcmp(r2.manifest_id, "mf-rec-0001") == 0);
    CHECK(consumed == rlen);

    memset(&r1, 0, sizeof r1);
    r1.type = KV_JOURNAL_REC_COMMIT;
    r1.seq = 9;
    snprintf(r1.manifest_id, sizeof r1.manifest_id, "%s", "mf-rec-0002");
    CHECK(kv_journal_record_encode(&r1, rbuf, sizeof rbuf, &rlen) == KV_JOURNAL_OK);
    memset(&r2, 0, sizeof r2);
    CHECK(kv_journal_record_decode(rbuf, rlen, &r2, &consumed) == KV_JOURNAL_OK);
    CHECK(r2.type == KV_JOURNAL_REC_COMMIT);
    CHECK(r2.seq == 9);
    CHECK(strcmp(r2.manifest_id, "mf-rec-0002") == 0);
    CHECK(consumed == rlen);

    // rechazos del codec de records: todo < 0; cap chico es ERR_BOUNDS
    r1.type = 99;
    CHECK(kv_journal_record_encode(&r1, rbuf, sizeof rbuf, &rlen) < 0);

    r1.type = KV_JOURNAL_REC_BEGIN;
    r1.seq = 0;
    CHECK(kv_journal_record_encode(&r1, rbuf, sizeof rbuf, &rlen) < 0);

    r1.seq = 9;
    snprintf(r1.manifest_id, sizeof r1.manifest_id, "%s", "..");
    CHECK(kv_journal_record_encode(&r1, rbuf, sizeof rbuf, &rlen) < 0);

    snprintf(r1.manifest_id, sizeof r1.manifest_id, "%s", "mf-rec-0003");
    CHECK(kv_journal_record_encode(&r1, rbuf, 4, &rlen) == KV_JOURNAL_ERR_BOUNDS);
    CHECK(kv_journal_record_encode(&r1, rbuf, sizeof rbuf, &rlen) == KV_JOURNAL_OK);

    memcpy(rbuf2, rbuf, rlen);
    CHECK(kv_journal_record_decode(rbuf2, rlen / 2, &r2, &consumed) < 0); // truncado

    memcpy(rbuf2, rbuf, rlen);
    rbuf2[rlen / 2] ^= 0x01; // byte mutado
    CHECK(kv_journal_record_decode(rbuf2, rlen, &r2, &consumed) < 0);

    memcpy(rbuf2, rbuf, rlen);
    rbuf2[0] ^= 0xFF; // magic bad
    CHECK(kv_journal_record_decode(rbuf2, rlen, &r2, &consumed) < 0);
}

// ------------------------ parte 1b: guardas de publish y readback ---
static void test_publish_guards_and_readback(void) {
    uint8_t rb[64];
    size_t rl = 0;
    char err[128];
    int rc;
    const uint8_t* block_bytes[1];
    size_t block_lens[1];
    uint8_t b0[BLK_LEN];
    KvManifest m1;
    KvFsOps fs;
    KvLeaseOps lease;

    // caps apagadas por separado -> ERR_FS_CAPS
    {
        static const int caps_cases[3][3] = {{0, 1, 1}, {1, 0, 1}, {1, 1, 0}};
        for (size_t i = 0; i < 3; i++) {
            mock_reset();
            g_fs.caps = (KvFsCaps){caps_cases[i][0], caps_cases[i][1], caps_cases[i][2]};
            fs = mock_fs_ops();
            lease = mock_lease_ops();
            seed_manifest(&m1, 1, "mf-caps-0001", "", "blk-caps-0001", 0xaa, b0);
            block_bytes[0] = b0;
            block_lens[0] = BLK_LEN;
            err[0] = '\0';
            rc = kv_journal_publish(&fs, &lease, &m1, block_bytes, block_lens, err);
            CHECK(rc == KV_JOURNAL_ERR_FS_CAPS);
        }
    }

    // fail_acquire -> ERR_LEASE: mock_lease_acquire incrementa antes de fallar,
    // no hay release, no hay gpu_pending ni escrituras FS
    mock_reset();
    g_lease.fail_acquire = 1;
    fs = mock_fs_ops();
    lease = mock_lease_ops();
    seed_manifest(&m1, 1, "mf-lease-0001", "", "blk-lease-0001", 0xbb, b0);
    block_bytes[0] = b0;
    block_lens[0] = BLK_LEN;
    err[0] = '\0';
    rc = kv_journal_publish(&fs, &lease, &m1, block_bytes, block_lens, err);
    CHECK(rc == KV_JOURNAL_ERR_LEASE);
    CHECK(g_lease.acquire_count == 1);
    CHECK(g_lease.release_count == 0);
    CHECK(fs.read_file(fs.ctx, "journal.log", rb, sizeof rb, &rl) == 1);
    CHECK(fs.read_file(fs.ctx, "current", rb, sizeof rb, &rl) == 1);

    // gpu_pending -> ERR_GPU_PENDING con lease liberado
    mock_reset();
    g_lease.gpu_pending = 1;
    fs = mock_fs_ops();
    lease = mock_lease_ops();
    seed_manifest(&m1, 1, "mf-gpu-0001", "", "blk-gpu-0001", 0xcc, b0);
    block_bytes[0] = b0;
    block_lens[0] = BLK_LEN;
    err[0] = '\0';
    rc = kv_journal_publish(&fs, &lease, &m1, block_bytes, block_lens, err);
    CHECK(rc == KV_JOURNAL_ERR_GPU_PENDING);
    CHECK(g_lease.acquire_count == g_lease.release_count);

    // pre-BEGIN hash mismatch: b0 alterado sin actualizar block_shas[0]
    mock_reset();
    fs = mock_fs_ops();
    lease = mock_lease_ops();
    seed_manifest(&m1, 1, "mf-hash-0001", "", "blk-hash-0001", 0xdd, b0);
    b0[0] ^= 0xFF;
    block_bytes[0] = b0;
    block_lens[0] = BLK_LEN;
    err[0] = '\0';
    rc = kv_journal_publish(&fs, &lease, &m1, block_bytes, block_lens, err);
    CHECK(rc == KV_JOURNAL_ERR_BLOCK_HASH);
    CHECK(fs.read_file(fs.ctx, "journal.log", rb, sizeof rb, &rl) == 1);
    CHECK(g_lease.acquire_count == g_lease.release_count);

    // readback hash mismatch: write 2 (blocks/<id>.tmp) corrupto en el mock
    mock_reset();
    g_fs.corrupt_write_index = 2; // write 1 = BEGIN en journal.log, write 2 = tmp
    fs = mock_fs_ops();
    lease = mock_lease_ops();
    seed_manifest(&m1, 1, "mf-rb-0001", "", "blk-rb-0001", 0xee, b0);
    block_bytes[0] = b0;
    block_lens[0] = BLK_LEN;
    err[0] = '\0';
    rc = kv_journal_publish(&fs, &lease, &m1, block_bytes, block_lens, err);
    CHECK(rc == KV_JOURNAL_ERR_BLOCK_HASH);
    CHECK(fs.read_file(fs.ctx, "current", rb, sizeof rb, &rl) == 1);
    CHECK(g_lease.acquire_count == g_lease.release_count);

    // publicacion limpia -> OK; current parsea y coincide con manifest_id
    mock_reset();
    fs = mock_fs_ops();
    lease = mock_lease_ops();
    seed_manifest(&m1, 1, "mf-clean-0001", "", "blk-clean-0001", 0x5e, b0);
    block_bytes[0] = b0;
    block_lens[0] = BLK_LEN;
    err[0] = '\0';
    rc = kv_journal_publish(&fs, &lease, &m1, block_bytes, block_lens, err);
    CHECK(rc == KV_JOURNAL_OK);
    CHECK(err[0] == 0);
    {
        uint8_t cur[KV_JOURNAL_MAX_FILE];
        size_t cur_len = 0;
        // current contiene los bytes de manifest_id sin NUL terminal
        CHECK(fs.read_file(fs.ctx, "current", cur, sizeof cur, &cur_len) == 0);
        CHECK(cur_len == strlen(m1.manifest_id));
        CHECK(memcmp(cur, m1.manifest_id, cur_len) == 0);
    }
    CHECK(g_lease.acquire_count == g_lease.release_count);
}

// ------------------ parte 2: matriz de recuperacion ante crashes (H7) ---
static void test_h7_crash_recovery_matrix(void) {
    static MockFs snap;              // ~3 MB: prohibido en el stack (Windows)
    static uint8_t b1[BLK_LEN];
    static uint8_t b2[BLK_LEN];
    KvFsOps fs;
    KvLeaseOps lease;
    KvManifest m1;
    KvManifest m2;
    KvJournalRecovery rec;
    const uint8_t* block_bytes[1];
    size_t block_lens[1];
    char err[128];
    int rc;
    int k;

    // 1) escenario limpio base m1
    mock_reset();
    fs = mock_fs_ops();
    lease = mock_lease_ops();
    seed_manifest(&m1, 1, "mf-h7-m1", "", "blk-h7-m1", 0xab, b1);
    block_bytes[0] = b1;
    block_lens[0] = BLK_LEN;
    err[0] = '\0';
    rc = kv_journal_publish(&fs, &lease, &m1, block_bytes, block_lens, err);
    CHECK(rc == KV_JOURNAL_OK);

    snap = g_fs;

    // m2 preparado sobre m1, llenado distinto
    seed_manifest(&m2, 2, "mf-h7-m2", "mf-h7-m1", "blk-h7-m2", 0xcd, b2);

    // 2) matriz de crashes k = 0..15 durante la publicacion de m2
    // op 0=write BEGIN, 1=fsync BEGIN, 2=write blk.tmp, 3=fsync blk.tmp,
    // 4=rename blk, 5=fsync_dir blocks, 6=write mf.tmp, 7=fsync mf.tmp,
    // 8=rename mf, 9=fsync_dir manifests, 10=write current.tmp,
    // 11=fsync current.tmp, 12=rename current, 13=fsync_dir punto,
    // 14=write COMMIT, 15=fsync COMMIT
    for (k = 0; k <= 15; k++) {
        g_fs = snap;
        g_fs.op_count = 0;
        g_fs.fail_after_ops = k;
        g_lease.acquire_count = 0;
        g_lease.release_count = 0;

        block_bytes[0] = b2;
        block_lens[0] = BLK_LEN;
        err[0] = '\0';
        rc = kv_journal_publish(&fs, &lease, &m2, block_bytes, block_lens, err);
        CHECK(rc != KV_JOURNAL_OK);
        CHECK(g_lease.acquire_count == g_lease.release_count);

        // apagar inyeccion y recuperar
        g_fs.fail_after_ops = -1;
        g_lease.acquire_count = 0;
        g_lease.release_count = 0;
        memset(&rec, 0, sizeof rec);
        err[0] = '\0';
        rc = kv_journal_recover(&fs, &lease, &rec, err);
        CHECK(rc == KV_JOURNAL_OK);
        CHECK(rec.has_current == 1);
        CHECK(g_lease.acquire_count == g_lease.release_count);
        if (k <= 12) {
            // crash antes del swap de current: m1 intacto
            CHECK(strcmp(rec.current.manifest_id, m1.manifest_id) == 0);
            CHECK(rec.repaired_commits == 0);
            CHECK(rec.orphaned_begins == (uint32_t)(k >= 1 ? 1 : 0));
        } else if (k <= 14) {
            // post-swap / pre-COMMIT: recover repara el COMMIT de m2
            CHECK(strcmp(rec.current.manifest_id, m2.manifest_id) == 0);
            CHECK(rec.repaired_commits == 1);
            CHECK(rec.orphaned_begins == 0);
            // idempotencia: segunda recuperacion inmediata no repara nada
            g_lease.acquire_count = 0;
            g_lease.release_count = 0;
            memset(&rec, 0, sizeof rec);
            err[0] = '\0';
            rc = kv_journal_recover(&fs, &lease, &rec, err);
            CHECK(rc == KV_JOURNAL_OK);
            CHECK(strcmp(rec.current.manifest_id, m2.manifest_id) == 0);
            CHECK(rec.repaired_commits == 0);
            CHECK(g_lease.acquire_count == g_lease.release_count);
        } else {
            // k == 15: COMMIT ya escrito, fallo solo en fsync final
            CHECK(strcmp(rec.current.manifest_id, m2.manifest_id) == 0);
            CHECK(rec.repaired_commits == 0);
        }
    }

    // 3) cola truncada no fatal en journal.log
    {
        uint32_t valid_before = 0;
        const uint8_t tail[5] = {0xde, 0xad, 0xbe, 0xef, 0x01};

        g_fs = snap;
        g_lease.acquire_count = 0;
        g_lease.release_count = 0;
        memset(&rec, 0, sizeof rec);
        err[0] = '\0';
        rc = kv_journal_recover(&fs, &lease, &rec, err);
        CHECK(rc == KV_JOURNAL_OK);
        valid_before = rec.valid_journal_records;
        CHECK(g_lease.acquire_count == g_lease.release_count);

        g_lease.acquire_count = 0;
        g_lease.release_count = 0;
        CHECK(fs.write_file(fs.ctx, "journal.log", tail, sizeof tail, 1) == 0);
        memset(&rec, 0, sizeof rec);
        err[0] = '\0';
        rc = kv_journal_recover(&fs, &lease, &rec, err);
        CHECK(rc == KV_JOURNAL_OK);
        CHECK(rec.valid_journal_records == valid_before);
        CHECK(strcmp(rec.current.manifest_id, m1.manifest_id) == 0);
        CHECK(g_lease.acquire_count == g_lease.release_count);
    }

    // 4) fallos duros ante corrupcion
    {
        static uint8_t garbage[16];
        memset(garbage, 0x77, sizeof garbage);

        // current colgante
        g_fs = snap;
        g_lease.acquire_count = 0;
        g_lease.release_count = 0;
        CHECK(fs.write_file(fs.ctx, "current", (const uint8_t*)"mf-missing",
                            10, 0) == 0);
        memset(&rec, 0, sizeof rec);
        err[0] = '\0';
        rc = kv_journal_recover(&fs, &lease, &rec, err);
        CHECK(rc == KV_JOURNAL_ERR_CORRUPT);
        CHECK(g_lease.acquire_count == g_lease.release_count);

        // manifiesto de current corrupto
        g_fs = snap;
        g_lease.acquire_count = 0;
        g_lease.release_count = 0;
        CHECK(fs.write_file(fs.ctx, "manifests/mf-h7-m1", garbage,
                            sizeof garbage, 0) == 0);
        memset(&rec, 0, sizeof rec);
        err[0] = '\0';
        rc = kv_journal_recover(&fs, &lease, &rec, err);
        CHECK(rc == KV_JOURNAL_ERR_CORRUPT);
        CHECK(g_lease.acquire_count == g_lease.release_count);

        // bloque faltante de current
        g_fs = snap;
        g_lease.acquire_count = 0;
        g_lease.release_count = 0;
        CHECK(fs.remove_file(fs.ctx, "blocks/blk-h7-m1") == 0);
        memset(&rec, 0, sizeof rec);
        err[0] = '\0';
        rc = kv_journal_recover(&fs, &lease, &rec, err);
        CHECK(rc == KV_JOURNAL_ERR_CORRUPT);
        CHECK(g_lease.acquire_count == g_lease.release_count);

        // byte alterado en bloque de current
        g_fs = snap;
        g_lease.acquire_count = 0;
        g_lease.release_count = 0;
        g_fs.files[mock_find("blocks/blk-h7-m1")].data[0] ^= 1;
        memset(&rec, 0, sizeof rec);
        err[0] = '\0';
        rc = kv_journal_recover(&fs, &lease, &rec, err);
        CHECK(rc == KV_JOURNAL_ERR_BLOCK_HASH);
        CHECK(g_lease.acquire_count == g_lease.release_count);
    }
}

// ----------------------------- parte 3: GC de huerfanos (H9) ---
static void test_h9_gc_orphans(void) {
    static uint8_t b1[BLK_LEN];
    static uint8_t b2[BLK_LEN];
    static uint8_t b3[BLK_LEN];
    static uint8_t b4[BLK_LEN];
    static uint8_t bsh[BLK_LEN];
    static uint8_t rb[KV_JOURNAL_MAX_FILE];
    KvFsOps fs;
    KvLeaseOps lease;
    KvManifest m1;
    KvManifest m2;
    KvManifest m3;
    KvManifest m4;
    const uint8_t* block_bytes[2];
    size_t block_lens[2];
    char err[128];
    int rc;
    size_t rl = 0;
    uint32_t rem_m = 0;
    uint32_t rem_b = 0;

    // cadena de 4 manifiestos publicada limpiamente
    mock_reset();
    fs = mock_fs_ops();
    lease = mock_lease_ops();
    err[0] = '\0';

    seed_manifest(&m1, 1, "mf-h9-m1", "", "blk-h9-1", 0xa1, b1);
    block_bytes[0] = b1;
    block_lens[0] = BLK_LEN;
    rc = kv_journal_publish(&fs, &lease, &m1, block_bytes, block_lens, err);
    CHECK(rc == KV_JOURNAL_OK);

    seed_manifest(&m2, 2, "mf-h9-m2", "mf-h9-m1", "blk-h9-2", 0xa2, b2);
    block_bytes[0] = b2;
    block_lens[0] = BLK_LEN;
    rc = kv_journal_publish(&fs, &lease, &m2, block_bytes, block_lens, err);
    CHECK(rc == KV_JOURNAL_OK);

    seed_manifest(&m3, 3, "mf-h9-m3", "mf-h9-m2", "blk-h9-3", 0xa3, b3);
    m3.block_count = 2;
    snprintf(m3.block_ids[1], sizeof m3.block_ids[1], "%s", "blk-h9-shared");
    memset(bsh, 0x5b, BLK_LEN);
    sha256(bsh, BLK_LEN, m3.block_shas[1]);
    block_bytes[0] = b3;
    block_bytes[1] = bsh;
    block_lens[0] = BLK_LEN;
    block_lens[1] = BLK_LEN;
    rc = kv_journal_publish(&fs, &lease, &m3, block_bytes, block_lens, err);
    CHECK(rc == KV_JOURNAL_OK);

    seed_manifest(&m4, 4, "mf-h9-m4", "mf-h9-m3", "blk-h9-4", 0xa4, b4);
    m4.block_count = 2;
    snprintf(m4.block_ids[1], sizeof m4.block_ids[1], "%s", "blk-h9-shared");
    sha256(bsh, BLK_LEN, m4.block_shas[1]);
    block_bytes[0] = b4;
    block_bytes[1] = bsh;
    rc = kv_journal_publish(&fs, &lease, &m4, block_bytes, block_lens, err);
    CHECK(rc == KV_JOURNAL_OK);

    // huerfanos y tmps sembrados directamente, con un bloque pineado en lease
    CHECK(fs.write_file(fs.ctx, "manifests/orphan.tmp", (const uint8_t*)"junk", 4, 0) == 0);
    CHECK(fs.write_file(fs.ctx, "blocks/blk-orphan", (const uint8_t*)"junk", 4, 0) == 0);
    CHECK(fs.write_file(fs.ctx, "blocks/blk-pin", (const uint8_t*)"pin", 3, 0) == 0);
    snprintf(g_lease.pinned[0], KV_JOURNAL_MAX_ID, "%s", "blk-pin");
    g_lease.n_pinned = 1;
    CHECK(fs.write_file(fs.ctx, "blocks/blk-pin.tmp", (const uint8_t*)"junk", 4, 0) == 0);
    CHECK(fs.write_file(fs.ctx, "blocks/extra.tmp", (const uint8_t*)"junk", 4, 0) == 0);
    CHECK(fs.write_file(fs.ctx, "current.tmp", (const uint8_t*)"junk", 4, 0) == 0);

    // GC con max_ancestors = 1
    g_lease.acquire_count = 0;
    g_lease.release_count = 0;
    err[0] = '\0';
    rc = kv_journal_gc_orphans(&fs, &lease, 1u, &rem_m, &rem_b, err);
    CHECK(rc == KV_JOURNAL_OK);
    CHECK(err[0] == 0);
    CHECK(g_lease.acquire_count == g_lease.release_count);
    CHECK(rem_m == 3u); // mf-h9-m1, mf-h9-m2, orphan.tmp
    CHECK(rem_b == 5u); // blk-h9-1, blk-h9-2, blk-orphan, blk-pin.tmp, extra.tmp

    // supervivientes: cadena reciente, bloque pineado y estado vivo
    CHECK(fs.read_file(fs.ctx, "manifests/mf-h9-m4", rb, sizeof rb, &rl) == 0);
    CHECK(fs.read_file(fs.ctx, "manifests/mf-h9-m3", rb, sizeof rb, &rl) == 0);
    CHECK(fs.read_file(fs.ctx, "blocks/blk-h9-4", rb, sizeof rb, &rl) == 0);
    CHECK(fs.read_file(fs.ctx, "blocks/blk-h9-3", rb, sizeof rb, &rl) == 0);
    CHECK(fs.read_file(fs.ctx, "blocks/blk-h9-shared", rb, sizeof rb, &rl) == 0);
    CHECK(fs.read_file(fs.ctx, "blocks/blk-pin", rb, sizeof rb, &rl) == 0);
    CHECK(fs.read_file(fs.ctx, "current", rb, sizeof rb, &rl) == 0);
    CHECK(fs.read_file(fs.ctx, "journal.log", rb, sizeof rb, &rl) == 0);

    // eliminados
    CHECK(fs.read_file(fs.ctx, "manifests/mf-h9-m1", rb, sizeof rb, &rl) == 1);
    CHECK(fs.read_file(fs.ctx, "manifests/mf-h9-m2", rb, sizeof rb, &rl) == 1);
    CHECK(fs.read_file(fs.ctx, "manifests/orphan.tmp", rb, sizeof rb, &rl) == 1);
    CHECK(fs.read_file(fs.ctx, "blocks/blk-h9-1", rb, sizeof rb, &rl) == 1);
    CHECK(fs.read_file(fs.ctx, "blocks/blk-h9-2", rb, sizeof rb, &rl) == 1);
    CHECK(fs.read_file(fs.ctx, "blocks/blk-orphan", rb, sizeof rb, &rl) == 1);
    CHECK(fs.read_file(fs.ctx, "blocks/blk-pin.tmp", rb, sizeof rb, &rl) == 1);
    CHECK(fs.read_file(fs.ctx, "blocks/extra.tmp", rb, sizeof rb, &rl) == 1);
    CHECK(fs.read_file(fs.ctx, "current.tmp", rb, sizeof rb, &rl) == 1);

    // punteros de salida nulos: igualmente OK e idempotente
    err[0] = '\0';
    rc = kv_journal_gc_orphans(&fs, &lease, 1u, NULL, NULL, err);
    CHECK(rc == KV_JOURNAL_OK);

    // gpu_pending bloquea el GC sin tocar nada
    CHECK(fs.write_file(fs.ctx, "blocks/blk-stay", (const uint8_t*)"stay", 4, 0) == 0);
    g_lease.gpu_pending = 1;
    g_lease.acquire_count = 0;
    g_lease.release_count = 0;
    rc = kv_journal_gc_orphans(&fs, &lease, 1u, &rem_m, &rem_b, err);
    CHECK(rc == KV_JOURNAL_ERR_GPU_PENDING);
    CHECK(fs.read_file(fs.ctx, "blocks/blk-stay", rb, sizeof rb, &rl) == 0);
    CHECK(g_lease.acquire_count == g_lease.release_count);
    g_lease.gpu_pending = 0;

    // current corrupto: fallo duro sin borrar huerfanos
    g_lease.acquire_count = 0;
    g_lease.release_count = 0;
    CHECK(fs.write_file(fs.ctx, "current", (const uint8_t*)"mf-missing", 10, 0) == 0);
    rc = kv_journal_gc_orphans(&fs, &lease, 1u, &rem_m, &rem_b, err);
    CHECK(rc == KV_JOURNAL_ERR_CORRUPT);
    CHECK(fs.read_file(fs.ctx, "blocks/blk-stay", rb, sizeof rb, &rl) == 0);
    CHECK(g_lease.acquire_count == g_lease.release_count);
}

int main(void) {
    test_harness_smoke();
    test_status_str_and_codecs();
    test_publish_guards_and_readback();
    test_h7_crash_recovery_matrix();
    test_h9_gc_orphans();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
