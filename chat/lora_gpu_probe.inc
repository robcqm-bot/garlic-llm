// Opt-in hardware validation uses the production dispatch wrapper, with scratch that never touches model state.
// The host harness substitutes dispatch/submit only; its PASS is not a GPU result.
int engine_lora_selftest(Engine* e, const LoraPlan* plan) {
    const LoraPlan* previous=e->lora;
    uint64_t mark=e->next, values=0;
    unsigned cases=0;
    double max_abs=0, gpu_seconds=0;
    int result=-1;
    float* reference=NULL;
    if(!plan || !plan->layers || plan->layers>LORA_MAX_LAYERS || !e->k_lora_mv || !e->k_lora_mvr) goto done;
    e->lora=plan;
    for(uint32_t layer=0;layer<plan->layers;layer++) for(int c=0;c<LORA_PLAN_SLOTS;c++) {
        const LoraPlanSlot* slot=&plan->slot[layer][c];
        if(slot->off==UINT32_MAX) continue;
        uint32_t cols=slot->d_in;
        if(!cols || cols>1u<<20 || !slot->y1 || slot->y1>1u<<20) goto done;
        uint32_t stride=slot->y1+8;
        float* x=(float*)(uintptr_t)gpu_alloc(e,3ull*cols*sizeof(float));
        float* y=(float*)(uintptr_t)gpu_alloc(e,3ull*stride*sizeof(float));
        reference=malloc(3ull*stride*sizeof(float));
        if(!x || !y || !reference) goto done;
        for(unsigned mode=0;mode<2;mode++) {
            uint32_t rows=mode ? 3 : 1;
            for(uint32_t t=0;t<rows;t++) {
                for(uint32_t j=0;j<cols;j++) x[t*cols+j]=((int)((j+5*t)%17)-8)/8.0f;
                for(uint32_t j=0;j<stride;j++) y[t*stride+j]=reference[t*stride+j]=((int)(j%13)-6)/16.0f;
                lora_delta_ref(plan,layer,slot->tidx,x+t*cols,reference+t*stride);
            }
            __asm__ volatile("sfence" ::: "memory");
            begin(e);
            lora_delta(e,layer,slot->tidx,(uint64_t)(uintptr_t)x,(uint64_t)(uintptr_t)y,stride,rows);
            // A timeout does not prove the GPU stopped: keep scratch and caller-owned factors pinned.
            if(submit(e)) { result=-2; goto done; }
            gpu_seconds+=e->last_gpu_seconds;
            for(uint32_t j=0;j<rows*stride;j++) {
                double error=fabs((double)y[j]-reference[j]);
                float baseline=((int)((j%stride)%13)-6)/16.0f;
                double tolerance=j%stride>=slot->y1 ? 0 : 1e-7+2e-4*fabs(reference[j]-baseline);
                if(!isfinite(y[j]) || !isfinite(reference[j]) || error>tolerance) {
                    say("lora GPU validation: FAIL layer=%u class=%d rows=%u index=%u got=%.9g expected=%.9g",
                        layer,c,rows,j,(double)y[j],(double)reference[j]);
                    goto done;
                }
                if(error>max_abs) max_abs=error;
            }
            values+=(uint64_t)rows*slot->y1; cases++;
        }
        free(reference); reference=NULL;
        e->next=mark;
    }
    if(!cases) goto done;
    say("lora GPU validation: PASS cases=%u values=%llu max_abs=%.9g gpu_ms=%.6f",
        cases,(unsigned long long)values,max_abs,gpu_seconds*1e3);
    result=0;
done:
    free(reference);
    if(result!=-2) e->next=mark;
    e->lora=previous;
    if(result) say("lora GPU validation: incomplete or failed; no LoRA generation authorized");
    return result;
}
