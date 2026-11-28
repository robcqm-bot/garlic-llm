#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "kv_fs_observer.h"
#include "kv_fs_posix.h"
#include "sha256.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#endif

static void put32(uint8_t* p, uint32_t v) { for (unsigned i=0;i<4;i++) p[i]=(uint8_t)(v>>(8*i)); }
static uint32_t get32(const uint8_t* p) {
    uint32_t v=0; for (unsigned i=0;i<4;i++) v|=(uint32_t)p[i]<<(8*i); return v;
}
static uint8_t pattern(uint32_t epoch, size_t i) {
    return (uint8_t)(((uint32_t)i*131u+epoch*17u)^(epoch>>8)^((uint32_t)i>>8));
}
static void record_digest(const uint8_t* data, uint8_t out[32]) {
    Sha256 h; sha256_init(&h); sha256_update(&h,data,16);
    sha256_update(&h,data+48,KV_FS_OBSERVER_BYTES-48); sha256_final(&h,out);
}
int kv_fs_observer_record(uint32_t epoch, uint8_t* out, size_t len) {
    if (!out || len!=KV_FS_OBSERVER_BYTES || epoch>KV_FS_OBSERVER_ROUNDS) return -1;
    memcpy(out,"KVAT",4); put32(out+4,1); put32(out+8,epoch); put32(out+12,KV_FS_OBSERVER_BYTES);
    for (size_t i=48;i<len;i++) out[i]=pattern(epoch,i);
    record_digest(out,out+16); return 0;
}
int kv_fs_observer_check(const uint8_t* data, size_t len, uint32_t max_epoch, uint32_t* epoch) {
    uint8_t digest[32]; uint32_t e;
    if (!data || !epoch || len!=KV_FS_OBSERVER_BYTES || max_epoch>KV_FS_OBSERVER_ROUNDS) return -1;
    if (memcmp(data,"KVAT",4) || get32(data+4)!=1 || get32(data+12)!=len) return -1;
    e=get32(data+8); if (e>max_epoch) return -1;
    record_digest(data,digest); if (memcmp(digest,data+16,32)) return -1;
    for (size_t i=48;i<len;i++) if (data[i]!=pattern(e,i)) return -1;
    *epoch=e; return 0;
}

typedef struct {
    KvFsPosix fs; KvFsProbeOps ops; KvFsObserverReport report;
    uint8_t write_buf[KV_FS_OBSERVER_BYTES], read_buf[KV_FS_OBSERVER_BYTES+1];
    char current[KV_FS_POSIX_PATH], next[KV_FS_POSIX_PATH];
    int stop, ready, writer_active, reader_error, saw_gap;
    uint32_t observed_epoch;
} Observer;

