// standalone host preflight; pass a new scratch directory, never an existing one.
#include "kv_fs_posix.h"
#include <stdio.h>
int main(int argc, char** argv) {
    KvFsPosix ctx; KvFsProbeOps ops; KvFsProbeReport r; char json[512];
    int rc;
    if (argc != 2 || kv_fs_posix_init(&ctx, argv[1], &ops)) {
        fprintf(stderr, "usage: kv_fs_probe <new-scratch-directory>\n");
        return 2;
    }
    rc = kv_fs_probe_run(&ops, &r);
    if (kv_fs_probe_json(&r, json, sizeof(json)) < 0) return 2;
    puts(json);
    return rc ? 1 : 0;
}
