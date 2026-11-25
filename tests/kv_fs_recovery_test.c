// boundary ordering, fault refusal, independent digest and real read-only I/O.
#include "kv_fs_recovery.h"
#include "kv_fs_posix.h"
#include "sha256.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#include <direct.h>
#define process_id _getpid
#else
#include <unistd.h>
#define process_id getpid
#endif
static int checks,failed;
#define CHECK(x) do { checks++;if (!(x)) { failed++;printf("FAIL %d %s\n",__LINE__,#x); } } while (0)
static const char* id="0123456789abcdef0123456789abcdef";
typedef struct {
    uint8_t current[KV_FS_RECOVERY_BYTES+1], next[KV_FS_RECOVERY_BYTES+1];
    size_t current_size,next_size;
    int current_exists,next_exists,call,fail_at,owned,cleanup_calls;
} Mock;
static int hit(Mock* m) { return ++m->call==m->fail_at ? 77 : 0; }
static int begin(void* ctx) { Mock* m=ctx;int rc=hit(m);if (!rc) m->owned=1;return rc; }
static int sync_op(void* ctx) { Mock* m=ctx;CHECK(m->owned);return hit(m); }
static int sync_file(void* ctx,const char* name) {
    Mock* m=ctx;CHECK(!strcmp(name,"current") || !strcmp(name,"next"));return sync_op(m);
}
static int write_new(void* ctx,const char* name,const uint8_t* data,size_t size) {
    Mock* m=ctx;CHECK(m->owned);int rc=hit(m);if (rc) return rc;
    CHECK(size==KV_FS_RECOVERY_BYTES);
    if (!strcmp(name,"current")) { CHECK(!m->current_exists);memcpy(m->current,data,size);m->current_size=size;m->current_exists=1; }
    else { CHECK(!strcmp(name,"next") && !m->next_exists);memcpy(m->next,data,size);m->next_size=size;m->next_exists=1; }
    return 0;
}
static int replace(void* ctx,const char* src,const char* dst) {
    Mock* m=ctx;CHECK(!strcmp(src,"next") && !strcmp(dst,"current"));int rc=hit(m);if (rc) return rc;
    memcpy(m->current,m->next,m->next_size);m->current_size=m->next_size;m->next_exists=0;return 0;
}
static int read_record(void* ctx,const char* name,uint8_t* out,size_t cap,size_t* size) {
    Mock* m=ctx;int rc=hit(m);if (rc) return rc;
    int current=!strcmp(name,"current");CHECK(current || !strcmp(name,"next"));
    if (!(current ? m->current_exists : m->next_exists)) return ENOENT;
    *size=current ? m->current_size : m->next_size;CHECK(*size<=cap);
    if (*size>cap) return EOVERFLOW;
    memcpy(out,current ? m->current : m->next,*size);return 0;
}
static int verify(void* ctx,const char* name,const uint8_t* expected,size_t size) {
    uint8_t data[KV_FS_RECOVERY_BYTES+1];size_t got=0;int rc=read_record(ctx,name,data,sizeof(data),&got);
    return rc ? rc : got==size && !memcmp(data,expected,size) ? 0 : EIO;
}
static int absent(void* ctx,const char* name) {
    Mock* m=ctx;CHECK(!strcmp(name,"next"));int rc=hit(m);return rc ? rc : m->next_exists ? EEXIST : 0;
}
static int cleanup(void* ctx) { Mock* m=ctx;m->cleanup_calls++;return 0; }
static KvFsRecoveryOps ops(Mock* m) {
    KvFsRecoveryOps o={{m,begin,write_new,sync_file,replace,sync_op,verify,absent,cleanup},sync_op};return o;
}
int main(void) {
    uint8_t data[KV_FS_RECOVERY_BYTES],hash[32];char hex[65],json[768];KvFsRecoveryReport r;Mock m;
    CHECK(kv_fs_recovery_id(id));CHECK(!kv_fs_recovery_id("../escape"));CHECK(!kv_fs_recovery_id("0123456789ABCDEF0123456789abcdef"));
    CHECK(!kv_fs_recovery_id("0123456789abcdef0123456789abcdef0"));
    CHECK(!kv_fs_recovery_record(id,4,1,data));sha256(data,sizeof(data),hash);sha256_hex(hash,hex);
    CHECK(!strcmp(hex,"42c0b9bd3ea21c54b74faf42181f80602bffe943e56957fe1ce828e5ee42e49a"));
    CHECK(kv_fs_recovery_record(id,0,0,data));CHECK(kv_fs_recovery_record(id,1,2,data));
    for (unsigned boundary=1;boundary<=4;boundary++) {
        memset(&m,0,sizeof(m));KvFsRecoveryOps o=ops(&m);
        CHECK(!kv_fs_recovery_prepare(&o,id,boundary,&r));CHECK(r.baseline_synced && r.observation_passed);
        CHECK(!m.cleanup_calls && m.owned);int calls=m.call;
        CHECK(r.current_state==(boundary<3 ? KV_REC_OLD : KV_REC_NEW));
        CHECK(kv_fs_recovery_json(&r,json,2)==-1 && !json[0]);
        CHECK(kv_fs_recovery_json(&r,json,sizeof(json))>0 && strstr(json,"\"durability_verified\":false"));
        CHECK(!kv_fs_recovery_verify(read_record,&m,id,boundary,&r));CHECK(r.observation_passed && !r.baseline_synced);
        m.current[100]^=1;CHECK(kv_fs_recovery_verify(read_record,&m,id,boundary,&r));CHECK(r.current_state==KV_REC_INVALID);
        m.current[100]^=1;m.current_size--;CHECK(kv_fs_recovery_verify(read_record,&m,id,boundary,&r));
        m.current_size+=2;CHECK(kv_fs_recovery_verify(read_record,&m,id,boundary,&r));m.current_size--;
        CHECK(kv_fs_recovery_verify(read_record,&m,"11111111111111111111111111111111",boundary,&r));
        m.current_exists=0;CHECK(kv_fs_recovery_verify(read_record,&m,id,boundary,&r));CHECK(r.current_state==KV_REC_MISSING);
        for (int fail_at=1;fail_at<=calls;fail_at++) {
            memset(&m,0,sizeof(m));m.fail_at=fail_at;o=ops(&m);
            CHECK(kv_fs_recovery_prepare(&o,id,boundary,&r));CHECK(r.error_code==77 && r.failed_step);
            CHECK(m.call==fail_at && !m.cleanup_calls && !r.observation_passed);
        }
    }
    // The unsynced next may be partial or absent, but never replace baseline.
    memset(&m,0,sizeof(m));KvFsRecoveryOps o=ops(&m);CHECK(!kv_fs_recovery_prepare(&o,id,1,&r));
    m.next_size=8;CHECK(!kv_fs_recovery_verify(read_record,&m,id,1,&r));CHECK(r.next_state==KV_REC_INVALID);
    m.next_exists=0;CHECK(!kv_fs_recovery_verify(read_record,&m,id,1,&r));
    // Before directory sync, either complete pointer epoch is acceptable.
    memset(&m,0,sizeof(m));o=ops(&m);CHECK(!kv_fs_recovery_prepare(&o,id,3,&r));
    kv_fs_recovery_record(id,3,0,m.current);CHECK(!kv_fs_recovery_verify(read_record,&m,id,3,&r));
    // A synced directory must retain the new pointer and remove next.
    memset(&m,0,sizeof(m));o=ops(&m);CHECK(!kv_fs_recovery_prepare(&o,id,4,&r));
    m.next_exists=1;CHECK(kv_fs_recovery_verify(read_record,&m,id,4,&r));m.next_exists=0;
    kv_fs_recovery_record(id,4,0,m.current);CHECK(kv_fs_recovery_verify(read_record,&m,id,4,&r));
    m.fail_at=m.call+1;CHECK(kv_fs_recovery_verify(read_record,&m,id,4,&r));CHECK(r.error_code==77 && r.failed_step==12);
    // Native verification performs real read-through-EOF I/O without adopting
    // the directory for writes. Fixture ownership remains with this test.
    char dir[256];KvFsPosix fs;KvFsProbeOps f;
    // Use an already existing build root and PID-derived experiment identity.
    char disk_id[33];snprintf(disk_id,sizeof(disk_id),"%032lx",(unsigned long)process_id());
    snprintf(dir,sizeof(dir),"build/garlic-kv-recovery-%s-4",disk_id);
    CHECK(!kv_fs_posix_init(&fs,dir,&f));CHECK(!f.begin(f.ctx));
    kv_fs_recovery_record(disk_id,4,1,data);CHECK(!f.write_new(f.ctx,"current",data,sizeof(data)));
    CHECK(!kv_fs_recovery_native("build",disk_id,4,1,&r));CHECK(r.current_state==KV_REC_NEW);
    CHECK(kv_fs_recovery_native("build",disk_id,4,0,&r));CHECK(r.failed_step==1 && r.error_code==EEXIST);
    CHECK(!f.verify(f.ctx,"current",data,sizeof(data)));CHECK(!f.cleanup(f.ctx));
#ifdef _WIN32
    // Windows cannot silently claim directory fsync support. It stops before
    // creating baseline files; remove only the empty directory this call owns.
    CHECK(kv_fs_recovery_native("build",disk_id,4,0,&r));CHECK(r.failed_step==2 && r.error_code==ENOSYS);
    if (r.failed_step==2 && r.error_code==ENOSYS && r.completed_mask==2) CHECK(!_rmdir(dir));
#endif
    CHECK(kv_fs_recovery_native("build","../escape",1,0,&r));
    printf("%d checks, %d failed\n",checks,failed);return failed!=0;
}
