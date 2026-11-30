// ---- the LoRA adapters (P1-01, PR-03 + PR-04) ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
// The pair (.lora.json + .lora.bin) is copied to /data like the API key. At start-up every manifest is checked
// against the loaded model and the valid ones are staged into the adapters' arena: one block of Garlic carved once
// (the engine's bump cannot free, and unloading an adapter must return its bytes -- the backlog's 100 cycles).
// Activation publishes one adapter for the next generation (POST /v1/lora/activate; the job runs on the main
// loop, which is the frontier); a generation that began with one keeps it to the end, through the registry's
// refcount. The budget is Calculado (docs/design/P1-01-lora-activacion.md); the real ceiling is Medido on
// hardware only.
#ifdef GARLIC_4B
#define LORA_DEFAULT_MIB 64u
#else
#define LORA_DEFAULT_MIB 16u
#endif

static LoraRegistry lora_reg;
static LoraArena lora_arena;
static LoraView lora_view;          // the engine's tensors as the plan builder sees them (built once)
static OrbisPthreadMutex lora_mu;   // the server thread reads the registry for GET /v1/lora while the main loop mutates it

static void* lora_alloc(void* user, uint64_t bytes) {
    (void)user;
    return lora_arena_alloc(&lora_arena, bytes);
}

static void lora_free(void* user, void* p, uint64_t bytes) {
    (void)user;
    (void)bytes;
    lora_arena_free(&lora_arena, p);
}

// what the loaded model is, against which every manifest is checked (the fingerprint must match field by field)
static void lora_model_info(LoraModelInfo* mi) {
    snprintf(mi->arch, sizeof(mi->arch), "%s", eng.qwen35 ? "PMQ5" : "PMDL");
    mi->layers = eng.n_layers;
    mi->hidden = eng.hidden;
    mi->inter = eng.inter;
    mi->heads = eng.n_heads;
    mi->kv_heads = eng.n_kv;
    mi->head_dim = eng.head_dim;
    mi->vocab = eng.vocab;
    mi->rope_dim = eng.rope_dim;
}

// the plan builder's view of the engine's real tensors: for each matrix class, the first instance anywhere (for
// the shape) and the offset the class takes inside each kind of layer's block -- the two kinds do not agree
// (wgu/wdown sit at different places in a full-attention layer than in a DeltaNet one), so the plan binds per
// layer kind. A class the loaded model lacks (wqkv/w_in on the 4B) is UINT32_MAX: activating an adapter that
// targets it refuses.
static void lora_view_build(void) {
    LoraView* v = &lora_view;
    memset(v, 0, sizeof(*v));
    v->layers = eng.n_layers;
    v->layer_base = eng.layer_base;
    v->full_mask = eng.full_mask;
    static const uint8_t in_full[6] = {6, 7, 5, 0, 4, 0};    // wgu, wdown, wo, -, wqkv, - (0: not in this kind)
    static const uint8_t in_delta[6] = {8, 9, 0, 7, 0, 2};   // wgu, wdown, -, wout, -, w_in
    int first_full = -1, first_delta = -1;
    for (uint32_t i = 0; i < eng.n_layers && (first_full < 0 || first_delta < 0); i++) {
        if (first_full < 0 && (eng.full_mask >> i & 1)) first_full = (int)i;
        if (first_delta < 0 && !(eng.full_mask >> i & 1)) first_delta = (int)i;
    }
    for (int c = 0; c < 6; c++) {
        v->off_full[c] = in_full[c];
        v->off_delta[c] = in_delta[c];
        int layer = (c == 2 || c == 4) ? first_full : (c == 3 || c == 5) ? first_delta
                                            : first_full >= 0 ? first_full : first_delta;   // wgu/wdown live in both
        uint8_t off = 0;
        if (layer >= 0) off = ((eng.full_mask >> layer) & 1) ? in_full[c] : in_delta[c];
        if (off == 0) {
            v->idx[c] = UINT32_MAX;
            continue;
        }
        v->idx[c] = eng.layer_base[layer] + off;
        v->rows[c] = eng.t[v->idx[c]].rows;
        v->cols[c] = eng.t[v->idx[c]].cols;
    }
}

#include "lora_files.inc"   // path validation before any filesystem access

