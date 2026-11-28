// Build: zig cc -std=c99 -I chat tests/swar_target_dispatch_test.c -o build/swar_target_dispatch_test
// Capture the real dispatch planner, not GPU math. Production probe supplies GPU parity evidence.
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint32_t rows, cols, fmt; uint64_t scales; } Tensor;
typedef struct { int id; } GpuKernel;
typedef struct {
    Tensor t[1]; int swar_n, swar_reference, swar_policy, qwen35; uint32_t hidden;
    struct { uint32_t rows, cols, fmt; uint8_t v[4]; } swar_tab[1];
    uint64_t x8, dx8, init8, yp; uint32_t yp_rows;
    GpuKernel *k_swar[4][5], *k_swar3[4][5], *k_qx8, *k_sumsplit;
} Engine;
typedef struct { uint64_t a[12]; } Arguments;
static Arguments argument;
static struct { int kernel; uint64_t a[12]; uint32_t groups, threads; } calls[64];
static int nc, checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("failed line %d\n", __LINE__); } } while (0)
static uint64_t W(Engine* e, uint32_t idx) { (void)e; (void)idx; return 0x1000; }
static Arguments* args(Engine* e, const char* fmt, ...) {
    (void)e; memset(&argument, 0, sizeof(argument)); va_list ap; va_start(ap, fmt);
    for (int i=0;fmt[i];i++) argument.a[i]=fmt[i]=='p' ? va_arg(ap,uint64_t) : va_arg(ap,uint32_t);
    va_end(ap); return &argument;
}
static void dispatch(Engine* e, const GpuKernel* k, Arguments* a, uint32_t groups, uint32_t threads) {
    (void)e; calls[nc].kernel=k->id; memcpy(calls[nc].a,a->a,sizeof(a->a));
    calls[nc].groups=groups; calls[nc++].threads=threads;
}
#include "engine_swar.inc"
int main(void) {
    Engine e={0}; GpuKernel kernels[4][5], q={100}, sum={101};
    for(int n=0;n<4;n++) for(int v=0;v<5;v++) {
        kernels[n][v].id=10*n+v; e.k_swar[n][v]=e.k_swar3[n][v]=&kernels[n][v];
    }
    e.k_qx8=&q; e.k_sumsplit=&sum; e.x8=0x10000; e.dx8=0x20000; e.init8=0x30000; e.yp=0x40000;
    e.t[0]=(Tensor){128,4096,6,32768}; e.yp_rows=128; e.swar_n=1;
    e.swar_tab[0].rows=128; e.swar_tab[0].cols=4096; e.swar_tab[0].fmt=6;
    e.swar_tab[0].v[0]=3; e.swar_tab[0].v[1]=1; e.swar_tab[0].v[2]=2; e.swar_tab[0].v[3]=4;
    uint64_t input=0x50000, output=0x60000, gate=0x70000;
    e.swar_reference=1;
    swar_mm(&e,0,input,output,3,1,gate);
    CHECK(nc==7 && calls[0].kernel==100 && calls[0].a[4]==384);
    for(int r=0;r<3;r++) {
        int k=1+2*r;
        CHECK(calls[k].kernel==3 && calls[k].threads==512 && calls[k].groups==2);
        CHECK(calls[k].a[2]==e.x8+(uint64_t)r*4096*4);
        CHECK(calls[k].a[3]==e.dx8+(uint64_t)r*128*4);
        CHECK(calls[k].a[4]==e.init8+(uint64_t)r*128*4);
        CHECK(calls[k].a[5]==e.yp && calls[k].a[8]==1 && calls[k].a[9]==gate);
        CHECK(calls[k+1].kernel==101 && calls[k+1].a[1]==output+(uint64_t)r*128*4);
        CHECK(calls[k+1].a[2]==128 && calls[k+1].a[3]==2 && calls[k+1].a[4]==1);
    }
    nc=0; e.swar_reference=0;
    swar_mm(&e,0,input,output,3,1,gate);
    CHECK(nc==2 && calls[1].kernel==22 && calls[1].threads==1024);
    nc=0; e.swar_reference=1; e.yp_rows=0;
    swar_mm(&e,0,input,output,3,0,gate);
    CHECK(nc==4);
    for(int r=0;r<3;r++) CHECK(calls[r+1].kernel==1 && calls[r+1].a[5]==output+(uint64_t)r*512);
    nc=0; e.t[0].fmt=8; e.swar_tab[0].fmt=8;
    swar_mm(&e,0,input,output,1,0,gate);
    CHECK(nc==2 && calls[1].kernel==1);
    nc=0; e.t[0].fmt=e.swar_tab[0].fmt=6; e.yp_rows=128; e.swar_reference=2;
    swar_mm(&e,0,input,output,3,0,gate);
    CHECK(nc==3 && calls[1].kernel==23 && calls[1].threads==512);
    CHECK(calls[2].kernel==101 && calls[2].a[2]==384 && calls[2].a[3]==2);
    nc=0;
    swar_mm(&e,0,input,output,6,0,gate);
    CHECK(nc==5 && calls[1].kernel==33 && calls[3].kernel==13);
    CHECK(calls[3].a[2]==e.x8+4ull*4096*4);
    CHECK(calls[4].a[1]==output+4ull*128*4 && calls[4].a[2]==256);
    // changing timing winners cannot change the production 9B profile, for any row count.
    e.qwen35=1; e.hidden=4096; e.swar_policy=0;
    Tensor shape={10240,4096,6,0};
    for(uint32_t n=1;n<=4;n++) {
        int expected=swar_profile_variant(&shape,n,0);
        for(int timing=0;timing<5;timing++) {
            e.swar_tab[0].rows=shape.rows; e.swar_tab[0].cols=shape.cols; e.swar_tab[0].fmt=shape.fmt;
            e.swar_tab[0].v[n-1]=(uint8_t)timing;
            CHECK(swar_variant(&e,&shape,n)==expected);
            e.swar_policy=1; CHECK(swar_variant(&e,&shape,n)==timing); e.swar_policy=0;
        }
    }
    e.swar_policy=2; CHECK(swar_variant(&e,&shape,1)==0);
    e.swar_policy=0; CHECK(swar_variant(&e,&shape,1)==3);
    shape.rows=384; CHECK(swar_variant(&e,&shape,1)==1);
    shape.rows=32768; CHECK(swar_variant(&e,&shape,1)==1);
    CHECK(swar_profile_variant(&shape,0,0)==-1 && swar_profile_variant(&shape,5,0)==-1);
    printf("%d checks, %d failed\n",checks,failed); return failed!=0;
}
