// Request-boundary diagnostic only: initialise one otherwise-zero recurrent state, then clear it before prefill.
static void probe_state(float* state, uint64_t count) {
    for (uint64_t j = 0; j < count; j++) state[j] = ((int)(j * 13 % 257) - 128) / 65536.0f;
}
static uint64_t probe_diff(const float* a, const float* b, uint64_t count, double* maximum) {
    uint64_t bad = 0; *maximum = 0;
    for (uint64_t j = 0; j < count; j++) {
        if (!isfinite(a[j]) || !isfinite(b[j])) return UINT64_MAX;
        if (memcmp(a+j,b+j,sizeof(float))) bad++;
        double d=fabs((double)a[j]-b[j]); if(d>*maximum)*maximum=d;
    }
    return bad;
}
static int spec_ops_probe(Engine* e) {
    uint32_t layer=0;
    while(layer<e->n_layers && (e->full_mask>>layer&1))layer++;
    if(layer==e->n_layers)return -1;
    uint32_t b=e->layer_base[layer],ld=e->t[b+2].rows,vd=e->n_vh*e->dv;
    if(vd>3*e->hidden || e->conv_n>3*e->hidden || (uint64_t)3*ld>(uint64_t)SPEC_ROWS*2*e->hidden)return -1;
    float* state=(float*)(uintptr_t)e->vc[layer];
    float* x=(float*)(uintptr_t)e->pf_a;
    float* out=(float*)(uintptr_t)e->pf_h;
    float* saved=(float*)(uintptr_t)g_spec.L;
    float* reference=malloc((size_t)3*e->hidden*4);
    FILE* f=fopen("/data/garlic_mtp_ops_probe.jsonl.tmp","wb");
    int rc=-1;
    if(!reference || !f)goto done;
    fprintf(f,"{\"kind\":\"target_operation_parity\",\"layer\":%u}\n",layer);
    for(uint32_t r=0;r<3;r++)for(uint32_t j=0;j<ld;j++)
        x[(uint64_t)r*ld+j]=((int)((j*17u+r*11u)%97u)-48)/64.0f;
    memcpy((void*)(uintptr_t)g_spec.X,x,(size_t)3*ld*4);
    uint32_t cn=(uint32_t)e->conv_n;
    float* cs=(float*)(uintptr_t)e->kc[layer];
    for(int shared=0;shared<2;shared++) {
        memcpy(x,(void*)(uintptr_t)g_spec.X,(size_t)3*ld*4);
        probe_state(cs,(uint64_t)3*cn);
        __asm__ volatile("sfence" ::: "memory");begin(e);
        if(shared)spec_conv_single(e,e->pf_a,W(e,b+3),e->kc[layer],ld);
        else dispatch(e,e->k_conv,args(e,"pppu",e->pf_a,W(e,b+3),e->kc[layer],cn),(cn+255)/256,256);
        dispatch(e,e->k_copy,args(e,"ppu",e->kc[layer],g_spec.L,3*cn),(3*cn+255)/256,256);
        if(submit(e))goto done;
        memcpy(reference,x,(size_t)cn*4);
        for(uint32_t n=1;n<=3;n+=2) {
            memcpy(x,(void*)(uintptr_t)g_spec.X,(size_t)3*ld*4);probe_state(cs,(uint64_t)3*cn);
            __asm__ volatile("sfence" ::: "memory");begin(e);
            dispatch(e,g_spec.k_convv,args(e,"pppuuup",e->pf_a,W(e,b+3),e->kc[layer],cn,ld,n,g_spec.raw),(cn+255)/256,256);
            dispatch(e,g_spec.k_commit,args(e,"ppup",e->kc[layer],g_spec.raw,cn,g_spec.st+ST_ONE*4),(cn+255)/256,256);
            if(submit(e))goto done;
            double od,sd;uint64_t ob=probe_diff(x,reference,cn,&od),sb=probe_diff(cs,saved,(uint64_t)3*cn,&sd);
            if(ob==UINT64_MAX || sb==UINT64_MAX)goto done;
            fprintf(f,"{\"op\":\"conv\",\"shared\":%d,\"rows\":%u,\"output_mismatches\":%llu,\"state_mismatches\":%llu,\"output_max_abs\":%.9g,\"state_max_abs\":%.9g}\n",
                    shared,n,(unsigned long long)ob,(unsigned long long)sb,od,sd);
        }
    }
    memset(cs,0,(size_t)3*cn*4);memcpy(x,(void*)(uintptr_t)g_spec.X,(size_t)3*ld*4);
    for(int shared=0;shared<2;shared++) {
        probe_state(state,e->state_bytes/4);
        __asm__ volatile("sfence" ::: "memory");
        begin(e);
        if(shared)dispatch(e,g_spec.k_deltav,
            args(e,"ppppppuufuupu",e->pf_a,W(e,b+4),W(e,b+5),e->vc[layer],W(e,b+6),e->pf_h,
                 e->n_kh,e->n_vh,(double)e->eps,ld,1u,(uint64_t)0,1u),e->n_vh,256);
        else dispatch(e,e->k_delta,args(e,"ppppppuuf",e->pf_a,W(e,b+4),W(e,b+5),e->vc[layer],W(e,b+6),
                      e->pf_h,e->n_kh,e->n_vh,(double)e->eps),e->n_vh,256);
        dispatch(e,e->k_copy,args(e,"ppu",e->vc[layer],g_spec.L,(uint32_t)(e->state_bytes/4)),(uint32_t)(e->state_bytes/4/256),256);
        if(submit(e))goto done;
        memcpy(reference,out,(size_t)vd*4);
        for(uint32_t n=1;n<=3;n+=2) {
            probe_state(state,e->state_bytes/4);
            *(uint32_t*)(uintptr_t)(g_spec.st+ST_COMMIT*4)=1;
            __asm__ volatile("sfence" ::: "memory");
            begin(e);
            dispatch(e,g_spec.k_deltav,args(e,"ppppppuufuupu",e->pf_a,W(e,b+4),W(e,b+5),e->vc[layer],W(e,b+6),
                     e->pf_h,e->n_kh,e->n_vh,(double)e->eps,ld,n,(uint64_t)0,0u),e->n_vh,256);
            dispatch(e,g_spec.k_deltav,args(e,"ppppppuufuupu",e->pf_a,W(e,b+4),W(e,b+5),e->vc[layer],W(e,b+6),
                     (uint64_t)0,e->n_kh,e->n_vh,(double)e->eps,ld,n,g_spec.st+ST_COMMIT*4,1u),e->n_vh,256);
            if(submit(e))goto done;
            double od,sd;uint64_t ob=probe_diff(out,reference,vd,&od),sb=probe_diff(state,saved,e->state_bytes/4,&sd);
            if(ob==UINT64_MAX || sb==UINT64_MAX)goto done;
            fprintf(f,"{\"op\":\"delta\",\"shared\":%d,\"rows\":%u,\"output_mismatches\":%llu,\"state_mismatches\":%llu,\"output_max_abs\":%.9g,\"state_max_abs\":%.9g}\n",
                    shared,n,(unsigned long long)ob,(unsigned long long)sb,od,sd);
        }
    }
    memset(state,0,e->state_bytes);
    // Compare fused accumulation against normal's separate product and add with identical SWAR kernels.
    uint32_t idx=b+7,H=e->hidden,cols=e->t[idx].cols;
    if(cols!=vd || e->t[idx].rows!=H)goto done;
    for(uint32_t j=0;j<3*cols;j++)out[j]=((int)(j*19u%101u)-50)/64.0f;
    for(uint32_t j=0;j<3*H;j++)((float*)(uintptr_t)e->pf_x)[j]=((int)(j%43u)-21)/8.0f;
    __asm__ volatile("sfence" ::: "memory");
    e->swar_reference=1;begin(e);
    swar_mm(e,idx,e->pf_h,g_spec.L,3,0,0);
    dispatch(e,e->k_add,args(e,"ppu",e->pf_x,g_spec.L,3*H),(3*H+255)/256,256);
    if(submit(e))goto done;
    memcpy(reference,(void*)(uintptr_t)e->pf_x,(size_t)3*H*4);
    for(int separate=0;separate<2;separate++) {
        e->swar_reference=2;
        for(uint32_t j=0;j<3*H;j++)((float*)(uintptr_t)e->pf_x)[j]=((int)(j%43u)-21)/8.0f;
        __asm__ volatile("sfence" ::: "memory");begin(e);
        if(separate)target_mmr(e,idx,e->pf_h,e->pf_x,3,1);
        else swar_mm(e,idx,e->pf_h,e->pf_x,3,1,0);
        if(submit(e))goto done;
        double d;uint64_t bad=probe_diff((float*)(uintptr_t)e->pf_x,reference,3*H,&d);
        if(bad==UINT64_MAX)goto done;
        fprintf(f,"{\"op\":\"residual\",\"separate\":%d,\"mismatches\":%llu,\"max_abs\":%.9g}\n",separate,(unsigned long long)bad,d);
    }
    fprintf(f,"{\"complete\":true}\n");rc=0;
done:
    e->swar_reference=0;free(reference);
    if(!e->gpu_pending) {memset(state,0,e->state_bytes);memset((void*)(uintptr_t)e->kc[layer],0,e->conv_n*12);}
    if(f && fclose(f))rc=-1;
    if(!rc && rename("/data/garlic_mtp_ops_probe.jsonl.tmp","/data/garlic_mtp_ops_probe.jsonl"))rc=-1;
    if(rc && !e->gpu_pending)fail(e,"operation parity probe failed; partial report retained");
    return rc;
}
