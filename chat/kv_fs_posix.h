// native filesystem adapter; no KvFsCaps promotion from this preflight alone.
#ifndef CHAT_KV_FS_POSIX_H
#define CHAT_KV_FS_POSIX_H
#include "kv_fs_probe.h"
#define KV_FS_POSIX_PATH 512u
typedef struct { char directory[KV_FS_POSIX_PATH]; int owned; } KvFsPosix;
int kv_fs_posix_init(KvFsPosix* ctx, const char* exclusive_directory, KvFsProbeOps* out);
#endif
