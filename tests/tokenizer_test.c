// Real tokenizer and chat-template tests; allocation failures must not drop an unreported tail.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int allocations, releases, fail_alloc;
static void* test_malloc(size_t n) { allocations++; return fail_alloc ? NULL : malloc(n); }
static void test_free(void* p) { releases++; free(p); }
#define malloc test_malloc
#define free test_free
#include "../chat/tokenizer.c"
#undef malloc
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
    allocations=releases=fail_alloc=0;
}
static void test_long_pieces(void) {
    const int lengths[]={511,512,513,600,15000};
    static uint32_t out[15002]; char text[15001];
    for(unsigned j=0;j<sizeof(lengths)/sizeof(lengths[0]);j++) {
        int len=lengths[j]; fixture(0);
        memset(text,'a',(size_t)len); text[len]=0;
        out[len]=0xdeadbeef;
        CHECK(tok_encode(&tok,text,out,len)==len);
        CHECK(out[len]==0xdeadbeef && allocations==0);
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
}
static void test_merge_and_oom(void) {
    char text[601]; memset(text,'a',600); text[600]=0;
    uint32_t out[602];
    fixture(1);
    CHECK(tok_encode(&tok,text,out,600)==300 && allocations==0);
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
int main(void) {
    test_long_pieces(); test_merge_and_oom(); test_chat_suffix_budget();
    printf("%d checks, %d failed\n",checks,failed);
    return !!failed;
}
