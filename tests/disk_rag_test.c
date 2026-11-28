/* Build: gcc -std=c99 -Wall -Wextra -Werror -Ichat tests/disk_rag_test.c chat/disk_rag.c chat/sha256.c -lm -o build/disk_rag_test */
#include "disk_rag.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { \
        g_failed++; \
        fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); \
    } \
} while (0)

static int copy_and_tamper(const char* src, const char* dst, long offset_xor, int truncate_tail) {
    FILE* fi = fopen(src, "rb");
    if (!fi) return -1;
    fseek(fi, 0, SEEK_END);
    long sz = ftell(fi);
    fseek(fi, 0, SEEK_SET);
    if (sz <= 64) {
        fclose(fi);
        return -1;
    }
    unsigned char* buf = malloc((size_t)sz);
    if (!buf) {
        fclose(fi);
        return -1;
    }
    size_t got = fread(buf, 1u, (size_t)sz, fi);
    fclose(fi);
    if ((long)got != sz) {
        free(buf);
        return -1;
    }
    if (offset_xor >= 0 && offset_xor < sz) {
        buf[offset_xor] ^= 0x5Au;
    }
    long out_sz = truncate_tail ? (sz - 32) : sz;
    FILE* fo = fopen(dst, "wb");
    if (!fo) {
        free(buf);
        return -1;
    }
    fwrite(buf, 1u, (size_t)out_sz, fo);
    fclose(fo);
    free(buf);
    return 0;
}

int main(void) {
    DiskRag dr;
    drag_init_struct(&dr);

    /* Not-open and missing file guards */
    DragHit hits[5];
    size_t count = 99u;
    CHECK(drag_query(&dr, "water", NULL, hits, 5u, &count) == DRAG_ERR_NOT_OPEN);
    CHECK(count == 0u);
    CHECK(drag_open(&dr, "build/does_not_exist.grag") == DRAG_ERR_IO);

    /* Real packed Lastbook GRAG validation */
    const char* pack_path = "chat/assets/rag/lastbook.grag";
    CHECK(drag_open(&dr, pack_path) == DRAG_OK);
    CHECK(dr.initialized == 1);
    CHECK(dr.doc_count >= 150u && dr.doc_count <= DRAG_MAX_DOCS);
    CHECK(strlen(dr.sha256_hex) == 64u);

    /* Water ranking test */
    memset(hits, 0, sizeof(hits));
    CHECK(drag_query(&dr, "water purification boil", NULL, hits, 3u, &count) == DRAG_OK);
    CHECK(count >= 1u);
    CHECK(strcmp(hits[0].topic, "water") == 0);
    CHECK(hits[0].score_x1000 > 0u);
    CHECK(strlen(hits[0].text) > 0u);

    /* Medical / injury ranking test */
    memset(hits, 0, sizeof(hits));
    CHECK(drag_query(&dr, "bleeding tourniquet", NULL, hits, 3u, &count) == DRAG_OK);
    CHECK(count >= 1u);
    CHECK(strcmp(hits[0].topic, "hurt") == 0 ||
          strcmp(hits[0].topic, "health") == 0 ||
          strcmp(hits[0].topic, "emergency") == 0);

    /* Topic filter test */
    memset(hits, 0, sizeof(hits));
    CHECK(drag_query(&dr, "ambulance", "emergency", hits, 3u, &count) == DRAG_OK);
    CHECK(count >= 1u);
    for (size_t i = 0u; i < count; i++) {
        CHECK(strcmp(hits[i].topic, "emergency") == 0);
    }

    /* Empty / no-match query */
    CHECK(drag_query(&dr, "   ", NULL, hits, 3u, &count) == DRAG_OK);
    CHECK(count == 0u);
    CHECK(drag_query(&dr, "zzzznonexistenttoken999", NULL, hits, 3u, &count) == DRAG_OK);
    CHECK(count == 0u);

    drag_close(&dr);
    CHECK(dr.initialized == 0);

    /* Tamper (SHA-256 mismatch) and truncation fail-closed checks */
    const char* tamper_path = "build/disk_rag_tampered.grag";
    const char* trunc_path = "build/disk_rag_truncated.grag";
    CHECK(copy_and_tamper(pack_path, tamper_path, (long)(dr.total_bytes > 80 ? 80 : 65), 0) == 0);
    CHECK(drag_open(&dr, tamper_path) == DRAG_ERR_HASH);
    CHECK(dr.initialized == 0);

    CHECK(copy_and_tamper(pack_path, trunc_path, -1, 1) == 0);
    CHECK(drag_open(&dr, trunc_path) == DRAG_ERR_FORMAT);
    CHECK(dr.initialized == 0);

    remove(tamper_path);
    remove(trunc_path);

    printf("disk_rag_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
