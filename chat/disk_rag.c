#include "disk_rag.h"
#include "sha256.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static uint32_t read_u32_le(const uint8_t* p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static uint64_t read_u64_le(const uint8_t* p) {
    return (uint64_t)read_u32_le(p)
         | ((uint64_t)read_u32_le(p + 4) << 32);
}

static int cstr_valid_nul(const char* s, size_t cap) {
    for (size_t i = 0; i < cap; i++) {
        if (s[i] == '\0') return 1;
    }
    return 0;
}

static void copy_cstr(char* dst, size_t dst_cap, const char* src, size_t src_cap) {
    size_t n = 0;
    while (n + 1u < dst_cap && n < src_cap && src[n] != '\0') {
        dst[n] = src[n];
        n++;
    }
    dst[n] = '\0';
}

static int ascii_eq_ci(const char* a, const char* b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static size_t tokenize_query_unique(const char* query,
                                    char terms[DRAG_MAX_QUERY_TERMS][32]) {
    size_t n_terms = 0;
    const unsigned char* p = (const unsigned char*)(query ? query : "");
    while (*p && n_terms < DRAG_MAX_QUERY_TERMS) {
        while (*p && !isalnum(*p)) p++;
        if (!*p) break;
        char tok[32];
        size_t len = 0;
        while (*p && isalnum(*p)) {
            if (len + 1u < sizeof(tok)) {
                tok[len++] = (char)tolower(*p);
            }
            p++;
        }
        tok[len] = '\0';
        if (len == 0u) continue;
        int dup = 0;
        for (size_t i = 0; i < n_terms; i++) {
            if (strcmp(terms[i], tok) == 0) {
                dup = 1;
                break;
            }
        }
        if (!dup) {
            memcpy(terms[n_terms], tok, len + 1u);
            n_terms++;
        }
    }
    return n_terms;
}

static void count_term_hits(const char* text,
                            const char terms[DRAG_MAX_QUERY_TERMS][32],
                            size_t n_terms,
                            uint16_t out_counts[DRAG_MAX_QUERY_TERMS]) {
    const unsigned char* p = (const unsigned char*)(text ? text : "");
    while (*p) {
        while (*p && !isalnum(*p)) p++;
        if (!*p) break;
        char tok[32];
        size_t len = 0;
        int overflow = 0;
        while (*p && isalnum(*p)) {
            if (len + 1u < sizeof(tok)) {
                tok[len++] = (char)tolower(*p);
            } else {
                overflow = 1;
            }
            p++;
        }
        tok[len] = '\0';
        if (overflow || len == 0u) continue;
        for (size_t t = 0; t < n_terms; t++) {
            if (strcmp(terms[t], tok) == 0 && out_counts[t] < UINT16_MAX) {
                out_counts[t]++;
            }
        }
    }
}

void drag_init_struct(DiskRag* dr) {
    if (!dr) return;
    memset(dr, 0, sizeof(*dr));
}

void drag_close(DiskRag* dr) {
    if (!dr) return;
    if (dr->fp) {
        fclose(dr->fp);
        dr->fp = NULL;
    }
    if (dr->records) {
        free(dr->records);
        dr->records = NULL;
    }
    memset(dr, 0, sizeof(*dr));
}

int drag_open(DiskRag* dr, const char* path) {
    if (!dr || !path || !path[0]) return DRAG_ERR_ARG;
    drag_close(dr);

    FILE* fp = fopen(path, "rb");
    if (!fp) return DRAG_ERR_IO;

    uint8_t hdr[DRAG_HEADER_SIZE];
    if (fread(hdr, 1u, DRAG_HEADER_SIZE, fp) != DRAG_HEADER_SIZE) {
        fclose(fp);
        return DRAG_ERR_FORMAT;
    }
    if (hdr[0] != (uint8_t)DRAG_MAGIC_0 ||
        hdr[1] != (uint8_t)DRAG_MAGIC_1 ||
        hdr[2] != (uint8_t)DRAG_MAGIC_2 ||
        hdr[3] != (uint8_t)DRAG_MAGIC_3) {
        fclose(fp);
        return DRAG_ERR_FORMAT;
    }
    uint32_t version = read_u32_le(hdr + 4);
    uint32_t doc_count = read_u32_le(hdr + 8);
    uint32_t flags = read_u32_le(hdr + 12);
    uint32_t table_offset = read_u32_le(hdr + 16);
    uint32_t payload_offset = read_u32_le(hdr + 20);
    uint64_t total_bytes = read_u64_le(hdr + 24);
    const uint8_t* expected_sha = hdr + 32;

    if (version != DRAG_VERSION || flags != 0u) {
        fclose(fp);
        return DRAG_ERR_FORMAT;
    }
    if (doc_count == 0u || doc_count > DRAG_MAX_DOCS) {
        fclose(fp);
        return DRAG_ERR_BOUNDS;
    }
    if (table_offset != DRAG_HEADER_SIZE ||
        payload_offset != DRAG_HEADER_SIZE + doc_count * DRAG_RECORD_SIZE) {
        fclose(fp);
        return DRAG_ERR_FORMAT;
    }
    if (total_bytes <= (uint64_t)payload_offset || total_bytes > (uint64_t)DRAG_MAX_FILE_BYTES) {
        fclose(fp);
        return DRAG_ERR_BOUNDS;
    }

    Sha256 sha;
    sha256_init(&sha);
    uint8_t stream_buf[4096];
    uint64_t remaining = total_bytes - (uint64_t)DRAG_HEADER_SIZE;
    while (remaining > 0u) {
        size_t want = remaining > sizeof(stream_buf) ? sizeof(stream_buf) : (size_t)remaining;
        size_t got = fread(stream_buf, 1u, want, fp);
        if (got != want) {
            fclose(fp);
            return DRAG_ERR_FORMAT;
        }
        sha256_update(&sha, stream_buf, got);
        remaining -= (uint64_t)got;
    }
    if (fgetc(fp) != EOF) {
        fclose(fp);
        return DRAG_ERR_FORMAT;
    }

    uint8_t digest[SHA256_DIGEST];
    sha256_final(&sha, digest);
    if (memcmp(digest, expected_sha, SHA256_DIGEST) != 0) {
        fclose(fp);
        return DRAG_ERR_HASH;
    }

    DragRecord* recs = calloc((size_t)doc_count, sizeof(DragRecord));
    if (!recs) {
        fclose(fp);
        return DRAG_ERR_IO;
    }

    if (fseek(fp, (long)table_offset, SEEK_SET) != 0) {
        free(recs);
        fclose(fp);
        return DRAG_ERR_IO;
    }

    for (uint32_t i = 0u; i < doc_count; i++) {
        uint8_t raw[DRAG_RECORD_SIZE];
        if (fread(raw, 1u, DRAG_RECORD_SIZE, fp) != DRAG_RECORD_SIZE) {
            free(recs);
            fclose(fp);
            return DRAG_ERR_FORMAT;
        }
        if (!cstr_valid_nul((const char*)(raw + 0), DRAG_MAX_ID) ||
            !cstr_valid_nul((const char*)(raw + 32), DRAG_MAX_TOPIC) ||
            !cstr_valid_nul((const char*)(raw + 56), DRAG_MAX_TITLE)) {
            free(recs);
            fclose(fp);
            return DRAG_ERR_FORMAT;
        }
        uint32_t text_off = read_u32_le(raw + 104);
        uint32_t text_len = read_u32_le(raw + 108);
        uint32_t tok_cnt = read_u32_le(raw + 112);
        if (text_off < payload_offset || text_len == 0u || text_len > DRAG_MAX_TEXT || tok_cnt == 0u) {
            free(recs);
            fclose(fp);
            return DRAG_ERR_BOUNDS;
        }
        if ((uint64_t)text_off + (uint64_t)text_len + 1u > total_bytes) {
            free(recs);
            fclose(fp);
            return DRAG_ERR_BOUNDS;
        }
        copy_cstr(recs[i].id, sizeof(recs[i].id), (const char*)(raw + 0), DRAG_MAX_ID);
        copy_cstr(recs[i].topic, sizeof(recs[i].topic), (const char*)(raw + 32), DRAG_MAX_TOPIC);
        copy_cstr(recs[i].title, sizeof(recs[i].title), (const char*)(raw + 56), DRAG_MAX_TITLE);
        recs[i].text_off = text_off;
        recs[i].text_len = text_len;
        recs[i].token_count = tok_cnt;
    }

    dr->fp = fp;
    dr->doc_count = doc_count;
    dr->payload_offset = payload_offset;
    dr->total_bytes = total_bytes;
    copy_cstr(dr->path, sizeof(dr->path), path, strlen(path) + 1u);
    sha256_hex(digest, dr->sha256_hex);
    dr->records = recs;
    dr->initialized = 1;
    return DRAG_OK;
}

static int read_record_text(FILE* fp, const DragRecord* rec, char buf[DRAG_MAX_TEXT + 1u]) {
    if (fseek(fp, (long)rec->text_off, SEEK_SET) != 0) return DRAG_ERR_IO;
    if (fread(buf, 1u, (size_t)rec->text_len, fp) != (size_t)rec->text_len) return DRAG_ERR_IO;
    buf[rec->text_len] = '\0';
    return DRAG_OK;
}

int drag_query(const DiskRag* dr,
               const char* query,
               const char* opt_topic,
               DragHit* hits,
               size_t max_hits,
               size_t* out_count) {
    if (!dr || !out_count) return DRAG_ERR_ARG;
    *out_count = 0u;
    if (!dr->initialized || !dr->fp || !dr->records || dr->doc_count == 0u) {
        return DRAG_ERR_NOT_OPEN;
    }
    if (!query || (!hits && max_hits > 0u)) return DRAG_ERR_ARG;
    if (max_hits == 0u) return DRAG_OK;

    char qterms[DRAG_MAX_QUERY_TERMS][32];
    size_t n_terms = tokenize_query_unique(query, qterms);
    if (n_terms == 0u) return DRAG_OK;

    uint32_t df[DRAG_MAX_QUERY_TERMS];
    double total_dl = 0.0;
    memset(df, 0, sizeof(df));

    char body[DRAG_MAX_TEXT + 1u];
    for (uint32_t i = 0u; i < dr->doc_count; i++) {
        const DragRecord* rec = &dr->records[i];
        total_dl += (double)rec->token_count;
        if (read_record_text(dr->fp, rec, body) != DRAG_OK) return DRAG_ERR_IO;

        uint16_t tf_title[DRAG_MAX_QUERY_TERMS];
        uint16_t tf_topic[DRAG_MAX_QUERY_TERMS];
        uint16_t tf_body[DRAG_MAX_QUERY_TERMS];
        memset(tf_title, 0, sizeof(tf_title));
        memset(tf_topic, 0, sizeof(tf_topic));
        memset(tf_body, 0, sizeof(tf_body));
        count_term_hits(rec->title, qterms, n_terms, tf_title);
        count_term_hits(rec->topic, qterms, n_terms, tf_topic);
        count_term_hits(body, qterms, n_terms, tf_body);

        for (size_t t = 0u; t < n_terms; t++) {
            if (tf_title[t] > 0u || tf_topic[t] > 0u || tf_body[t] > 0u) {
                df[t]++;
            }
        }
    }

    double N = (double)dr->doc_count;
    double avgdl = total_dl / N;
    if (avgdl < 1.0) avgdl = 1.0;

    double idf[DRAG_MAX_QUERY_TERMS];
    for (size_t t = 0u; t < n_terms; t++) {
        if (df[t] == 0u) {
            idf[t] = 0.0;
        } else {
            double v = log(((N - (double)df[t] + 0.5) / ((double)df[t] + 0.5)) + 1.0);
            idf[t] = (v > 0.05) ? v : 0.05;
        }
    }

    const int has_topic = (opt_topic && opt_topic[0] != '\0');
    const double k1 = 1.2;
    const double b = 0.75;
    size_t n_out = 0u;

    for (uint32_t i = 0u; i < dr->doc_count; i++) {
        const DragRecord* rec = &dr->records[i];
        if (has_topic && !ascii_eq_ci(rec->topic, opt_topic)) continue;

        uint16_t tf_title[DRAG_MAX_QUERY_TERMS];
        uint16_t tf_topic[DRAG_MAX_QUERY_TERMS];
        uint16_t tf_body[DRAG_MAX_QUERY_TERMS];
        memset(tf_title, 0, sizeof(tf_title));
        memset(tf_topic, 0, sizeof(tf_topic));
        memset(tf_body, 0, sizeof(tf_body));

        count_term_hits(rec->title, qterms, n_terms, tf_title);
        count_term_hits(rec->topic, qterms, n_terms, tf_topic);
        int any_meta = 0;
        for (size_t t = 0u; t < n_terms; t++) {
            if (tf_title[t] > 0u || tf_topic[t] > 0u) {
                any_meta = 1;
                break;
            }
        }
        if (read_record_text(dr->fp, rec, body) != DRAG_OK) return DRAG_ERR_IO;
        count_term_hits(body, qterms, n_terms, tf_body);

        double dl_norm = 1.0 - b + b * ((double)rec->token_count / avgdl);
        double score = 0.0;
        for (size_t t = 0u; t < n_terms; t++) {
            double wtf = (double)tf_title[t] * 2.5
                       + (double)tf_topic[t] * 1.5
                       + (double)tf_body[t];
            if (wtf <= 0.0) continue;
            score += idf[t] * ((wtf * (k1 + 1.0)) / (wtf + k1 * dl_norm));
        }
        (void)any_meta;
        if (score <= 0.0) continue;

        uint32_t sx = (uint32_t)(score * 1000.0 + 0.5);
        if (sx == 0u) sx = 1u;

        size_t pos = n_out;
        while (pos > 0u && hits[pos - 1u].score_x1000 < sx) {
            if (pos < max_hits) {
                hits[pos] = hits[pos - 1u];
            }
            pos--;
        }
        if (pos < max_hits) {
            DragHit* h = &hits[pos];
            copy_cstr(h->id, sizeof(h->id), rec->id, sizeof(rec->id));
            copy_cstr(h->topic, sizeof(h->topic), rec->topic, sizeof(rec->topic));
            copy_cstr(h->title, sizeof(h->title), rec->title, sizeof(rec->title));
            h->score_x1000 = sx;
            copy_cstr(h->text, sizeof(h->text), body, rec->text_len + 1u);
            if (n_out < max_hits) n_out++;
        }
    }

    *out_count = n_out;
    return DRAG_OK;
}

const char* drag_status_str(int rc) {
    switch (rc) {
        case DRAG_OK: return "ok";
        case DRAG_ERR_ARG: return "err-arg";
        case DRAG_ERR_IO: return "err-io";
        case DRAG_ERR_FORMAT: return "err-format";
        case DRAG_ERR_HASH: return "err-hash";
        case DRAG_ERR_BOUNDS: return "err-bounds";
        case DRAG_ERR_NOT_OPEN: return "err-not-open";
        default: return "err-unknown";
    }
}
