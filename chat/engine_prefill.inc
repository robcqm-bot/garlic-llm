// The same operations as n calls of step(), layer by layer for all the tokens: each matrix is read and unpacked once
// for up to 32 tokens (matrix x matrix), each DeltaNet state is loaded and stored once per batch, and the attention
// runs token by token over the cache with the decode kernels. Residual adds are folded into the products.

// Y (+)= W X for n rows of X (q4i or q3i), with the kernel mm_tune found fastest for this shape (else the plain one).
static void mm_with(Engine* e, const GpuKernel* k, uint32_t r, uint32_t idx, uint64_t X, uint64_t Y, uint32_t n,
                    uint32_t accumulate) {
    const Tensor* t = &e->t[idx];
    uint64_t w = W(e, idx);
    dispatch(e, k, args(e, "ppppuuuu", w, w + t->scales, X, Y, t->cols, t->rows, n, accumulate),
             t->rows / 64 * ((n + r - 1) / r), 256);
}

static void mmr(Engine* e, uint32_t idx, uint64_t X, uint64_t Y, uint32_t n, uint32_t accumulate) {
    const Tensor* t = &e->t[idx];
    if (t->fmt == 6 || t->fmt == 8) {
        swar_mm(e, idx, X, Y, n, accumulate, 0);
        return;
    }
    for (int i = 0; i < e->pf_nmm; i++)
        if (e->pf_mm[i].fmt == t->fmt && e->pf_mm[i].rows == t->rows && e->pf_mm[i].cols == t->cols) {
            int s = n <= 16;
            mm_with(e, e->pf_mm[i].k[s], e->pf_mm[i].r[s], idx, X, Y, n, accumulate);
            return;
        }
    mm_with(e, t->fmt == 5 ? e->k_mm3r : e->k_mm4r, 16, idx, X, Y, n, accumulate);
}

