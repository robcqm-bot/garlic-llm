// Interoperability oracle: consumes Python-generated pairs through the real C staging/activation/math.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lora.h"
static void* alloc_block(void* u,uint64_t n) { (void)u; return malloc((size_t)n); }
static void free_block(void* u,void* p,uint64_t n) { (void)u;(void)n;free(p); }
static void* read_file(const char* path,size_t* n) {
    FILE* f=fopen(path,"rb"); if(!f) return NULL;
    fseek(f,0,SEEK_END); long size=ftell(f); rewind(f); if(size<0) { fclose(f); return NULL; }
    uint8_t* p=malloc((size_t)size+1); if(!p) { fclose(f); return NULL; }
    *n=fread(p,1,(size_t)size,f); fclose(f); p[*n]=0; return p;
}
int main(int argc,char** argv) {
    if(argc!=5) return 2;
    size_t jn,bn; char* json=read_file(argv[1],&jn); uint8_t* bin=read_file(argv[2],&bn);
    JNode nodes[API_MAX_NODES]; LoraManifest m;
    if(!json || !bin || lora_manifest_parse(&m,json,jn,nodes,API_MAX_NODES)) return 3;
    // Independent tiny model fixture, never inferred from the imported manifest under test.
    const LoraModelInfo expected={"PMQ5",2,8,12,2,1,4,32,4};
    LoraRegistry reg; lora_registry_init(&reg,LORA_MAX_BIN,alloc_block,free_block,NULL);
    const LoraEntry* e=lora_stage(&reg,&expected,m.name,json,jn,nodes,API_MAX_NODES,bin,bn);
    if(!e) { fprintf(stderr,"stage: %s\n",reg.error); return 4; }
    LoraView v; memset(&v,0,sizeof(v)); uint32_t base[LORA_MAX_LAYERS];
    v.layers=expected.layers; if(v.layers>LORA_MAX_LAYERS) return 5;
    for(uint32_t i=0;i<v.layers;i++) base[i]=8*i;
    v.layer_base=base; v.full_mask=(uint32_t)strtoul(argv[3],NULL,10);
    uint32_t qkv=(expected.heads+2*expected.kv_heads)*expected.head_dim;
    for(int c=0;c<6;c++) { v.idx[c]=1; v.cols[c]=expected.hidden; v.rows[c]=expected.hidden; }
    v.rows[0]=2*expected.inter; v.cols[1]=expected.inter; v.rows[4]=qkv+expected.hidden;
    v.rows[5]=(uint32_t)strtoul(argv[4],NULL,10);
    const uint8_t full[]={6,7,5,0,4,0},delta[]={6,7,0,5,0,4};
    memcpy(v.off_full,full,6); memcpy(v.off_delta,delta,6);
    char reason[LORA_REASON];
    if(lora_activate(&reg,m.name,&v,reason,sizeof(reason))) { fprintf(stderr,"activate: %s\n",reason); return 6; }
    const LoraPlan* plan=lora_generation_begin(&reg); printf("["); int first=1;
    for(uint32_t layer=0;layer<v.layers;layer++) for(int c=0;c<6;c++) {
        const LoraPlanSlot* slot=&plan->slot[layer][c]; if(slot->off==UINT32_MAX) continue;
        float* x=malloc(v.cols[c]*sizeof(float)); float* y=calloc(v.rows[c],sizeof(float));
        if(!x || !y) return 7;
        for(uint32_t j=0;j<v.cols[c];j++) x[j]=1.0f;
        lora_delta_ref(plan,layer,slot->tidx,x,y);
        printf("%s{\"layer\":%u,\"class\":%d,\"values\":[",first ? "" : ",",layer,c); first=0;
        for(uint32_t j=0;j<v.rows[c];j++) printf("%s%.9g",j ? "," : "",(double)y[j]);
        printf("]}"); free(x);free(y);
    }
    printf("]\n"); lora_generation_end(&reg); lora_deactivate(&reg,reason,sizeof(reason)); free(json);free(bin);
    return 0;
}
