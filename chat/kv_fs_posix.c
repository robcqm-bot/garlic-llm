#include "kv_fs_posix.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define native_open _open
#define native_close _close
#define native_write _write
#define native_read _read
#define native_sync _commit
#define native_unlink _unlink
#define native_rmdir _rmdir
#else
#include <unistd.h>
#define native_open open
#define native_close close
#define native_write write
#define native_read read
#define native_sync fsync
#define native_unlink unlink
#define native_rmdir rmdir
#ifndef O_BINARY
#define O_BINARY 0
#endif
#endif

static int failure(void) { return errno ? errno : EIO; }
static int path_for(KvFsPosix* c, const char* name, char* out) {
    int n;
    if (!c->owned || (strcmp(name, "current") && strcmp(name, "next"))) return EINVAL;
    n = snprintf(out, KV_FS_POSIX_PATH, "%s/%s", c->directory, name);
    return n < 0 || (unsigned)n >= KV_FS_POSIX_PATH ? ENAMETOOLONG : 0;
}
static int begin(void* ctx) {
    KvFsPosix* c = ctx;
    if (c->owned) return EBUSY;
#ifdef _WIN32
    if (_mkdir(c->directory)) return failure();
#else
    if (mkdir(c->directory, 0700)) return failure();
#endif
    c->owned = 1;
    return 0;
}
static int write_new(void* ctx, const char* name, const uint8_t* data, size_t len) {
    char path[KV_FS_POSIX_PATH]; int rc = path_for(ctx, name, path), fd;
    size_t off = 0;
    if (rc) return rc;
    fd = native_open(path, O_WRONLY | O_CREAT | O_EXCL | O_BINARY, 0600);
    if (fd < 0) return failure();
    while (off < len) {
        int n = (int)native_write(fd, data + off, (unsigned)(len - off));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { rc = n == 0 ? EIO : failure(); break; }
        off += (size_t)n;
    }
    if (native_close(fd) && !rc) rc = failure();
    return rc;
}
static int sync_file(void* ctx, const char* name) {
    char path[KV_FS_POSIX_PATH]; int rc = path_for(ctx, name, path), fd;
    if (rc) return rc;
    fd = native_open(path, O_RDWR | O_BINARY);
    if (fd < 0) return failure();
    rc = native_sync(fd) ? failure() : 0;
    if (native_close(fd) && !rc) rc = failure();
    return rc;
}
static int replace(void* ctx, const char* src, const char* dst) {
    char a[KV_FS_POSIX_PATH], b[KV_FS_POSIX_PATH]; int rc;
    if ((rc = path_for(ctx, src, a)) || (rc = path_for(ctx, dst, b))) return rc;
    // never emulate replacement by unlinking the old pointer first.
    return rename(a, b) ? failure() : 0;
}
static int sync_dir(void* ctx) {
#ifdef _WIN32
    (void)ctx;
    return ENOSYS;
#else
    KvFsPosix* c = ctx;
    int fd, rc;
    if (!c->owned) return EINVAL;
    fd = open(c->directory, O_RDONLY);
    if (fd < 0) return failure();
    rc = fsync(fd) ? failure() : 0;
    if (close(fd) && !rc) rc = failure();
    return rc;
#endif
}
static int verify(void* ctx, const char* name, const uint8_t* data, size_t len) {
    char path[KV_FS_POSIX_PATH]; uint8_t buf[256]; size_t off = 0;
    int rc = path_for(ctx, name, path), fd;
    if (rc) return rc;
    fd = native_open(path, O_RDONLY | O_BINARY);
    if (fd < 0) return failure();
    for (;;) {
        int n = (int)native_read(fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { rc = failure(); break; }
        if (!n) { if (off != len) rc = EIO; break; }
        if ((size_t)n > len - off || memcmp(buf, data + off, (size_t)n)) { rc = EIO; break; }
        off += (size_t)n;
    }
    if (native_close(fd) && !rc) rc = failure();
    return rc;
}
static int absent(void* ctx, const char* name) {
    char path[KV_FS_POSIX_PATH]; struct stat st;
    int rc = path_for(ctx, name, path);
    if (rc) return rc;
    if (!stat(path, &st)) return EEXIST;
    return errno == ENOENT ? 0 : failure();
}
static int cleanup(void* ctx) {
    KvFsPosix* c = ctx; char path[KV_FS_POSIX_PATH]; int rc = 0, e;
    const char* names[] = {"current", "next"};
    if (!c->owned) return EINVAL;
    for (unsigned i = 0; i < 2; i++) {
        e = path_for(c, names[i], path);
        if (!e && native_unlink(path) && errno != ENOENT) e = failure();
        if (e && !rc) rc = e;
    }
    if (native_rmdir(c->directory)) { if (!rc) rc = failure(); }
    else c->owned = 0;
    return rc;
}
int kv_fs_posix_init(KvFsPosix* c, const char* directory, KvFsProbeOps* out) {
    size_t n;
    if (!c || !directory || !out) return -1;
    memset(c, 0, sizeof(*c)); memset(out, 0, sizeof(*out));
    n = strlen(directory);
    if (!n || n + sizeof("/current") > sizeof(c->directory) ||
        directory[n - 1] == '/' || directory[n - 1] == '\\') return -1;
    memcpy(c->directory, directory, n + 1);
    *out = (KvFsProbeOps){c, begin, write_new, sync_file, replace, sync_dir, verify, absent, cleanup};
    return 0;
}
