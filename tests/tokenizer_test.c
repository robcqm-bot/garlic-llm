// Real tokenizer and chat-template tests; allocation failures must not drop an unreported tail.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int allocations, releases, fail_alloc, fail_at, live;
static void* test_malloc(size_t n) {
    allocations++;
    void* p = (fail_alloc || (fail_at && allocations==fail_at)) ? NULL : malloc(n);
    if(p) live++;
    return p;
}
static void* test_calloc(size_t n,size_t size) { void* p=test_malloc(n*size); if(p) memset(p,0,n*size); return p; }
static void test_free(void* p) { if(p) { releases++; live--; } free(p); }
#define malloc test_malloc
#define calloc test_calloc
#define free test_free
#include "../chat/tokenizer.c"
#undef malloc
#undef calloc
#undef free

static Tokenizer tok;
static uint32_t bytes[256], ranks[1024], merges[1024];
static uint64_t keys[1024];
static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAIL line %d: %s\n",__LINE__,#c); } } while (0)
#define IM_START 1000u
#define IM_END 1001u
#define THINK 1002u
#define THINK_END 1003u
static int encode_into(uint32_t* ids,int n,int max,const char* text) {
    return n+tok_encode(&tok,text,ids+n,max-n);
}
#include "chat_prompt.inc"

