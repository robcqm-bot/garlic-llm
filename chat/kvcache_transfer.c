#include "kvcache_transfer.h"
#include <string.h>

typedef struct { uint8_t* p; size_t n; } Span;
typedef struct {
    Span spans[6];
    size_t body, k_rows, k_unit, v_unit, scales, k_data, v_data;
} Shape;

static int overlaps(const void* a, size_t an, const void* b, size_t bn) {
    uintptr_t x=(uintptr_t)a, y=(uintptr_t)b;
    if (!an || !bn) return 0;
    return x<=y ? y-x<an : x-y<bn;
}
static size_t aligned(size_t n) { return (n+255u)&~(size_t)255u; }
static int zero(const uint8_t* p, size_t n) {
    for (size_t i=0;i<n;i++) if(p[i]) return 0;
    return 1;
}
static int shape(const KvTransferView* v, Shape* s) {
    if (!v) return KV_BLOCK_ERR_ARG;
    memset(s,0,sizeof *s);
    uint64_t total=0;
    int rc=kv_block_expected_body_len(&v->layout,v->layer_kind,v->valid_len,&total,NULL);
    if (rc) return rc;
    if (total>SIZE_MAX) return KV_BLOCK_ERR_OVERFLOW;
    s->body=(size_t)total;
    s->spans[0]=(Span){v->k,v->k_bytes}; s->spans[1]=(Span){v->v,v->v_bytes};
    s->spans[2]=(Span){v->table,v->table_bytes}; s->spans[3]=(Span){v->conv,v->conv_bytes};
    s->spans[4]=(Span){v->state,v->state_bytes}; s->spans[5]=(Span){v->carry,v->carry_bytes};
    uint64_t need[6]={0};
    if (v->layout.family==KV_LAYOUT_RECURRENT) {
        if (v->capacity) return KV_BLOCK_ERR_SPAN;
        need[3]=v->layout.conv_bytes;need[4]=v->layout.state_bytes;need[5]=v->layout.carry_bytes;
    } else {
        if (!v->capacity || v->valid_len>v->capacity) return KV_BLOCK_ERR_SPAN;
        uint64_t heads=v->layout.n_kv, dim=v->layout.head_dim, positions=v->capacity;
        if (v->layout.family==KV_LAYOUT_TQ4) {
            // native attn_tq.h packs eight nibbles per 32-bit word.
            if (dim!=256 || v->layout.tq_sides!=2 || positions!=v->layout.tq_block_pos)
                return KV_BLOCK_ERR_UNSUPPORTED_LAYOUT;
            s->k_rows=(size_t)(heads*dim/8);s->k_unit=4;s->v_unit=(size_t)(heads*dim/2);
            need[2]=160;
        } else {
            s->k_rows=(size_t)(heads*dim);s->k_unit=2;
            s->v_unit=(size_t)(heads*dim*(v->layout.family==KV_LAYOUT_DENSE?2:1));
        }
        if ((uint64_t)s->k_rows>SIZE_MAX/s->k_unit ||
            (uint64_t)s->k_rows*s->k_unit>SIZE_MAX/positions ||
            (uint64_t)s->v_unit>SIZE_MAX/positions) return KV_BLOCK_ERR_OVERFLOW;
        uint64_t kd=(uint64_t)s->k_rows*s->k_unit*positions;
        uint64_t vd=(uint64_t)s->v_unit*positions;
        uint64_t scales=heads*positions*4;
        if (kd>SIZE_MAX || vd>SIZE_MAX || scales>SIZE_MAX) return KV_BLOCK_ERR_OVERFLOW;
        s->k_data=(size_t)kd;s->v_data=(size_t)vd;s->scales=(size_t)scales;
        need[0]=kd+(v->layout.family==KV_LAYOUT_TQ4?scales:0);
        need[1]=vd+(v->layout.family==KV_LAYOUT_DENSE?0:scales);
        if (need[0]<kd || need[1]<vd) return KV_BLOCK_ERR_OVERFLOW;
    }
    for (unsigned i=0;i<6;i++) {
        if (need[i]>SIZE_MAX) return KV_BLOCK_ERR_OVERFLOW;
        if (s->spans[i].n!=(size_t)need[i] || (need[i]&&!s->spans[i].p)) return KV_BLOCK_ERR_BODY_LEN;
        if (need[i] && (uintptr_t)s->spans[i].p>UINTPTR_MAX-(size_t)need[i]) return KV_BLOCK_ERR_OVERFLOW;
        if (overlaps(v,sizeof *v,s->spans[i].p,s->spans[i].n)) return KV_TRANSFER_ERR_ALIAS;
        for (unsigned j=0;j<i;j++) if(overlaps(s->spans[i].p,s->spans[i].n,s->spans[j].p,s->spans[j].n))
            return KV_TRANSFER_ERR_ALIAS;
    }
    return KV_BLOCK_OK;
}
static int alias(const KvTransferView* v, const Shape* s, const void* p, size_t n) {
    if (n && (!p || (uintptr_t)p>UINTPTR_MAX-n)) return KV_BLOCK_ERR_ARG;
    if (overlaps(v,sizeof *v,p,n)) return KV_TRANSFER_ERR_ALIAS;
    for(unsigned i=0;i<6;i++) if(overlaps(s->spans[i].p,s->spans[i].n,p,n)) return KV_TRANSFER_ERR_ALIAS;
    return KV_BLOCK_OK;
}