// n (<= PF_ROWS) tokens at positions pos0.., their embedding rows at `stage` (the CPU put them there, cpu_embed) or
// dequantized from the table in GPU memory (the 4B: one embed dispatch per token, as step() does); with `sample`, the
// token after the last one is drawn as in step().
static void prefill(Engine* e, uint64_t stage, const uint32_t* tokens, uint32_t n, uint32_t pos0, int sample,
                    float inv_temp, uint32_t seed) {
    uint32_t H = e->hidden;
    if (e->cpu_embed) {
        dispatch(e, e->k_copy, args(e, "ppu", stage, e->pf_x, n * H), n * H / 256, 256);
    } else {
        uint64_t emb = W(e, 0);
        for (uint32_t r = 0; r < n; r++)
            dispatch(e, e->k_embed, args(e, "pppupu", emb, emb + e->t[0].scales, e->last, tokens[r],
                                         e->pf_x + (uint64_t)r * H * 4, H), 1, 256);
    }
#ifdef GARLIC_EXPERIMENTAL_LOOP
    uint32_t pass = 0;   // (layer_next, engine.c: the layers of a looped block run once per pass, each with its own state)
    for (uint32_t i = 0; i < e->n_layers; i = layer_next(e, i, &pass)) {
#else
    for (uint32_t i = 0; i < e->n_layers; i++) {
#endif
        uint32_t b = e->layer_base[i];
        int full = e->full_mask >> i & 1;
        uint32_t mlp = b + (full ? 6 : 8);
        uint64_t kc = e->kc[i], vc = e->vc[i];
#ifdef GARLIC_EXPERIMENTAL_LOOP
        if (pass) kc = e->loop_kc[(pass - 1) * e->n_layers + i], vc = e->loop_vc[(pass - 1) * e->n_layers + i];
        if ((pass || e->loop_euler) && i == e->loop_start && e->loop_snap)   // F0b: the n rows entering this extra pass (F0c: every pass)
            dispatch(e, e->k_copy, args(e, "ppu", e->pf_x, e->loop_snap, n * H), n * H / 256, 256);
#endif
        dispatch(e, e->k_rmsr, args(e, "pppuf", e->pf_x, W(e, b), e->pf_xn, H, (double)e->eps), n, 256);
        if (!full) {   // Gated DeltaNet: input projection, conv + delta rule over the tokens in order, out projection
            uint32_t ld = e->t[b + 2].rows;
            mmr(e, b + 2, e->pf_xn, e->pf_a, n, 0);
            lora_delta(e, i, b + 2, e->pf_xn, e->pf_a, ld, n);
            dispatch(e, e->k_convr, args(e, "pppuuu", e->pf_a, W(e, b + 3), kc, (uint32_t)e->conv_n, ld, n),
                     (uint32_t)(e->conv_n + 255) / 256, 256);
            dispatch(e, e->k_deltar,
                     args(e, "ppppppuufuu", e->pf_a, W(e, b + 4), W(e, b + 5), vc, W(e, b + 6), e->pf_h, e->n_kh,
                          e->n_vh, (double)e->eps, ld, n),
                     e->n_vh, 256);
            mmr(e, b + 7, e->pf_h, e->pf_x, n, 1);
            lora_delta(e, i, b + 7, e->pf_h, e->pf_x, H, n);
        } else {       // full attention: q | k | v | gate for all, then norms + RoPE + cache and attention per token
            uint32_t ld = e->t[b + 4].rows, nq = e->n_heads * e->head_dim, G = e->n_heads + 2 * e->n_kv;
            double sc = 1.0 / sqrt((double)e->head_dim);
            mmr(e, b + 4, e->pf_xn, e->pf_a, n, 0);
            lora_delta(e, i, b + 4, e->pf_xn, e->pf_a, ld, n);
            for (uint32_t r = 0; r < n; r++) {
                uint64_t q = e->pf_a + (uint64_t)r * ld * 4;
                if (e->tq)
                    dispatch(e, e->k_qk_tq,
                             args(e, "pppppppuuufp", q, W(e, b + 2), W(e, b + 3), e->rope, kc, vc, e->tq_tab, pos0 + r,
                                  e->n_heads, e->n_kv, (double)e->eps, e->tq_split),
                             G, 64);
                else
                    dispatch(e, e->k_qk,
                             args(e, "ppppppuuufp", q, W(e, b + 2), W(e, b + 3), e->rope, kc, vc, pos0 + r, e->n_heads,
                                  e->n_kv, (double)e->eps, e->kv_split),
                             G, 64);
            }
            for (uint32_t r = 0; r < n; r++) {   // token r sees positions up to its own (all written above)
                uint64_t q = e->pf_a + (uint64_t)r * ld * 4, out = e->pf_h + (uint64_t)r * nq * 4;
                uint32_t pos = pos0 + r, blocks = pos / ATT_BLOCK + 1;
                if (e->tq) {
                    dispatch(e, e->k_attn_tq,
                             args(e, "pppppuuufp", q, kc, vc, e->attn_part, e->tq_tab, pos, e->n_heads, e->n_kv, sc,
                                  e->tq_split),
                             blocks * e->n_kv, 256);
                    dispatch(e, e->k_comb_tq, args(e, "pppuu", e->attn_part, out, e->tq_tab, e->n_heads, blocks),
                             e->n_heads, 256);
                } else {
                    dispatch(e, e->k_attn,
                             args(e, "pppppuuufp", q, kc, vc, e->attn_part, out, pos, e->n_heads, e->n_kv, sc,
                                  e->kv_split),
                             blocks * e->n_kv, 256);
                    if (blocks > 1)
                        dispatch(e, e->k_attn_comb, args(e, "ppuu", e->attn_part, out, e->n_heads, blocks), e->n_heads,
                                 e->head_dim);
                }
            }
            uint64_t gate = e->pf_a + (uint64_t)(e->n_heads + 2 * e->n_kv) * e->head_dim * 4;
            dispatch(e, e->k_sigr, args(e, "ppuuu", e->pf_h, gate, nq, ld, n), (n * nq + 255) / 256, 256);
            mmr(e, b + 5, e->pf_h, e->pf_x, n, 1);
            lora_delta(e, i, b + 5, e->pf_h, e->pf_x, H, n);
        }
        dispatch(e, e->k_rmsr, args(e, "pppuf", e->pf_x, W(e, b + 1), e->pf_xn, H, (double)e->eps), n, 256);
        mmr(e, mlp, e->pf_xn, e->pf_a, n, 0);
        lora_delta(e, i, mlp, e->pf_xn, e->pf_a, e->t[mlp].rows, n);
        dispatch(e, e->k_silur, args(e, "ppuu", e->pf_a, e->pf_h, e->inter, n), (n * e->inter + 255) / 256, 256);
        mmr(e, mlp + 1, e->pf_h, e->pf_x, n, 1);
        lora_delta(e, i, mlp + 1, e->pf_h, e->pf_x, H, n);
#ifdef GARLIC_EXPERIMENTAL_LOOP
        if ((pass || e->loop_euler) && i == e->loop_end && e->loop_snap)   // F0b: x = x_in + alpha * (x - x_in), per row (F0c: every pass)
            dispatch(e, e->k_lerp, args(e, "ppfu", e->pf_x, e->loop_snap, (double)e->loop_alpha, n * H),
                     n * H / 256, 256);
#endif
    }
    if (sample) {   // as step(): the last token's final norm, the logits and the pick
        uint64_t xl = e->pf_x + (uint64_t)(n - 1) * H * 4;
        dispatch(e, e->k_rmsnorm, args(e, "pppuf", xl, W(e, 1), e->xn, H, (double)e->eps), 1, 256);
        matvec(e, e->head_idx, e->xn, e->logits);
        double min_gap = inv_temp > 0.0f ? 2.9957 / inv_temp : 0.0;
        dispatch(e, e->k_sample, args(e, "pufuppuf", e->logits, e->vocab, (double)inv_temp, seed, e->last, e->history, 0,
                                      min_gap),
                 1, 256);
    }
}

// submit = submit_go (the command buffer to the GPU) + submit_wait (until its end-of-pipe label); between the two the
// CPU may prepare the next submission's inputs (not the command buffer, which the GPU is reading).
static int submit_go(Engine* e) {
    eop(e, EV_CACHE_FLUSH_AND_INV_TS, (uint64_t)(uintptr_t)(e->stamps + 1), 3, 0);
    eop(e, EV_CACHE_FLUSH_AND_INV_TS | EOP_WB_INV_L1_L2, (uint64_t)(uintptr_t)e->label, 1, LABEL_DONE);
    while (e->ndw % 8) put(e, 0x80000000);
    if (e->ndw > e->dcb_cap || e->kargs_used > e->kargs_cap) {
        fail(e, "command buffer overflow (%u dwords, %u argument bytes)", e->ndw, e->kargs_used);
        return -1;
    }
    *e->label = 0;
    // Conservative, before the real submit: from here the submission's outcome is unknown. Only submit_wait
    // observing the label clears gpu_pending; a refusal here or a timeout there leaves it set (the GPU may have
    // started), and nothing may then be freed, recycled or run on the engine (review s058).
    e->gpu_pending = 1;
    __asm__ volatile("sfence" ::: "memory");   // the GPU must see the command buffer the CPU just wrote
    void* dcbs[1] = {e->dcb};
    uint32_t sizes[1] = {e->ndw * 4};
    int r = sceGnmSubmitCommandBuffers(1, dcbs, sizes, NULL, NULL);
    if (r) {
        fail(e, "sceGnmSubmitCommandBuffers -> 0x%08x", (unsigned)r);
        return -1;   // (ambiguous: the GPU may already be executing; gpu_pending stays set)
    }
    sceGnmSubmitDone();
    e->submit_tsc = sceKernelReadTsc();
    return 0;
}

static int submit_wait(Engine* e) {
    uint64_t t0 = e->submit_tsc;
    // Spin for the first 20 ms (T3 and the voice need the answer at once), then sleep between checks. Reading the
    // results as soon as the label flips relies on the L2 write-back before it (EOP_WB_INV_L1_L2): without it the
    // GPU's last writes could still sit in its L2.
    while (*e->label != LABEL_DONE) {
        uint64_t dt = sceKernelReadTsc() - t0;
        if (dt > e->tsc_freq * 10) {
            fail(e, "GPU did not finish within 10 s");
            return -1;   // (gpu_pending stays set: not proving the GPU stopped is exactly what it marks)
        }
        if (dt > e->tsc_freq / 50) sceKernelUsleep(200);
        else __asm__ volatile("pause" ::: "memory");
    }
    __asm__ volatile("mfence" ::: "memory");
    __asm__ volatile("lfence" ::: "memory");
    e->gpu_pending = 0;   // observed completion: everything submitted before this is done, nothing is in flight
    e->last_gpu_seconds = (double)(e->stamps[1] - e->stamps[0]) / 100.0e6;   // GPU timestamps tick at 100 MHz
    return 0;
}

static int submit(Engine* e) { return submit_go(e) || submit_wait(e) ? -1 : 0; }

static void begin(Engine* e) {
    e->ndw = 0;
    e->kargs_used = 0;
    for (int i = 0; i < 256; i++) put(e, e->init_state[i]);
    uint32_t all[2] = {0xFFFFFFFF, 0xFFFFFFFF}, zero3[3] = {0, 0, 0};
    set_sh1(e, SH_RESOURCE_LIMITS, 0);
    set_sh(e, SH_STATIC_THREAD_MGMT_SE0, 2, all);
    set_sh1(e, SH_TMPRING_SIZE, 0);
    set_sh(e, SH_START_X, 3, zero3);
    acquire(e, COHER_L2_TCL1_KCACHE);   // see COHER_L2_TCL1_KCACHE
    eop(e, EV_BOTTOM_OF_PIPE_TS, (uint64_t)(uintptr_t)e->stamps, 3, 0);
}

// Start-up check of what the engine relies on, with the "add" kernel every kernels.bin has: dispatches that read what
// the previous one wrote (L1 / scalar cache dropped in between), results written back for the CPU before the label, and
// a second submission after the CPU rewrote the inputs at the same addresses (L2 invalidated when a submission starts).
// Only tested on one console (FW 11.52); on another model or firmware a difference there would give nonsense answers
// instead of an error. Takes well under a millisecond; the buffers are given back.
// /data/garlic_selftest.txt = 0 skips it.
#include "lora_gpu_probe.inc"

static int gpu_selftest(Engine* e) {
    size_t fs;
    char* off = (char*)read_file("/data/garlic_selftest.txt", &fs);
    int skip = off && fs && off[0] == '0';
    free(off);
    if (skip) {
        say("GPU self-test: skipped (/data/garlic_selftest.txt)");
        return 0;
    }
    enum { N = 16384 };   // 64 groups of 256: every compute unit gets some
    uint64_t mark = e->next;
    float* a = (float*)(uintptr_t)gpu_alloc(e, N * 4);
    float* b = (float*)(uintptr_t)gpu_alloc(e, N * 4);
    if (!a || !b) {
        fail(e, "GPU self-test: no memory");
        return -1;
    }
    uint64_t pa = (uint64_t)(uintptr_t)a, pb = (uint64_t)(uintptr_t)b;
    const char* what = NULL;
    uint32_t bad = 0, first = 0;
    float got = 0.0f, want = 0.0f;
    double gpu = 0.0;
    // 1: a += b; b += a; a += b  ->  a = 2 a0 + 3 b0, b = a0 + 2 b0 (small halves and integers: exact in fp32)
    for (uint32_t i = 0; i < N; i++) a[i] = 0.5f * i, b[i] = 1.0f + (i & 7);
    __asm__ volatile("sfence" ::: "memory");
    begin(e);
    dispatch(e, e->k_add, args(e, "ppu", pa, pb, (uint32_t)N), N / 256, 256);
    dispatch(e, e->k_add, args(e, "ppu", pb, pa, (uint32_t)N), N / 256, 256);
    dispatch(e, e->k_add, args(e, "ppu", pa, pb, (uint32_t)N), N / 256, 256);
    if (submit(e)) {
        e->next = mark;
        return -1;   // (fail() said why: GPU did not finish, or the submission was refused)
    }
    gpu += e->last_gpu_seconds;
    for (uint32_t i = 0; i < N && !what; i++) {
        float a0 = 0.5f * i, b0 = 1.0f + (i & 7);
        if (a[i] != 2 * a0 + 3 * b0) what = "chained dispatches", first = i, got = a[i], want = 2 * a0 + 3 * b0;
        else if (b[i] != a0 + 2 * b0) what = "chained dispatches", first = i, got = b[i], want = a0 + 2 * b0;
    }
    for (uint32_t i = 0; i < N; i++) {
        float a0 = 0.5f * i, b0 = 1.0f + (i & 7);
        bad += a[i] != 2 * a0 + 3 * b0 || b[i] != a0 + 2 * b0;
    }
    // 2: new inputs at the same addresses, one more submission: a += b  ->  a = a0 + b0
    if (!what) {
        for (uint32_t i = 0; i < N; i++) a[i] = 3.0f * (i & 1023), b[i] = -0.25f * (i & 15);
        __asm__ volatile("sfence" ::: "memory");
        begin(e);
        dispatch(e, e->k_add, args(e, "ppu", pa, pb, (uint32_t)N), N / 256, 256);
        if (submit(e)) {
            e->next = mark;
            return -1;
        }
        gpu += e->last_gpu_seconds;
        for (uint32_t i = 0; i < N; i++) {
            float w = 3.0f * (i & 1023) - 0.25f * (i & 15);
            if (a[i] != w) {
                if (!what) what = "stale data in a new submission", first = i, got = a[i], want = w;
                bad++;
            }
        }
    }
    e->next = mark;   // give the two buffers back
    if (what) {
        // (e->error holds 160 bytes: the longest case is ~120)
        fail(e, "GPU self-test failed (%s): %u of %u values wrong, first [%u] = %g, expected %g", what, bad,
             (unsigned)N, first, (double)got, (double)want);
        return -1;
    }
    say("GPU self-test: ok (%u values, 4 dispatches in 2 submissions, %.3f ms GPU)", (unsigned)N, gpu * 1e3);
    return 0;
}

// The Gated DeltaNet layers' state (conv and delta rule), copied on the GPU to buf (save 1) or back from it (save 0).
// With the attention cache, which is written by position, that is all a conversation needs to go back to an earlier
// position: main.c takes a turn's reasoning out of the history this way ("Pensar"). 50.25 MiB for the 9B.
uint64_t engine_state_size(const Engine* e) {
    uint64_t n = 0;
    for (uint32_t i = 0; i < e->n_layers; i++)
        if (!(e->full_mask >> i & 1)) n += ((e->conv_n * 12 + 255) & ~255ull) + ((e->state_bytes + 255) & ~255ull);
#ifdef GARLIC_SPEC
    if (spec_carry()) n += (uint64_t)e->hidden * 4;   // the MTP head's carry (h before the next token)
#endif
    return n;
}

int engine_state_copy(Engine* e, uint64_t buf, int save) {
    if (!save) e->epoch++;
    if (e->gpu_pending) {   // (a submission is unresolved: the GPU may still be reading the command buffer begin()
        fail(e, "GPU submission unresolved; refusing to copy state");   //  would rewrite -- no new work until it is observed)
        return -1;
    }
    if (!e->qwen35 || !e->k_copy) return -1;
    begin(e);
    uint64_t p = buf;
    for (uint32_t i = 0; i < e->n_layers; i++) {
        if (e->full_mask >> i & 1) continue;
        const uint64_t part[2][2] = {{e->kc[i], e->conv_n * 12}, {e->vc[i], e->state_bytes}};
        for (int j = 0; j < 2; j++) {
            uint32_t n = (uint32_t)(part[j][1] / 4);
            dispatch(e, e->k_copy, args(e, "ppu", save ? part[j][0] : p, save ? p : part[j][0], n), (n + 255) / 256, 256);
            p += (part[j][1] + 255) & ~255ull;
        }
    }
#ifdef GARLIC_SPEC
    if (spec_carry())
        dispatch(e, e->k_copy, args(e, "ppu", save ? spec_carry() : p, save ? p : spec_carry(), e->hidden), e->hidden / 256,
                 256);
#endif
    return submit(e);
}

int engine_run(Engine* e, const uint32_t* tokens, int n, int pos0, float temperature, uint32_t seed, uint32_t* next) {
    e->epoch++;
    if (e->gpu_pending) {   // (a submission is unresolved: the GPU may still be reading the buffers this would
        fail(e, "GPU submission unresolved; refusing to run");   //  rewrite -- no new work until it is observed)
        return -1;
    }
    if (pos0 + n > (int)e->max_seq || pos0 + n > (int)e->ctx_limit) {
        fail(e, "context full (%d tokens)", pos0 + n);
        return -1;
    }
    float inv_temp = temperature > 0.0f ? 1.0f / temperature : 0.0f;
    double gpu = 0.0;
    // 16K: positions past lend_ctx are in kv_hi, so S3Gen's weights, if they were kept there after voice mode, are
    // about to be overwritten (voice mode reads them again when it starts)
    if (e->tq_split && pos0 + n > (int)e->lend_ctx && e->s3.loaded) e->s3.loaded = 0;
    int batched = e->pf && !e->pf_off && n >= 4;
#ifdef GARLIC_SPEC
    if (spec_active(e) && !ENGINE_LOOP_MODE(e)) batched = 1;   // (the MTP head needs the pairs of every position: engine_spec.inc)
#endif
    if (batched) {   // the prompt in batches of PF_ROWS tokens, one submission each
        // two halves of staging: the CPU reads the next batch's embedding rows (from the disk when they are not
        // cached, about as long per row as the GPU takes for a token) while the GPU runs this batch. The first batch
        // is of 8 tokens, so that even a short prompt (voice mode: 20-30 tokens) has most of its rows read meanwhile;
        // with the r8 products a batch of 8 costs about the same per token as one of 32.
#define PF_FIRST 8
#define PF_SIZE(i) ((i) == 0 && n > PF_FIRST ? PF_FIRST : n - (i) < PF_ROWS ? n - (i) : PF_ROWS)
        uint64_t rowb = (uint64_t)e->hidden * 4;
        for (int i = 0; e->cpu_embed && i < PF_SIZE(0); i++)
            if (fetch_row(e, tokens[i], (float*)(uintptr_t)(e->staging + (uint64_t)i * rowb))) return -1;
        for (int i0 = 0, c = 0, k; i0 < n; i0 += k, c ^= 1) {
            k = PF_SIZE(i0);
            int i1 = i0 + k, k1 = i1 < n ? PF_SIZE(i1) : 0;
            begin(e);
            prefill(e, e->staging + (uint64_t)c * PF_ROWS * rowb, tokens + i0, (uint32_t)k, (uint32_t)(pos0 + i0),
                    i0 + k == n, inv_temp, seed);
#ifdef GARLIC_SPEC
            if (spec_active(e) && !ENGINE_LOOP_MODE(e)) spec_prefill(e, e->staging + (uint64_t)c * PF_ROWS * rowb, (uint32_t)k, (uint32_t)(pos0 + i0));
#endif
            if (submit_go(e)) return -1;
            uint64_t next_stage = e->staging + (uint64_t)(c ^ 1) * PF_ROWS * rowb;
            for (int i = 0; e->cpu_embed && i < k1; i++)
                if (fetch_row(e, tokens[i1 + i], (float*)(uintptr_t)(next_stage + (uint64_t)i * rowb))) {
                    // (the batch in flight decides how the caller may treat this failure: submit_wait clears
                    // gpu_pending when its label arrives -- a failed disk read is then safe to clean up after --
                    // and leaves it set on the 10 s timeout, which the caller must treat as ambiguous)
                    submit_wait(e);
                    return -1;
                }
            if (submit_wait(e)) return -1;
            gpu += e->last_gpu_seconds;
        }
#undef PF_SIZE
#undef PF_FIRST
        e->last_gpu_seconds = e->pf_seconds = gpu;
        e->last_row = *(volatile uint32_t*)(uintptr_t)e->last;
        *next = engine_token_of(e, e->last_row);
        return 0;
    }
    for (int i0 = 0; i0 < n; i0 += STEPS_PER_SUBMIT) {
        int i1 = i0 + STEPS_PER_SUBMIT < n ? i0 + STEPS_PER_SUBMIT : n;
        begin(e);
        if (e->cpu_embed)
            for (int i = i0; i < i1; i++)
                if (fetch_row(e, tokens[i], (float*)(uintptr_t)(e->staging + (uint64_t)(i - i0) * e->hidden * 4)))
                    return -1;
        for (int i = i0; i < i1; i++) step(e, pos0 + i, tokens[i], (uint32_t)(i - i0), i == n - 1, inv_temp, seed);
        if (submit(e)) return -1;
        gpu += e->last_gpu_seconds;
    }
    e->last_gpu_seconds = gpu;
    e->last_row = *(volatile uint32_t*)(uintptr_t)e->last;
    *next = engine_token_of(e, e->last_row);
    return 0;
}

// For each matrix shape of the model, time the product kernels of shaders/prefill.h for batches of 32 and of 16
// tokens (3 runs each, the input a fixed pattern) and keep the fastest whose result matches mm_q*i_rows (sampled,
// relative difference under 1e-4). ~1 s at start-up; one log line per shape.
static void mm_tune(Engine* e) {
    static const char* names[2][5] = {{"mm_q4i_rows", "mm_q4i_r8", "mm_q4i_r32", "mm_q4i_w16", "mm_q4i_w32"},
                                      {"mm_q3i_rows", "mm_q3i_r8", "mm_q3i_r32", "mm_q3i_w16", "mm_q3i_w32"}};
    static const uint32_t rr[5] = {16, 8, 32, 16, 32};
    e->pf_nmm = 0;
    if (!e->pf) return;
    for (uint32_t i = 0; i < e->n_layers && e->pf_nmm < 8; i++) {
        uint32_t b = e->layer_base[i], full = e->full_mask >> i & 1;
        uint32_t m[4] = {b + (full ? 4 : 2), b + (full ? 5 : 7), b + (full ? 6 : 8), b + (full ? 7 : 9)};
        for (int j = 0; j < 4 && e->pf_nmm < 8; j++) {
            const Tensor* t = &e->t[m[j]];
            if (t->fmt == 6 || t->fmt == 8) continue;   // (q4s / q3s: swar_tune)
            int seen = 0;
            for (int s = 0; s < e->pf_nmm; s++)
                seen |= e->pf_mm[s].fmt == t->fmt && e->pf_mm[s].rows == t->rows && e->pf_mm[s].cols == t->cols;
            if (seen) continue;
            int q3 = t->fmt == 5;
            float* X = (float*)(uintptr_t)e->pf_h;
            for (uint32_t k = 0; k < PF_ROWS * t->cols; k++) X[k] = (float)(((k * 2654435761u) >> 16) & 1023) / 512.0f - 1.0f;
            __asm__ volatile("sfence" ::: "memory");
            char line[400];
            int o = snprintf(line, sizeof(line), "mm tune %ux%u %s:", t->rows, t->cols, q3 ? "q3i" : "q4i");
            int ent = e->pf_nmm++;
            e->pf_mm[ent].fmt = t->fmt, e->pf_mm[ent].rows = t->rows, e->pf_mm[ent].cols = t->cols;
            for (int s = 0; s < 2; s++) {
                uint32_t n = s ? 16 : PF_ROWS, nsamp = 0;
                static float ref[2048];
                volatile float* Y = (volatile float*)(uintptr_t)e->pf_a;
                uint64_t ny = (uint64_t)n * t->rows, stride = ny / 2048 + 1;
                double best = 1e9;
                e->pf_mm[ent].k[s] = q3 ? e->k_mm3r : e->k_mm4r, e->pf_mm[ent].r[s] = 16;
                o += snprintf(line + o, sizeof(line) - o, " n=%u", n);
                for (int v = 0; v < 5; v++) {
                    const GpuKernel* k = NULL;
                    for (int q = 0; q < e->nk; q++)
                        if (!strcmp(e->k[q].name, names[q3][v])) k = &e->k[q];
                    if (!k) continue;
                    begin(e);
                    for (int rep = 0; rep < 3; rep++) mm_with(e, k, rr[v], m[j], e->pf_h, e->pf_a, n, 0);
                    if (submit(e)) return;
                    double dt = e->last_gpu_seconds / 3;
                    float md = 0, mx = 0;
                    uint32_t c = 0;
                    for (uint64_t y = 0; y < ny && c < 2048; y += stride, c++) {
                        float a = Y[y];
                        if (v == 0) ref[c] = a;
                        float d = a - ref[c] < 0 ? ref[c] - a : a - ref[c], r = ref[c] < 0 ? -ref[c] : ref[c];
                        if (!(d <= md)) md = d;   // (a NaN counts as wrong)
                        if (r > mx) mx = r;
                    }
                    if (v == 0) nsamp = c;
                    int ok = c == nsamp && md <= 1e-4f * (mx > 0 ? mx : 1);
                    o += snprintf(line + o, sizeof(line) - o, " %s %.2f%s", names[q3][v] + 7, dt * 1e3, ok ? "" : " WRONG");
                    if (ok && dt < best) best = dt, e->pf_mm[ent].k[s] = k, e->pf_mm[ent].r[s] = rr[v];
                }
                o += snprintf(line + o, sizeof(line) - o, " ms -> %s;", e->pf_mm[ent].k[s]->name + 7);
            }
            say("%s", line);
        }
    }
}

// For each q4s matrix shape (and the extra shapes spec_load adds) and 1..4 tokens, time the SWAR variants
// (4 / 8 / 16 waves per tile, split-K in 2 or 4 parts; 3 runs each, the input a fixed pattern) and keep the fastest
// whose result matches the first one (sampled, relative difference under 1e-4). One log line per shape.
// t: the shape (rows may be the first rows of a tensor: the draft's 32K rows of lm_head), w its weights. A shape too
// tall for the test buffers (4 rows of output in pf_a: lm_head) is timed on its first rows.
static void swar_tune_shape(Engine* e, const Tensor* shape, uint64_t w) {
    static const char* names[5] = {"w4", "w8", "w16", "s2", "s4"};
    Tensor t = *shape;
    for (int i = 0; i < e->swar_n; i++)
        if (e->swar_tab[i].rows == t.rows && e->swar_tab[i].cols == t.cols && e->swar_tab[i].fmt == t.fmt) return;
    if (e->swar_n >= (int)(sizeof(e->swar_tab) / sizeof(e->swar_tab[0])) || !e->pf_h || !e->pf_a) return;
    if ((uint64_t)4 * t.cols > pf_h_floats) return;
    if (t.fmt == 8 && !e->k_swar3[0][0]) return;
    int ent = e->swar_n++;
    e->swar_tab[ent].rows = t.rows, e->swar_tab[ent].cols = t.cols, e->swar_tab[ent].fmt = t.fmt;
    while ((uint64_t)4 * t.rows > pf_a_floats) t.rows = (t.rows / 2) & ~127u;   // (timed on the first rows)
    float* X = (float*)(uintptr_t)e->pf_h;
    for (uint32_t k = 0; k < 4 * t.cols; k++) X[k] = (float)(((k * 2654435761u) >> 16) & 1023) / 512.0f - 1.0f;
    __asm__ volatile("sfence" ::: "memory");
    char line[400];
    int o = snprintf(line, sizeof(line), "swar tune %s %ux%u%s:", t.fmt == 8 ? "q3s" : "q4s", e->swar_tab[ent].rows, t.cols,
                     t.rows != e->swar_tab[ent].rows ? " (timed on the first rows)" : "");
    for (uint32_t n = 1; n <= 4; n++) {
        static float ref[2048];
        volatile float* Y = (volatile float*)(uintptr_t)e->pf_a;
        uint64_t ny = (uint64_t)n * t.rows, stride = ny / 2048 + 1;
        double best = 1e9;
        uint32_t nsamp = 0;
        e->swar_tab[ent].v[n - 1] = 1;
        o += snprintf(line + o, sizeof(line) - o, " n=%u", n);
        for (int v = 0; v < 5; v++) {
            if (swar_split[v] > 1 && t.rows > e->yp_rows) continue;
            if (!(t.fmt == 8 ? e->k_swar3 : e->k_swar)[n - 1][v]) continue;   // (q3s has no 16-wave variant)
            begin(e);
            dispatch(e, e->k_qx8, args(e, "ppppup", e->pf_h, e->x8, e->dx8, e->init8, n * (t.cols / 32), (uint64_t)0),
                     (n * (t.cols / 32) + 255) / 256, 256);
            for (int rep = 0; rep < 3; rep++) swar_chunk(e, &t, w, v, n, 0, e->pf_a, 0, 0);
            if (submit(e)) return;
            double dt = e->last_gpu_seconds / 3;
            float md = 0, mx = 0;
            uint32_t c = 0;
            for (uint64_t y = 0; y < ny && c < 2048; y += stride, c++) {
                float a = Y[y];
                if (v == 0) ref[c] = a;
                float d = a - ref[c] < 0 ? ref[c] - a : a - ref[c], r = ref[c] < 0 ? -ref[c] : ref[c];
                if (!(d <= md)) md = d;
                if (r > mx) mx = r;
            }
            if (v == 0) nsamp = c;
            int ok = c == nsamp && md <= 1e-4f * (mx > 0 ? mx : 1);
            o += snprintf(line + o, sizeof(line) - o, " %s %.3f%s", names[v], dt * 1e3, ok ? "" : " WRONG");
            if (ok && dt < best) best = dt, e->swar_tab[ent].v[n - 1] = (uint8_t)v;
        }
        o += snprintf(line + o, sizeof(line) - o, " -> %s;", names[e->swar_tab[ent].v[n - 1]]);
    }
    say("%s", line);
}

static void swar_tune(Engine* e) {
    if (!e->swar) return;
    for (uint32_t i = 0; i < e->n_tensors; i++)
        if (e->t[i].fmt == 6 || e->t[i].fmt == 8) {
            swar_tune_shape(e, &e->t[i], W(e, i));
            if (e->gpu_pending) return;   // (unresolved: the next shape would rewrite the command buffer and staging
                                          //  the GPU may still be reading; a safe pre-arm overflow keeps tuning)
        }
}



