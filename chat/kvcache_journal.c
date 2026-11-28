// KV cache journal (PR-07a3, parte 1): codecs y validacion. Implementa aqui
// kv_journal_status_str, el validador de IDs seguros, kv_manifest_serialize/
// parse (magic "GVKM", LE explicito) y kv_journal_record_encode/decode
// (magic "GVKJ", LE explicito). kv_journal_publish / kv_journal_recover /
// kv_journal_gc_orphans solo estan declarados en kvcache_journal.h; su
// implementacion va en el siguiente micro-despacho. Formatos segun §7 de
// docs/design/P1-03-kv-cache-contract.md.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kvcache_journal.h"

// ------------------------------------------------------------ status_str

const char* kv_journal_status_str(int status)
{
    switch (status) {
    case KV_JOURNAL_OK: return "KV_JOURNAL_OK";
    case KV_JOURNAL_ERR_ARG: return "KV_JOURNAL_ERR_ARG";
    case KV_JOURNAL_ERR_FS_CAPS: return "KV_JOURNAL_ERR_FS_CAPS";
    case KV_JOURNAL_ERR_IO: return "KV_JOURNAL_ERR_IO";
    case KV_JOURNAL_ERR_LEASE: return "KV_JOURNAL_ERR_LEASE";
    case KV_JOURNAL_ERR_GPU_PENDING: return "KV_JOURNAL_ERR_GPU_PENDING";
    case KV_JOURNAL_ERR_CORRUPT: return "KV_JOURNAL_ERR_CORRUPT";
    case KV_JOURNAL_ERR_NOT_FOUND: return "KV_JOURNAL_ERR_NOT_FOUND";
    case KV_JOURNAL_ERR_BOUNDS: return "KV_JOURNAL_ERR_BOUNDS";
    case KV_JOURNAL_ERR_AUTH: return "KV_JOURNAL_ERR_AUTH";
    case KV_JOURNAL_ERR_BLOCK_HASH: return "KV_JOURNAL_ERR_BLOCK_HASH";
    default: return "KV_JOURNAL_UNKNOWN";
    }
}

// --------------------------------------------- helpers LE / err / IDs seguros

