// real-sized immutable blocks, range-read failures and crash boundaries.
#include "kvcache_journal.h"
#include "kvcache.h"
#include "kvcache_registry.h"
#include "time_travel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)
#define REQUIRE(x) do { if (!(x)) { printf("PREREQUISITE %d: %s\n", __LINE__, #x); exit(2); } } while (0)
#define FILES 160
typedef struct { char name[128]; uint8_t* data; size_t len; int used; } File;
typedef struct {
    File files[FILES]; int operations, fail_at, crashed, acquired, released;
    int ranges, fail_read, missing_read, bad_count_read, whole_block_reads, block_writes;
    size_t short_read, max_request; const char* corrupt_write;
} Fs;
static Fs fs, baseline;
static KvReg registry;
static TtStore snapshots;
static File* lookup(Fs* f, const char* name, int create) {
    File* empty = NULL;
    for (unsigned i = 0; i < FILES; i++) {
        if (f->files[i].used && !strcmp(f->files[i].name, name)) return &f->files[i];
        if (!f->files[i].used && !empty) empty = &f->files[i];
    }
    if (create && empty) { empty->used = 1; snprintf(empty->name, sizeof empty->name, "%s", name); return empty; }
    return NULL;
}
static void clear(Fs* f) {
    for (unsigned i = 0; i < FILES; i++) free(f->files[i].data);
    memset(f, 0, sizeof *f); f->fail_at = -1;
}
static void clone(Fs* dst, const Fs* src) {
    clear(dst);
    for (unsigned i = 0; i < FILES; i++) if (src->files[i].used) {
        dst->files[i] = src->files[i]; dst->files[i].data = malloc(src->files[i].len+1);
        REQUIRE(dst->files[i].data); memcpy(dst->files[i].data, src->files[i].data, src->files[i].len);
    }
}
static int mutate(Fs* f) {
    if (f->crashed) return -1;
    if (f->fail_at >= 0 && f->operations == f->fail_at) { f->crashed = 1; return -1; }
    f->operations++; return 0;
}
static int probe(void* c, KvFsCaps* out) { (void)c; *out = (KvFsCaps){1,1,1}; return 0; }
static int read_file(void* c, const char* name, uint8_t* out, size_t cap, size_t* len) {
    Fs* f = c; File* p = lookup(f, name, 0); *len = 0;
    if (!strncmp(name, "blocks/", 7)) f->whole_block_reads++;
    if (!p) return 1;
    if (p->len > cap) return -1;
    memcpy(out, p->data, p->len); *len = p->len; return 0;
}
static int read_range(void* c, const char* name, uint64_t off, uint8_t* out, size_t cap, size_t* len) {
    Fs* f = c; File* p = lookup(f, name, 0); *len = 0; f->ranges++;
    CHECK(cap <= KV_JOURNAL_BLOCK_CHUNK);
    if (cap > f->max_request) f->max_request = cap;
    if (f->ranges == f->fail_read) return -1;
    if (f->ranges == f->missing_read) return 1;
    if (f->ranges == f->bad_count_read) { *len = cap+1; return 0; }
    if (!p) return 1;
    if (off > p->len) return -1;
    size_t n = p->len-(size_t)off;
    if (n > cap) n = cap;
    if (f->short_read && n > f->short_read) n = f->short_read;
    memcpy(out, p->data+(size_t)off, n); *len = n; return 0;
}
static int write_file(void* c, const char* name, const uint8_t* data, size_t len, int append) {
    Fs* f = c; if (mutate(f)) return -1;
    File* p = lookup(f, name, 1); if (!p) return -1;
    size_t old = append ? p->len : 0;
    uint8_t* next = malloc(old+len+1); if (!next) return -1;
    if (old) memcpy(next, p->data, old);
    if (len) memcpy(next+old, data, len);
    free(p->data); p->data = next; p->len = old+len;
    if (!strncmp(name, "blocks/", 7)) f->block_writes++;
    if (f->corrupt_write && !strcmp(name, f->corrupt_write) && p->len) p->data[p->len-1] ^= 1;
    return 0;
}
static int sync_file(void* c, const char* name) { (void)name; return mutate(c); }
static int sync_dir(void* c, const char* name) { (void)name; return mutate(c); }
static int rename_file(void* c, const char* src, const char* dst) {
    Fs* f = c; if (mutate(f)) return -1;
    File* a = lookup(f, src, 0); File* b = lookup(f, dst, 1);
    if (!a || !b || a == b) return -1;
    free(b->data); *b = *a; snprintf(b->name, sizeof b->name, "%s", dst); memset(a, 0, sizeof *a); return 0;
}
static int remove_file(void* c, const char* name) {
    Fs* f = c; File* p = lookup(f, name, 0);
    if (mutate(f)) return -1;
    if (p) { free(p->data); memset(p, 0, sizeof *p); }
    return 0;
}
static int list_dir(void* c, const char* dir, char names[][KV_JOURNAL_MAX_ID], size_t cap, size_t* count) {
    Fs* f = c; size_t n = 0, prefix = !strcmp(dir,".") ? 0 : strlen(dir)+1;
    for (unsigned i = 0; i < FILES; i++) if (f->files[i].used) {
        const char* p = f->files[i].name;
        if (prefix && (strncmp(p,dir,prefix-1) || p[prefix-1] != '/')) continue;
        p += prefix;
        if (strchr(p,'/')) continue;
        if (n == cap) return -1;
        snprintf(names[n++],KV_JOURNAL_MAX_ID,"%s",p);
    }
    *count = n; return 0;
}
static int acquire(void* c) { ((Fs*)c)->acquired++; return 0; }
static void release(void* c) { ((Fs*)c)->released++; }
static int pending(void* c) { (void)c; return 0; }
static int pinned(void* c, const char* id) { (void)c; (void)id; return 0; }
static KvFsOps ops(Fs* f, size_t cap) {
    KvFsOps o = {0}; o.ctx=f; o.probe=probe; o.read_file=read_file; o.write_file=write_file;
    o.fsync_file=sync_file; o.rename_atomic=rename_file; o.fsync_dir=sync_dir; o.remove_file=remove_file; o.list_dir=list_dir;
    o.max_block_bytes=cap; o.read_range=read_range; return o;
}
static KvLeaseOps lease(Fs* f) { KvLeaseOps l={f,acquire,release,pending,pinned}; return l; }
static KvManifest manifest(const char* name, const char* block, const uint8_t* bytes, size_t len) {
    KvManifest m = {0}; m.format_version=1; m.seq=1; m.position=8192; m.block_count=1;
    snprintf(m.manifest_id,sizeof m.manifest_id,"%s",name); snprintf(m.principal,sizeof m.principal,"alice");
    snprintf(m.session,sizeof m.session,"chat"); snprintf(m.block_ids[0],sizeof m.block_ids[0],"%s",block);
    memset(m.identity_sha,1,32); memset(m.sampler_sha,2,32); sha256(bytes,len,m.block_shas[0]); return m;
}
static int publish(Fs* f, const KvManifest* m, const uint8_t* data, size_t n, size_t cap) {
    const uint8_t* buffers[]={data}; size_t lengths[]={n}; KvFsOps o=ops(f,cap); KvLeaseOps l=lease(f);
    return kv_journal_publish(&o,&l,m,buffers,lengths,NULL);
}
static int recover(Fs* f, size_t cap, KvJournalRecovery* r) {
    KvFsOps o=ops(f,cap); KvLeaseOps l=lease(f); return kv_journal_recover(&o,&l,r,NULL);
}
static void current_is(Fs* f, const char* id) {
    File* p=lookup(f,"current",0); CHECK(p && p->len==strlen(id) && !memcmp(p->data,id,p->len));
}
static void large_and_negative_reads(uint8_t* data, size_t n) {
    KvManifest m=manifest("old","large",data,n); KvJournalRecovery r; clear(&fs); fs.short_read=997;
    REQUIRE(!publish(&fs,&m,data,n,n)); REQUIRE(!recover(&fs,n,&r));
    CHECK(r.has_current && !strcmp(r.current.manifest_id,"old"));
    CHECK(fs.max_request==KV_JOURNAL_BLOCK_CHUNK && fs.whole_block_reads==0 && fs.ranges>1000);
    clone(&baseline,&fs);
    for (int mode=0; mode<3; mode++) {
        clone(&fs,&baseline); fs.ranges=0;
        if(mode==0)fs.fail_read=2; if(mode==1)fs.missing_read=2; if(mode==2)fs.bad_count_read=2;
        CHECK(recover(&fs,n,&r)!=KV_JOURNAL_OK); CHECK(!r.has_current);
        CHECK(fs.acquired==fs.released);
    }
    clone(&fs,&baseline); File* p=lookup(&fs,"blocks/large",0); REQUIRE(p);
    p->data[n/2]^=1; CHECK(recover(&fs,n,&r)==KV_JOURNAL_ERR_BLOCK_HASH);
    clone(&fs,&baseline); p=lookup(&fs,"blocks/large",0); p->len--;
    CHECK(recover(&fs,n,&r)==KV_JOURNAL_ERR_BLOCK_HASH);
    clone(&fs,&baseline); p=lookup(&fs,"blocks/large",0); p->data=realloc(p->data,n+1); REQUIRE(p->data); p->data[n]=0;p->len=n+1;
    CHECK(recover(&fs,n,&r)==KV_JOURNAL_ERR_BOUNDS); CHECK(!r.has_current);
    clear(&fs); KvFsOps o=ops(&fs,n); KvLeaseOps l=lease(&fs); const uint8_t* ptr[]={data};size_t sizes[]={n};
    o.max_block_bytes=0; CHECK(kv_journal_publish(&o,&l,&m,ptr,sizes,NULL)==KV_JOURNAL_ERR_ARG); CHECK(!fs.operations);
    o.max_block_bytes=UINT64_MAX; CHECK(kv_journal_publish(&o,&l,&m,ptr,sizes,NULL)==KV_JOURNAL_ERR_ARG); CHECK(!fs.operations);
    o.max_block_bytes=0; o.read_range=NULL; CHECK(kv_journal_publish(&o,&l,&m,ptr,sizes,NULL)==KV_JOURNAL_ERR_BOUNDS); CHECK(!fs.operations);
}
static void immutable_and_metadata_failures(uint8_t* data, uint8_t* different, size_t n) {
    KvManifest a=manifest("old","large",data,n), b=manifest("new","large",different,n); KvJournalRecovery r;
    clear(&fs); REQUIRE(!publish(&fs,&a,data,n,n)); int before=fs.operations;
    CHECK(publish(&fs,&b,different,n,n)==KV_JOURNAL_ERR_BLOCK_HASH);
    CHECK(fs.operations==before); current_is(&fs,"old");
    clear(&fs); REQUIRE(!publish(&fs,&a,data,n,n)); before=fs.operations;
    KvManifest changed=a;changed.position++;
    CHECK(publish(&fs,&changed,data,n,n)==KV_JOURNAL_ERR_CORRUPT);
    CHECK(fs.operations==before); current_is(&fs,"old");
    int writes=fs.block_writes;
    CHECK(!publish(&fs,&a,data,n,n)); CHECK(fs.block_writes==writes);
    b=manifest("same-body","large",data,n);
    CHECK(!publish(&fs,&b,data,n,n)); CHECK(fs.block_writes==writes);
    current_is(&fs,"same-body"); CHECK(!recover(&fs,n,&r));
    CHECK(r.has_current && !strcmp(r.current.manifest_id,"same-body"));
    // two new aliases with different content must not overwrite one another.
    clear(&fs); b=manifest("aliases","same",data,n); b.block_count=2;
    snprintf(b.block_ids[1],sizeof b.block_ids[1],"same"); sha256(different,n,b.block_shas[1]);
    const uint8_t* buffers[]={data,different}; size_t sizes[]={n,n};
    KvFsOps o=ops(&fs,n); KvLeaseOps l=lease(&fs);
    CHECK(kv_journal_publish(&o,&l,&b,buffers,sizes,NULL)==KV_JOURNAL_ERR_ARG);
    CHECK(fs.operations==0 && fs.acquired==fs.released);
    const char* targets[]={"blocks/other.tmp","manifests/new.tmp","current.tmp"};
    b=manifest("new","other",different,n);
    for (unsigned i=0;i<3;i++) {
        clear(&fs); REQUIRE(!publish(&fs,&a,data,n,n)); fs.corrupt_write=targets[i];
        CHECK(publish(&fs,&b,different,n,n)!=KV_JOURNAL_OK); current_is(&fs,"old");
        fs.corrupt_write=NULL; CHECK(!recover(&fs,n,&r)); CHECK(r.has_current && !strcmp(r.current.manifest_id,"old"));
    }
}
static void crash_matrix(uint8_t* data, uint8_t* other, size_t n) {
    KvManifest a=manifest("old","a",data,n),b=manifest("new","b",other,n); KvJournalRecovery r;
    clear(&fs); REQUIRE(!publish(&fs,&a,data,n,n)); clone(&baseline,&fs);
    clone(&fs,&baseline); REQUIRE(!publish(&fs,&b,other,n,n)); int total=fs.operations; CHECK(total>=12);
    for (int cut=0;cut<=total;cut++) {
        clone(&fs,&baseline); fs.fail_at=cut;
        (void)publish(&fs,&b,other,n,n); fs.fail_at=-1;fs.crashed=0;
        CHECK(!recover(&fs,n,&r)); CHECK(r.has_current);
        CHECK(!strcmp(r.current.manifest_id,"old") || !strcmp(r.current.manifest_id,"new"));
        CHECK(fs.acquired==fs.released);
    }
}
static void full_reference_capacity(uint8_t* data, size_t n, unsigned count) {
    KvManifest m=manifest("full","block-0",data,n), decoded; KvJournalRecovery r;
    static uint8_t metadata[KV_JOURNAL_MAX_FILE]; size_t encoded;
    const uint8_t* bytes[64];size_t sizes[64];uint8_t tiny=9;char ids[64][32];const char* names[64];
    m.block_count=count;
    for (unsigned i=0;i<count;i++) {
        snprintf(ids[i],sizeof ids[i],"block-%u",i);names[i]=ids[i];snprintf(m.block_ids[i],sizeof m.block_ids[i],"%s",ids[i]);
        bytes[i]=i?&tiny:data;sizes[i]=i?1:n;sha256(bytes[i],sizes[i],m.block_shas[i]);
    }
    CHECK(!kv_manifest_serialize(&m,metadata,sizeof metadata,&encoded));CHECK(!kv_manifest_parse(metadata,encoded,&decoded,NULL));CHECK(decoded.block_count==count);
    if (count==64) {
        m.block_count=65;
        CHECK(kv_manifest_serialize(&m,metadata,sizeof metadata,&encoded)==KV_JOURNAL_ERR_BOUNDS);
        m.block_count=count;
    }
    clear(&fs);KvFsOps o=ops(&fs,n);KvLeaseOps l=lease(&fs);
    REQUIRE(!kv_journal_publish(&o,&l,&m,bytes,sizes,NULL));REQUIRE(!recover(&fs,n,&r));CHECK(r.current.block_count==count);
    KvRegLeaseOps rl={&fs,acquire,release,pending};KvRegCaller caller={"alice","chat",1};uint8_t digest[32]={1};
    REQUIRE(!kv_reg_init(&registry,128,&rl,NULL));
    for(unsigned i=0;i<count;i++) {
        KvRegBlockIn in={0};in.block_id=names[i];in.identity_sha=digest;in.prefix_id_sha=digest;in.valid_len=1;in.bytes_per_pos=1;in.bytes=1;in.payload=&tiny;in.payload_len=1;
        REQUIRE(!kv_reg_insert(&registry,&caller,&in,NULL));
    }
    TtModelVersion version={"model","tokenizer","PMQ5",1,1};TtSamplerState sampler={0};sampler.top_p=1;
    TtCreateReq req={0};req.label="full-refs";req.version=&version;req.sampler=&sampler;req.recurrent_state_sha=digest;req.block_ids=names;req.block_count=count;
    uint64_t sid;TtSnapshot restored;REQUIRE(!tt_init(&snapshots,&registry));
    CHECK(!tt_create_snapshot(&snapshots,&caller,&req,1,&sid,NULL));CHECK(!tt_restore_snapshot(&snapshots,&caller,sid,&version,&restored,NULL));CHECK(restored.block_count==count);
    CHECK(!tt_delete_snapshot(&snapshots,&caller,sid,1,2,NULL));uint32_t dropped,freed;
    CHECK(!kv_reg_delete_principal(&registry,&caller,"alice",&dropped,&freed,NULL));CHECK(dropped==count && freed==count);
}
int main(void) {
    size_t n=8650912u+KV_BLOCK_HEADER_SIZE;
    uint8_t* data=malloc(n);uint8_t* other=malloc(n);REQUIRE(data&&other);
    for(size_t i=0;i<n;i++)data[i]=(uint8_t)(i*13u+(i>>16)*7u);
    KvBlockHeader header={0}; header.format_version=KV_BLOCK_VERSION;
    header.kv_dtype=KV_DTYPE_TQ4;header.kv_format=KV_FORMAT_TQ_TABLE;header.layer_kind=KV_LAYER_FULL;
    header.layer=3;header.n_layers=32;header.n_heads=16;header.n_kv=4;header.head_dim=256;
    header.full_mask=0x88888888u;header.pos_last=8191;header.valid_len=8192;
    header.body_len=n-KV_BLOCK_HEADER_SIZE;header.rope_theta=10000000.0;
    memset(header.identity_sha,1,32);memset(header.prefix_id_sha,2,32);
    sha256(data+KV_BLOCK_HEADER_SIZE,n-KV_BLOCK_HEADER_SIZE,header.body_sha);
    REQUIRE(!kv_block_header_serialize(&header,data));
    memcpy(other,data,n);other[n-1]^=7;
    large_and_negative_reads(data,n);immutable_and_metadata_failures(data,other,n);crash_matrix(data,other,n);full_reference_capacity(data,n,42);full_reference_capacity(data,n,64);
    clear(&fs);clear(&baseline);free(data);free(other);
    printf("%d checks, %d failed; streamed block %llu bytes, snapshot refs 42 and 64\n",checks,failures,(unsigned long long)n);
    return failures!=0;
}
