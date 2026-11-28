// real host filesystem tests; ownership is acquired only by exclusive mkdir.
#include "kv_fs_posix.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
int main(void) {
    KvFsPosix c, other; KvFsProbeOps o, oo; KvFsProbeReport r;
    const char* dir = "build/kv-fs-posix-unit";
    const uint8_t a[] = {0, 1, 2, 3}, b[] = {9, 8, 7, 6, 5};
    char longpath[KV_FS_POSIX_PATH + 1];
    memset(longpath, 'x', sizeof(longpath)); longpath[sizeof(longpath)-1] = 0;
    CHECK(kv_fs_posix_init(&c, "", &o) == -1);
    CHECK(kv_fs_posix_init(&c, longpath, &o) == -1);
    CHECK(kv_fs_posix_init(&c, "build/", &o) == -1);
    CHECK(!kv_fs_posix_init(&c, dir, &o));
    // an existing directory is never adopted, even if it looks like our scratch.
    if (o.begin(o.ctx)) { puts("exclusive scratch unavailable; refusing to touch it"); return 1; }
    CHECK(!kv_fs_posix_init(&other, dir, &oo));
    CHECK(kv_fs_probe_run(&oo, &r) == -1);
    CHECK(r.failed_step == KV_FS_PROBE_BEGIN && r.completed_mask == 0 && !other.owned);
    CHECK(o.write_new(o.ctx, "../outside", a, sizeof(a)) == EINVAL);
    CHECK(!o.write_new(o.ctx, "current", a, sizeof(a)));
    CHECK(o.write_new(o.ctx, "current", b, sizeof(b)) != 0);
    CHECK(!o.verify(o.ctx, "current", a, sizeof(a)));
    CHECK(o.verify(o.ctx, "current", a, sizeof(a)-1) != 0); // extra byte
    CHECK(o.verify(o.ctx, "current", b, sizeof(b)) != 0);   // short/mismatch
    CHECK(!o.sync_file(o.ctx, "current"));
    CHECK(!o.absent(o.ctx, "next")); CHECK(o.absent(o.ctx, "current") == EEXIST);
    CHECK(!o.write_new(o.ctx, "next", b, sizeof(b)));
#ifdef _WIN32
    CHECK(o.replace(o.ctx, "next", "current") != 0);
    CHECK(!o.verify(o.ctx, "current", a, sizeof(a)));
    CHECK(o.sync_dir(o.ctx) == ENOSYS);
#else
    CHECK(!o.replace(o.ctx, "next", "current"));
    CHECK(!o.verify(o.ctx, "current", b, sizeof(b)));
    CHECK(!o.sync_dir(o.ctx));
#endif
    CHECK(!o.cleanup(o.ctx)); CHECK(!c.owned);
    CHECK(!kv_fs_posix_init(&c, dir, &o));
#ifdef _WIN32
    CHECK(kv_fs_probe_run(&o, &r) == -1); CHECK(r.failed_step == KV_FS_PROBE_REPLACE);
#else
    CHECK(!kv_fs_probe_run(&o, &r)); CHECK(r.io_passed);
#endif
    CHECK(!c.owned && !r.cleanup_error);
    CHECK(!r.atomicity_verified && !r.durability_verified);
    CHECK(!kv_fs_posix_init(&c, dir, &o)); CHECK(!o.begin(o.ctx));
    {
        FILE* sentinel = fopen("build/kv-fs-posix-unit/foreign", "wb");
        CHECK(sentinel != NULL);
        if (sentinel) { CHECK(fputs("preserve", sentinel) >= 0); CHECK(!fclose(sentinel)); }
        CHECK(o.cleanup(o.ctx) != 0 && c.owned);
        sentinel = fopen("build/kv-fs-posix-unit/foreign", "rb");
        CHECK(sentinel != NULL);
        if (sentinel) { CHECK(fgetc(sentinel) == 'p'); CHECK(!fclose(sentinel)); }
        CHECK(!remove("build/kv-fs-posix-unit/foreign"));
        CHECK(!o.cleanup(o.ctx) && !c.owned);
    }
    printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
