// Real concurrent host I/O plus independent record digests and broken-publication control.
#include "kv_fs_observer.h"
#include "kv_fs_posix.h"
#include "sha256.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#define process_id _getpid
#else
#include <unistd.h>
#define process_id getpid
#endif
static int checks,failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("FAIL line %d: %s\n",__LINE__,#x); } } while (0)
int main(void) {
    uint8_t* data=malloc(KV_FS_OBSERVER_BYTES+1); uint8_t digest[32]; char hex[65],json[1024];
    // Concurrent runners must not compete for each other's exclusive scratch.
    char owned_dir[128],concurrent_dir[128],gap_dir[128];
    snprintf(owned_dir,sizeof(owned_dir),"build/observer-owned-%lu",(unsigned long)process_id());
    snprintf(concurrent_dir,sizeof(concurrent_dir),"build/observer-concurrent-%lu",(unsigned long)process_id());
    snprintf(gap_dir,sizeof(gap_dir),"build/observer-gap-%lu",(unsigned long)process_id());
    uint32_t epoch=999; KvFsObserverReport r; KvFsPosix owned; KvFsProbeOps ops;
    CHECK(data!=NULL); if (!data) return 1;
    CHECK(!kv_fs_observer_record(0,data,KV_FS_OBSERVER_BYTES));
    sha256(data,KV_FS_OBSERVER_BYTES,digest);sha256_hex(digest,hex);
    CHECK(!strcmp(hex,"2ae00ba7f72bbdcdc11278f9eb165341f6c86b8f59ee43eb3be2f93217073f51"));
    CHECK(!kv_fs_observer_check(data,KV_FS_OBSERVER_BYTES,128,&epoch) && epoch==0);
    CHECK(!kv_fs_observer_record(7,data,KV_FS_OBSERVER_BYTES));
    sha256(data,KV_FS_OBSERVER_BYTES,digest);sha256_hex(digest,hex);
    CHECK(!strcmp(hex,"6a3a019893e927d16c03fc443b217d36cf35fb13dcec67fb97c767facadcaca1"));
    CHECK(!kv_fs_observer_check(data,KV_FS_OBSERVER_BYTES,128,&epoch) && epoch==7);
    CHECK(kv_fs_observer_check(data,KV_FS_OBSERVER_BYTES-1,128,&epoch));
    CHECK(kv_fs_observer_check(data,KV_FS_OBSERVER_BYTES+1,128,&epoch));
    CHECK(kv_fs_observer_check(data,KV_FS_OBSERVER_BYTES,6,&epoch));
    data[1024]^=1; CHECK(kv_fs_observer_check(data,KV_FS_OBSERVER_BYTES,128,&epoch));
    // Even a checksum-valid wrong payload cannot masquerade as a writer epoch.
    Sha256 h; sha256_init(&h);sha256_update(&h,data,16);
    sha256_update(&h,data+48,KV_FS_OBSERVER_BYTES-48);sha256_final(&h,data+16);
    CHECK(kv_fs_observer_check(data,KV_FS_OBSERVER_BYTES,128,&epoch));
    CHECK(kv_fs_observer_record(129,data,KV_FS_OBSERVER_BYTES));
    CHECK(kv_fs_observer_record(0,data,12));
    CHECK(kv_fs_observer_run("build/observer-invalid",1,0,&r)==-1 && r.error_code==EINVAL);
    CHECK(kv_fs_observer_run("build/observer-invalid",129,0,&r)==-1 && r.error_code==EINVAL);
    // Exclusive ownership refusal must preserve another owner's actual file.
    CHECK(!kv_fs_posix_init(&owned,owned_dir,&ops));
    CHECK(!ops.begin(ops.ctx)); CHECK(!ops.write_new(ops.ctx,"current",(const uint8_t*)"keep",4));
    CHECK(kv_fs_observer_run(owned_dir,2,0,&r)==-1 && r.error_code);
    CHECK(!ops.verify(ops.ctx,"current",(const uint8_t*)"keep",4)); CHECK(!ops.cleanup(ops.ctx));
    int rc=kv_fs_observer_run(concurrent_dir,128,0,&r);
    if (rc) { kv_fs_observer_json(&r,json,sizeof(json)); puts(json); }
    CHECK(!rc);
    CHECK(r.observation_passed && !r.error_code && !r.cleanup_error);
    CHECK(r.replacements==128 && r.during_writer>=128 && r.transitions==128 && r.last_epoch==128);
    CHECK(!r.missing && !r.invalid && !r.backwards && r.reads<=KV_FS_OBSERVER_MAX_READS);
    CHECK(kv_fs_observer_json(&r,json,sizeof(json))>0 && strstr(json,"\"durability_verified\":false"));
    CHECK(kv_fs_observer_json(&r,json,2)==-1 && json[0]==0);
    CHECK(kv_fs_observer_run(gap_dir,2,1,&r)==-1);
    CHECK(r.negative_control && r.missing>0 && !r.observation_passed && !r.error_code && !r.cleanup_error);
    // Reusing the same scratch proves both workers joined before owned cleanup.
    CHECK(!kv_fs_observer_run(concurrent_dir,2,0,&r));
    CHECK(r.observation_passed);
    free(data);printf("%d checks, %d failed\n",checks,failed);return failed!=0;
}