static void pause_reader(void) {
#ifdef _WIN32
    Sleep(1);
#else
    struct timespec t={0,1000000}; while (nanosleep(&t,&t) && errno==EINTR) {}
#endif
}
static int snapshot(Observer* c, size_t* size) {
    size_t n=0; int rc=0;
#ifdef _WIN32
    // Share-delete is essential: ordinary CRT opens can themselves prevent a
    // Windows replacement. This host backend does not stand in for Orbis rename.
    HANDLE f=CreateFileA(c->current,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                         NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if (f==INVALID_HANDLE_VALUE) return GetLastError()==ERROR_FILE_NOT_FOUND ? ENOENT : EIO;
    while (n<sizeof(c->read_buf)) {
        DWORD got=0;
        if (!ReadFile(f,c->read_buf+n,(DWORD)(sizeof(c->read_buf)-n),&got,NULL)) { rc=EIO; break; }
        if (!got) break;
        n+=got;
    }
    if (!CloseHandle(f) && !rc) rc=EIO;
#else
    int f=open(c->current,O_RDONLY);
    if (f<0) return errno ? errno : EIO;
    while (n<sizeof(c->read_buf)) {
        ssize_t got=read(f,c->read_buf+n,sizeof(c->read_buf)-n);
        if (got<0 && errno==EINTR) continue;
        if (got<0) { rc=errno ? errno : EIO; break; }
        if (!got) break;
        n+=(size_t)got;
    }
    if (close(f) && !rc) rc=errno ? errno : EIO;
#endif
    *size=n; return rc;
}
static void read_loop(Observer* c) {
    KvFsObserverReport* r=&c->report;
    while (!__atomic_load_n(&c->stop,__ATOMIC_ACQUIRE) && r->reads<KV_FS_OBSERVER_MAX_READS) {
        size_t size=0; uint32_t epoch=0; int rc=snapshot(c,&size);
        r->reads++;
        if (__atomic_load_n(&c->writer_active,__ATOMIC_ACQUIRE)) r->during_writer++;
        if (rc==ENOENT) { r->missing++; __atomic_store_n(&c->saw_gap,1,__ATOMIC_RELEASE); }
        else if (rc) { __atomic_store_n(&c->reader_error,rc,__ATOMIC_RELEASE); break; }
        else if (kv_fs_observer_check(c->read_buf,size,r->rounds,&epoch)) r->invalid++;
        else {
            if (epoch<r->last_epoch) r->backwards++;
            if (epoch!=r->last_epoch) r->transitions++;
            r->last_epoch=epoch;
            __atomic_store_n(&c->observed_epoch,epoch,__ATOMIC_RELEASE);
            __atomic_store_n(&c->ready,1,__ATOMIC_RELEASE);
        }
        pause_reader();
    }
    if (r->reads==KV_FS_OBSERVER_MAX_READS) __atomic_store_n(&c->reader_error,EOVERFLOW,__ATOMIC_RELEASE);
}
#ifdef _WIN32
static DWORD WINAPI reader(void* p) { read_loop(p); return 0; }
#else
static void* reader(void* p) { read_loop(p); return NULL; }
#endif
static int wait_for(Observer* c, int gap, uint32_t epoch) {
    for (unsigned i=0;i<5000;i++) {
        if (__atomic_load_n(&c->reader_error,__ATOMIC_ACQUIRE)) return EIO;
        if (gap ? __atomic_load_n(&c->saw_gap,__ATOMIC_ACQUIRE) :
            (__atomic_load_n(&c->ready,__ATOMIC_ACQUIRE) && __atomic_load_n(&c->observed_epoch,__ATOMIC_ACQUIRE)>=epoch)) return 0;
        pause_reader();
    }
    return ETIMEDOUT;
}
static int replace_current(Observer* c) {
#ifdef _WIN32
    WCHAR relative[KV_FS_POSIX_PATH], absolute[KV_FS_POSIX_PATH];
    DWORD count; int rc=0;
    if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,c->current,-1,relative,KV_FS_POSIX_PATH)) return EINVAL;
    count=GetFullPathNameW(relative,KV_FS_POSIX_PATH,absolute,NULL);
    if (!count || count>=KV_FS_POSIX_PATH) return ENAMETOOLONG;
    size_t bytes=count*sizeof(WCHAR), length=sizeof(FILE_RENAME_INFO)+bytes;
    FILE_RENAME_INFO* info=calloc(1,length);
    if (!info) return ENOMEM;
    info->Flags=FILE_RENAME_FLAG_REPLACE_IF_EXISTS|FILE_RENAME_FLAG_POSIX_SEMANTICS;
    info->FileNameLength=(DWORD)bytes;memcpy(info->FileName,absolute,bytes);
    // MoveFileEx can refuse replacement while our reader holds the destination.
    // Request the documented open-handle POSIX semantics; never unlink as fallback.
    HANDLE file=CreateFileA(c->next,DELETE|SYNCHRONIZE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                            NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if (file==INVALID_HANDLE_VALUE) rc=(int)GetLastError();
    else {
        // FileRenameInfoEx is class 22. The bundled MinGW header hides its name
        // behind a mis-sized _WIN32_WINNT check; do not falsify the OS version.
        if (!SetFileInformationByHandle(file,(FILE_INFO_BY_HANDLE_CLASS)22,info,(DWORD)length)) rc=(int)GetLastError();
        if (!CloseHandle(file) && !rc) rc=(int)GetLastError();
    }
    free(info);return rc;
#else
    return c->ops.replace(c->ops.ctx,"next","current");
#endif
}
int kv_fs_observer_run(const char* directory, uint32_t rounds, int inject_gap, KvFsObserverReport* out) {
    Observer* c; int rc=0, step=1, started=0, joined=0;
#ifdef _WIN32
    HANDLE thread=NULL;
#else
    pthread_t thread;
#endif
    if (!out) return -1;
    memset(out,0,sizeof(*out));
    if (!directory || rounds<2 || rounds>KV_FS_OBSERVER_ROUNDS || (inject_gap!=0 && inject_gap!=1)) { out->error_code=EINVAL; return -1; }
    c=calloc(1,sizeof(*c)); if (!c) { out->error_code=ENOMEM; return -1; }
    c->report.rounds=rounds; c->report.negative_control=inject_gap;
    if (kv_fs_posix_init(&c->fs,directory,&c->ops)) { rc=EINVAL; goto done; }
    rc=c->ops.begin(c->ops.ctx); if (rc) goto done;
    snprintf(c->current,sizeof(c->current),"%s/current",directory);
    snprintf(c->next,sizeof(c->next),"%s/next",directory);
    kv_fs_observer_record(0,c->write_buf,sizeof(c->write_buf));
    step=2; rc=c->ops.write_new(c->ops.ctx,"current",c->write_buf,sizeof(c->write_buf)); if (rc) goto done;
    step=3; rc=c->ops.sync_file(c->ops.ctx,"current"); if (rc) goto done;
    step=4;
#ifdef _WIN32
    thread=CreateThread(NULL,0,reader,c,0,NULL); if (!thread) { rc=EIO; goto done; }
#else
    rc=pthread_create(&thread,NULL,reader,c); if (rc) goto done;
#endif
    started=1; step=5; rc=wait_for(c,0,0); if (rc) goto done;
    __atomic_store_n(&c->writer_active,1,__ATOMIC_RELEASE);
    for (uint32_t epoch=1;epoch<=rounds;epoch++) {
        kv_fs_observer_record(epoch,c->write_buf,sizeof(c->write_buf));
        step=6; rc=c->ops.write_new(c->ops.ctx,"next",c->write_buf,sizeof(c->write_buf)); if (rc) break;
        step=7; rc=c->ops.sync_file(c->ops.ctx,"next"); if (rc) break;
        if (inject_gap && epoch==1) {
            step=8; if (remove(c->current)) { rc=errno ? errno : EIO; break; }
            step=9; rc=wait_for(c,1,0); if (rc) break;
        }
        step=10; rc=replace_current(c); if (rc) break;
        c->report.replacements++;
        // The reader independently samples during the next file's write/sync.
        // Waiting after publication also prevents a scheduler-starved fake pass.
        step=11; rc=wait_for(c,0,epoch); if (rc) break;
    }
done:
    __atomic_store_n(&c->stop,1,__ATOMIC_RELEASE);
    if (started) {
#ifdef _WIN32
        joined=WaitForSingleObject(thread,INFINITE)==WAIT_OBJECT_0;
        CloseHandle(thread);
#else
        joined=pthread_join(thread,NULL)==0;
#endif
        // A failed join does not prove the reader stopped. Keep its context and
        // owned directory alive instead of freeing memory under a possible user.
        if (!joined) {
            out->rounds=rounds; out->negative_control=inject_gap;
            out->failed_step=12; out->error_code=EIO; out->cleanup_error=EBUSY; return -1;
        }
    }
    if (!rc) { rc=__atomic_load_n(&c->reader_error,__ATOMIC_ACQUIRE); if (rc) step=13; }
    c->report.failed_step=rc ? step : 0;
    c->report.error_code=rc;
    if (c->fs.owned) c->report.cleanup_error=c->ops.cleanup(c->ops.ctx);
    c->report.observation_passed=!inject_gap && !rc && !c->report.cleanup_error &&
        c->report.replacements==rounds && c->report.during_writer>=rounds &&
        c->report.transitions>=2 && c->report.last_epoch==rounds &&
        !c->report.missing && !c->report.invalid && !c->report.backwards;
    *out=c->report; free(c);
    return out->observation_passed ? 0 : -1;
}
int kv_fs_observer_json(const KvFsObserverReport* r, char* out, size_t cap) {
    int n;
#ifdef _WIN32
    const char* backend="windows_posix_rename";
#else
    const char* backend="posix_rename";
#endif
    if (!r || !out || !cap) return -1;
    n=snprintf(out,cap,"{\"schema_version\":1,\"kind\":\"kv_fs_concurrent_observation\","
        "\"backend\":\"%s\",\"payload_bytes\":%u,\"rounds\":%u,\"replacements\":%u,\"reads\":%u,"
        "\"during_writer\":%u,\"transitions\":%u,\"last_epoch\":%u,"
        "\"missing\":%u,\"invalid\":%u,\"backwards\":%u,\"failed_step\":%d,\"error_code\":%d,"
        "\"cleanup_error\":%d,\"negative_control\":%s,\"observation_passed\":%s,\"durability_verified\":false}",
        backend,KV_FS_OBSERVER_BYTES,r->rounds,r->replacements,r->reads,r->during_writer,r->transitions,r->last_epoch,
        r->missing,r->invalid,r->backwards,r->failed_step,r->error_code,r->cleanup_error,
        r->negative_control ? "true" : "false",r->observation_passed ? "true" : "false");
    if (n<0 || (size_t)n>=cap) { out[0]=0; return -1; } return n;
}