static void kv_j_put_u16le(uint8_t* p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void kv_j_put_u32le(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void kv_j_put_u64le(uint8_t* p, uint64_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
    p[4] = (uint8_t)((v >> 32) & 0xFFu);
    p[5] = (uint8_t)((v >> 40) & 0xFFu);
    p[6] = (uint8_t)((v >> 48) & 0xFFu);
    p[7] = (uint8_t)((v >> 56) & 0xFFu);
}

static uint16_t kv_j_get_u16le(const uint8_t* p)
{
    return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
}

static uint32_t kv_j_get_u32le(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t kv_j_get_u64le(const uint8_t* p)
{
    return (uint64_t)p[0] | ((uint64_t)p[1] << 8) |
           ((uint64_t)p[2] << 16) | ((uint64_t)p[3] << 24) |
           ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
}

// err puede ser NULL. Si arg != NULL, fmt debe contener exactamente un %s.
static void kv_j_set_err(char err[128], const char* fmt, const char* arg)
{
    if (err == NULL) {
        return;
    }
    if (arg != NULL) {
        (void)snprintf(err, 128, fmt, arg);
    } else {
        (void)snprintf(err, 128, "%s", fmt);
    }
}

// Validador seguro de componentes/IDs sobre char* NUL-terminado: la cadena debe
// terminar dentro de max_buf bytes, sin '/', sin '\\', sin la subcadena "..",
// sin el componente "." y sin caracteres de control (< 0x20 o 0x7F). Vacio solo
// si allow_empty != 0. Retorna 1 si es seguro, 0 si no.
static int kv_j_safe_id(const char* s, size_t max_buf, int allow_empty)
{
    size_t len = 0;
    size_t i;
    if (s == NULL) {
        return 0;
    }
    while (len < max_buf && s[len] != '\0') {
        len++;
    }
    if (len >= max_buf) {
        return 0; // NUL no cabe dentro de max_buf
    }
    if (len == 0) {
        return (allow_empty != 0);
    }
    if (len == 1u && s[0] == '.') {
        return 0; // componente "." prohibido
    }
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u || c == 0x7Fu) {
            return 0;
        }
        if (c == '/' || c == '\\') {
            return 0;
        }
        if (c == '.' && i + 1u < len && s[i + 1u] == '.') {
            return 0;
        }
    }
    return 1;
}

// Variante sobre bytes crudos del wire (longitud conocida, sin NUL): rechaza
// NUL embebido (control), separadores, "..", el componente "." y control;
// exige len <= max_len.
static int kv_j_safe_id_bytes(const uint8_t* p, size_t len, size_t max_len, int allow_empty)
{
    size_t i;
    if (len > max_len) {
        return 0;
    }
    if (len == 0) {
        return (allow_empty != 0);
    }
    if (len == 1u && p[0] == (uint8_t)'.') {
        return 0; // componente "." prohibido
    }
    for (i = 0; i < len; i++) {
        if (p[i] < 0x20u || p[i] == 0x7Fu) {
            return 0;
        }
        if (p[i] == (uint8_t)'/' || p[i] == (uint8_t)'\\') {
            return 0;
        }
        if (p[i] == (uint8_t)'.' && i + 1u < len && p[i + 1u] == (uint8_t)'.') {
            return 0;
        }
    }
    return 1;
}

// -------------------------------------------------- codec manifiesto "GVKM"
//
// Layout LE explicito:
//   magic "GVKM" (4) | format_version=1 u16 | seq u64 |
//   manifest_id (u16 len + bytes) | parent_id (u16 len + bytes) |
//   principal (u16 len + bytes) | session (u16 len + bytes) |
//   position u32 | identity_sha 32B | sampler_sha 32B |
//   block_count u32 (<= KV_MANIFEST_MAX_BLOCKS) |
//   block_count x { u16 id_len + id bytes + block_sha 32B } |
//   manifest_sha 32B = sha256(bytes[0..body_end))
//
// Politica de vacio: manifest_id/principal/session no vacios; parent_id vacio
// solo para el manifest raiz; ids de bloque no vacios.

int kv_manifest_serialize(const KvManifest* m, uint8_t* out, size_t cap, size_t* out_len)
{
    size_t manifest_id_len, parent_id_len, principal_len, session_len;
    size_t needed, off, body_end;
    uint32_t i;

    if (m == NULL || out == NULL || out_len == NULL) {
        return KV_JOURNAL_ERR_ARG;
    }
    if (m->format_version != 1) {
        return KV_JOURNAL_ERR_ARG;
    }
    if (m->seq == 0u) {
        return KV_JOURNAL_ERR_ARG;
    }
    if (!kv_j_safe_id(m->manifest_id, sizeof m->manifest_id, 0) ||
        !kv_j_safe_id(m->parent_id, sizeof m->parent_id, 1) ||
        !kv_j_safe_id(m->principal, sizeof m->principal, 0) ||
        !kv_j_safe_id(m->session, sizeof m->session, 0)) {
        return KV_JOURNAL_ERR_ARG;
    }
    if (m->block_count > KV_MANIFEST_MAX_BLOCKS) {
        return KV_JOURNAL_ERR_BOUNDS;
    }
    for (i = 0; i < m->block_count; i++) {
        if (!kv_j_safe_id(m->block_ids[i], sizeof m->block_ids[i], 0)) {
            return KV_JOURNAL_ERR_ARG;
        }
    }

    manifest_id_len = strlen(m->manifest_id);
    parent_id_len = strlen(m->parent_id);
    principal_len = strlen(m->principal);
    session_len = strlen(m->session);

    needed = 4u + 2u + 8u
           + 2u + manifest_id_len
           + 2u + parent_id_len
           + 2u + principal_len
           + 2u + session_len
           + 4u + SHA256_DIGEST + SHA256_DIGEST
           + 4u + SHA256_DIGEST;
    for (i = 0; i < m->block_count; i++) {
        needed += 2u + strlen(m->block_ids[i]) + SHA256_DIGEST;
    }
    if (cap < needed) {
        return KV_JOURNAL_ERR_BOUNDS;
    }

    // Todo validado: a partir de aqui no hay camino de fallo.
    memcpy(out, "GVKM", 4u);
    off = 4u;
    kv_j_put_u16le(out + off, m->format_version);
    off += 2u;
    kv_j_put_u64le(out + off, m->seq);
    off += 8u;
    kv_j_put_u16le(out + off, (uint16_t)manifest_id_len);
    off += 2u;
    memcpy(out + off, m->manifest_id, manifest_id_len);
    off += manifest_id_len;
    kv_j_put_u16le(out + off, (uint16_t)parent_id_len);
    off += 2u;
    memcpy(out + off, m->parent_id, parent_id_len);
    off += parent_id_len;
    kv_j_put_u16le(out + off, (uint16_t)principal_len);
    off += 2u;
    memcpy(out + off, m->principal, principal_len);
    off += principal_len;
    kv_j_put_u16le(out + off, (uint16_t)session_len);
    off += 2u;
    memcpy(out + off, m->session, session_len);
    off += session_len;
    kv_j_put_u32le(out + off, m->position);
    off += 4u;
    memcpy(out + off, m->identity_sha, SHA256_DIGEST);
    off += SHA256_DIGEST;
    memcpy(out + off, m->sampler_sha, SHA256_DIGEST);
    off += SHA256_DIGEST;
    kv_j_put_u32le(out + off, m->block_count);
    off += 4u;
    for (i = 0; i < m->block_count; i++) {
        size_t id_len = strlen(m->block_ids[i]);
        kv_j_put_u16le(out + off, (uint16_t)id_len);
        off += 2u;
        memcpy(out + off, m->block_ids[i], id_len);
        off += id_len;
        memcpy(out + off, m->block_shas[i], SHA256_DIGEST);
        off += SHA256_DIGEST;
    }
    body_end = off;
    sha256(out, body_end, out + body_end);
    off += SHA256_DIGEST;
    *out_len = off;
    return KV_JOURNAL_OK;
}

// Lee u16 len + bytes del wire hacia dst NUL-terminado (dst_cap incluye el
// NUL). Valida longitud, bytes seguros y vacio solo si allow_empty.
static int kv_j_read_string(const uint8_t* in, size_t len, size_t* off, char err[128],
                            const char* what, char* dst, size_t dst_cap, int allow_empty)
{
    size_t slen;
    if (*off + 2u > len) {
        kv_j_set_err(err, "manifiesto truncado leyendo len de '%s'", what);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    slen = (size_t)kv_j_get_u16le(in + *off);
    *off += 2u;
    if (slen > dst_cap - 1u) {
        kv_j_set_err(err, "string '%s' excede su buffer", what);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    if (*off + slen > len) {
        kv_j_set_err(err, "manifiesto truncado leyendo '%s'", what);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    if (!kv_j_safe_id_bytes(in + *off, slen, dst_cap - 1u, allow_empty)) {
        kv_j_set_err(err, "string '%s' con caracteres invalidos", what);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    memcpy(dst, in + *off, slen);
    dst[slen] = '\0';
    *off += slen;
    return KV_JOURNAL_OK;
}

int kv_manifest_parse(const uint8_t* in, size_t len, KvManifest* out, char err[128])
{
    KvManifest tmp;
    size_t off;
    uint16_t format_version;
    uint32_t block_count;
    uint32_t i;
    uint8_t digest[SHA256_DIGEST];

    if (out == NULL) {
        kv_j_set_err(err, "parse: out NULL", NULL);
        return KV_JOURNAL_ERR_ARG;
    }
    memset(out, 0, sizeof *out); // en fallo, out queda limpio
    if (in == NULL) {
        kv_j_set_err(err, "parse: in NULL", NULL);
        return KV_JOURNAL_ERR_ARG;
    }
    memset(&tmp, 0, sizeof tmp);

    // Minimo sin bloques ni contenido en strings: magic(4) fv(2) seq(8)
    // 4 lens (2 c/u) position(4) identity(32) sampler(32) block_count(4)
    // manifest_sha(32) = 126 bytes.
    if (len < 4u + 2u + 8u + 2u * 4u + 4u + SHA256_DIGEST + SHA256_DIGEST + 4u + SHA256_DIGEST) {
        kv_j_set_err(err, "manifiesto truncado (cabecera)", NULL);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    if (memcmp(in, "GVKM", 4u) != 0) {
        kv_j_set_err(err, "manifiesto: magic invalido", NULL);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    off = 4u;
    format_version = kv_j_get_u16le(in + off);
    if (format_version != 1) {
        kv_j_set_err(err, "manifiesto: format_version != 1", NULL);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    tmp.format_version = format_version;
    off += 2u;
    tmp.seq = kv_j_get_u64le(in + off);
    off += 8u;
    if (tmp.seq == 0u) {
        kv_j_set_err(err, "manifiesto: seq == 0", NULL);
        return KV_JOURNAL_ERR_CORRUPT;
    }

    if (kv_j_read_string(in, len, &off, err, "manifest_id",
                         tmp.manifest_id, sizeof tmp.manifest_id, 0) != KV_JOURNAL_OK ||
        kv_j_read_string(in, len, &off, err, "parent_id",
                         tmp.parent_id, sizeof tmp.parent_id, 1) != KV_JOURNAL_OK ||
        kv_j_read_string(in, len, &off, err, "principal",
                         tmp.principal, sizeof tmp.principal, 0) != KV_JOURNAL_OK ||
        kv_j_read_string(in, len, &off, err, "session",
                         tmp.session, sizeof tmp.session, 0) != KV_JOURNAL_OK) {
        return KV_JOURNAL_ERR_CORRUPT;
    }

    if (off + 4u > len) {
        kv_j_set_err(err, "manifiesto truncado (position)", NULL);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    tmp.position = kv_j_get_u32le(in + off);
    off += 4u;
    if (off + SHA256_DIGEST > len) {
        kv_j_set_err(err, "manifiesto truncado (identity_sha)", NULL);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    memcpy(tmp.identity_sha, in + off, SHA256_DIGEST);
    off += SHA256_DIGEST;
    if (off + SHA256_DIGEST > len) {
        kv_j_set_err(err, "manifiesto truncado (sampler_sha)", NULL);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    memcpy(tmp.sampler_sha, in + off, SHA256_DIGEST);
    off += SHA256_DIGEST;

    if (off + 4u > len) {
        kv_j_set_err(err, "manifiesto truncado (block_count)", NULL);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    block_count = kv_j_get_u32le(in + off);
    if (block_count > KV_MANIFEST_MAX_BLOCKS) {
        kv_j_set_err(err, "manifiesto: block_count > KV_MANIFEST_MAX_BLOCKS", NULL);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    tmp.block_count = block_count;
    off += 4u;

    for (i = 0; i < block_count; i++) {
        size_t id_len;
        if (off + 2u > len) {
            kv_j_set_err(err, "manifiesto truncado (len de id de bloque)", NULL);
            return KV_JOURNAL_ERR_CORRUPT;
        }
        id_len = (size_t)kv_j_get_u16le(in + off);
        off += 2u;
        if (id_len > KV_JOURNAL_MAX_ID - 1u) {
            kv_j_set_err(err, "bloque: id excede KV_JOURNAL_MAX_ID", NULL);
            return KV_JOURNAL_ERR_CORRUPT;
        }
        if (off + id_len > len) {
            kv_j_set_err(err, "manifiesto truncado (id de bloque)", NULL);
            return KV_JOURNAL_ERR_CORRUPT;
        }
        if (!kv_j_safe_id_bytes(in + off, id_len, KV_JOURNAL_MAX_ID - 1u, 0)) {
            kv_j_set_err(err, "bloque: id con caracteres invalidos", NULL);
            return KV_JOURNAL_ERR_CORRUPT;
        }
        memcpy(tmp.block_ids[i], in + off, id_len);
        tmp.block_ids[i][id_len] = '\0';
        off += id_len;
        if (off + SHA256_DIGEST > len) {
            kv_j_set_err(err, "manifiesto truncado (block_sha)", NULL);
            return KV_JOURNAL_ERR_CORRUPT;
        }
        memcpy(tmp.block_shas[i], in + off, SHA256_DIGEST);
        off += SHA256_DIGEST;
    }

    if (len < off + SHA256_DIGEST) {
        kv_j_set_err(err, "manifiesto truncado (manifest_sha)", NULL);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    if (len > off + SHA256_DIGEST) {
        kv_j_set_err(err, "manifiesto: bytes sobrantes tras checksum", NULL);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    sha256(in, off, digest);
    if (memcmp(digest, in + off, SHA256_DIGEST) != 0) {
        kv_j_set_err(err, "manifiesto: checksum invalido", NULL);
        return KV_JOURNAL_ERR_CORRUPT;
    }
    memcpy(tmp.manifest_sha, in + off, SHA256_DIGEST);

    *out = tmp;
    return KV_JOURNAL_OK;
}

// -------------------------------------------------- codec record "GVKJ"
//
// Layout LE explicito:
//   magic "GVKJ" (4) | type u8 (1=BEGIN, 2=COMMIT) | seq u64 (> 0) |
//   id_len u16 | manifest_id[id_len] | record_sha256 32B = sha256(lo anterior).
// En decode, truncado, checksum o campos invalidos -> KV_JOURNAL_ERR_CORRUPT.
// Bytes sobrantes tras el record son permitidos (journal append-only): el
// record es autodelimitado via id_len y consumed = longitud exacta.

int kv_journal_record_encode(const KvJournalRecord* r, uint8_t* out, size_t cap, size_t* out_len)
{
    size_t id_len, needed, off;

    if (r == NULL || out == NULL || out_len == NULL) {
        return KV_JOURNAL_ERR_ARG;
    }
    if (r->type != (uint8_t)KV_JOURNAL_REC_BEGIN && r->type != (uint8_t)KV_JOURNAL_REC_COMMIT) {
        return KV_JOURNAL_ERR_ARG;
    }
    if (r->seq == 0u) {
        return KV_JOURNAL_ERR_ARG;
    }
    if (!kv_j_safe_id(r->manifest_id, sizeof r->manifest_id, 0)) {
        return KV_JOURNAL_ERR_ARG;
    }
    id_len = strlen(r->manifest_id);
    needed = 4u + 1u + 8u + 2u + id_len + SHA256_DIGEST;
    if (cap < needed) {
        return KV_JOURNAL_ERR_BOUNDS;
    }

    memcpy(out, "GVKJ", 4u);
    off = 4u;
    out[off] = r->type;
    off += 1u;
    kv_j_put_u64le(out + off, r->seq);
    off += 8u;
    kv_j_put_u16le(out + off, (uint16_t)id_len);
    off += 2u;
    memcpy(out + off, r->manifest_id, id_len);
    off += id_len;
    sha256(out, off, out + off);
    off += SHA256_DIGEST;
    *out_len = off;
    return KV_JOURNAL_OK;
}

int kv_journal_record_decode(const uint8_t* in, size_t len, KvJournalRecord* out, size_t* consumed)
{
    KvJournalRecord tmp;
    size_t off, id_len, needed;
    uint8_t digest[SHA256_DIGEST];

    if (out == NULL) {
        return KV_JOURNAL_ERR_ARG;
    }
    memset(out, 0, sizeof *out);
    if (in == NULL || consumed == NULL) {
        return KV_JOURNAL_ERR_ARG;
    }
    *consumed = 0;
    memset(&tmp, 0, sizeof tmp);

    if (len < 4u + 1u + 8u + 2u + SHA256_DIGEST) {
        return KV_JOURNAL_ERR_CORRUPT; // truncado antes del minimo estructural
    }
    if (memcmp(in, "GVKJ", 4u) != 0) {
        return KV_JOURNAL_ERR_CORRUPT;
    }
    off = 4u;
    tmp.type = in[off];
    if (tmp.type != (uint8_t)KV_JOURNAL_REC_BEGIN && tmp.type != (uint8_t)KV_JOURNAL_REC_COMMIT) {
        return KV_JOURNAL_ERR_CORRUPT;
    }
    off += 1u;
    tmp.seq = kv_j_get_u64le(in + off);
    if (tmp.seq == 0u) {
        return KV_JOURNAL_ERR_CORRUPT;
    }
    off += 8u;
    id_len = (size_t)kv_j_get_u16le(in + off);
    if (id_len > KV_JOURNAL_MAX_ID - 1u) {
        return KV_JOURNAL_ERR_CORRUPT;
    }
    off += 2u;
    needed = off + id_len + SHA256_DIGEST;
    if (len < needed) {
        return KV_JOURNAL_ERR_CORRUPT; // truncado
    }
    if (!kv_j_safe_id_bytes(in + off, id_len, KV_JOURNAL_MAX_ID - 1u, 0)) {
        return KV_JOURNAL_ERR_CORRUPT;
    }
    memcpy(tmp.manifest_id, in + off, id_len);
    tmp.manifest_id[id_len] = '\0';
    off += id_len;
    sha256(in, off, digest);
    if (memcmp(digest, in + off, SHA256_DIGEST) != 0) {
        return KV_JOURNAL_ERR_CORRUPT;
    }
    off += SHA256_DIGEST;

    *out = tmp;
    *consumed = off;
    return KV_JOURNAL_OK;
}

// --- Parte 2: publicacion (§7) ---

// Arma "dir/id" + "suffix"; si dir es NULL o vacio usa "id" + "suffix"; si
// suffix es NULL se omite. ERR_BOUNDS si no cabe en cap.
static int kv_j_path(char* dst, size_t cap, const char* dir, const char* id, const char* suffix) {
    int n;
    if (dir == NULL || dir[0] == '\0') {
        if (suffix == NULL) {
            n = snprintf(dst, cap, "%s", id);
        } else {
            n = snprintf(dst, cap, "%s%s", id, suffix);
        }
    } else if (suffix == NULL) {
        n = snprintf(dst, cap, "%s/%s", dir, id);
    } else {
        n = snprintf(dst, cap, "%s/%s%s", dir, id, suffix);
    }
    if (n < 0 || (size_t)n >= cap) {
        return KV_JOURNAL_ERR_BOUNDS;
    }
    return KV_JOURNAL_OK;
}

// Validacion de ops + probe de caps + lease sin GPU pendiente. Al salir OK, el
// lease queda adquirido y el llamador debe liberarlo en toda salida.
static int kv_j_begin_ops(const KvFsOps* fs, const KvLeaseOps* lease, char err[128]) {
    KvFsCaps caps;
    if (err != NULL) {
        err[0] = '\0';
    }
    if (fs == NULL || lease == NULL || fs->probe == NULL || fs->read_file == NULL ||
        fs->write_file == NULL || fs->fsync_file == NULL || fs->rename_atomic == NULL ||
        fs->fsync_dir == NULL || fs->remove_file == NULL || fs->list_dir == NULL ||
        lease->acquire == NULL || lease->release == NULL || lease->gpu_pending == NULL) {
        return KV_JOURNAL_ERR_ARG;
    }
    if ((fs->read_range != NULL) != (fs->max_block_bytes != 0)) {
        kv_j_set_err(err, "fs: incoherent streaming %s", "policy");
        return KV_JOURNAL_ERR_ARG;
    }
    if (fs->max_block_bytes > UINT64_MAX / 8u) {
        kv_j_set_err(err, "fs: streaming cap exceeds %s", "SHA256 length range");
        return KV_JOURNAL_ERR_ARG;
    }
    if ((fs->max_journal_bytes != 0) != (fs->max_journal_records != 0) ||
        (fs->max_journal_bytes && (!fs->read_range || fs->max_journal_bytes > UINT64_MAX / 8u)) ||
        fs->max_journal_records > KV_JOURNAL_MAX_RECORDS) {
        kv_j_set_err(err, "fs: invalid bounded %s", "journal policy");
        return KV_JOURNAL_ERR_ARG;
    }
    if (fs->probe(fs->ctx, &caps) != 0 || caps.atomic_rename != 1 || caps.file_fsync != 1 ||
        caps.dir_fsync != 1) {
        kv_j_set_err(err, "publish: fs sin caps %s", "atomic_rename/file_fsync/dir_fsync");
        return KV_JOURNAL_ERR_FS_CAPS;
    }
    if (lease->acquire(lease->ctx) != 0) {
        return KV_JOURNAL_ERR_LEASE;
    }
    if (lease->gpu_pending(lease->ctx) != 0) {
        lease->release(lease->ctx);
        return KV_JOURNAL_ERR_GPU_PENDING;
    }
    return KV_JOURNAL_OK;
}

// hash complete immutable block files without a payload-sized scratch buffer.
// probe EOF even at the cap: a correct prefix followed by extra bytes is invalid.
static int kv_j_block_digest(const KvFsOps* fs, const char* path, uint8_t* scratch,
                             uint8_t sum[SHA256_DIGEST], uint64_t* length) {
    size_t got = 0;
    int rc;
    *length = 0;
    if (!fs->read_range) {
        rc = fs->read_file(fs->ctx, path, scratch, KV_JOURNAL_MAX_FILE, &got);
        if (rc == 1) return KV_JOURNAL_ERR_NOT_FOUND;
        if (rc != 0 || got > KV_JOURNAL_MAX_FILE) return KV_JOURNAL_ERR_IO;
        sha256(scratch, got, sum);
        *length = got;
        return KV_JOURNAL_OK;
    }
    Sha256 hash;
    uint64_t offset = 0;
    sha256_init(&hash);
    for (;;) {
        uint64_t remaining = fs->max_block_bytes - offset;
        size_t want = remaining > KV_JOURNAL_BLOCK_CHUNK ? KV_JOURNAL_BLOCK_CHUNK : (size_t)remaining;
        // the extra-byte probe is bounded and never incorporated into the hash.
        if (!want) want = 1;
        got = 0;
        rc = fs->read_range(fs->ctx, path, offset, scratch, want, &got);
        if (rc == 1) return offset == 0 ? KV_JOURNAL_ERR_NOT_FOUND : KV_JOURNAL_ERR_CORRUPT;
        if (rc != 0 || got > want) return KV_JOURNAL_ERR_IO;
        if (!got) {
            sha256_final(&hash, sum);
            *length = offset;
            return KV_JOURNAL_OK;
        }
        if ((uint64_t)got > remaining) return KV_JOURNAL_ERR_BOUNDS;
        sha256_update(&hash, scratch, got);
        offset += (uint64_t)got;
    }
}

// one bounded metadata window; incomplete records survive arbitrary short reads.
typedef struct {
    const KvFsOps* fs;
    uint8_t* buffer;
    size_t length, offset;
    uint64_t read_offset, valid_bytes;
    int streaming, eof;
} KvJLogReader;

static int kv_j_log_open(KvJLogReader* r, const KvFsOps* fs, uint8_t* buffer) {
    memset(r, 0, sizeof *r);
    r->fs = fs; r->buffer = buffer;
    r->streaming = fs->max_journal_bytes != 0;
    r->eof = !r->streaming;
    if (!r->streaming) {
        int rc = fs->read_file(fs->ctx, "journal.log", buffer, KV_JOURNAL_MAX_FILE, &r->length);
        if (rc == 1) { r->length = 0; return KV_JOURNAL_OK; }
        if (rc != 0 || r->length > KV_JOURNAL_MAX_FILE) return KV_JOURNAL_ERR_IO;
    }
    return KV_JOURNAL_OK;
}

// 0 record, 1 clean EOF, 2 malformed/torn tail; negative means a hard error.
static int kv_j_log_next(KvJLogReader* r, KvJournalRecord* record) {
    for (;;) {
        size_t available = r->length-r->offset, needed = 15;
        uint8_t* p = r->buffer+r->offset;
        if (available >= 15) {
            size_t id_len = (size_t)p[13] | ((size_t)p[14] << 8);
            if (id_len >= KV_JOURNAL_MAX_ID) return 2;
            needed += id_len + SHA256_DIGEST;
        }
        if (available < needed && !r->eof) {
            memmove(r->buffer, p, available);
            r->length = available; r->offset = 0;
            uint64_t remaining = r->fs->max_journal_bytes-r->read_offset;
            size_t want = remaining > KV_JOURNAL_BLOCK_CHUNK ? KV_JOURNAL_BLOCK_CHUNK : (size_t)remaining;
            if (!want) want = 1;
            size_t got = 0;
            int rc = r->fs->read_range(r->fs->ctx, "journal.log", r->read_offset,
                                       r->buffer+r->length, want, &got);
            if (rc == 1 && r->read_offset == 0) { r->eof = 1; continue; }
            if (rc != 0 || got > want) return KV_JOURNAL_ERR_IO;
            if ((uint64_t)got > remaining) return KV_JOURNAL_ERR_BOUNDS;
            r->length += got; r->read_offset += got;
            if (!got) r->eof = 1;
            continue;
        }
        if (!available) return 1;
        size_t consumed = 0;
        int rc = kv_journal_record_decode(p, available, record, &consumed);
        if (rc != KV_JOURNAL_OK || !consumed) return 2;
        r->offset += consumed; r->valid_bytes += consumed;
        return KV_JOURNAL_OK;
    }
}

// never append behind an unreadable tail or cross the configured recovery budget.
static int kv_j_log_can_append(const KvFsOps* fs, uint8_t* scratch, const char* id) {
    KvJLogReader reader;
    KvJournalRecord record;
    uint32_t records = 0;
    int rc = kv_j_log_open(&reader, fs, scratch);
    if (rc != KV_JOURNAL_OK) return rc;
    while ((rc = kv_j_log_next(&reader, &record)) == KV_JOURNAL_OK) {
        records++;
        if (fs->max_journal_records && records > fs->max_journal_records) return KV_JOURNAL_ERR_BOUNDS;
    }
    if (rc < 0) return rc;
    if (rc == 2) return KV_JOURNAL_ERR_CORRUPT;
    uint64_t cap = fs->max_journal_bytes ? fs->max_journal_bytes : KV_JOURNAL_MAX_FILE;
    uint64_t added = 2u * (15u+strlen(id)+SHA256_DIGEST);
    if (reader.valid_bytes > cap || added > cap-reader.valid_bytes) return KV_JOURNAL_ERR_BOUNDS;
    if (fs->max_journal_records && (uint64_t)records+2u > fs->max_journal_records) return KV_JOURNAL_ERR_BOUNDS;
    return KV_JOURNAL_OK;
}

// replace only an invalid suffix, preserving every complete record. The missing
// COMMIT is included before rename so retries never append behind unreadable data.
static int kv_j_repair_torn_log(const KvFsOps* fs, uint8_t* scratch, uint64_t prefix,
                                const KvManifest* current) {
    uint8_t encoded[15u+KV_JOURNAL_MAX_ID+SHA256_DIGEST], expected[SHA256_DIGEST], actual[SHA256_DIGEST];
    KvJournalRecord record;
    size_t encoded_len = 0;
    record.type = KV_JOURNAL_REC_COMMIT; record.seq = current->seq;
    snprintf(record.manifest_id, sizeof record.manifest_id, "%s", current->manifest_id);
    int rc = kv_journal_record_encode(&record, encoded, sizeof encoded, &encoded_len);
    if (rc != KV_JOURNAL_OK) return rc;
    Sha256 hash;
    sha256_init(&hash);
    if (fs->write_file(fs->ctx, "journal.tmp", encoded, 0, 0) != 0) return KV_JOURNAL_ERR_IO;
    if (!fs->max_journal_bytes) {
        sha256_update(&hash, scratch, (size_t)prefix);
        if (fs->write_file(fs->ctx, "journal.tmp", scratch, (size_t)prefix, 1) != 0) return KV_JOURNAL_ERR_IO;
    } else {
        uint64_t offset = 0;
        while (offset < prefix) {
            size_t want = prefix-offset > KV_JOURNAL_BLOCK_CHUNK ? KV_JOURNAL_BLOCK_CHUNK : (size_t)(prefix-offset);
            size_t got = 0;
            if (fs->read_range(fs->ctx, "journal.log", offset, scratch, want, &got) != 0 ||
                !got || got > want) return KV_JOURNAL_ERR_IO;
            sha256_update(&hash, scratch, got);
            if (fs->write_file(fs->ctx, "journal.tmp", scratch, got, 1) != 0) return KV_JOURNAL_ERR_IO;
            offset += got;
        }
    }
    sha256_update(&hash, encoded, encoded_len); sha256_final(&hash, expected);
    if (fs->write_file(fs->ctx, "journal.tmp", encoded, encoded_len, 1) != 0 ||
        fs->fsync_file(fs->ctx, "journal.tmp") != 0) return KV_JOURNAL_ERR_IO;
    KvFsOps verify = *fs;
    verify.max_block_bytes = fs->max_journal_bytes;
    if (!fs->max_journal_bytes) verify.read_range = NULL;
    uint64_t read_len = 0;
    rc = kv_j_block_digest(&verify, "journal.tmp", scratch, actual, &read_len);
    if (rc != KV_JOURNAL_OK) return rc;
    if (read_len != prefix+encoded_len || memcmp(actual, expected, SHA256_DIGEST)) return KV_JOURNAL_ERR_CORRUPT;
    if (fs->rename_atomic(fs->ctx, "journal.tmp", "journal.log") != 0 ||
        fs->fsync_dir(fs->ctx, ".") != 0) return KV_JOURNAL_ERR_IO;
    return KV_JOURNAL_OK;
}

// Append-only de un record BEGIN/COMMIT al journal.log (write append + fsync).
static int kv_j_append_record(const KvFsOps* fs, uint8_t type, uint64_t seq, const char* id,
                              char err[128]) {
    KvJournalRecord rec;
    uint8_t buf[256];
    size_t len = 0u;
    size_t id_len;
    id_len = strlen(id);
    if (id_len > KV_JOURNAL_MAX_ID - 1u) {
        return KV_JOURNAL_ERR_BOUNDS;
    }
    memset(&rec, 0, sizeof(rec));
    rec.type = type;
    rec.seq = seq;
    memcpy(rec.manifest_id, id, id_len + 1u);
    if (kv_journal_record_encode(&rec, buf, sizeof(buf), &len) != KV_JOURNAL_OK) {
        return KV_JOURNAL_ERR_BOUNDS;
    }
    if (fs->write_file(fs->ctx, "journal.log", buf, len, 1) != 0) {
        kv_j_set_err(err, "publish: fallo write de record %s", "journal.log");
        return KV_JOURNAL_ERR_IO;
    }
    if (fs->fsync_file(fs->ctx, "journal.log") != 0) {
        kv_j_set_err(err, "publish: fallo fsync de record %s", "journal.log");
        return KV_JOURNAL_ERR_IO;
    }
    return KV_JOURNAL_OK;
}

// Publicacion §7: BEGIN -> bloques (tmp+fsync+rename+fsync_dir+re-lectura con
// sha) -> manifest -> current -> COMMIT. Toda salida tras begin_ops libera
// buffers y libera el lease.
int kv_journal_publish(const KvFsOps* fs, const KvLeaseOps* lease, const KvManifest* m,
                       const uint8_t* const* block_bytes, const size_t* block_lens,
                       char err[128]) {
    uint8_t* mbuf = NULL;
    uint8_t* rbuf = NULL;
    uint8_t sum[SHA256_DIGEST];
    const uint8_t* data;
    char ptmp[KV_JOURNAL_MAX_ID + 16u];
    char pfin[KV_JOURNAL_MAX_ID + 16u];
    size_t mlen = 0u;
    uint64_t rlen = 0u;
    uint32_t i;
    int rc;
    uint8_t reused[KV_MANIFEST_MAX_BLOCKS] = {0};
    int reused_manifest = 0;

    if (err != NULL) {
        err[0] = '\0';
    }
    if (m == NULL || (m->block_count > 0u && (block_bytes == NULL || block_lens == NULL))) {
        kv_j_set_err(err, "publish: args %s", "nulos");
        return KV_JOURNAL_ERR_ARG;
    }
    rc = kv_j_begin_ops(fs, lease, err);
    if (rc != KV_JOURNAL_OK) {
        return rc;
    }
    mbuf = (uint8_t*)malloc((size_t)KV_JOURNAL_MAX_FILE);
    rbuf = (uint8_t*)malloc((size_t)KV_JOURNAL_MAX_FILE);
    if (mbuf == NULL || rbuf == NULL) {
        rc = KV_JOURNAL_ERR_IO;
        goto done;
    }
    rc = kv_manifest_serialize(m, mbuf, (size_t)KV_JOURNAL_MAX_FILE, &mlen);
    if (rc != KV_JOURNAL_OK) {
        goto done;
    }
    if (m->block_count > KV_MANIFEST_MAX_BLOCKS) {
        rc = KV_JOURNAL_ERR_BOUNDS;
        goto done;
    }
    // reject aliases inside this transaction before any file can be overwritten.
    for (i = 0u; i < m->block_count; i++) {
        for (uint32_t j = 0; j < i; j++) {
            if (!strcmp(m->block_ids[i], m->block_ids[j])) {
                rc = KV_JOURNAL_ERR_ARG;
                kv_j_set_err(err, "publish: duplicate block id %s", m->block_ids[i]);
                goto done;
            }
        }
    }
    // Pre-verificacion: longitudes y sha256 de cada bloque contra el manifiesto.
    for (i = 0u; i < m->block_count; i++) {
        uint64_t cap = fs->read_range ? fs->max_block_bytes : KV_JOURNAL_MAX_FILE;
        if ((uint64_t)block_lens[i] > cap) {
            rc = KV_JOURNAL_ERR_BOUNDS;
            goto done;
        }
        if (block_lens[i] > 0u && block_bytes[i] == NULL) {
            rc = KV_JOURNAL_ERR_ARG;
            goto done;
        }
        data = (block_bytes[i] != NULL) ? block_bytes[i] : (const uint8_t*)"";
        sha256(data, block_lens[i], sum);
        if (memcmp(sum, m->block_shas[i], SHA256_DIGEST) != 0) {
            rc = KV_JOURNAL_ERR_BLOCK_HASH;
            goto done;
        }
        rc = kv_j_path(pfin, sizeof(pfin), "blocks", m->block_ids[i], NULL);
        if (rc != KV_JOURNAL_OK) goto done;
        rc = kv_j_block_digest(fs, pfin, rbuf, sum, &rlen);
        if (rc == KV_JOURNAL_OK) {
            if (rlen != (uint64_t)block_lens[i] || memcmp(sum, m->block_shas[i], SHA256_DIGEST)) {
                rc = KV_JOURNAL_ERR_BLOCK_HASH;
                kv_j_set_err(err, "publish: immutable block id collision %s", m->block_ids[i]);
                goto done;
            }
            reused[i] = 1;
        } else if (rc != KV_JOURNAL_ERR_NOT_FOUND) {
            goto done;
        }
    }
    // a new snapshot may reuse identical immutable data, never overwrite history.
    rc = kv_j_path(pfin, sizeof(pfin), "manifests", m->manifest_id, NULL);
    if (rc != KV_JOURNAL_OK) goto done;
    size_t existing_len = 0;
    rc = fs->read_file(fs->ctx, pfin, rbuf, KV_JOURNAL_MAX_FILE, &existing_len);
    if (rc == 0) {
        if (existing_len != mlen || memcmp(rbuf, mbuf, mlen)) {
            rc = KV_JOURNAL_ERR_CORRUPT;
            kv_j_set_err(err, "publish: immutable manifest id collision %s", m->manifest_id);
            goto done;
        }
        reused_manifest = 1;
    } else if (rc != 1) {
        rc = KV_JOURNAL_ERR_IO;
        goto done;
    }
    rc = kv_j_log_can_append(fs, rbuf, m->manifest_id);
    if (rc != KV_JOURNAL_OK) {
        kv_j_set_err(err, "publish: journal cannot accept %s", "transaction");
        goto done;
    }
    // (a) record BEGIN.
    rc = kv_j_append_record(fs, KV_JOURNAL_REC_BEGIN, m->seq, m->manifest_id, err);
    if (rc != KV_JOURNAL_OK) {
        goto done;
    }
    // (b) bloques: write tmp + fsync + rename atomico + fsync_dir + re-lectura.
    for (i = 0u; i < m->block_count; i++) {
        data = (block_bytes[i] != NULL) ? block_bytes[i] : (const uint8_t*)"";
        rc = kv_j_path(ptmp, sizeof(ptmp), "blocks", m->block_ids[i], ".tmp");
        if (rc != KV_JOURNAL_OK) {
            goto done;
        }
        rc = kv_j_path(pfin, sizeof(pfin), "blocks", m->block_ids[i], NULL);
        if (rc != KV_JOURNAL_OK) {
            goto done;
        }
        if ((!reused[i] && (fs->write_file(fs->ctx, ptmp, data, block_lens[i], 0) != 0 ||
                           fs->fsync_file(fs->ctx, ptmp) != 0 ||
                           fs->rename_atomic(fs->ctx, ptmp, pfin) != 0)) ||
            (reused[i] && fs->fsync_file(fs->ctx, pfin) != 0) ||
            fs->fsync_dir(fs->ctx, "blocks") != 0) {
            rc = KV_JOURNAL_ERR_IO;
            goto done;
        }
        rc = kv_j_block_digest(fs, pfin, rbuf, sum, &rlen);
        if (rc != KV_JOURNAL_OK) {
            if (rc == KV_JOURNAL_ERR_NOT_FOUND) rc = KV_JOURNAL_ERR_IO;
            goto done;
        }
        if (rlen != (uint64_t)block_lens[i]) {
            rc = KV_JOURNAL_ERR_BLOCK_HASH;
            goto done;
        }
        if (memcmp(sum, m->block_shas[i], SHA256_DIGEST) != 0) {
            rc = KV_JOURNAL_ERR_BLOCK_HASH;
            goto done;
        }
    }
    // (c) manifest: write tmp + fsync + rename atomico + fsync_dir.
    rc = kv_j_path(ptmp, sizeof(ptmp), "manifests", m->manifest_id, ".tmp");
    if (rc != KV_JOURNAL_OK) {
        goto done;
    }
    rc = kv_j_path(pfin, sizeof(pfin), "manifests", m->manifest_id, NULL);
    if (rc != KV_JOURNAL_OK) {
        goto done;
    }
    if ((!reused_manifest && (fs->write_file(fs->ctx, ptmp, mbuf, mlen, 0) != 0 ||
                             fs->fsync_file(fs->ctx, ptmp) != 0 ||
                             fs->rename_atomic(fs->ctx, ptmp, pfin) != 0)) ||
        (reused_manifest && fs->fsync_file(fs->ctx, pfin) != 0) ||
        fs->fsync_dir(fs->ctx, "manifests") != 0) {
        rc = KV_JOURNAL_ERR_IO;
        goto done;
    }
    existing_len = 0;
    if (fs->read_file(fs->ctx, pfin, rbuf, KV_JOURNAL_MAX_FILE, &existing_len) != 0) {
        rc = KV_JOURNAL_ERR_IO;
        goto done;
    }
    if (existing_len != mlen || memcmp(rbuf, mbuf, mlen)) {
        rc = KV_JOURNAL_ERR_CORRUPT;
        goto done;
    }
    // (d) linealizacion: current.tmp -> current con fsync de archivo y de ".".
    rc = kv_j_path(ptmp, sizeof(ptmp), NULL, "current", ".tmp");
    if (rc != KV_JOURNAL_OK) {
        goto done;
    }
    rc = kv_j_path(pfin, sizeof(pfin), NULL, "current", NULL);
    if (rc != KV_JOURNAL_OK) {
        goto done;
    }
    if (fs->write_file(fs->ctx, ptmp, (const uint8_t*)m->manifest_id, strlen(m->manifest_id), 0) != 0 ||
        fs->fsync_file(fs->ctx, ptmp) != 0) {
        rc = KV_JOURNAL_ERR_IO;
        goto done;
    }
    existing_len = 0;
    if (fs->read_file(fs->ctx, ptmp, rbuf, KV_JOURNAL_MAX_ID, &existing_len) != 0) {
        rc = KV_JOURNAL_ERR_IO;
        goto done;
    }
    if (existing_len != strlen(m->manifest_id) || memcmp(rbuf, m->manifest_id, existing_len)) {
        rc = KV_JOURNAL_ERR_CORRUPT;
        goto done;
    }
    if (fs->rename_atomic(fs->ctx, ptmp, pfin) != 0 || fs->fsync_dir(fs->ctx, ".") != 0) {
        rc = KV_JOURNAL_ERR_IO;
        goto done;
    }
    // (e) record COMMIT.
    rc = kv_j_append_record(fs, KV_JOURNAL_REC_COMMIT, m->seq, m->manifest_id, err);
    if (rc != KV_JOURNAL_OK) {
        goto done;
    }
    if (err != NULL) {
        err[0] = '\0';
    }
    rc = KV_JOURNAL_OK;
done:
    free(mbuf);
    free(rbuf);
    lease->release(lease->ctx);
    return rc;
}

// --- Parte 2: recuperacion y GC de huerfanos (§7) ---

// Normaliza el contrato de read_file: 0 = OK con datos, 1 = no existe,
// KV_JOURNAL_ERR_IO = error I/O (incluye cualquier codigo no reconocido).
static int kv_j_read_status(int rc)
{
    if (rc == 0 || rc == 1) {
        return rc;
    }
    return KV_JOURNAL_ERR_IO;
}

// Conjunto dinamico de IDs NUL-terminados (kept_* del GC). Crecimiento por
// duplicacion con realloc; liberacion garantizada en el done del llamador.
typedef struct {
    char (*ids)[KV_JOURNAL_MAX_ID];
    size_t count;
    size_t cap;
} KvJIdList;

static void kv_j_ids_free(KvJIdList* l)
{
    if (l != NULL) {
        free(l->ids);
        l->ids = NULL;
        l->count = 0u;
        l->cap = 0u;
    }
}

static int kv_j_ids_contains(const KvJIdList* l, const char* id)
{
    size_t i;
    for (i = 0u; i < l->count; i++) {
        if (strcmp(l->ids[i], id) == 0) {
            return 1;
        }
    }
    return 0;
}

// Inserta sin duplicados: 0 = OK (ya estaba o insertado), -1 = sin memoria.
static int kv_j_ids_push(KvJIdList* l, const char* id)
{
    char (*tmp)[KV_JOURNAL_MAX_ID];
    size_t ncap;
    if (kv_j_ids_contains(l, id)) {
        return 0;
    }
    if (l->count == l->cap) {
        ncap = (l->cap == 0u) ? 16u : l->cap * 2u;
        tmp = (char (*)[KV_JOURNAL_MAX_ID])realloc(l->ids, ncap * sizeof(*tmp));
        if (tmp == NULL) {
            return -1;
        }
        l->ids = tmp;
        l->cap = ncap;
    }
    (void)snprintf(l->ids[l->count], KV_JOURNAL_MAX_ID, "%s", id);
    l->count++;
    return 0;
}

// Evento BEGIN visto en journal.log con su estado de COMMIT asociado.
typedef struct {
    uint64_t seq;
    char id[KV_JOURNAL_MAX_ID];
    int committed;
} KvJBegin;

typedef struct {
    KvJBegin* items;
    size_t count;
    size_t cap;
} KvJBeginList;

static int kv_j_begins_find(const KvJBeginList* l, uint64_t seq, const char* id)
{
    size_t i;
    for (i = 0u; i < l->count; i++) {
        if (l->items[i].seq == seq && strcmp(l->items[i].id, id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int kv_j_begins_push(KvJBeginList* l, uint64_t seq, const char* id)
{
    KvJBegin* tmp;
    size_t ncap;
    if (l->count == l->cap) {
        ncap = (l->cap == 0u) ? 16u : l->cap * 2u;
        tmp = (KvJBegin*)realloc(l->items, ncap * sizeof(*tmp));
        if (tmp == NULL) {
            return -1;
        }
        l->items = tmp;
        l->cap = ncap;
    }
    l->items[l->count].seq = seq;
    (void)snprintf(l->items[l->count].id, KV_JOURNAL_MAX_ID, "%s", id);
    l->items[l->count].committed = 0;
    l->count++;
    return 0;
}

static void kv_j_begins_mark(KvJBeginList* l, uint64_t seq, const char* id)
{
    int idx = kv_j_begins_find(l, seq, id);
    if (idx >= 0) {
        l->items[idx].committed = 1;
    }
}

// Nombre de entrada de list_dir con sufijo .tmp (siempre eliminable en GC).
static int kv_j_is_tmp_name(const char* name)
{
    size_t len = strlen(name);
    return (len >= 4u && strcmp(name + len - 4u, ".tmp") == 0);
}

// Recuperacion idempotente (§7): verifica current -> manifest -> hashes de
// bloques (hard-fail CORRUPT/BLOCK_HASH), re-escanea journal.log tolerando
// cola truncada no fatal y repara el caso post-swap/pre-COMMIT anexando el
// COMMIT faltante. Nunca revierte current ni re-etiqueta BEGINs viejos.
int kv_journal_recover(const KvFsOps* fs, const KvLeaseOps* lease, KvJournalRecovery* out,
                       char err[128]) {
    uint8_t* mbuf = NULL;
    uint8_t* rbuf = NULL;
    KvManifest* tmp_m = NULL;
    KvJBeginList begins;
    KvJournalRecord rec;
    uint8_t cur_buf[KV_JOURNAL_MAX_ID];
    uint8_t sum[SHA256_DIGEST];
    char cur_id[KV_JOURNAL_MAX_ID];
    char pth[KV_JOURNAL_MAX_ID + 16u];
    size_t cur_len = 0u;
    size_t flen = 0u;
    uint32_t i;
    int saw_current_commit = 0;
    int rc;

    begins.items = NULL;
    begins.count = 0u;
    begins.cap = 0u;
    if (err != NULL) {
        err[0] = '\0';
    }
    if (out == NULL) {
        return KV_JOURNAL_ERR_ARG;
    }
    memset(out, 0, sizeof(*out));
    rc = kv_j_begin_ops(fs, lease, err);
    if (rc != KV_JOURNAL_OK) {
        return rc;
    }
    mbuf = (uint8_t*)malloc((size_t)KV_JOURNAL_MAX_FILE);
    rbuf = (uint8_t*)malloc((size_t)KV_JOURNAL_MAX_FILE);
    tmp_m = (KvManifest*)malloc(sizeof(*tmp_m));
    if (mbuf == NULL || rbuf == NULL || tmp_m == NULL) {
        rc = KV_JOURNAL_ERR_IO;
        kv_j_set_err(err, "recover: sin memoria para %s", "buffers");
        goto done;
    }
    // --- Paso A: verificar current y su manifiesto con todos sus bloques.
    rc = kv_j_read_status(fs->read_file(fs->ctx, "current", cur_buf,
                                        (size_t)KV_JOURNAL_MAX_ID, &cur_len));
    if (rc == KV_JOURNAL_ERR_IO) {
        kv_j_set_err(err, "recover: fallo lectura de %s", "current");
        goto done;
    }
    if (rc == 0) {
        if (cur_len == 0u || cur_len >= (size_t)KV_JOURNAL_MAX_ID) {
            rc = KV_JOURNAL_ERR_CORRUPT;
            kv_j_set_err(err, "recover: current con longitud %s", "invalida");
            goto done;
        }
        memcpy(cur_id, cur_buf, cur_len);
        cur_id[cur_len] = '\0';
        if (!kv_j_safe_id(cur_id, sizeof cur_id, 0)) {
            rc = KV_JOURNAL_ERR_CORRUPT;
            kv_j_set_err(err, "recover: current con id %s", "inseguro");
            goto done;
        }
        rc = kv_j_path(pth, sizeof(pth), "manifests", cur_id, NULL);
        if (rc != KV_JOURNAL_OK) {
            goto done;
        }
        rc = kv_j_read_status(fs->read_file(fs->ctx, pth, mbuf,
                                            (size_t)KV_JOURNAL_MAX_FILE, &flen));
        if (rc == KV_JOURNAL_ERR_IO) {
            kv_j_set_err(err, "recover: fallo lectura de manifest %s", cur_id);
            goto done;
        }
        if (rc == 1) {
            rc = KV_JOURNAL_ERR_CORRUPT;
            kv_j_set_err(err, "recover: current colgante, falta manifest %s", cur_id);
            goto done;
        }
        memset(tmp_m, 0, sizeof(*tmp_m));
        if (kv_manifest_parse(mbuf, flen, tmp_m, err) != KV_JOURNAL_OK) {
            rc = KV_JOURNAL_ERR_CORRUPT;
            kv_j_set_err(err, "recover: manifest de current %s", "invalido");
            goto done;
        }
        if (strcmp(tmp_m->manifest_id, cur_id) != 0) {
            rc = KV_JOURNAL_ERR_CORRUPT;
            kv_j_set_err(err, "recover: manifest_id no coincide con %s", "current");
            goto done;
        }
        for (i = 0u; i < tmp_m->block_count; i++) {
            uint64_t block_len = 0;
            rc = kv_j_path(pth, sizeof(pth), "blocks", tmp_m->block_ids[i], NULL);
            if (rc != KV_JOURNAL_OK) {
                goto done;
            }
            rc = kv_j_block_digest(fs, pth, rbuf, sum, &block_len);
            if (rc == KV_JOURNAL_ERR_NOT_FOUND) {
                rc = KV_JOURNAL_ERR_CORRUPT;
                kv_j_set_err(err, "recover: falta bloque de current %s", tmp_m->block_ids[i]);
                goto done;
            }
            if (rc != KV_JOURNAL_OK) {
                kv_j_set_err(err, "recover: fallo lectura de bloque %s", tmp_m->block_ids[i]);
                goto done;
            }
            if (memcmp(sum, tmp_m->block_shas[i], SHA256_DIGEST) != 0) {
                rc = KV_JOURNAL_ERR_BLOCK_HASH;
                kv_j_set_err(err, "recover: hash de bloque invalido en %s", tmp_m->block_ids[i]);
                goto done;
            }
        }
        out->current = *tmp_m;
        out->has_current = 1;
    }
    KvJLogReader reader;
    rc = kv_j_log_open(&reader, fs, rbuf);
    if (rc != KV_JOURNAL_OK) goto done;
    while ((rc = kv_j_log_next(&reader, &rec)) == KV_JOURNAL_OK) {
        if (fs->max_journal_records && out->valid_journal_records >= fs->max_journal_records) {
            rc = KV_JOURNAL_ERR_BOUNDS; goto done;
        }
        out->valid_journal_records++;
        if (rec.type == KV_JOURNAL_REC_BEGIN) {
            if (kv_j_begins_find(&begins, rec.seq, rec.manifest_id) < 0 &&
                kv_j_begins_push(&begins, rec.seq, rec.manifest_id) != 0) {
                rc = KV_JOURNAL_ERR_IO; goto done;
            }
        } else {
            kv_j_begins_mark(&begins, rec.seq, rec.manifest_id);
            if (out->has_current && rec.seq == out->current.seq &&
                !strcmp(rec.manifest_id, out->current.manifest_id)) saw_current_commit = 1;
        }
    }
    if (rc < 0) goto done;
    int torn_tail = rc == 2;
    if (out->has_current && !saw_current_commit) {
        uint64_t cap = fs->max_journal_bytes ? fs->max_journal_bytes : KV_JOURNAL_MAX_FILE;
        uint64_t added = 15u+strlen(out->current.manifest_id)+SHA256_DIGEST;
        if (reader.valid_bytes > cap || added > cap-reader.valid_bytes ||
            (fs->max_journal_records && out->valid_journal_records >= fs->max_journal_records)) {
            rc = KV_JOURNAL_ERR_BOUNDS; goto done;
        }
    }
    rc = KV_JOURNAL_OK;
    // Post-swap/pre-COMMIT: anexar el COMMIT faltante (reparacion unica).
    if (out->has_current == 1 && !saw_current_commit) {
        rc = torn_tail ? kv_j_repair_torn_log(fs, rbuf, reader.valid_bytes, &out->current) :
            kv_j_append_record(fs, KV_JOURNAL_REC_COMMIT, out->current.seq,
                                out->current.manifest_id, err);
        if (rc != KV_JOURNAL_OK) {
            goto done;
        }
        out->repaired_commits++;
        kv_j_begins_mark(&begins, out->current.seq, out->current.manifest_id);
    }
    for (i = 0u; i < begins.count; i++) {
        if (begins.items[i].committed == 0) {
            out->orphaned_begins++;
        }
    }
    rc = KV_JOURNAL_OK;
    if (err != NULL) {
        err[0] = '\0';
    }
done:
    free(begins.items);
    free(mbuf);
    free(rbuf);
    free(tmp_m);
    lease->release(lease->ctx);
    return rc;
}

// GC de huerfanos (§7): preserva current + cadena de ancestros (hasta
// max_ancestors pasos, con corte anti-ciclo) y sus bloques; elimina manifests
// y blocks huerfanos, cualquier *.tmp (aun con pin) y current.tmp del raiz.
// Nunca toca current ni journal.log; ante estado corrupto no borra nada.
int kv_journal_gc_orphans(const KvFsOps* fs, const KvLeaseOps* lease, uint32_t max_ancestors,
                          uint32_t* removed_manifests, uint32_t* removed_blocks,
                          char err[128]) {
    uint8_t* mbuf = NULL;
    KvManifest* tmp_m = NULL;
    char (*names)[KV_JOURNAL_MAX_ID] = NULL;
    KvJIdList kept_m;
    KvJIdList kept_b;
    uint8_t cur_buf[KV_JOURNAL_MAX_ID];
    char cur_id[KV_JOURNAL_MAX_ID];
    char parent_id[KV_JOURNAL_MAX_ID];
    char pth[KV_JOURNAL_MAX_ID + 16u];
    size_t cur_len = 0u;
    size_t flen = 0u;
    size_t count = 0u;
    size_t kmax;
    size_t k;
    uint32_t removed_m = 0u;
    uint32_t removed_b = 0u;
    uint32_t step;
    uint32_t i;
    int dir_dirty;
    int rc;

    kept_m.ids = NULL;
    kept_m.count = 0u;
    kept_m.cap = 0u;
    kept_b.ids = NULL;
    kept_b.count = 0u;
    kept_b.cap = 0u;
    if (err != NULL) {
        err[0] = '\0';
    }
    if (removed_manifests != NULL) {
        *removed_manifests = 0u;
    }
    if (removed_blocks != NULL) {
        *removed_blocks = 0u;
    }
    rc = kv_j_begin_ops(fs, lease, err);
    if (rc != KV_JOURNAL_OK) {
        return rc;
    }
    mbuf = (uint8_t*)malloc((size_t)KV_JOURNAL_MAX_FILE);
    tmp_m = (KvManifest*)malloc(sizeof(*tmp_m));
    names = (char (*)[KV_JOURNAL_MAX_ID])malloc((size_t)KV_JOURNAL_MAX_LIST *
                                                sizeof(*names));
    if (mbuf == NULL || tmp_m == NULL || names == NULL) {
        rc = KV_JOURNAL_ERR_IO;
        kv_j_set_err(err, "gc: sin memoria para %s", "buffers");
        goto done;
    }
    // --- Paso A: current + ancestros definen lo vivo (kept_m / kept_b).
    rc = kv_j_read_status(fs->read_file(fs->ctx, "current", cur_buf,
                                        (size_t)KV_JOURNAL_MAX_ID, &cur_len));
    if (rc == KV_JOURNAL_ERR_IO) {
        kv_j_set_err(err, "gc: fallo lectura de %s", "current");
        goto done;
    }
    if (rc == 0) {
        if (cur_len == 0u || cur_len >= (size_t)KV_JOURNAL_MAX_ID) {
            rc = KV_JOURNAL_ERR_CORRUPT;
            kv_j_set_err(err, "gc: current con longitud %s", "invalida");
            goto done;
        }
        memcpy(cur_id, cur_buf, cur_len);
        cur_id[cur_len] = '\0';
        if (!kv_j_safe_id(cur_id, sizeof cur_id, 0)) {
            rc = KV_JOURNAL_ERR_CORRUPT;
            kv_j_set_err(err, "gc: current con id %s", "inseguro");
            goto done;
        }
        rc = kv_j_path(pth, sizeof(pth), "manifests", cur_id, NULL);
        if (rc != KV_JOURNAL_OK) {
            goto done;
        }
        rc = kv_j_read_status(fs->read_file(fs->ctx, pth, mbuf,
                                            (size_t)KV_JOURNAL_MAX_FILE, &flen));
        if (rc == KV_JOURNAL_ERR_IO) {
            kv_j_set_err(err, "gc: fallo lectura de manifest %s", cur_id);
            goto done;
        }
        if (rc == 1) {
            rc = KV_JOURNAL_ERR_CORRUPT;
            kv_j_set_err(err, "gc: current colgante, falta manifest %s", cur_id);
            goto done;
        }
        memset(tmp_m, 0, sizeof(*tmp_m));
        if (kv_manifest_parse(mbuf, flen, tmp_m, err) != KV_JOURNAL_OK ||
            strcmp(tmp_m->manifest_id, cur_id) != 0) {
            rc = KV_JOURNAL_ERR_CORRUPT;
            kv_j_set_err(err, "gc: manifest de current %s", "invalido");
            goto done;
        }
        if (kv_j_ids_push(&kept_m, cur_id) != 0) {
            rc = KV_JOURNAL_ERR_IO;
            kv_j_set_err(err, "gc: sin memoria para %s", "kept");
            goto done;
        }
        for (i = 0u; i < tmp_m->block_count; i++) {
            if (kv_j_ids_push(&kept_b, tmp_m->block_ids[i]) != 0) {
                rc = KV_JOURNAL_ERR_IO;
                kv_j_set_err(err, "gc: sin memoria para %s", "kept");
                goto done;
            }
        }
        (void)snprintf(parent_id, sizeof(parent_id), "%s", tmp_m->parent_id);
        for (step = 0u; step < max_ancestors && parent_id[0] != '\0'; step++) {
            if (kv_j_ids_contains(&kept_m, parent_id)) {
                break; // ciclo en la cadena: la cadena viva ya esta cubierta
            }
            if (!kv_j_safe_id(parent_id, sizeof parent_id, 0)) {
                rc = KV_JOURNAL_ERR_CORRUPT;
                kv_j_set_err(err, "gc: parent_id de ancestro %s", "inseguro");
                goto done;
            }
            rc = kv_j_path(pth, sizeof(pth), "manifests", parent_id, NULL);
            if (rc != KV_JOURNAL_OK) {
                goto done;
            }
            rc = kv_j_read_status(fs->read_file(fs->ctx, pth, mbuf,
                                                (size_t)KV_JOURNAL_MAX_FILE, &flen));
            if (rc == 1) {
                break; // ancestro ya podado antes: la cadena termina aqui
            }
            if (rc == KV_JOURNAL_ERR_IO) {
                kv_j_set_err(err, "gc: fallo lectura de ancestro %s", parent_id);
                goto done;
            }
            memset(tmp_m, 0, sizeof(*tmp_m));
            if (kv_manifest_parse(mbuf, flen, tmp_m, err) != KV_JOURNAL_OK ||
                strcmp(tmp_m->manifest_id, parent_id) != 0) {
                rc = KV_JOURNAL_ERR_CORRUPT;
                kv_j_set_err(err, "gc: manifest ancestro %s", "invalido");
                goto done;
            }
            if (kv_j_ids_push(&kept_m, parent_id) != 0) {
                rc = KV_JOURNAL_ERR_IO;
                kv_j_set_err(err, "gc: sin memoria para %s", "kept");
                goto done;
            }
            for (i = 0u; i < tmp_m->block_count; i++) {
                if (kv_j_ids_push(&kept_b, tmp_m->block_ids[i]) != 0) {
                    rc = KV_JOURNAL_ERR_IO;
                    kv_j_set_err(err, "gc: sin memoria para %s", "kept");
                    goto done;
                }
            }
            (void)snprintf(parent_id, sizeof(parent_id), "%s", tmp_m->parent_id);
        }
    }
    // --- Paso B: manifests huerfanos y *.tmp fuera.
    rc = fs->list_dir(fs->ctx, "manifests", names, (size_t)KV_JOURNAL_MAX_LIST, &count);
    if (rc != 0) {
        rc = KV_JOURNAL_ERR_IO;
        kv_j_set_err(err, "gc: fallo list_dir de %s", "manifests");
        goto done;
    }
    dir_dirty = 0;
    kmax = (count < (size_t)KV_JOURNAL_MAX_LIST) ? count : (size_t)KV_JOURNAL_MAX_LIST;
    for (k = 0u; k < kmax; k++) {
        if (strcmp(names[k], ".") == 0 || strcmp(names[k], "..") == 0) {
            continue;
        }
        if (kv_j_ids_contains(&kept_m, names[k])) {
            continue;
        }
        rc = kv_j_path(pth, sizeof(pth), "manifests", names[k], NULL);
        if (rc != KV_JOURNAL_OK) {
            goto done;
        }
        if (fs->remove_file(fs->ctx, pth) != 0) {
            rc = KV_JOURNAL_ERR_IO;
            kv_j_set_err(err, "gc: fallo remove de %s", pth);
            goto done;
        }
        removed_m++;
        dir_dirty = 1;
    }
    if (dir_dirty != 0 && fs->fsync_dir(fs->ctx, "manifests") != 0) {
        rc = KV_JOURNAL_ERR_IO;
        kv_j_set_err(err, "gc: fallo fsync_dir de %s", "manifests");
        goto done;
    }
    // --- Paso B (blocks): *.tmp siempre fuera; vivos o pinneados se quedan.
    rc = fs->list_dir(fs->ctx, "blocks", names, (size_t)KV_JOURNAL_MAX_LIST, &count);
    if (rc != 0) {
        rc = KV_JOURNAL_ERR_IO;
        kv_j_set_err(err, "gc: fallo list_dir de %s", "blocks");
        goto done;
    }
    dir_dirty = 0;
    kmax = (count < (size_t)KV_JOURNAL_MAX_LIST) ? count : (size_t)KV_JOURNAL_MAX_LIST;
    for (k = 0u; k < kmax; k++) {
        if (strcmp(names[k], ".") == 0 || strcmp(names[k], "..") == 0) {
            continue;
        }
        if (!kv_j_is_tmp_name(names[k])) {
            if (kv_j_ids_contains(&kept_b, names[k])) {
                continue;
            }
            if (lease->block_is_pinned != NULL &&
                lease->block_is_pinned(lease->ctx, names[k]) != 0) {
                continue; // bloque en vuelo bajo pin: conservar
            }
        }
        rc = kv_j_path(pth, sizeof(pth), "blocks", names[k], NULL);
        if (rc != KV_JOURNAL_OK) {
            goto done;
        }
        if (fs->remove_file(fs->ctx, pth) != 0) {
            rc = KV_JOURNAL_ERR_IO;
            kv_j_set_err(err, "gc: fallo remove de %s", pth);
            goto done;
        }
        removed_b++;
        dir_dirty = 1;
    }
    if (dir_dirty != 0 && fs->fsync_dir(fs->ctx, "blocks") != 0) {
        rc = KV_JOURNAL_ERR_IO;
        kv_j_set_err(err, "gc: fallo fsync_dir de %s", "blocks");
        goto done;
    }
    // --- Paso B (raiz): solo current.tmp; nunca current ni journal.log.
    rc = fs->list_dir(fs->ctx, ".", names, (size_t)KV_JOURNAL_MAX_LIST, &count);
    if (rc != 0) {
        rc = KV_JOURNAL_ERR_IO;
        kv_j_set_err(err, "gc: fallo list_dir de %s", ".");
        goto done;
    }
    dir_dirty = 0;
    kmax = (count < (size_t)KV_JOURNAL_MAX_LIST) ? count : (size_t)KV_JOURNAL_MAX_LIST;
    for (k = 0u; k < kmax; k++) {
        if (strcmp(names[k], "current.tmp") != 0) {
            continue;
        }
        if (fs->remove_file(fs->ctx, "current.tmp") != 0) {
            rc = KV_JOURNAL_ERR_IO;
            kv_j_set_err(err, "gc: fallo remove de %s", "current.tmp");
            goto done;
        }
        dir_dirty = 1;
    }
    if (dir_dirty != 0 && fs->fsync_dir(fs->ctx, ".") != 0) {
        rc = KV_JOURNAL_ERR_IO;
        kv_j_set_err(err, "gc: fallo fsync_dir de %s", ".");
        goto done;
    }
    if (removed_manifests != NULL) {
        *removed_manifests = removed_m;
    }
    if (removed_blocks != NULL) {
        *removed_blocks = removed_b;
    }
    rc = KV_JOURNAL_OK;
    if (err != NULL) {
        err[0] = '\0';
    }
done:
    kv_j_ids_free(&kept_m);
    kv_j_ids_free(&kept_b);
    free(mbuf);
    free(tmp_m);
    free(names);
    lease->release(lease->ctx);
    return rc;
}