static void fixture(int merge) {
    memset(&tok,0,sizeof(tok)); memset(keys,0,sizeof(keys));
    for(int i=0;i<256;i++) bytes[i]=(uint32_t)i+1;
    tok.byte_id=bytes; tok.keys=keys; tok.rank=ranks; tok.merged=merges; tok.mask=1023;
    if(merge) {
        uint64_t key=((uint64_t)bytes['a']<<32|bytes['a'])+1;
        unsigned h=(unsigned)(key*UINT64_C(0x9E3779B97F4A7C15)>>40)&tok.mask;
        keys[h]=key; ranks[h]=0; merges[h]=257;
    }
    allocations=releases=fail_alloc=fail_at=0;
}
static void test_long_pieces(void) {
    const int lengths[]={511,512,513,600,15000};
    static uint32_t out[15002]; char text[15001];
    for(unsigned j=0;j<sizeof(lengths)/sizeof(lengths[0]);j++) {
        int len=lengths[j]; fixture(0);
        memset(text,'a',(size_t)len); text[len]=0;
        out[len]=0xdeadbeef;
        CHECK(tok_encode(&tok,text,out,len)==len);
        CHECK(out[len]==0xdeadbeef && (len<=512 ? allocations==0 : live==0));
        for(int i=0;i<len;i++) CHECK(out[i]==bytes['a']);
    }
    fixture(0);
    for(int i=0;i<300;i++) { text[2*i]=(char)0xc3; text[2*i+1]=(char)0xa9; }
    text[600]=0;
    CHECK(tok_encode(&tok,text,out,1000)==600);
    for(int i=0;i<600;i++) CHECK(out[i]==bytes[(unsigned char)text[i]]);
    memset(text,'!',900); text[900]=0;
    CHECK(tok_encode(&tok,text,out,1000)==900);
    for(int i=0;i<900;i++) CHECK(out[i]==bytes['!']);
    // A later long piece uses the remaining output region without overwriting its prefix.
    memset(text,'a',600); text[600]=' '; memset(text+601,'b',600); text[1201]=0;
    CHECK(tok_encode(&tok,text,out,1500)==1201);
    for(int i=0;i<1201;i++) CHECK(out[i]==bytes[(unsigned char)text[i]]);
    // Windowed bpe_long over >4096 bytes with exact merge pairing across windows.
    fixture(1);
    static uint16_t raw_len_tbl[258];
    static uint8_t single_bytes[256];
    static uint8_t raw_aa[2] = {'a', 'a'};
    static const uint8_t* raw_ptr_tbl[258];
    for (int i = 0; i < 256; i++) {
        single_bytes[i] = (uint8_t)i;
        raw_len_tbl[bytes[i]] = 1;
        raw_ptr_tbl[bytes[i]] = &single_bytes[i];
    }
    raw_len_tbl[257] = 2;
    raw_ptr_tbl[257] = raw_aa;
    tok.n_vocab = 258;
    tok.raw = raw_ptr_tbl;
    tok.raw_len = raw_len_tbl;
    memset(text, 'a', 5000); text[5000] = 0;
    CHECK(tok_encode(&tok, text, out, 6000) == 2500 && live == 0);
    for (int i = 0; i < 2500; i++) CHECK(out[i] == 257);
}
static void test_merge_and_oom(void) {
    char text[601]; memset(text,'a',600); text[600]=0;
    uint32_t out[602];
    fixture(1);
    CHECK(tok_encode(&tok,text,out,600)==300 && live==0);
    for(int i=0;i<300;i++) CHECK(out[i]==257);
    fixture(1); out[400]=0xdeadbeef;
    CHECK(tok_encode(&tok,text,out,400)==300 && allocations==1 && releases==1);
    CHECK(out[400]==0xdeadbeef);
    for(int i=0;i<300;i++) CHECK(out[i]==257);
    fixture(1); fail_alloc=1; out[400]=0xdeadbeef;
    CHECK(tok_encode(&tok,text,out,400)==400 && allocations==1 && releases==0);
    CHECK(out[400]==0xdeadbeef);
    for(int i=0;i<400;i++) CHECK(out[i]==bytes['a']);
    fixture(0); out[0]=0xdeadbeef;
    CHECK(tok_encode(&tok,text,out,0)==0 && out[0]==0xdeadbeef && allocations==0);
}
static void test_chat_suffix_budget(void) {
    static uint32_t ids[8193]; char text[6000]; memset(text,'a',5999); text[5999]=0;
    for(int thought=0;thought<=1;thought++) for(int qwen=0;qwen<=1;qwen++) {
        fixture(0); for(int i=0;i<3016;i++) ids[i]=77;
        ids[8192]=0xdeadbeef; int head=-1;
        int n=chat_user_ids(ids,3016,8192,text,thought,qwen,&head);
        CHECK(n>0 && n<=8192 && ids[8192]==0xdeadbeef);
        CHECK(head==8192-32+13);
        CHECK(n==head+(thought ? 2 : qwen ? 6 : 0));
        CHECK(ids[8192-32]==IM_END);
        for(int i=0;i<3016;i++) CHECK(ids[i]==77);
    }
}
static void put32(uint8_t* p,uint32_t v) { for(int i=0;i<4;i++) p[i]=(uint8_t)(v>>(8*i)); }
static size_t asset(uint8_t* p,int merge) {
    memcpy(p,"PTOK",4); put32(p+4,merge ? 257 : 256); put32(p+8,(uint32_t)merge);
    for(int i=0;i<256;i++) put32(p+12+4*i,(uint32_t)i);
    size_t off=1036;
    for(int i=0;i<256;i++) { p[off++]=0; p[off++]=1; p[off++]=0; p[off++]=(uint8_t)i; }
    if(merge) {
        p[off++]=0; p[off++]=2; p[off++]=0; p[off++]='a'; p[off++]='a';
        put32(p+off,'a'); put32(p+off+4,'a'); put32(p+off+8,256); off+=12;
    }
    return off;
}
static void test_load(void) {
    uint8_t storage[2100]; uint8_t* data=storage+1; size_t n=asset(data,1);
    Tokenizer t; uint32_t out[8];
    fixture(0);
    CHECK(!tok_load(&t,data,n) && t.byte_id==t.byte_map);
    CHECK(tok_encode(&t,"aaaa",out,8)==2 && out[0]==256 && out[1]==256);
    tok_free(&t); CHECK(live==0 && !t.raw && allocations==6 && releases==6);
    for(size_t cut=0;cut<n;cut++) {
        fixture(0);
        CHECK(tok_load(&t,data,cut)!=0 && !t.raw && live==0);
        CHECK(allocations==0);
    }
    for(int failure=1;failure<=6;failure++) {
        fixture(0); fail_at=failure;
        CHECK(tok_load(&t,data,n)!=0 && !t.raw && !t.byte_id && live==0);
    }
    fixture(0); size_t zero=asset(data,0);
    CHECK(!tok_load(&t,data,zero) && t.mask==0); tok_free(&t); CHECK(live==0);
    const uint32_t bad[]={0,UINT32_MAX,UINT32_C(0x40000001),UINT32_C(0x80000000)};
    for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++) {
        n=asset(data,1); put32(data+4,bad[i]); CHECK(tok_load(&t,data,n)!=0 && live==0);
        n=asset(data,1); put32(data+8,bad[i]); CHECK(tok_load(&t,data,n)!=0 && live==0);
    }
    n=asset(data,1); put32(data+12,UINT32_MAX); CHECK(tok_load(&t,data,n)!=0 && live==0);
    n=asset(data,1); put32(data+n-12,UINT32_MAX); CHECK(tok_load(&t,data,n)!=0 && live==0);
    n=asset(data,1); data[n]=0; CHECK(tok_load(&t,data,n+1)!=0 && live==0);
    n=asset(data,1); data[1036+3]='x'; CHECK(tok_load(&t,data,n)!=0 && live==0);
}
static void test_real_asset(const char* path) {
    FILE* f=fopen(path,"rb"); CHECK(f!=NULL); if(!f) return;
    fseek(f,0,SEEK_END); long size=ftell(f); rewind(f);
    uint8_t* data=malloc((size_t)size); CHECK(data!=NULL); if(!data) { fclose(f); return; }
    CHECK(fread(data,1,(size_t)size,f)==(size_t)size); fclose(f);
    Tokenizer t; fixture(0); CHECK(!tok_load(&t,data,(size_t)size));
    if(t.raw) {
        char input[601]; memset(input,'a',600); input[600]=0; uint32_t out[1000];
        int n=tok_encode(&t,input,out,1000); size_t total=0;
        for(int i=0;i<n;i++) { const uint8_t* bytes; int len=tok_piece(&t,out[i],&bytes);
            CHECK(len>0 && total+(size_t)len<=600);
            if(len>0 && total+(size_t)len<=600) CHECK(!memcmp(input+total,bytes,(size_t)len));
            total+=(size_t)len;
        }
        CHECK(total==600); tok_free(&t); CHECK(live==0);
    }
    free(data);
}
int main(int argc,char** argv) {
    test_long_pieces(); test_merge_and_oom(); test_chat_suffix_budget();
    test_load();
    if(argc==3 && !strcmp(argv[1],"--asset")) test_real_asset(argv[2]);
    printf("%d checks, %d failed\n",checks,failed);
    return !!failed;
}