static void lora_config(void) {
    // Production and the opt-in probe have independent configuration and lifecycles.
    FILE* flag=fopen("/data/garlic_lora_validate.txt","rb");
    int validation=flag && fgetc(flag)=='1' && fgetc(flag)==EOF;
    if(flag) fclose(flag);
    uint32_t budget=0;
    FILE* profile=fopen("/data/garlic_lora_arena_mib.txt","rb");
    if(profile) {
        char text[33];size_t n=fread(text,1,sizeof(text),profile);int read_error=ferror(profile);
        int close_error=fclose(profile);
        if(read_error || close_error || lora_profile_parse(text,n,LORA_DEFAULT_MIB,&budget))
            say("lora: invalid/unreadable arena profile; LoRA disabled");
    } else {
        if(errno!=ENOENT)
            say("lora: arena profile cannot be read; LoRA disabled");
        else lora_profile_parse(NULL,0,LORA_DEFAULT_MIB,&budget);
    }
    if(validation) budget=16u<<20;
    scePthreadMutexInit(&lora_mu, NULL, "garlic_lora");
    lora_registry_init(&lora_reg, budget, lora_alloc, lora_free, NULL);
    lora_view_build();
    if(!budget && !validation) { say("lora: disabled by arena profile"); return; }
    void* base = budget ? engine_alloc(&eng, budget) : NULL;
    if (base) {
        lora_arena_init(&lora_arena, base, budget);
        say("lora: arena reserved %u MiB; validation=%d",budget>>20,validation);
    }
    else {
        lora_reg.budget=0; // the API reports actual staging capacity, with policy_budget kept separately
        say("lora: Garlic had no %u MiB left for the arena; no adapter can be staged",budget>>20);
    }
    if(!base && !validation) return;
    DIR* d = opendir("/data");
    if (!d) {
        if(validation) show_error("LoRA validation cannot scan /data.");
        say("lora: /data does not scan; no adapters");
        return;
    }
    struct dirent* de;
    while ((de = readdir(d))) {
        size_t len = strlen(de->d_name);
        if (len <= 10 || strcmp(de->d_name + len - 10, ".lora.json")) continue;   // (the manifest of the pair)
        if(validation && strcmp(de->d_name,"chart-qa-real.lora.json")) continue;
        char base_name[256];
        snprintf(base_name, sizeof(base_name), "%.*s", (int)(len - 10), de->d_name);
        const LoraEntry* e = lora_stage_pair(base_name);
        telemetry_add(&api_tel, e ? "lora_loaded" : "lora_refused", 1);
        if (e)
            say("lora: %s ready, %u of %u MiB of the arena reserved", base_name, (unsigned)(e->reserved >> 20),
                (unsigned)(budget >> 20));
        else
            say("lora: %s refused: %s", base_name, lora_reg.error);
    }
    closedir(d);
    if(validation) {
        char reason[LORA_REASON];
        if(lora_activate(&lora_reg,"chart-qa-real",&lora_view,reason,sizeof(reason)))
            show_error(reason);
        else {
            const LoraPlan* plan=lora_generation_begin(&lora_reg);
            // show_error never returns or submits engine work; an in-flight GPU may still own these buffers.
            int result=engine_lora_selftest(&eng,plan);
            if(result) show_error(result==-2 ? eng.error : "LoRA GPU validation failed; see log before retrying.");
            lora_generation_end(&lora_reg);
            lora_deactivate(&lora_reg,reason,sizeof(reason));
        }
    }
}

// GET /v1/lora (api.c serves it on the server thread): the registry's state as one JSON object. The same deal as
// /v1/stats: the server thread reads while the main loop mutates, so every read goes through lora_mu.
void api_lora_json(Sb* out) {
    scePthreadMutexLock(&lora_mu);
    lora_registry_json(out, &lora_reg, lora_arena.high_water);
    scePthreadMutexUnlock(&lora_mu);
}

// The /v1/lora control jobs (api.c queues them; the main loop runs them between generations, which is exactly the
// frontier the swap is allowed at). The reply goes straight to the connection, then api_done releases it.
static void lora_run_job(ApiJob* job) {
    char reason[LORA_REASON] = "";
    int ok = 0;
    scePthreadMutexLock(&lora_mu);
    uint32_t freed0 = lora_reg.freed;
    if (job->kind == 1) {
        // no kernels, no activation: an adapter that silently applied nothing would be a lie (the base matvecs
        // would run alone while /v1/lora claimed it was active)
        if (!eng.k_lora_mv || !eng.k_lora_mvr)
            snprintf(reason, sizeof(reason), "%s", "this kernels.bin has no LoRA kernels: regenerate the assets");
        else {
            const LoraEntry* staged = NULL;
            for (int i = 0; i < lora_reg.n && !staged; i++)
                if (lora_reg.entry[i].state != LORA_ABSENT && !strcmp(lora_reg.entry[i].manifest.name, job->lora_name))
                    staged = &lora_reg.entry[i];
            if (!staged) staged = lora_stage_pair(job->lora_name);   // (installed while running: stage it now)
            if (staged)
                ok = lora_activate(&lora_reg, job->lora_name, &lora_view, reason, sizeof(reason)) == 0;
            else
                snprintf(reason, sizeof(reason), "%s", lora_reg.error);
        }
        telemetry_add(&api_tel, ok ? "lora_activated" : "lora_refused", 1);
    } else {
        ok = lora_deactivate(&lora_reg, reason, sizeof(reason)) == 0;
        telemetry_add(&api_tel, ok ? "lora_retired" : "lora_refused", 1);
    }
    if (lora_reg.freed != freed0) telemetry_add(&api_tel, "lora_freed", lora_reg.freed - freed0);
    scePthreadMutexUnlock(&lora_mu);
    Sb body;
    sb_init(&body);
    if (ok) {
        const char* nm = lora_reg.active ? lora_reg.active->manifest.name : "";
        sb_str(&body, "{\"ok\":true,\"active\":");
        if (nm[0]) sb_json_str(&body, nm, strlen(nm));
        else sb_str(&body, "null");
        sb_str(&body, "}");
    } else {
        sb_str(&body, "{\"ok\":false,\"error\":");
        sb_json_str(&body, reason, strlen(reason));
        sb_str(&body, "}");
    }
    api_release_busy(job);
    api_reply_control(job->fd, ok, &body);
    sb_free(&body);
}