static void transfer(const KvTransferView* v, const Shape* s, uint8_t* body, int restore) {
    if(v->layout.family==KV_LAYOUT_RECURRENT) {
        size_t off=0;
        for(unsigned i=3;i<6;i++) {
            size_t n=s->spans[i].n;
            if(n) {
                if(restore)memcpy(s->spans[i].p,body+off,n);
                else memcpy(body+off,s->spans[i].p,n);
            }
            off+=aligned(n);
        }
        return;
    }
    size_t valid=v->valid_len, capacity=v->capacity, off=0;
    int tq=v->layout.family==KV_LAYOUT_TQ4;
    if(tq) { if(!restore)memcpy(body,v->table,160);off=160; }
    size_t stride=tq?capacity:valid;
    for(size_t row=0;row<s->k_rows;row++) {
        size_t n=valid*s->k_unit;
        if(restore)memcpy(v->k+row*capacity*s->k_unit,body+off+row*stride*s->k_unit,n);
        else memcpy(body+off+row*stride*s->k_unit,v->k+row*capacity*s->k_unit,n);
    }
    off+=s->k_rows*stride*s->k_unit;
    if(tq) {
        for(size_t head=0;head<v->layout.n_kv;head++) {
            if(restore)memcpy(v->k+s->k_data+head*capacity*4,body+off+head*capacity*4,valid*4);
            else memcpy(body+off+head*capacity*4,v->k+s->k_data+head*capacity*4,valid*4);
        }
        off+=s->scales;
    }
    if(restore)memcpy(v->v,body+off,valid*s->v_unit);
    else memcpy(body+off,v->v,valid*s->v_unit);
    off+=stride*s->v_unit;
    if(v->layout.family!=KV_LAYOUT_DENSE) {
        size_t n=valid*v->layout.n_kv*4;
        if(restore)memcpy(v->v+s->v_data,body+off,n);
        else memcpy(body+off,v->v+s->v_data,n);
    }
}
static int canonical(const KvTransferView* v, const Shape* s, const uint8_t* body) {
    if(v->layout.family==KV_LAYOUT_RECURRENT) {
        size_t off=0;
        for(unsigned i=3;i<6;i++) {
            size_t n=s->spans[i].n;
            if(!zero(body+off+n,aligned(n)-n))return KV_TRANSFER_ERR_PADDING;
            off+=aligned(n);
        }
    } else if(v->layout.family==KV_LAYOUT_TQ4) {
        if(memcmp(body,v->table,160))return KV_BLOCK_ERR_COMPAT_MISMATCH;
        size_t cap=v->capacity,valid=v->valid_len,tail=cap-valid,off=160;
        for(size_t row=0;row<s->k_rows;row++)
            if(!zero(body+off+(row*cap+valid)*4,tail*4))return KV_TRANSFER_ERR_PADDING;
        off+=s->k_data;
        for(size_t head=0;head<v->layout.n_kv;head++)
            if(!zero(body+off+(head*cap+valid)*4,tail*4))return KV_TRANSFER_ERR_PADDING;
        off+=s->scales;
        if(!zero(body+off+valid*s->v_unit,tail*s->v_unit))return KV_TRANSFER_ERR_PADDING;
        off+=s->v_data;
        if(!zero(body+off+valid*v->layout.n_kv*4,tail*v->layout.n_kv*4))return KV_TRANSFER_ERR_PADDING;
    }
    return KV_BLOCK_OK;
}
int kv_transfer_capture(const KvTransferView* v, uint8_t* out, size_t cap,
                         size_t* out_len, uint8_t digest[SHA256_DIGEST]) {
    Shape s;
    int rc=shape(v,&s);
    if(rc)return rc;
    if(!out || !out_len || !digest)return KV_BLOCK_ERR_ARG;
    if(cap<s.body)return KV_BLOCK_ERR_CAP;
    if((rc=alias(v,&s,out,s.body)) || (rc=alias(v,&s,out_len,sizeof *out_len)) ||
       (rc=alias(v,&s,digest,SHA256_DIGEST)))return rc;
    if(overlaps(out,s.body,out_len,sizeof *out_len) || overlaps(out,s.body,digest,SHA256_DIGEST) ||
       overlaps(out_len,sizeof *out_len,digest,SHA256_DIGEST))return KV_TRANSFER_ERR_ALIAS;
    memset(out,0,s.body);transfer(v,&s,out,0);
    sha256(out,s.body,digest);*out_len=s.body;
    return KV_BLOCK_OK;
}
int kv_transfer_restore(const KvTransferView* v, const uint8_t* body, size_t len,
                         const uint8_t expected[SHA256_DIGEST]) {
    Shape s;
    int rc=shape(v,&s);
    if(rc)return rc;
    if(!body || !expected)return KV_BLOCK_ERR_ARG;
    if(len!=s.body)return KV_BLOCK_ERR_BODY_LEN;
    if((rc=alias(v,&s,body,len)) || (rc=alias(v,&s,expected,SHA256_DIGEST)))return rc;
    uint8_t actual[SHA256_DIGEST];sha256(body,len,actual);
    if(memcmp(actual,expected,SHA256_DIGEST))return KV_BLOCK_ERR_BODY_CHECKSUM;
    if((rc=canonical(v,&s,body)))return rc;
    // no fallible operation remains after the first destination write.
    for(unsigned i=0;i<2;i++)if(s.spans[i].n)memset(s.spans[i].p,0,s.spans[i].n);
    transfer(v,&s,(uint8_t*)body,1);
    return KV_BLOCK_OK;
}
