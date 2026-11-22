// Host control-flow checks only: fake GPU operations prove the probe detects bad results, not GPU equivalence.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lora.h"
typedef struct { const LoraPlan* lora; uint64_t next; void* k_lora_mv; void* k_lora_mvr; double last_gpu_seconds; } Engine;
static unsigned char memory[1<<20];
static int fault,failed,checks,dispatches;
static void say(const char* fmt,...) { (void)fmt; }
static uint64_t gpu_alloc(Engine* e,uint64_t bytes) {
    if(fault==3) return 0;
    uint64_t aligned=(bytes+255)&~255ull;
    if(e->next+aligned>sizeof(memory)) return 0;
    void* p=memory+e->next; e->next+=aligned; return (uint64_t)(uintptr_t)p;
}
static void begin(Engine* e) { (void)e; }
static int submit(Engine* e) { (void)e; return fault==4 ? -1 : 0; }
static void lora_delta(Engine* e,uint32_t layer,uint32_t tidx,uint64_t xp,uint64_t yp,uint32_t stride,uint32_t rows) {
    float* x=(float*)(uintptr_t)xp; float* y=(float*)(uintptr_t)yp;
    const LoraPlanSlot* s=lora_plan_slot(e->lora,layer,tidx); dispatches++;
    for(uint32_t t=0;t<rows;t++) {
        if(fault==2 && t==2) continue;
        lora_delta_ref(e->lora,layer,tidx,x+t*s->d_in,y+t*stride);
        if(fault==1) y[t*stride+s->y1-1]=0;
        if(fault==5) y[t*stride+s->y1]=1; // guard corruption
    }
}
#include "lora_gpu_probe.inc"
#define CHECK(c) do { checks++; if(!(c)) { failed++; printf("FAIL line %d\n",__LINE__); } } while(0)
int main(void) {
    uint16_t ab[2*8+24*2];
    for(unsigned i=0;i<sizeof(ab)/sizeof(ab[0]);i++) ab[i]=0x3800; // 0.5 in fp16
    LoraPlan plan; memset(&plan,0,sizeof(plan)); plan.layers=1; plan.mem=(const uint8_t*)ab;
    for(int l=0;l<LORA_MAX_LAYERS;l++) for(int c=0;c<6;c++) plan.slot[l][c].off=UINT32_MAX;
    plan.slot[0][4]=(LoraPlanSlot){4,0,0,24,2,8};
    LoraPlan previous; memset(&previous,0,sizeof(previous));
    Engine e={&previous,256,(void*)1,(void*)1,0};
    for(fault=0;fault<=5;fault++) {
        dispatches=0; e.next=256;
        CHECK(engine_lora_selftest(&e,&plan)==(fault==4 ? -2 : fault ? -1 : 0));
        CHECK((fault==4 ? e.next>256 : e.next==256) && e.lora==&previous);
        if(!fault) CHECK(dispatches==2);
    }
    printf("%d checks, %d failed\n",checks,failed); return !!failed;
}
