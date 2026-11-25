// independent native-stride oracles, poisoned tails and no-write failures.
#include "engine_kv_transfer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int checks, failures;
#define CHECK(x) do { checks++;if(!(x)){failures++;printf("FAIL %d: %s\n",__LINE__,#x);} }while(0)
#define REQUIRE(x) do {if(!(x)){printf("PREREQUISITE %d\n",__LINE__);exit(2);}}while(0)
static uint8_t* alloc(size_t n) {uint8_t* p=malloc(n?n:1);REQUIRE(p);memset(p,0xA5,n);return p;}
static KvTransferView base(unsigned family,unsigned cap,unsigned valid) {
    KvTransferView v={0};v.layout.version=1;v.layout.family=(uint8_t)family;
    v.layout.n_heads=4;v.layout.n_kv=2;v.layout.head_dim=4;
    v.layout.kv_dtype=KV_DTYPE_F16;v.layer_kind=KV_LAYER_FULL;
    v.layout.kv_format=family==KV_LAYOUT_DENSE?KV_FORMAT_PLANAR:KV_FORMAT_V_INT8;
    v.capacity=cap;v.valid_len=valid;return v;
}
static void dense(unsigned family,unsigned valid) {
    KvTransferView v=base(family,5,valid);uint8_t k[80],value[120];
    v.k=k;v.k_bytes=80;v.v=value;v.v_bytes=family==KV_LAYOUT_DENSE?80:80;
    for(size_t i=0;i<sizeof k;i++)k[i]=(uint8_t)(i+1);
    for(size_t i=0;i<sizeof value;i++)value[i]=(uint8_t)(190-i);
    uint8_t original_k[80],original_v[80];memcpy(original_k,k,80);memcpy(original_v,value,80);
    uint8_t expected[160]={0},body[160],digest[32];size_t n=0,len=99;
    for(unsigned row=0;row<8;row++)for(unsigned p=0;p<valid;p++)
        for(unsigned b=0;b<2;b++)expected[n++]=k[(row*5+p)*2+b];
    unsigned unit=family==KV_LAYOUT_DENSE?16:8;
    for(unsigned p=0;p<valid;p++)for(unsigned b=0;b<unit;b++)expected[n++]=value[p*unit+b];
    if(family==KV_LAYOUT_V_INT8)for(unsigned p=0;p<valid;p++)for(unsigned b=0;b<8;b++)expected[n++]=value[40+p*8+b];
    CHECK(!kv_transfer_capture(&v,body,sizeof body,&len,digest));CHECK(len==n && !memcmp(body,expected,n));
    memset(k,0xCC,sizeof k);memset(value,0xCC,sizeof value);
    CHECK(!kv_transfer_restore(&v,body,len,digest));
    for(unsigned row=0;row<8;row++)for(unsigned p=0;p<5;p++)for(unsigned b=0;b<2;b++) {
        unsigned i=(row*5+p)*2+b;CHECK(k[i]==(p<valid?original_k[i]:0));
    }
    for(unsigned p=0;p<5;p++)for(unsigned b=0;b<unit;b++)CHECK(value[p*unit+b]==(p<valid?original_v[p*unit+b]:0));
    if(family==KV_LAYOUT_V_INT8)for(unsigned p=0;p<5;p++)for(unsigned b=0;b<8;b++)
        CHECK(value[40+p*8+b]==(p<valid?original_v[40+p*8+b]:0));
    if(len) {
        memset(k,0x77,sizeof k);memset(value,0x77,sizeof value);body[0]^=1;
        CHECK(kv_transfer_restore(&v,body,len,digest)==KV_BLOCK_ERR_BODY_CHECKSUM);
        CHECK(k[0]==0x77 && value[0]==0x77);
    }
}
static void recurrent(void) {
    KvTransferView v={0};v.layout.version=1;v.layout.family=KV_LAYOUT_RECURRENT;
    v.layout.kv_dtype=KV_DTYPE_F32;v.layout.kv_format=KV_FORMAT_RECURRENT;v.layer_kind=KV_LAYER_DELTANET;
    uint8_t conv[13],state[257],carry[4];memset(conv,1,sizeof conv);memset(state,2,sizeof state);memset(carry,3,sizeof carry);
    v.conv=conv;v.conv_bytes=v.layout.conv_bytes=13;v.state=state;v.state_bytes=v.layout.state_bytes=257;
    v.carry=carry;v.carry_bytes=v.layout.carry_bytes=4;
    uint8_t body[1024],digest[32];size_t len=0;
    CHECK(!kv_transfer_capture(&v,body,sizeof body,&len,digest));CHECK(len==1024);
    for(unsigned i=0;i<1024;i++)CHECK(body[i]==(i<13?1:i>=256&&i<513?2:i>=768&&i<772?3:0));
    memset(conv,0,sizeof conv);memset(state,0,sizeof state);memset(carry,0,sizeof carry);
    CHECK(!kv_transfer_restore(&v,body,len,digest));CHECK(conv[12]==1 && state[256]==2 && carry[3]==3);
    body[13]=9;sha256(body,len,digest);conv[0]=8;
    CHECK(kv_transfer_restore(&v,body,len,digest)==KV_TRANSFER_ERR_PADDING);CHECK(conv[0]==8);
}
static void tq(void) {
    KvTransferView v=base(KV_LAYOUT_TQ4,8192,8191);v.layout.n_kv=4;v.layout.head_dim=256;
    v.layout.kv_dtype=KV_DTYPE_TQ4;v.layout.kv_format=KV_FORMAT_TQ_TABLE;
    v.layout.tq_block_pos=8192;v.layout.tq_sides=2;v.layout.tq_table_bytes=160;
    size_t side=4u*8192u*132u,n=2*side+160;uint8_t table[160];
    for(unsigned i=0;i<160;i++)table[i]=(uint8_t)i;
    v.k=alloc(side);v.k_bytes=side;v.v=alloc(side);v.v_bytes=side;v.table=table;v.table_bytes=160;
    uint8_t* body=alloc(n);uint8_t* expected=calloc(n,1);REQUIRE(expected);memcpy(expected,table,160);
    // Oracle enumerates shader (head,word,position) and V (position,head,byte).
    for(unsigned h=0;h<4;h++)for(unsigned w=0;w<32;w++)for(unsigned p=0;p<8192;p++) {
        size_t index=((size_t)h*32+w)*8192*4+p*4;
        for(unsigned b=0;b<4;b++) {
            uint8_t value=(uint8_t)(h*17+w*11+p*3+b+1);v.k[index+b]=value;
            if(p<8191)expected[160+index+b]=value;
        }
    }
    for(unsigned p=0;p<8192;p++)for(unsigned h=0;h<4;h++)for(unsigned b=0;b<128;b++) {
        size_t index=((size_t)p*4+h)*128+b;uint8_t value=(uint8_t)(p+h*7+b*13+1);
        v.v[index]=value;if(p<8191)expected[160+side+index]=value;
    }
    for(unsigned h=0;h<4;h++)for(unsigned p=0;p<8192;p++)for(unsigned b=0;b<4;b++) {
        size_t ki=4194304u+((size_t)h*8192+p)*4+b,vi=4194304u+((size_t)p*4+h)*4+b;
        uint8_t value=(uint8_t)(p+h*19+b+1);v.k[ki]=value;v.v[vi]=value;
        if(p<8191){expected[160+ki]=value;expected[160+side+vi]=value;}
    }
    size_t len=0;uint8_t digest[32];
    CHECK(!kv_transfer_capture(&v,body,n,&len,digest));CHECK(len==8650912 && !memcmp(body,expected,n));
    memset(v.k,0xEE,side);memset(v.v,0xEE,side);
    CHECK(!kv_transfer_restore(&v,body,n,digest));
    CHECK(!memcmp(v.k,expected+160,side) && !memcmp(v.v,expected+160+side,side));
    size_t poisoned[]={160+8191*4,160+4194304u+8191*4,160+side+8191*512,160+side+4194304u+8191*16};
    for(unsigned i=0;i<4;i++) {
        body[poisoned[i]]=1;sha256(body,n,digest);v.k[0]=0x71;
        CHECK(kv_transfer_restore(&v,body,n,digest)==KV_TRANSFER_ERR_PADDING);CHECK(v.k[0]==0x71);body[poisoned[i]]=0;
    }
    body[0]^=1;sha256(body,n,digest);
    CHECK(kv_transfer_restore(&v,body,n,digest)==KV_BLOCK_ERR_COMPAT_MISMATCH);CHECK(v.k[0]==0x71);
    free(v.k);free(v.v);free(body);free(expected);
}
static void refusals(void) {
    KvTransferView v=base(KV_LAYOUT_DENSE,5,3);uint8_t k[80],value[80],body[128],digest[32];
    v.k=k;v.k_bytes=80;v.v=value;v.v_bytes=80;memset(body,9,sizeof body);size_t n=123;
    CHECK(kv_transfer_capture(&v,body,1,&n,digest)==KV_BLOCK_ERR_CAP);CHECK(n==123 && body[0]==9);
    v.valid_len=6;CHECK(kv_transfer_capture(&v,body,sizeof body,&n,digest)==KV_BLOCK_ERR_SPAN);v.valid_len=3;
    v.k_bytes--;CHECK(kv_transfer_capture(&v,body,sizeof body,&n,digest)==KV_BLOCK_ERR_BODY_LEN);v.k_bytes++;
    v.v=v.k;CHECK(kv_transfer_capture(&v,body,sizeof body,&n,digest)==KV_TRANSFER_ERR_ALIAS);v.v=value;
    v.valid_len=1;CHECK(kv_transfer_capture(&v,k,sizeof k,&n,digest)==KV_TRANSFER_ERR_ALIAS);v.valid_len=3;
    CHECK(kv_transfer_capture(&v,body,sizeof body,(size_t*)body,digest)==KV_TRANSFER_ERR_ALIAS);
    CHECK(kv_transfer_restore(&v,body,1,digest)==KV_BLOCK_ERR_BODY_LEN);
    v.layout.n_heads=v.layout.n_kv=v.layout.head_dim=65534;v.capacity=UINT32_MAX;
    CHECK(kv_transfer_capture(&v,body,sizeof body,&n,digest)==KV_BLOCK_ERR_OVERFLOW);
}
static void engine_mapping(void) {
    static Engine e;memset(&e,0,sizeof e);uint8_t* mem=alloc(20*1024*1024);
    uint64_t k[2],v[2];e.mem=mem;e.mem_size=20*1024*1024;e.qwen35=1;e.n_layers=2;
    e.n_heads=16;e.n_kv=4;e.head_dim=256;e.full_mask=2;e.max_seq=e.ctx_limit=16384;e.tq=1;
    e.tq_split=9*1024*1024;e.kc=k;e.vc=v;e.conv_n=2;e.state_bytes=16;e.hidden=4;
    k[0]=(uintptr_t)mem;v[0]=(uintptr_t)(mem+256);k[1]=(uintptr_t)(mem+4096);v[1]=k[1]+4325376;
    e.tq_tab=(uintptr_t)(mem+19*1024*1024);KvTransferView out;
    CHECK(!engine_kv_transfer_view(&e,1,0,8192,0,&out));CHECK(out.k_bytes==4325376 && out.k==(uint8_t*)(uintptr_t)k[1]);
    CHECK(!engine_kv_transfer_view(&e,1,1,1,0,&out));CHECK(out.k==(uint8_t*)(uintptr_t)(k[1]+e.tq_split));
    uint8_t* body=alloc(8650912);uint8_t digest[32];size_t len=0;
    CHECK(!kv_transfer_capture(&out,body,8650912,&len,digest));
    memset(out.k,0xD9,out.k_bytes);memset(out.v,0xD9,out.v_bytes);
    CHECK(!kv_transfer_restore(&out,body,len,digest));
    CHECK(out.k[0]==0xA5 && out.k[4]==0 && out.v[0]==0xA5 && out.v[512]==0);
    CHECK(mem[4096]==0xA5); // the other attention half was not restored
    free(body);
    CHECK(!engine_kv_transfer_view(&e,0,0,100,(uintptr_t)(mem+512),&out));CHECK(out.conv_bytes==24 && out.carry_bytes==16);
    e.gpu_pending=1;memset(&out,0x9A,sizeof out);CHECK(engine_kv_transfer_view(&e,1,0,1,0,&out)==KV_TRANSFER_ERR_GPU_PENDING);
    CHECK(((uint8_t*)&out)[0]==0x9A);e.gpu_pending=0;
    e.ctx_limit=8192;CHECK(engine_kv_transfer_view(&e,1,1,1,0,&out)==KV_BLOCK_ERR_SPAN);e.ctx_limit=16384;
    k[1]=(uintptr_t)mem+e.mem_size-4;CHECK(engine_kv_transfer_view(&e,1,0,1,0,&out)==KV_BLOCK_ERR_CAP);
    k[1]=(uintptr_t)(mem+4096);e.tq=0;e.max_seq=e.ctx_limit=8;e.kv_split=4096;
    CHECK(!engine_kv_transfer_view(&e,1,1,3,0,&out));CHECK(out.layout.family==KV_LAYOUT_V_INT8 && out.capacity==4 && out.k_bytes==8192);
    CHECK(engine_kv_transfer_view(&e,0,0,1,0,(KvTransferView*)mem)==KV_TRANSFER_ERR_ALIAS);free(mem);
}
int main(void) {
    dense(KV_LAYOUT_DENSE,3);dense(KV_LAYOUT_DENSE,5);dense(KV_LAYOUT_DENSE,0);
    dense(KV_LAYOUT_V_INT8,3);dense(KV_LAYOUT_V_INT8,5);dense(KV_LAYOUT_V_INT8,0);
    recurrent();tq();refusals();engine_mapping();
    printf("%d checks, %d failed; real TQ body 8650912 bytes\n",checks,failures);return failures!=0;
}
