#include "kv_fs_recovery.h"
#include "kv_fs_posix.h"
#include "sha256.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#define rec_open _open
#define rec_read _read
#define rec_close _close
#else
#include <unistd.h>
#define rec_open open
#define rec_read read
#define rec_close close
#ifndef O_BINARY
#define O_BINARY 0
#endif
#endif

int kv_fs_recovery_id(const char* id) {
    if (!id) return 0;
    for (unsigned i=0;i<32;i++)
        if (!((id[i]>='0' && id[i]<='9') || (id[i]>='a' && id[i]<='f'))) return 0;
    return id[32]==0;
}
static unsigned nibble(char c) { return c<='9' ? (unsigned)(c-'0') : (unsigned)(c-'a'+10); }
static void put32(uint8_t* p, unsigned value) {
    for (unsigned i=0;i<4;i++) p[i]=(uint8_t)(value>>(i*8));
}
int kv_fs_recovery_record(const char* id, unsigned boundary, unsigned epoch, uint8_t* out) {
    Sha256 h;
    if (!kv_fs_recovery_id(id) || boundary<1 || boundary>4 || epoch>1 || !out) return -1;
    memcpy(out,"KVRP",4);put32(out+4,1);put32(out+8,boundary);put32(out+12,epoch);
    for (unsigned i=0;i<16;i++) out[16+i]=(uint8_t)(16*nibble(id[2*i])+nibble(id[2*i+1]));
    for (unsigned i=64;i<KV_FS_RECOVERY_BYTES;i++)
        out[i]=(uint8_t)((i*37u+epoch*113u+boundary*19u)^out[16+(i%16)]^(i>>7));
    sha256_init(&h);sha256_update(&h,out,32);
    sha256_update(&h,out+64,KV_FS_RECOVERY_BYTES-64);sha256_final(&h,out+32);return 0;
}
static int init_report(const char* id, unsigned boundary, int verify, KvFsRecoveryReport* r) {
    if (!r) return -1;
    memset(r,0,sizeof(*r));r->verify_only=verify;
    r->current_state=r->next_state=KV_REC_UNREAD;
    if (!kv_fs_recovery_id(id) || boundary<1 || boundary>4) {
        r->failed_step=1;r->error_code=EINVAL;return -1;
    }
    memcpy(r->run_id,id,33);r->boundary=boundary;return 0;
}
int kv_fs_recovery_prepare(const KvFsRecoveryOps* o, const char* id,
                           unsigned boundary, KvFsRecoveryReport* r) {
    uint8_t old[KV_FS_RECOVERY_BYTES], next[KV_FS_RECOVERY_BYTES];
    int rc=0,step;
    if (init_report(id,boundary,0,r)) return -1;
    if (!o || !o->sync_parent || !o->files.begin || !o->files.write_new ||
        !o->files.sync_file || !o->files.sync_dir || !o->files.replace ||
        !o->files.verify || !o->files.absent) {
        r->failed_step=1;r->error_code=EINVAL;return -1;
    }
    const KvFsProbeOps* f=&o->files;
    kv_fs_recovery_record(id,boundary,0,old);kv_fs_recovery_record(id,boundary,1,next);
    for (step=1;step<=11;step++) {
        if ((step==7 && boundary<2) || (step==8 && boundary<3) || (step==9 && boundary<4)) continue;
        switch (step) {
        case 1:rc=f->begin(f->ctx);break;
        case 2:rc=o->sync_parent(f->ctx);break;
        case 3:rc=f->write_new(f->ctx,"current",old,sizeof(old));break;
        case 4:rc=f->sync_file(f->ctx,"current");break;
        case 5:rc=f->sync_dir(f->ctx);if (!rc) r->baseline_synced=1;break;
        case 6:rc=f->write_new(f->ctx,"next",next,sizeof(next));break;
        case 7:rc=f->sync_file(f->ctx,"next");break;
        case 8:rc=f->replace(f->ctx,"next","current");break;
        case 9:rc=f->sync_dir(f->ctx);break;
        case 10:rc=f->verify(f->ctx,"current",boundary<3 ? old : next,sizeof(old));break;
        case 11:rc=boundary<3 ? f->verify(f->ctx,"next",next,sizeof(next)) : f->absent(f->ctx,"next");break;
        default:rc=EINVAL;break;
        }
        if (rc) { r->failed_step=step;r->error_code=rc;return -1; }
        r->completed_mask|=1u<<step;
    }
    // No cleanup: these bytes must remain available to the next process/boot.
    r->current_state=boundary<3 ? KV_REC_OLD : KV_REC_NEW;
    r->next_state=boundary<3 ? KV_REC_NEW : KV_REC_MISSING;
    r->observation_passed=1;return 0;
}
static int classify(KvFsRecoveryRead read_record, void* ctx, const char* name,
                     const char* id, unsigned boundary, int* error) {
    uint8_t data[KV_FS_RECOVERY_BYTES+1], expected[KV_FS_RECOVERY_BYTES];size_t size=0;
    int rc=read_record(ctx,name,data,sizeof(data),&size);
    if (rc==ENOENT) return KV_REC_MISSING;
    if (rc) { if (!*error) *error=rc;return KV_REC_IO; }
    if (size!=KV_FS_RECOVERY_BYTES) return KV_REC_INVALID;
    for (unsigned epoch=0;epoch<=1;epoch++) {
        kv_fs_recovery_record(id,boundary,epoch,expected);
        if (!memcmp(data,expected,sizeof(expected))) return epoch ? KV_REC_NEW : KV_REC_OLD;
    }
    return KV_REC_INVALID;
}
int kv_fs_recovery_verify(KvFsRecoveryRead read_record, void* ctx, const char* id,
                          unsigned boundary, KvFsRecoveryReport* r) {
    if (init_report(id,boundary,1,r)) return -1;
    if (!read_record) { r->failed_step=1;r->error_code=EINVAL;return -1; }
    r->current_state=classify(read_record,ctx,"current",id,boundary,&r->error_code);
    r->next_state=classify(read_record,ctx,"next",id,boundary,&r->error_code);
    if (r->error_code) r->failed_step=12;
    int current_ok=boundary<3 ? r->current_state==KV_REC_OLD :
        boundary==3 ? (r->current_state==KV_REC_OLD || r->current_state==KV_REC_NEW) :
                       r->current_state==KV_REC_NEW;
    int next_ok=boundary==1 ? r->next_state!=KV_REC_IO :
        boundary<4 ? (r->next_state==KV_REC_NEW || r->next_state==KV_REC_MISSING) :
                      r->next_state==KV_REC_MISSING;
    // Unsynced next at boundary 1 may be absent or partial. The synced baseline
    // must still be exact. Later boundaries never accept a malformed record.
    r->observation_passed=!r->error_code && current_ok && next_ok;return r->observation_passed ? 0 : -1;
}
static int sync_parent(void* ctx) {
#ifdef _WIN32
    (void)ctx;return ENOSYS;
#else
    KvFsPosix* c=ctx;char parent[KV_FS_POSIX_PATH];
    memcpy(parent,c->directory,strlen(c->directory)+1);
    char* slash=strrchr(parent,'/');if (!slash) return EINVAL;
    if (slash==parent) slash[1]=0;else *slash=0;
    int fd=open(parent,O_RDONLY),rc=0;if (fd<0) return errno ? errno : EIO;
    if (fsync(fd)) rc=errno ? errno : EIO;
    if (close(fd) && !rc) rc=errno ? errno : EIO;return rc;
#endif
}
static int read_record(void* ctx, const char* name, uint8_t* out, size_t cap, size_t* size) {
    const char* directory=ctx;char path[KV_FS_POSIX_PATH];int rc=0;
    if (strcmp(name,"current") && strcmp(name,"next")) return EINVAL;
    int length=snprintf(path,sizeof(path),"%s/%s",directory,name);
    if (length<0 || (size_t)length>=sizeof(path)) return ENAMETOOLONG;
    int fd=rec_open(path,O_RDONLY|O_BINARY);if (fd<0) return errno ? errno : EIO;
    *size=0;
    while (*size<cap) {
        int n=(int)rec_read(fd,out+*size,(unsigned)(cap-*size));
        if (n<0 && errno==EINTR) continue;
        if (n<0) { rc=errno ? errno : EIO;break; }
        if (!n) break;
        *size+=(size_t)n;
    }
    if (rec_close(fd) && !rc) rc=errno ? errno : EIO;return rc;
}
int kv_fs_recovery_native(const char* root, const char* id, unsigned boundary,
                          int verify_only, KvFsRecoveryReport* out) {
    char directory[KV_FS_POSIX_PATH];KvFsPosix ctx;KvFsRecoveryOps ops;
    if (init_report(id,boundary,verify_only,out)) return -1;
    if (!root || !*root || (verify_only!=0 && verify_only!=1)) goto invalid;
    int length=snprintf(directory,sizeof(directory),"%s/garlic-kv-recovery-%s-%u",root,id,boundary);
    if (length<0 || (size_t)length>=sizeof(directory)) goto invalid;
    if (verify_only) return kv_fs_recovery_verify(read_record,directory,id,boundary,out);
    if (kv_fs_posix_init(&ctx,directory,&ops.files)) goto invalid;
    ops.sync_parent=sync_parent;
    return kv_fs_recovery_prepare(&ops,id,boundary,out);
invalid:
    out->failed_step=1;out->error_code=EINVAL;return -1;
}
int kv_fs_recovery_json(const KvFsRecoveryReport* r, char* out, size_t cap) {
#ifdef _WIN32
    const char* backend="windows_crt";
#else
    const char* backend="posix";
#endif
    if (!r || !out || !cap || !kv_fs_recovery_id(r->run_id)) return -1;
    int n=snprintf(out,cap,"{\"schema_version\":1,\"kind\":\"kv_fs_recovery_boundary\","
        "\"backend\":\"%s\",\"action\":\"%s\",\"run_id\":\"%s\",\"boundary\":%u,\"payload_bytes\":%u,"
        "\"completed_mask\":%u,\"baseline_synced\":%s,\"current_state\":%d,\"next_state\":%d,"
        "\"failed_step\":%d,\"error_code\":%d,\"observation_passed\":%s,\"durability_verified\":false}",
        backend,r->verify_only ? "verify" : "prepare",r->run_id,r->boundary,KV_FS_RECOVERY_BYTES,
        r->completed_mask,r->baseline_synced ? "true" : "false",r->current_state,r->next_state,
        r->failed_step,r->error_code,r->observation_passed ? "true" : "false");
    if (n<0 || (size_t)n>=cap) { out[0]=0;return -1; }return n;
}
