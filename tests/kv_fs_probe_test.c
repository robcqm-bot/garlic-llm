// zig cc -std=c99 -Wall -Wextra -Werror -I chat tests/kv_fs_probe_test.c chat/kv_fs_probe.c -o build/kv_fs_probe_test.exe
#include "kv_fs_probe.h"
#include <stdio.h>
#include <string.h>

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
typedef struct {
    int call, fail_at, cleanup_calls, cleanup_fail, owned;
    uint8_t old[KV_FS_PROBE_BYTES], next[KV_FS_PROBE_BYTES];
    size_t old_len, next_len;
    int old_present, next_present;
} Mock;
static int hit(Mock* m) { return ++m->call == m->fail_at ? 77 : 0; }
static int begin(void* ctx) { Mock* m = ctx; int rc = hit(m); if (!rc) m->owned = 1; return rc; }
static int write_new(void* ctx, const char* name, const uint8_t* b, size_t n) {
    Mock* m = ctx; int rc = hit(m);
    CHECK(m->owned); CHECK(n == KV_FS_PROBE_BYTES);
    if (rc) return rc;
    if (!strcmp(name, "current")) { CHECK(!m->old_present); memcpy(m->old, b, n); m->old_len = n; m->old_present = 1; }
    else { CHECK(!strcmp(name, "next")); CHECK(!m->next_present); memcpy(m->next, b, n); m->next_len = n; m->next_present = 1; }
    return 0;
}
static int sync_file(void* ctx, const char* name) {
    Mock* m = ctx;
    CHECK(!strcmp(name, "current") ? m->old_present : m->next_present);
    return hit(m);
}
static int replace(void* ctx, const char* src, const char* dst) {
    Mock* m = ctx; int rc = hit(m);
    CHECK(!strcmp(src, "next") && !strcmp(dst, "current"));
    CHECK(m->old_present && m->next_present);
    CHECK(memcmp(m->old, m->next, sizeof(m->old)) != 0);
    if (rc) return rc;
    memcpy(m->old, m->next, m->next_len); m->old_len = m->next_len; m->next_present = 0;
    return 0;
}
static int sync_dir(void* ctx) { return hit(ctx); }
static int verify(void* ctx, const char* name, const uint8_t* b, size_t n) {
    Mock* m = ctx; int rc = hit(m);
    CHECK(!strcmp(name, "current")); CHECK(m->old_present);
    if (rc) return rc;
    return m->old_len == n && !memcmp(m->old, b, n) ? 0 : 88;
}
static int absent(void* ctx, const char* name) {
    Mock* m = ctx; int rc = hit(m);
    CHECK(!strcmp(name, "next"));
    return rc ? rc : m->next_present;
}
static int cleanup(void* ctx) {
    Mock* m = ctx; m->cleanup_calls++; CHECK(m->owned);
    m->owned = 0; m->old_present = m->next_present = 0;
    return m->cleanup_fail;
}
static KvFsProbeOps ops(Mock* m) {
    KvFsProbeOps o = {m, begin, write_new, sync_file, replace, sync_dir, verify, absent, cleanup};
    return o;
}
int main(void) {
    Mock m; KvFsProbeReport r; KvFsProbeOps o; char json[512], tiny[4];
    memset(&m, 0, sizeof(m)); o = ops(&m);
    CHECK(!kv_fs_probe_run(&o, &r)); CHECK(r.io_passed);
    CHECK(r.completed_mask == 1022u); CHECK(m.call == 9); CHECK(m.cleanup_calls == 1);
    CHECK(!r.atomicity_verified && !r.durability_verified);
    CHECK(kv_fs_probe_json(&r, json, sizeof(json)) > 0);
    CHECK(strstr(json, "\"durability_verified\":false") != NULL);
    CHECK(strstr(json, "\"atomicity_verified\":false") != NULL);
    CHECK(kv_fs_probe_json(&r, tiny, sizeof(tiny)) == -1 && !tiny[0]);
    for (int step = 1; step <= 9; step++) {
        memset(&m, 0, sizeof(m)); o = ops(&m); m.fail_at = step;
        CHECK(kv_fs_probe_run(&o, &r) == -1); CHECK(!r.io_passed);
        CHECK(r.failed_step == step && r.error_code == 77);
        CHECK(r.completed_mask == (1u << step) - 2u);
        CHECK(m.call == step); CHECK(m.cleanup_calls == (step > 1));
        CHECK(!r.atomicity_verified && !r.durability_verified);
    }
    memset(&m, 0, sizeof(m)); o = ops(&m); m.cleanup_fail = 99;
    CHECK(kv_fs_probe_run(&o, &r) == -1); CHECK(r.cleanup_error == 99 && !r.io_passed);
    CHECK(r.failed_step == 0 && r.error_code == 0);
    memset(&m, 0, sizeof(m)); o = ops(&m); m.fail_at = 5; m.cleanup_fail = 99;
    CHECK(kv_fs_probe_run(&o, &r) == -1); CHECK(r.error_code == 77 && r.cleanup_error == 99);
    o.cleanup = NULL;
    CHECK(kv_fs_probe_run(&o, &r) == -1); CHECK(m.call == 5);
    CHECK(kv_fs_probe_run(NULL, &r) == -1); CHECK(kv_fs_probe_run(&o, NULL) == -1);
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
