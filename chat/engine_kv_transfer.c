#include "engine_kv_transfer.h"
#include <string.h>

static int inside(const Engine* e, uint64_t address, uint64_t bytes) {
    uint64_t base=(uint64_t)(uintptr_t)e->mem;
    return address>=base && bytes<=e->mem_size && address-base<=e->mem_size-bytes && bytes<=SIZE_MAX;
}
static int span(const Engine* e, uint64_t address, uint64_t bytes, uint8_t** p, size_t* n) {
    if(!bytes) { *p=NULL;*n=0;return 0; }
    if(!inside(e,address,bytes))return KV_BLOCK_ERR_CAP;
    *p=(uint8_t*)(uintptr_t)address;*n=(size_t)bytes;return 0;
}
static int overlap(uintptr_t a,size_t an,uintptr_t b,size_t bn) {
    if(!an||!bn)return 0;
    return a<=b ? b-a<an : a-b<bn;
}
int engine_kv_transfer_view(const Engine* e,uint32_t layer,uint32_t part,
                             uint32_t valid,uint64_t carry,KvTransferView* out) {
    if(!e||!out)return KV_BLOCK_ERR_ARG;
    if(e->gpu_pending)return KV_TRANSFER_ERR_GPU_PENDING;
    if(!e->qwen35 || !e->n_layers || e->n_layers>32 || layer>=e->n_layers ||
       !e->n_heads || e->n_heads>UINT16_MAX || !e->n_kv || e->n_kv>UINT16_MAX ||
       !e->head_dim || e->head_dim>UINT16_MAX || !e->kc || !e->vc || !e->mem ||
       e->mem_size>UINTPTR_MAX-(uintptr_t)e->mem || e->ctx_limit>e->max_seq ||
       (e->n_layers<32 && e->full_mask>>e->n_layers))return KV_BLOCK_ERR_BOUNDS;
    uintptr_t dest=(uintptr_t)out;
    if(overlap(dest,sizeof *out,(uintptr_t)e,sizeof *e) ||
       overlap(dest,sizeof *out,(uintptr_t)e->mem,(size_t)e->mem_size) ||
       overlap(dest,sizeof *out,(uintptr_t)e->kc,e->n_layers*sizeof *e->kc) ||
       overlap(dest,sizeof *out,(uintptr_t)e->vc,e->n_layers*sizeof *e->vc))return KV_TRANSFER_ERR_ALIAS;
    KvTransferView v;memset(&v,0,sizeof v);
    KvLayerLayout* l=&v.layout;
    l->version=KV_LAYER_LAYOUT_VERSION;l->n_heads=(uint16_t)e->n_heads;
    l->n_kv=(uint16_t)e->n_kv;l->head_dim=(uint16_t)e->head_dim;v.valid_len=valid;
    uint64_t k=e->kc[layer],value=e->vc[layer],kn=0,vn=0;
    if(e->full_mask>>layer&1u) {
        if(carry || part>1)return KV_BLOCK_ERR_ARG;
        v.layer_kind=KV_LAYER_FULL;
        uint64_t split=e->tq?e->tq_split:e->kv_split;
        uint32_t capacity=e->tq?8192:e->max_seq/2;
        if(!capacity || (!e->tq && e->max_seq%2) || (part && !split) ||
           (uint64_t)part*capacity+valid>e->ctx_limit || valid>capacity)
            return KV_BLOCK_ERR_SPAN;
        if(part && (k>UINT64_MAX-split || value>UINT64_MAX-split))return KV_BLOCK_ERR_OVERFLOW;
        k+=part?split:0;value+=part?split:0;v.capacity=capacity;
        if(e->tq) {
            if(e->head_dim!=256)return KV_BLOCK_ERR_UNSUPPORTED_LAYOUT;
            l->family=KV_LAYOUT_TQ4;l->kv_dtype=KV_DTYPE_TQ4;l->kv_format=KV_FORMAT_TQ_TABLE;
            l->tq_block_pos=capacity;l->tq_sides=2;l->tq_table_bytes=160;
            kn=vn=(uint64_t)e->n_kv*capacity*(e->head_dim/2+4);
            int rc=span(e,e->tq_tab,160,&v.table,&v.table_bytes);if(rc)return rc;
        } else {
            l->family=KV_LAYOUT_V_INT8;l->kv_dtype=KV_DTYPE_F16;l->kv_format=KV_FORMAT_V_INT8;
            kn=(uint64_t)e->n_kv*e->head_dim*capacity*2;
            vn=(uint64_t)e->n_kv*(e->head_dim+4)*capacity;
        }
    } else {
        if(part || valid>e->ctx_limit || e->conv_n>UINT32_MAX/12 || e->state_bytes>UINT32_MAX ||
           (carry && e->hidden>UINT32_MAX/4))return KV_BLOCK_ERR_BOUNDS;
        v.layer_kind=KV_LAYER_DELTANET;l->family=KV_LAYOUT_RECURRENT;
        l->kv_dtype=KV_DTYPE_F32;l->kv_format=KV_FORMAT_RECURRENT;
        l->conv_bytes=(uint32_t)e->conv_n*12;l->state_bytes=(uint32_t)e->state_bytes;
        l->carry_bytes=carry?e->hidden*4:0;
        int rc=span(e,k,l->conv_bytes,&v.conv,&v.conv_bytes);if(rc)return rc;
        rc=span(e,value,l->state_bytes,&v.state,&v.state_bytes);if(rc)return rc;
        rc=span(e,carry,l->carry_bytes,&v.carry,&v.carry_bytes);if(rc)return rc;
    }
    if(kn) { int rc=span(e,k,kn,&v.k,&v.k_bytes);if(rc)return rc; }
    if(vn) { int rc=span(e,value,vn,&v.v,&v.v_bytes);if(rc)return rc; }
    uint64_t body=0;
    int rc=kv_block_expected_body_len(l,v.layer_kind,valid,&body,NULL);if(rc)return rc;
    *out=v;
    return KV_BLOCK_OK;
}
