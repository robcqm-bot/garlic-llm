// Interoperability oracle: consumes Python-generated pairs through the real C staging/activation/math.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lora.h"
static int allocations;
static void* alloc_block(void* u,uint64_t n) { (void)u; allocations++; return malloc((size_t)n); }
static void free_block(void* u,void* p,uint64_t n) { (void)u;(void)n;free(p); }
static void* read_file(const char* path,size_t* n) {
    FILE* f=fopen(path,"rb"); if(!f) return NULL;
    fseek(f,0,SEEK_END); long size=ftell(f); rewind(f); if(size<0) { fclose(f); return NULL; }
    uint8_t* p=malloc((size_t)size+1); if(!p) { fclose(f); return NULL; }
    *n=fread(p,1,(size_t)size,f); fclose(f); p[*n]=0; return p;
}

static uint32_t u32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}

// Independent decoder of the engine index; expected dimensions and view never come from the imported pair.
static int index_model(const char* path,LoraModelInfo* expected,LoraView* v,uint32_t* base) {
    size_t n; uint8_t* raw=read_file(path,&n); int rc=-1;
    if(!raw) return -1;
    if(n<224 || memcmp(raw,"PMQ5",4)) goto done;
    uint32_t layers=u32(raw+4),count=u32(raw+188);
    if(!layers || layers>32 || n!=224ull+36ull*count) goto done;
    snprintf(expected->arch,sizeof(expected->arch),"PMQ5");
    expected->layers=layers; expected->hidden=u32(raw+8); expected->inter=u32(raw+12);
    expected->heads=u32(raw+16); expected->kv_heads=u32(raw+20); expected->head_dim=u32(raw+24);
    expected->vocab=u32(raw+28); expected->rope_dim=u32(raw+208);
    memset(v,0,sizeof(*v)); v->layers=layers; v->layer_base=base; v->full_mask=u32(raw+212);
    const uint8_t full[]={6,7,5,0,4,0},delta[]={8,9,0,7,0,2};
    memcpy(v->off_full,full,6); memcpy(v->off_delta,delta,6);
    for(int c=0;c<6;c++) v->idx[c]=UINT32_MAX;
    uint32_t b=2;
    for(uint32_t layer=0;layer<layers;layer++) {
        int is_full=(v->full_mask>>layer)&1; base[layer]=b;
        for(int c=0;c<6;c++) {
            uint8_t offset=is_full ? full[c] : delta[c];
            if(!offset) continue;
            if(b+offset>=count) goto done;
            const uint8_t* record=raw+224+36*(b+offset);
            uint32_t rows=u32(record+16),cols=u32(record+20);
            if(!rows || !cols || rows>1u<<20 || cols>1u<<20) goto done;
            if(v->idx[c]!=UINT32_MAX && (v->rows[c]!=rows || v->cols[c]!=cols)) goto done;
            if(v->idx[c]==UINT32_MAX) v->idx[c]=b+offset;
            v->rows[c]=rows; v->cols[c]=cols;
        }
        b+=is_full ? 8 : 10;
    }
    rc=0;
done:
    free(raw); return rc;
}

int main(int argc,char** argv) {
    if(argc!=5 && argc!=6) return 2;
    size_t jn,bn; char* json=read_file(argv[1],&jn); uint8_t* bin=read_file(argv[2],&bn);
    JNode nodes[API_MAX_NODES]; LoraManifest m;
    if(!json || !bin || lora_manifest_parse(&m,json,jn,nodes,API_MAX_NODES)) return 3;
    // Independent tiny model fixture, never inferred from the imported manifest under test.
    LoraModelInfo expected={"PMQ5",2,8,12,2,1,4,32,4};
    LoraView v; memset(&v,0,sizeof(v)); uint32_t base[LORA_MAX_LAYERS];
    int real_index=!strcmp(argv[3],"--index");
    if(real_index && index_model(argv[4],&expected,&v,base)) return 8;
    LoraRegistry reg; lora_registry_init(&reg,LORA_MAX_BIN,alloc_block,free_block,NULL);
    const LoraEntry* e=lora_stage(&reg,&expected,m.name,json,jn,nodes,API_MAX_NODES,bin,bn);
    if(!e) { fprintf(stderr,"stage: %s (allocations=%d)\n",reg.error,allocations); return 4; }
    if(!real_index) {
    v.layers=expected.layers; if(v.layers>LORA_MAX_LAYERS) return 5;
    for(uint32_t i=0;i<v.layers;i++) base[i]=8*i;
    v.layer_base=base; v.full_mask=(uint32_t)strtoul(argv[3],NULL,10);
    uint32_t qkv=(expected.heads+2*expected.kv_heads)*expected.head_dim;
    for(int c=0;c<6;c++) { v.idx[c]=1; v.cols[c]=expected.hidden; v.rows[c]=expected.hidden; }
    v.rows[0]=2*expected.inter; v.cols[1]=expected.inter; v.rows[4]=qkv+expected.hidden;
    v.rows[5]=(uint32_t)strtoul(argv[4],NULL,10);
    const uint8_t full[]={6,7,5,0,4,0},delta[]={6,7,0,5,0,4};
    memcpy(v.off_full,full,6); memcpy(v.off_delta,delta,6);
    }
    char reason[LORA_REASON];
    if(lora_activate(&reg,m.name,&v,reason,sizeof(reason))) { fprintf(stderr,"activate: %s\n",reason); return 6; }
    const LoraPlan* plan=lora_generation_begin(&reg); printf("["); int first=1;
    for(uint32_t layer=0;layer<v.layers;layer++) for(int c=0;c<6;c++) {
        const LoraPlanSlot* slot=&plan->slot[layer][c]; if(slot->off==UINT32_MAX) continue;
        float* x=malloc(v.cols[c]*sizeof(float)); float* y=calloc(v.rows[c],sizeof(float));
        if(!x || !y) return 7;
        for(uint32_t j=0;j<v.cols[c];j++) x[j]=argc==6 ? ((int)(j%17)-8)/8.0f : 1.0f;
        lora_delta_ref(plan,layer,slot->tidx,x,y);
        printf("%s{\"layer\":%u,\"class\":%d,\"values\":[",first ? "" : ",",layer,c); first=0;
        for(uint32_t j=0;j<v.rows[c];j++) printf("%s%.9g",j ? "," : "",(double)y[j]);
        printf("]}"); free(x);free(y);
    }
    printf("]\n"); lora_generation_end(&reg); lora_deactivate(&reg,reason,sizeof(reason)); free(json);free(bin);
    return 0;
}
