// Qwen3 / Qwen3.5 inference on the PS4 GPU from a native app (the same command packets as pc/gpu.py).
//
// One block of Garlic memory (CPU write-combined, GPU read/write) holds everything the GPU touches. Each run builds
// a command buffer: Sony's default state, then for every token ~400 compute dispatches (embed, per layer: norm,
// q/k/v, q/k norm + RoPE + cache, attention, o, add, norm, gate/up, SiLU x up, down, add; final norm, logits,
// sample), each followed by CS_PARTIAL_FLUSH and an ACQUIRE_MEM that drops stale L1 / scalar cache lines; then an
// end-of-pipe event writes a label the CPU polls. Kernels come from assets/kernels.bin (shaders/qwen3.cl or,
// for Qwen3.5, shaders/qwen35.cl, whose DeltaNet layers replace attention by conv + delta rule).

#include "engine.h"

#include "lora.h"   // lora_plan_slot: the staged adapters' deltas (PR-04)
#ifdef GARLIC_EXPERIMENTAL_LOOP
#include "loop_layers.h"   // P3-13: a block of layers run in a loop
#endif

#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <orbis/GnmDriver.h>
#include <orbis/libkernel.h>

#define SH_START_X 0x204
#define SH_NUM_THREAD_X 0x207
#define SH_PGM_LO 0x20C
#define SH_PGM_RSRC1 0x212
#define SH_RESOURCE_LIMITS 0x215
#define SH_STATIC_THREAD_MGMT_SE0 0x216
#define SH_TMPRING_SIZE 0x218
#define SH_USER_DATA_0 0x240
#define EV_CS_PARTIAL_FLUSH (7 | (4 << 8))
#define EV_BOTTOM_OF_PIPE_TS (0x28 | (5 << 8))
#define EV_CACHE_FLUSH_AND_INV_TS (0x14 | (5 << 8))
#define COHER_TCL1_KCACHE ((1u << 22) | (1u << 27))
// The GPU's L2 is write-back and does not see the CPU's writes: invalidate it (writing back dirty lines) when a
// submission starts, so kernel arguments, staged rows and the like that the CPU just rewrote at the same addresses are
// fetched fresh, and write it back before the end-of-pipe label, so the CPU reads the GPU's last results.
// (CP_COHER_CNTL TC_ACTION_ENA; on the end-of-pipe event, Gnm's kCacheActionWriteBackAndInvalidateL1andL2 = 0x38 << 12.)
#define COHER_L2_TCL1_KCACHE ((1u << 22) | (1u << 23) | (1u << 27))
#define EOP_WB_INV_L1_L2 (0x38u << 12)
#define LABEL_DONE 0x600DF00Du
#define NO_TOKEN 0xFFFFFFFFu
#define DCB_BYTES (4u << 20)
#define KARGS_BYTES (4u << 20)
#define STEPS_PER_SUBMIT 40
#define PF_ROWS 32              // prompt tokens per batch (shaders/prefill.h; at most STEPS_PER_SUBMIT staging rows)
#define ALIGN_2MB (2ull << 20)
#define ATT_BLOCK 64            // ATT_BLOCK in shaders/attn.h (MAX_SEQ comes from model.idx)
#define ROW_CACHE 4096          // embedding rows kept in memory (power of two)
#define SWAR_SPLIT_ROWS 12416   // split-K (partial sums) only for matrices up to this many rows

void say(const char* fmt, ...);   // main.c
static void mm_tune(Engine* e);   // (after engine_run)
static void swar_tune(Engine* e);
static uint64_t pf_a_floats, pf_h_floats;   // sizes of the batched prompt's buffers (swar_tune uses them)
#ifdef GARLIC_SPEC
// speculative decoding with the MTP head (engine_spec.inc, at the end)
int spec_active(const Engine* e);
static void spec_reset(Engine* e);
static void spec_prefill(Engine* e, uint64_t stage, uint32_t n, uint32_t pos0);
uint64_t spec_carry(void);
static int spec_conv_single(Engine*, uint64_t, uint64_t, uint64_t, uint32_t);
#endif
static int gpu_selftest(Engine* e);   // (after begin)
#ifdef GARLIC_EXPERIMENTAL_LOOP
static void loop_init(Engine* e);     // (after engine_kv_return)
#endif

static void fail(Engine* e, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->error, sizeof(e->error), fmt, ap);
    va_end(ap);
    char line[200];
    snprintf(line, sizeof(line), "[ps4ai] error: %s\n", e->error);
    sceKernelDebugOutText(0, line);
}

// Where a weights file is: inside the package (/app0/models, the all-in-one PKG) or, with an app-only package, at the
// path its index names (in /data). The first one that exists; path (129 bytes or more) is rewritten in place.
static void weights_locate(char* path) {
    const char* base = strrchr(path, '/');
    char in_pkg[129];
    snprintf(in_pkg, sizeof(in_pkg), "/app0/models/%s", base ? base + 1 : path);
    int f = open(in_pkg, O_RDONLY);
    if (f >= 0) {
        close(f);
        strcpy(path, in_pkg);
    }
    say("weights: %s", path);
}

static uint8_t* read_file(const char* path, size_t* size) {
    int f = open(path, O_RDONLY);
    if (f < 0) return NULL;
    off_t n = lseek(f, 0, SEEK_END);
    lseek(f, 0, SEEK_SET);
    uint8_t* buf = malloc(n);
    size_t done = 0;
    while (buf && done < (size_t)n) {
        ssize_t r = read(f, buf + done, n - done);
        if (r <= 0) break;
        done += r;
    }
    close(f);
    if (!buf || done != (size_t)n) {
        free(buf);
        return NULL;
    }
    *size = n;
    return buf;
}

static uint64_t gpu_alloc(Engine* e, uint64_t size) {
    uint64_t off = (e->next + 255) & ~255ull;
    if (off + size > e->mem_size) return 0;
    e->next = off + size;
    return (uint64_t)(uintptr_t)(e->mem + off);
}

void* engine_alloc(Engine* e, uint64_t bytes) { return (void*)(uintptr_t)gpu_alloc(e, bytes); }

int eng_margin_mb = 64;

static int reserve_garlic(Engine* e) {
    // as much of the app's direct memory as is still free (the framebuffers took theirs), 32 MiB at a time
    // (the first size that works, less eng_margin_mb left for the system dialogs: 64 MiB, or 32 when main.c took
    // 32 of them for the screen copies, which leaves the same block for the model)
    for (uint64_t m = (sceKernelGetDirectMemorySize() >> 20) & ~31ull; m >= 1024; m -= 32) {
        uint64_t size = m << 20;
        off_t off = 0;
        void* addr = NULL;
        if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), size, ALIGN_2MB, 3 /* WC Garlic */, &off))
            continue;
        if (sceKernelMapDirectMemory(&addr, size, 0x33 /* CPU + GPU read/write */, 0, off, ALIGN_2MB)) {
            sceKernelReleaseDirectMemory(off, size);
            continue;
        }
        sceKernelMunmap(addr, size);   // found the largest block; take it again with a 64 MiB margin
        sceKernelReleaseDirectMemory(off, size);
        size -= (uint64_t)eng_margin_mb << 20;
        if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), size, ALIGN_2MB, 3, &off)) return -1;
        if (sceKernelMapDirectMemory(&addr, size, 0x33, 0, off, ALIGN_2MB)) return -1;
        e->mem = addr;
        e->mem_size = size;
        return 0;
    }
    return -1;
}

static const GpuKernel* kernel(Engine* e, const char* name) {
    for (int i = 0; i < e->nk; i++)
        if (!strcmp(e->k[i].name, name)) return &e->k[i];
    fail(e, "kernel %s missing from kernels.bin", name);
    return NULL;
}

static int load_kernels(Engine* e, const char* dir) {
    char path[256];
    size_t size;
    snprintf(path, sizeof(path), "%s/kernels.bin", dir);
    uint8_t* d = read_file(path, &size);
    if (!d || memcmp(d, "PKRN", 4)) {
        fail(e, "cannot read %s", path);
        return -1;
    }
    uint32_t n, text_size;
    memcpy(&n, d + 4, 4);
    memcpy(&text_size, d + 8, 4);
    uint64_t text = gpu_alloc(e, text_size);
    memcpy((void*)(uintptr_t)text, d + 12 + n * 52, text_size);
    e->nk = 0;
    for (uint32_t i = 0; i < n && i < sizeof(e->k) / sizeof(e->k[0]); i++) {
        const uint8_t* r = d + 12 + i * 52;
        GpuKernel* k = &e->k[e->nk++];
        memcpy(k->name, r, 32);
        k->name[31] = 0;
        uint32_t entry;
        memcpy(&entry, r + 32, 4);
        memcpy(&k->rsrc1, r + 36, 4);
        memcpy(&k->rsrc2, r + 40, 4);
        memcpy(&k->user_sgprs, r + 44, 4);
        memcpy(&k->kernarg_sgpr, r + 48, 4);
        k->addr = text + entry;
    }
    free(d);
    int q4i = e->t[0].fmt == 3 || e->t[0].fmt == 4;   // the embedding's format tells the layout of the file
    e->k_embed = kernel(e, q4i ? "embed_q4i" : "embed_q4");
    if (q4i) {
        e->k_bsum = kernel(e, "block_sums");
        e->k_mvi = kernel(e, "matvec_q4i");
        e->k_mvi8 = kernel(e, "matvec_q4i8");
        if (!e->k_bsum || !e->k_mvi || !e->k_mvi8) return -1;
    }
    e->k_copy = kernel(e, "copy_f32");   // (all models: "Pensar" copies the DeltaNet state with it)
    if (e->swar) {   // q4s weights: the SWAR kernels of shaders/spec.h
        static const char* var[5] = {"w4", "w8", "w16", "w8_s2", "w8_s4"};
        e->k_qx8 = kernel(e, "quant_x8");
        e->k_sumsplit = kernel(e, "sum_split");
        if (!e->k_qx8 || !e->k_sumsplit) return -1;
        for (int n = 0; n < 4; n++)
            for (int v = 0; v < 5; v++) {
                char nm[32];
                snprintf(nm, sizeof(nm), "swar_mv%d_%s", n + 1, var[v]);
                if (!(e->k_swar[n][v] = kernel(e, nm))) return -1;
                snprintf(nm, sizeof(nm), "swar3_mv%d_%s", n + 1, var[v]);
                e->k_swar3[n][v] = kernel(e, nm);   // (q3s: only needed if the model has such matrices)
            }
        e->error[0] = 0;
    }
    // the LoRA delta kernels (optional on purpose: an older kernels.bin without them means adapters cannot be
    // activated -- main.c refuses -- but the base model runs exactly as before)
    e->k_lora_mv = kernel(e, "lora_mv");
    e->k_lora_mvr = kernel(e, "lora_mvr");
    e->k_lora_a = kernel(e, "lora_a");
    e->k_lora_b = kernel(e, "lora_b");
    e->k_lerp = kernel(e, "lerp_back");   // (P3-13 F0b: optional too, only a loop request with alpha < 1 needs it)
    e->error[0] = 0;
    if (e->cpu_embed) {
        e->k_mv3 = kernel(e, "matvec_q3i");
        e->k_mv38 = kernel(e, "matvec_q3i8");
        if (!e->k_mv3 || !e->k_mv38 || !e->k_copy) return -1;
    }
    e->k_rmsnorm = kernel(e, "rmsnorm");
    e->k_qk = kernel(e, "qk_rope_cache");
    e->k_attn = kernel(e, "attn_part");
    e->k_attn_comb = kernel(e, "attn_combine");
    e->k_silu = kernel(e, "silu_mul");
    e->k_add = kernel(e, "add");
    e->k_mv = kernel(e, "matvec_q4");
    e->k_sample = kernel(e, "sample");
    if (e->qwen35) {
        e->k_sig = kernel(e, "mul_sigmoid");
        e->k_conv = kernel(e, "conv_silu");
        e->k_delta = kernel(e, "delta_step");
        if (!e->k_sig || !e->k_conv || !e->k_delta) return -1;
    }
    if (e->qwen35) {   // TurboQuant cache (shaders/attn_tq.h) when kernels.bin has it; /data/garlic_tq.txt = 0: off
        for (int i = 0; i < e->nk; i++) {
            if (!strcmp(e->k[i].name, "qk_rope_cache_tq")) e->k_qk_tq = &e->k[i];
            if (!strcmp(e->k[i].name, "attn_part_tq")) e->k_attn_tq = &e->k[i];
            if (!strcmp(e->k[i].name, "attn_combine_tq")) e->k_comb_tq = &e->k[i];
        }
        size_t fs;
        char* off = (char*)read_file("/data/garlic_tq.txt", &fs);
        e->tq = e->k_qk_tq && e->k_attn_tq && e->k_comb_tq && !(off && fs && off[0] == '0');
        free(off);
        // a kernels.bin built with the batched prompt (mm_q4i_rows) has the attn_tq.h that takes the split
        // argument: the cache can hold 16K (positions 8192.. in kv_hi)
        for (int i = 0; i < e->nk; i++)
            if (!strcmp(e->k[i].name, "mm_q4i_rows")) e->tq16 = 1;
    }
    // the prompt in batches (shaders/prefill.h); the same kernels.bin has the TurboQuant kernels for 16K (split).
    // The embedding rows come from the disk (cpu_embed, the 9B) or from the GPU (4B).
    static const char* pf_names[7] = {"mm_q4i_rows", "mm_q3i_rows", "rmsnorm_rows", "silu_mul_rows",
                                      "mul_sigmoid_rows", "conv_silu_rows", "delta_rows"};
    const GpuKernel** pf_k[7] = {&e->k_mm4r, &e->k_mm3r, &e->k_rmsr, &e->k_silur, &e->k_sigr, &e->k_convr, &e->k_deltar};
    e->pf = e->qwen35 && (e->cpu_embed || e->k_embed);
    for (int j = 0; j < 7; j++) {
        *pf_k[j] = NULL;
        for (int i = 0; i < e->nk; i++)
            if (!strcmp(e->k[i].name, pf_names[j])) *pf_k[j] = &e->k[i];
        if (!*pf_k[j]) e->pf = 0;
    }
    {   // /data/garlic_pf.txt = 0: the prompt token by token again, without rebuilding (the 16K context stays)
        size_t fs;
        char* sw = (char*)read_file("/data/garlic_pf.txt", &fs);
        if (sw && fs && sw[0] == '0') e->pf = 0;
        free(sw);
    }
    return e->k_embed && e->k_rmsnorm && e->k_qk && e->k_attn && e->k_attn_comb && e->k_silu && e->k_add && e->k_mv && e->k_sample ? 0 : -1;
}

static int load_index(Engine* e, const char* dir) {
    char path[256];
    size_t size;
    snprintf(path, sizeof(path), "%s/model.idx", dir);
    uint8_t* d = read_file(path, &size);
    if (!d || (memcmp(d, "PMDL", 4) && memcmp(d, "PMQ5", 4))) {
        fail(e, "cannot read %s", path);
        return -1;
    }
    e->qwen35 = !memcmp(d, "PMQ5", 4);
    uint32_t v[10];
    memcpy(v, d + 4, 40);
    e->n_layers = v[0], e->hidden = v[1], e->inter = v[2], e->n_heads = v[3], e->n_kv = v[4];
    e->head_dim = v[5], e->vocab = v[6], e->max_seq = v[7], e->eos = v[8], e->eos2 = v[9];
    memcpy(&e->eps, d + 44, 4);
    memcpy(&e->rope_theta, d + 48, 4);
    memcpy(e->weights_path, d + 52, 128);
    e->weights_path[128] = 0;
    weights_locate(e->weights_path);
    memcpy(&e->weights_size, d + 180, 8);
    memcpy(&e->n_tensors, d + 188, 4);
    uint32_t rec0 = 192, vocab_map = 0;
    if (e->qwen35) {   // "<8I" after the header: n_kh, n_vh, dk, dv, rope_dim, full_mask, im_start, 0
        uint32_t x[8];
        memcpy(x, d + 192, 32);
        e->n_kh = x[0], e->n_vh = x[1], e->dk = x[2], e->dv = x[3], e->rope_dim = x[4], e->full_mask = x[5];
        e->im_start = x[6];
        e->has_head = x[7] & 1;
        e->cpu_embed = (x[7] >> 1) & 1;
        vocab_map = (x[7] >> 2) & 1;   // lm_head trimmed, an "ids" record (row -> token id) after it
        rec0 = 224;
    } else {
        e->rope_dim = e->head_dim;
        e->full_mask = 0xFFFFFFFFu;
        e->im_start = 151644;
    }
    e->im_end = e->eos;
    e->layer_base = calloc(e->n_layers, sizeof(uint32_t));
    for (uint32_t i = 0, b = 2; i < e->n_layers; i++) {   // full attention 8 tensors per layer, DeltaNet 10
        e->layer_base[i] = b;
        b += (e->full_mask >> i & 1) ? 8 : 10;
    }
    e->t = calloc(e->n_tensors, sizeof(Tensor));
    for (uint32_t i = 0; i < e->n_tensors; i++) {
        const uint8_t* r = d + rec0 + i * 36;   // "<QQIIQI" records (pc/export_chat.py)
        memcpy(&e->t[i].off, r, 8);
        memcpy(&e->t[i].size, r + 8, 8);
        memcpy(&e->t[i].rows, r + 16, 4);
        memcpy(&e->t[i].cols, r + 20, 4);
        memcpy(&e->t[i].scales, r + 24, 8);
        memcpy(&e->t[i].fmt, r + 32, 4);
        if (e->t[i].fmt == 6 || e->t[i].fmt == 8) e->swar = 1;   // q4s / q3s matrices: SWAR products (spec.h)
    }
    free(d);
    e->head_idx = e->has_head ? e->n_tensors - 1 - vocab_map : 0;
    if (vocab_map && (e->t[e->n_tensors - 1].fmt != 7 || e->t[e->n_tensors - 1].rows != e->vocab)) {
        fail(e, "model.idx: the ids record does not match the vocabulary");
        return -1;
    }
    return 0;
}

// TurboQuant 4-bit KV cache (shaders/attn_tq.h): the 16 Lloyd-Max levels for the coordinates of a rotated head of
// 256, the 15 boundaries between them, 0, then the 8 words of random sign bits; as float bit patterns, from
// pc/turboquant.py (python -c "import turboquant as t; print(t.c_table())")
#define TQ_TABLE \
    0xc02d6e45u, 0xc0039f58u, 0xbfce1f1du, 0xbfa0262eu, 0xbf705f2du, 0xbf2790a4u, 0xbec60879u, 0xbe030d12u, \
    0x3e030d12u, 0x3ec60879u, 0x3f2790a4u, 0x3f705f2du, 0x3fa0262eu, 0x3fce1f1du, 0x40039f58u, 0x402d6e45u, \
    0xc01886ceu, 0xbfeaaee6u, 0xbfb722a6u, 0xbf8c2ae2u, 0xbf4bf7e8u, 0xbf054a70u, 0xbe83c781u, 0x00000000u, \
    0x3e83c781u, 0x3f054a70u, 0x3f4bf7e8u, 0x3f8c2ae2u, 0x3fb722a6u, 0x3feaaee6u, 0x401886ceu, 0x00000000u, \
    0x76452f77u, 0x1d5aee0du, 0xda3d646du, 0x05d4b13du, 0x9642207cu, 0x5d203182u, 0x0d2a2a6du, 0xb4a5b633u

int engine_init(Engine* e, const char* dir, ProgressFn progress, void* user) {
    memset(e, 0, sizeof(*e));
    e->tsc_freq = sceKernelGetTscFrequency();
    e->swar_boot_tsc = sceKernelReadTsc();
    if (load_index(e, dir)) return -1;
    if (reserve_garlic(e)) {
        fail(e, "could not reserve GPU memory");
        return -1;
    }
    char line[200];
    snprintf(line, sizeof(line), "[ps4ai] %u MiB of GPU memory at %p; model %u layers, hidden %u, vocab %u\n",
             (unsigned)(e->mem_size >> 20), e->mem, e->n_layers, e->hidden, e->vocab);
    sceKernelDebugOutText(0, line);

    e->dcb = (uint32_t*)(uintptr_t)gpu_alloc(e, DCB_BYTES);
    e->dcb_cap = DCB_BYTES / 4;
    e->kargs = (uint8_t*)(uintptr_t)gpu_alloc(e, KARGS_BYTES);
    e->kargs_cap = KARGS_BYTES;
    e->label = (volatile uint32_t*)(uintptr_t)gpu_alloc(e, 256);
    e->stamps = (volatile uint64_t*)(uintptr_t)gpu_alloc(e, 256);
    if (load_kernels(e, dir)) return -1;

    uint32_t* init = (uint32_t*)(uintptr_t)gpu_alloc(e, 1024);
    sceGnmDrawInitDefaultHardwareState350(init, 256);
    memcpy(e->init_state, init, sizeof(e->init_state));
    if (gpu_selftest(e)) return -1;   // before reading gigabytes of weights: does this console's GPU do the right thing?

    if (e->tq && (e->head_dim != 256 || e->max_seq != 8192)) e->tq = 0;   // the kernels' shape (qwen35.cl MAX_SEQ)
    // TurboQuant with a kernels.bin whose attn_tq.h takes the split argument: 16K of context, positions 8192.. in
    // kv_hi (while it is not lent to S3Gen)
    if (e->tq && e->tq16) e->max_seq = 2 * 8192;
    // RoPE table: [max_seq][rope_dim] = cos of the first half, then sin (RoPE on the first rope_dim dims of a head)
    uint32_t half = e->rope_dim / 2;
    e->rope = gpu_alloc(e, (uint64_t)e->max_seq * e->rope_dim * 4);
    float* rope = (float*)(uintptr_t)e->rope;
    for (uint32_t p = 0; p < e->max_seq; p++)
        for (uint32_t i = 0; i < half; i++) {
            double ang = p * pow((double)e->rope_theta, -2.0 * i / e->rope_dim);
            rope[(uint64_t)p * e->rope_dim + i] = (float)cos(ang);
            rope[(uint64_t)p * e->rope_dim + half + i] = (float)sin(ang);
        }

    if (e->head_dim != (e->qwen35 ? 256u : 128u) || e->n_heads / e->n_kv > 4 || e->max_seq % ATT_BLOCK) {
        fail(e, "model shape not supported by the kernels (max_seq %u, head_dim %u)", e->max_seq, e->head_dim);
        return -1;
    }
    // per layer: fp16 KV cache, k transposed [n_kv][head_dim][max_seq], v [max_seq][n_kv][head_dim] (shaders/attn.h);
    // or, for a Gated DeltaNet layer, the conv state [conv_n][3] and the delta-rule state [n_vh][dk][dv] (fp32)
    e->layer_cache = (uint64_t)e->max_seq * e->n_kv * e->head_dim * 2;
    e->conv_n = 2ull * e->n_kh * e->dk + (uint64_t)e->n_vh * e->dv;
    e->state_bytes = (uint64_t)e->n_vh * e->dk * e->dv * 4;
    e->kc = calloc(e->n_layers, sizeof(uint64_t));
    e->vc = calloc(e->n_layers, sizeof(uint64_t));
    e->ctx_limit = e->max_seq;
    e->lend_ctx = e->max_seq / 2;
    if (e->qwen35 && e->tq) {
        // TurboQuant (shaders/attn_tq.h), per full layer and block of 8192 positions: k = 4-bit words
        // [n_kv][head_dim / 8][8192] + scales [n_kv][8192]; v = 4-bit codes [8192][n_kv][head_dim / 2 bytes] +
        // scales [8192][n_kv]. Positions 0..8191 of all the layers in one block (66 MiB). kv_hi is a block of its own,
        // the size of the second halves without TurboQuant (S3Gen's weights in voice mode). With 16K (max_seq 16384)
        // positions 8192.. of each layer are in kv_hi at the same offset (tq_split bytes from the first block):
        // lending it shortens the context to 8192 (lend_ctx); with 8K, lending it leaves the context whole.
        static const uint32_t tab[40] = {TQ_TABLE};
        uint64_t kb = (uint64_t)e->n_kv * 8192 * (e->head_dim / 2 + 4), n_full = 0;
        for (uint32_t i = 0; i < e->n_layers; i++) n_full += e->full_mask >> i & 1;
        uint64_t all = gpu_alloc(e, n_full * 2 * kb);
        e->kv_split = n_full * (4096ull * e->n_kv * e->head_dim * 2 + 4096ull * e->n_kv * (e->head_dim + 4));
        e->kv_hi = e->kv_split ? gpu_alloc(e, e->kv_split) : 0;
        e->lend_ctx = e->max_seq;
        if (e->max_seq > 8192) {
            if (all && e->kv_hi && e->kv_split >= n_full * 2 * kb) {
                e->tq_split = e->kv_hi - all;
                e->lend_ctx = 8192;
            } else {
                e->max_seq = 8192;   // (cannot happen: the block is 96.5 MiB, the second 8K takes 66)
            }
        }
        e->ctx_limit = e->max_seq;
        e->tq_tab = gpu_alloc(e, 256);
        if (e->tq_tab) memcpy((void*)(uintptr_t)e->tq_tab, tab, sizeof(tab));
        for (uint32_t i = 0, j = 0; all && e->tq_tab && i < e->n_layers; i++) {
            if (e->full_mask >> i & 1) {
                e->kc[i] = all + j * 2 * kb;
                e->vc[i] = e->kc[i] + kb;
                j++;
            } else {
                e->kc[i] = gpu_alloc(e, e->conv_n * 12);
                e->vc[i] = gpu_alloc(e, e->state_bytes);
            }
        }
        char line[160];
        snprintf(line, sizeof(line), "[ps4ai] TurboQuant KV cache: %u MiB for 8192 positions (+%u MiB lendable; "
                 "context %u, %u while lent)\n", (unsigned)(n_full * 2 * kb >> 20), (unsigned)(e->kv_split >> 20),
                 e->max_seq, e->lend_ctx);
        sceKernelDebugOutText(0, line);
    } else if (e->qwen35) {
        // values in int8 + a float scale per (position, kv head) (V_INT8 in shaders/qwen35.cl); each full layer's
        // k and v in two halves of max_seq / 2 positions (ATTN_SPLIT): the first halves of all the layers in one
        // block, the second halves in the next, kv_split bytes further
        uint64_t khalf = e->layer_cache / 2, vhalf = (uint64_t)e->max_seq / 2 * e->n_kv * (e->head_dim + 4), n_full = 0;
        for (uint32_t i = 0; i < e->n_layers; i++) n_full += e->full_mask >> i & 1;
        e->kv_split = n_full * (khalf + vhalf);
        uint64_t lo = gpu_alloc(e, e->kv_split);
        e->kv_hi = gpu_alloc(e, e->kv_split);
        if (lo && e->kv_hi && e->kv_hi != lo + e->kv_split) e->kv_hi = 0;   // (gpu_alloc rounds to 256 bytes)
        for (uint32_t i = 0, j = 0; lo && e->kv_hi && i < e->n_layers; i++) {
            if (e->full_mask >> i & 1) {
                e->kc[i] = lo + j * (khalf + vhalf);
                e->vc[i] = e->kc[i] + khalf;
                j++;
            } else {
                e->kc[i] = gpu_alloc(e, e->conv_n * 12);
                e->vc[i] = gpu_alloc(e, e->state_bytes);
            }
        }
    } else {
        for (uint32_t i = 0; i < e->n_layers; i++) {
            int full = e->full_mask >> i & 1;
            e->kc[i] = gpu_alloc(e, full ? e->layer_cache : e->conv_n * 12);
            e->vc[i] = gpu_alloc(e, full ? e->layer_cache : e->state_bytes);
        }
    }
    for (uint32_t i = 0; i < e->n_layers; i++)
        if (!e->kc[i] || !e->vc[i]) {
            fail(e, "caches do not fit in %u MiB", (unsigned)(e->mem_size >> 20));
            return -1;
        }
#ifdef GARLIC_EXPERIMENTAL_LOOP
    loop_init(e);
#endif
    e->x = gpu_alloc(e, e->hidden * 4);
    e->xn = gpu_alloc(e, e->hidden * 4);
    e->attn = gpu_alloc(e, (uint64_t)(e->n_heads * e->head_dim > e->n_vh * e->dv ? e->n_heads * e->head_dim
                                                                                  : e->n_vh * e->dv) * 4);
    // (the TurboQuant kernels of a kernels.bin with the batched prompt always lay it out for 16K, 256 blocks)
    uint32_t part_seq = e->max_seq;
    if (e->tq16 && part_seq < 16384) part_seq = 16384;
    e->attn_part = gpu_alloc(e, (uint64_t)e->n_heads * (part_seq / ATT_BLOCK) * (e->head_dim + 2) * 4);
    e->hmlp = gpu_alloc(e, e->inter * 4);
    e->bsum = gpu_alloc(e, (uint64_t)(e->inter > e->hidden ? e->inter : e->hidden) / 32 * 4 + 4096);
    uint32_t stage_rows = STEPS_PER_SUBMIT;
    if (e->pf && e->cpu_embed)
        stage_rows = 2 * PF_ROWS > STEPS_PER_SUBMIT ? 2 * PF_ROWS : STEPS_PER_SUBMIT;   // two batches of the prompt
    e->staging = gpu_alloc(e, (uint64_t)stage_rows * e->hidden * 4);
    // q | k | v (| output gate, Qwen3.5); the DeltaNet input projection: q | k | v | z | b | a
    e->qkv = gpu_alloc(e, (uint64_t)(e->n_heads + 2 * e->n_kv + (e->qwen35 ? e->n_heads : 0)) * e->head_dim * 4);
    e->lin = gpu_alloc(e, (e->conv_n + (uint64_t)e->n_vh * e->dv + 2 * e->n_vh + 64) * 4);
    e->o = gpu_alloc(e, e->hidden * 4);
    e->gu = gpu_alloc(e, 2 * e->inter * 4);
    e->down = gpu_alloc(e, e->hidden * 4);
    e->logits = gpu_alloc(e, (uint64_t)(e->head_idx ? e->t[e->head_idx].rows : e->vocab) * 4);
    if (e->swar) {   // int8 activations for up to PF_ROWS rows of the widest input, and the split-K partial sums
        uint32_t mc = 0, mr = 0;
        for (uint32_t i = 0; i < e->n_tensors; i++)
            if (e->t[i].fmt == 6 || e->t[i].fmt == 8) {
                if (e->t[i].cols > mc) mc = e->t[i].cols;
                if (e->t[i].rows > mr && e->t[i].rows <= SWAR_SPLIT_ROWS) mr = e->t[i].rows;
            }
        e->x8 = gpu_alloc(e, (uint64_t)PF_ROWS * mc * 4);
        e->dx8 = gpu_alloc(e, (uint64_t)PF_ROWS * mc / 32 * 4);
        e->init8 = gpu_alloc(e, (uint64_t)PF_ROWS * mc / 32 * 4);
        e->yp_rows = mr;
        e->yp = gpu_alloc(e, 16ull * mr * 4);
    }
    e->last = gpu_alloc(e, 256);
    e->history = gpu_alloc(e, 4096 * 4);
    // the batched prompt: q4i / q3i matrices (rows in tiles of 64), and PF_ROWS rows of each buffer (5.8 MiB for the 9B)
    uint64_t pf_wa = 0, pf_wh = 0;
    for (uint32_t i = 0; e->pf && i < e->n_layers; i++) {
        uint32_t b = e->layer_base[i], full = e->full_mask >> i & 1;
        uint32_t m[4] = {b + (full ? 4 : 2), b + (full ? 5 : 7), b + (full ? 6 : 8), b + (full ? 7 : 9)};
        for (int j = 0; j < 4; j++) {
            const Tensor* t = &e->t[m[j]];
            int sw = t->fmt == 6 || t->fmt == 8;
            if ((t->fmt != 3 && t->fmt != 5 && !sw) || t->rows % (sw ? 128 : 64) || t->cols % 32)
                e->pf = 0;
            if (!(j & 1) && t->rows > pf_wa) pf_wa = t->rows;   // input projection, gate|up: rows out
            if ((j & 1) && t->cols > pf_wh) pf_wh = t->cols;    // o / out projection, down: columns in
        }
    }
    pf_a_floats = (uint64_t)PF_ROWS * pf_wa, pf_h_floats = (uint64_t)PF_ROWS * pf_wh;
    if (e->pf) {
        e->pf_x = gpu_alloc(e, (uint64_t)PF_ROWS * e->hidden * 4);
        e->pf_xn = gpu_alloc(e, (uint64_t)PF_ROWS * e->hidden * 4);
        e->pf_a = gpu_alloc(e, PF_ROWS * pf_wa * 4);
        e->pf_h = gpu_alloc(e, PF_ROWS * pf_wh * 4);
        if (!e->pf_h) e->pf = 0;
    }
    if (e->k_lora_a && e->k_lora_b)
        e->lora_dots = gpu_alloc(e, (uint64_t)PF_ROWS * LORA_MAX_RANK * sizeof(float));
    e->model = gpu_alloc(e, e->weights_size);
    if (!e->model) {
        fail(e, "model does not fit in %u MiB", (unsigned)(e->mem_size >> 20));
        return -1;
    }

    int f = open(e->weights_path, O_RDONLY);
    if (f < 0) {
        fail(e, "cannot open %s", e->weights_path);
        return -1;
    }
    uint64_t done = 0, chunk = 32ull << 20;
    while (done < e->weights_size) {
        uint64_t n = e->weights_size - done < chunk ? e->weights_size - done : chunk;
        ssize_t r = read(f, (uint8_t*)(uintptr_t)e->model + done, n);
        if (r <= 0) break;
        done += r;
        if (progress) progress(user, (float)done / e->weights_size, "Cargando el modelo");
    }
    close(f);
    if (done != e->weights_size) {
        fail(e, "weights file incomplete (%llu of %llu bytes)", (unsigned long long)done,
             (unsigned long long)e->weights_size);
        return -1;
    }
    sceKernelDebugOutText(0, "[ps4ai] model loaded\n");
    if (e->head_idx && e->head_idx != e->n_tensors - 1) {   // the row -> token id table (trimmed lm_head)
        const Tensor* t = &e->t[e->n_tensors - 1];
        e->ids = malloc((size_t)t->rows * 4);
        int fi = open(e->weights_path, O_RDONLY);
        int ok = e->ids && fi >= 0 && pread(fi, e->ids, (size_t)t->rows * 4, (off_t)t->off) == (ssize_t)t->rows * 4;
        if (fi >= 0) close(fi);
        if (!ok) {
            fail(e, "cannot read the vocabulary table");
            return -1;
        }
    }
    if (e->cpu_embed) {   // the input embedding stays in the file; keep it open and cache rows
        const Tensor* t = &e->t[0];
        e->fd = open(e->weights_path, O_RDONLY);
        e->row_cache = malloc((size_t)ROW_CACHE * (t->cols / 2 + t->cols / 16));
        e->row_tag = malloc(ROW_CACHE * sizeof(int32_t));
        if (e->fd < 0 || !e->row_cache || !e->row_tag) {
            fail(e, "cannot set up the embedding rows");
            return -1;
        }
        for (int i = 0; i < ROW_CACHE; i++) e->row_tag[i] = -1;
    }
    mm_tune(e);   // the batched prompt's product kernels, fastest per shape
    if (e->gpu_pending) return -1;   // (an unresolved submission in tuning: swar_tune would begin() a new command
                                     //  buffer and rewrite staging the GPU may still be reading. A safe pre-arm
                                     //  overflow leaves gpu_pending clear, so only the ambiguous case stops
                                     //  here; like the other init failures nothing is freed and the caller
                                     //  halts on the -1)
    swar_tune(e);
    if (e->gpu_pending) return -1;   // (same, before engine_reset's memsets)
    engine_reset(e);
    return 0;
}

// Dequantized embedding row of token `tok` ("q4row": nibbles as q4, then fp16 scales) into dst.
static int fetch_row(Engine* e, uint32_t tok, float* dst) {
    const Tensor* t = &e->t[0];
    uint32_t cols = t->cols, rb = cols / 2 + cols / 16, slot = tok & (ROW_CACHE - 1);
    uint8_t* row = e->row_cache + (size_t)slot * rb;
    if (e->row_tag[slot] != (int32_t)tok) {
        if (lseek(e->fd, (off_t)(t->off + (uint64_t)tok * rb), SEEK_SET) < 0 || read(e->fd, row, rb) != (ssize_t)rb) {
            fail(e, "cannot read the embedding row of token %u", tok);
            return -1;
        }
        e->row_tag[slot] = (int32_t)tok;
    }
    const uint16_t* sc = (const uint16_t*)(row + cols / 2);
    for (uint32_t b = 0; b < cols / 32; b++) {
        uint32_t h = sc[b], ex = (h >> 10) & 31;   // fp16 -> fp32 (normal numbers)
        uint32_t f = ex ? ((h & 0x8000u) << 16) | ((ex + 112u) << 23) | ((h & 0x3FFu) << 13) : (h & 0x8000u) << 16;
        float d;
        memcpy(&d, &f, 4);
        const uint8_t* q = row + b * 16;
        for (int j = 0; j < 16; j++) {
            dst[b * 32 + j] = ((float)(q[j] & 15) - 8.0f) * d;
            dst[b * 32 + 16 + j] = ((float)(q[j] >> 4) - 8.0f) * d;
        }
    }
    return 0;
}

uint64_t engine_kv_lend(Engine* e, uint64_t* size) {
    e->epoch++;
    if (!e->kv_hi || e->loop_mode) return *size = 0, 0;   // (a request in loop mode has the block: engine_loop_begin)
    e->ctx_limit = e->lend_ctx;
    e->kv_lent = 1;
    *size = e->kv_split;
    return e->kv_hi;
}

void engine_kv_return(Engine* e) {
    e->ctx_limit = e->max_seq;
    e->kv_lent = 0;
}

#ifdef GARLIC_EXPERIMENTAL_LOOP
// ---- P3-13: a block of layers in a loop (loop_layers.h; docs/design/P3-13-capas-en-bucle-F0.md) ---------------------
// The extra passes' state (per layer of the block and pass 2..T: what pass 1 has in kc / vc) is carved from kv_hi, the
// block the voice lends to S3Gen. In loop mode the context is 8192, so kv_hi holds nothing of the conversation (with 16K
// its second half is the only thing there). Voice mode and loop mode never overlap: a request in loop mode refuses
// while kv_hi is lent (ENGINE_LOOP_LENT), and engine_kv_lend refuses while a request is in loop mode.
static uint64_t loop_attn_bytes(const Engine* e) {   // TurboQuant k + v of 8192 positions of one full-attention layer
    return (2ull * e->n_kv * 8192 * (e->head_dim / 2 + 4) + 255) & ~255ull;
}

static uint64_t loop_delta_bytes(const Engine* e) {  // conv state + delta-rule state of one DeltaNet layer
    return ((e->conv_n * 12 + 255) & ~255ull) + ((e->state_bytes + 255) & ~255ull);
}

static void loop_init(Engine* e) {
    char line[420];
    const char* why = NULL;
    if (!e->qwen35 || !e->tq) why = "needs the Qwen3.5 model with the TurboQuant cache";
    else if (!e->kv_hi || !e->kv_split) why = "kv_hi is not there";
    else if (!(e->loop_kc = calloc(2ull * e->n_layers, sizeof(uint64_t))) ||
             !(e->loop_vc = calloc(2ull * e->n_layers, sizeof(uint64_t)))) why = "no memory for its tables";
    LoopCfg ref = {12, 23, 2};   // the design's block (12 layers of the 9B)
    uint64_t t2 = 0, t3 = 0;
    if (!why && loop_cfg_valid(&ref, e->n_layers, e->full_mask)) {
        t2 = loop_extra_bytes(&ref, e->full_mask, loop_attn_bytes(e), loop_delta_bytes(e));
        ref.passes = 3;
        t3 = loop_extra_bytes(&ref, e->full_mask, loop_attn_bytes(e), loop_delta_bytes(e));
        if (t3 > e->kv_split) why = "the extra passes of layers 12..23 do not fit in kv_hi";
    }
    if (why) {   // fail closed: every loop request answers 503 (engine_loop_begin), the plain model is untouched
        free(e->loop_kc);
        free(e->loop_vc);
        e->loop_kc = e->loop_vc = NULL;
        snprintf(line, sizeof(line), "EXPERIMENTAL layer loop (P3-13): disabled, %s", why);
    } else {
        snprintf(line, sizeof(line), "EXPERIMENTAL layer loop (P3-13): extra passes' state from kv_hi (%u MiB); layers "
                 "12..23 take %.1f MiB for T=2 and %.1f MiB for T=3 (%.1f MiB per extra pass); a loop request limits "
                 "the context to 8192 and takes kv_hi from the voice", (unsigned)(e->kv_split >> 20),
                 (double)t2 / 1048576.0, (double)t3 / 1048576.0, (double)t2 / 1048576.0);
    }
    say("%s", line);
}

int engine_loop_begin(Engine* e, uint32_t start, uint32_t end, uint32_t passes, float alpha, int euler) {
    LoopCfg cfg = {start, end, passes};
    if (e->loop_mode || !loop_cfg_valid(&cfg, e->n_layers, e->full_mask) || !loop_alpha_valid(alpha)) {
        fail(e, "loop %u..%u x%u is not valid for this model (or a loop request is running)", start, end, passes);
        return ENGINE_LOOP_INVALID;
    }
    if (e->gpu_pending) {   // (the caches of the passes would be written under a GPU that may still be reading kv_hi)
        fail(e, "GPU submission unresolved; refusing to start a loop request");
        return ENGINE_LOOP_UNAVAILABLE;
    }
    uint64_t need = loop_extra_bytes(&cfg, e->full_mask, loop_attn_bytes(e), loop_delta_bytes(e));
    if (passes > 1) {
        if (e->kv_lent) {
            fail(e, "kv_hi is lent to the voice (S3Gen): leave voice mode first");
            return ENGINE_LOOP_LENT;
        }
        if (!e->loop_kc || !e->loop_vc) {
            fail(e, "the layer loop is off in this boot (see the start-up log)");
            return ENGINE_LOOP_UNAVAILABLE;
        }
        if (need > e->kv_split) {
            fail(e, "loop %u..%u x%u needs %u MiB of state, kv_hi has %u", start, end, passes, (unsigned)(need >> 20),
                 (unsigned)(e->kv_split >> 20));
            return ENGINE_LOOP_UNAVAILABLE;
        }
        // F0b: the snapshot of the stream that entered the block (PF_ROWS rows for the prompt, 1 for a step) goes in kv_hi
        // right after the extra passes' state (about 96.5 MiB of kv_hi less 43.6 MiB per extra pass of the 9B's 12..23: the
        // leftover is 9 MiB at T=3, the snapshot 0.5 MiB); with alpha == 1 nothing is reserved and nothing extra runs
        uint64_t snap = 0, snap_bytes = (uint64_t)PF_ROWS * e->hidden * 4;
        if (alpha < 1.0f) {
            if (!e->k_lerp) {
                fail(e, "this kernels.bin has no lerp_back (alpha < 1 needs the F0b kernels)");
                return ENGINE_LOOP_UNAVAILABLE;
            }
            if (need + snap_bytes > e->kv_split) {
                fail(e, "loop %u..%u x%u alpha %.3f needs %u MiB of state + %u KiB of snapshot, kv_hi has %u MiB", start,
                     end, passes, (double)alpha, (unsigned)(need >> 20), (unsigned)(snap_bytes >> 10),
                     (unsigned)(e->kv_split >> 20));
                return ENGINE_LOOP_UNAVAILABLE;
            }
            snap = e->kv_hi + need;
        }
        e->loop_snap = snap;
        uint64_t kb = 2ull * e->n_kv * 8192 * (e->head_dim / 2 + 4) / 2, cur = e->kv_hi;
        for (uint32_t p = 1; p < passes; p++)
            for (uint32_t i = start; i <= end; i++) {
                uint64_t* k = &e->loop_kc[(p - 1) * e->n_layers + i];
                uint64_t* v = &e->loop_vc[(p - 1) * e->n_layers + i];
                if (e->full_mask >> i & 1) {
                    *k = cur, *v = cur + kb;
                    cur += loop_attn_bytes(e);
                } else {
                    *k = cur, *v = cur + ((e->conv_n * 12 + 255) & ~255ull);
                    memset((void*)(uintptr_t)*k, 0, e->conv_n * 12);
                    memset((void*)(uintptr_t)*v, 0, e->state_bytes);
                    cur += loop_delta_bytes(e);
                }
            }
        __asm__ volatile("sfence" ::: "memory");
        e->s3.loaded = 0;   // (S3Gen's weights, kept in kv_hi after voice mode, are gone: voice mode reads them again)
    }
    e->loop_mode = 1;
    e->loop_start = start, e->loop_end = end, e->loop_passes = passes;
    e->loop_alpha = passes > 1 ? alpha : 1.0f;
    e->loop_euler = passes > 1 && euler ? 1 : 0;
    if (passes <= 1) e->loop_snap = 0;
    e->loop_saved_ctx = e->ctx_limit;
    if (e->ctx_limit > 8192) e->ctx_limit = 8192;
    e->epoch++;
    return ENGINE_LOOP_OK;
}

void engine_loop_end(Engine* e) {
    if (!e->loop_mode) return;
    e->loop_mode = 0;
    e->loop_passes = 0;
    e->loop_snap = 0;
    e->loop_alpha = 1.0f;
    e->loop_euler = 0;
    e->ctx_limit = e->loop_saved_ctx;
    e->epoch++;
}
#endif

void engine_reset(Engine* e) {
    e->epoch++;
    if (e->gpu_pending) {   // (an unresolved submission may still be running: clearing the states would rewrite
        fail(e, "reset refused: a GPU submission is unresolved");   //  memory it may be reading)
        return;
    }
    for (uint32_t i = 0; i < e->n_layers; i++)
        if (!(e->full_mask >> i & 1)) {
            memset((void*)(uintptr_t)e->kc[i], 0, e->conv_n * 12);
            memset((void*)(uintptr_t)e->vc[i], 0, e->state_bytes);
        }
    __asm__ volatile("sfence" ::: "memory");
#ifdef GARLIC_SPEC
    spec_reset(e);
#endif
}

// ---- command buffer ----------------------------------------------------------------------------------------------

static void put(Engine* e, uint32_t w) {
    if (e->ndw < e->dcb_cap) e->dcb[e->ndw] = w;
    e->ndw++;
}

static void pkt3(Engine* e, uint32_t op, int n, int compute) {
    put(e, (3u << 30) | ((uint32_t)(n - 1) << 16) | (op << 8) | (compute ? 2 : 0));
}

static void set_sh(Engine* e, uint32_t reg, int n, const uint32_t* v) {
    pkt3(e, 0x76, n + 1, 0);
    put(e, reg);
    for (int i = 0; i < n; i++) put(e, v[i]);
}

static void set_sh1(Engine* e, uint32_t reg, uint32_t a) { set_sh(e, reg, 1, &a); }

// ACQUIRE_MEM over all memory: the cache actions in cntl (CP_COHER_CNTL), waiting for them to finish.
static void acquire(Engine* e, uint32_t cntl) {
    pkt3(e, 0x58, 6, 0);
    put(e, cntl);
    put(e, 0xFFFFFFFF);
    put(e, 0);
    put(e, 0);
    put(e, 0);
    put(e, 0x0A);
}

static void eop(Engine* e, uint32_t event, uint64_t addr, uint32_t data_sel, uint32_t value) {
    pkt3(e, 0x47, 5, 0);
    put(e, event);
    put(e, (uint32_t)addr);
    put(e, (uint32_t)((addr >> 32) & 0xFFFF) | (data_sel << 29));
    put(e, value);
    put(e, 0);
}

// Kernel arguments as the compiler lays out the C struct: 'p' pointer (8 bytes), 'u' uint, 'f' float.
static uint64_t args_v(Engine* e, const char* spec, ...) {
    uint32_t off = (e->kargs_used + 63) & ~63u;
    uint8_t* p = e->kargs + off;
    uint32_t pos = 0;
    va_list ap;
    va_start(ap, spec);
    for (const char* s = spec; *s; s++) {
        if (*s == 'p') {
            pos = (pos + 7) & ~7u;
            uint64_t v = va_arg(ap, uint64_t);
            memcpy(p + pos, &v, 8);
            pos += 8;
        } else if (*s == 'u') {
            uint32_t v = va_arg(ap, uint32_t);
            memcpy(p + pos, &v, 4);
            pos += 4;
        } else {
            float v = (float)va_arg(ap, double);
            memcpy(p + pos, &v, 4);
            pos += 4;
        }
    }
    va_end(ap);
    e->kargs_used = off + pos;
    return (uint64_t)(uintptr_t)p;
}

// args(e, "spec", values...): the spec must name every value passed, checked when compiling. A spec with one letter
// too many would make va_arg read stack garbage into a kernel's arguments.
#define NARGS_(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, _13, _14, _15, _16, N, ...) N
#define NARGS(...) NARGS_(__VA_ARGS__, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0)
#define args(e, spec, ...) \
    (sizeof(char[sizeof(spec) - 1 == NARGS(__VA_ARGS__) ? 1 : -1]) ? args_v(e, spec, __VA_ARGS__) : 0)

static void dispatch(Engine* e, const GpuKernel* k, uint64_t kargs, uint32_t groups, uint32_t threads) {
    uint32_t pgm[2] = {(uint32_t)(k->addr >> 8), (uint32_t)((k->addr >> 40) & 0xFF)};
    uint32_t rsrc[2] = {k->rsrc1, k->rsrc2};
    uint32_t nthr[3] = {threads, 1, 1};
    uint32_t user[6] = {0, 0, 0, 0, (uint32_t)kargs, (uint32_t)(kargs >> 32)};
    set_sh(e, SH_PGM_LO, 2, pgm);
    set_sh(e, SH_PGM_RSRC1, 2, rsrc);
    set_sh(e, SH_NUM_THREAD_X, 3, nthr);
    set_sh(e, SH_USER_DATA_0, (int)k->user_sgprs, user);
    pkt3(e, 0x15, 4, 1);   // DISPATCH_DIRECT
    put(e, groups);
    put(e, 1);
    put(e, 1);
    put(e, 1);
    pkt3(e, 0x46, 1, 0);   // EVENT_WRITE CS_PARTIAL_FLUSH: wait for the dispatch to finish...
    put(e, EV_CS_PARTIAL_FLUSH);
    acquire(e, COHER_TCL1_KCACHE);   // ...and drop stale L1 / scalar cache lines before the next one
}

static uint64_t W(Engine* e, uint32_t idx) { return (uint64_t)(uintptr_t)e->model + e->t[idx].off; }

uint32_t engine_token_of(const Engine* e, uint32_t row) { return e->ids && row < e->vocab ? e->ids[row] : row; }

int32_t engine_row_of(const Engine* e, uint32_t token) {
    if (!e->ids) return token < e->vocab ? (int32_t)token : -1;
    for (uint32_t r = 0; r < e->vocab; r++)
        if (e->ids[r] == token) return (int32_t)r;
    return -1;
}

#ifdef GARLIC_SPEC
// (the token engine_run or engine_spec_step drew last has its row at hand)
static int32_t engine_row_of_fast(const Engine* e, uint32_t token) {
    if (e->ids && e->last_row < e->vocab && e->ids[e->last_row] == token) return (int32_t)e->last_row;
    return engine_row_of(e, token);
}
#endif

// ---- SWAR products on q4s weights (shaders/spec.h) ----------------------------------------------------------------
// Y[t] (+)= W X[t] for n rows of X (row-major, cols floats each) into Y rows of t->rows: the activations go to int8
// per block of 32 once (quant_x8), then the weights are read once per group of up to 4 rows (swar_mv<n>), with the
// variant swar_tune found fastest for this shape and count (split-K ones add their parts with sum_split).
// gate (0 = none): a GPU word; when it is not 0 the kernels do nothing (the draft chain after it stopped).
#include "engine_swar.inc"

static void matvec(Engine* e, uint32_t idx, uint64_t x, uint64_t y) {
    const Tensor* t = &e->t[idx];
    uint64_t w = W(e, idx);
    if (t->fmt == 6 || t->fmt == 8) {
        swar_mm(e, idx, x, y, 1, 0, 0);
        return;
    }
    if (t->fmt == 3 || t->fmt == 5) {   // q4i / q3i: block sums of x, then one lane per row (4 waves per tile
        uint32_t waves = t->rows < 4096 || t->cols < 4096 ? 8 : 4;   // of 64 rows, 8 for small matrices)
        const GpuKernel* k = t->fmt == 5 ? (waves == 8 ? e->k_mv38 : e->k_mv3) : (waves == 8 ? e->k_mvi8 : e->k_mvi);
        dispatch(e, e->k_bsum, args(e, "ppu", x, e->bsum, t->cols), (t->cols / 32 + 255) / 256, 256);
        dispatch(e, k, args(e, "pppppu", w, w + t->scales, x, e->bsum, y, t->cols), t->rows / 64, 64 * waves);
        return;
    }
    dispatch(e, e->k_mv, args(e, "ppppu", w, w + t->scales, x, y, t->cols), t->rows / 4, 64);
}

// The staged adapter's contribution to a matrix the base matvec just computed (shaders/lora.h): y's covered rows
// get += B * (A * x), the fp32 activations the base read, never its quantized intermediate. Cheap no-ops without
// an adapter (one pointer test per matvec site), without the kernels (an older kernels.bin: adapters cannot be
// activated anyway), or when this layer/matrix has no block in the plan (that layer stays base). Prefill dispatches
// n rows per call (one workgroup each, y advancing y_stride -- the full matrix's rows, which is how mmr lays them).
static void lora_delta_ex(Engine* e, uint32_t layer, uint32_t tidx, uint64_t x, uint64_t y, uint32_t y_stride,
                          uint32_t n, int is_decode) {
    if (!e->lora || !e->k_lora_mv || (n > 1 && !e->k_lora_mvr)) return;   // (main.c refuses activation without
                                                                          // both kernels; this is the seat belt)
    const LoraPlanSlot* s = lora_plan_slot(e->lora, layer, tidx);
    if (!s) return;
    if (is_decode) e->lora_decode_dispatches++; else e->lora_prefill_dispatches++;
    uint64_t ab = (uint64_t)(uintptr_t)e->lora->mem + s->off;
    uint32_t rows = s->y1 - s->y0;
    if (e->k_lora_a && e->k_lora_b && e->lora_dots && n >= 1 && n <= PF_ROWS && s->rank > 0 &&
        s->rank <= LORA_MAX_RANK && rows > 0) {
        dispatch(e, e->k_lora_a, args(e, "pppuuu", ab, x, e->lora_dots, s->rank, s->d_in, n), n * s->rank, 256);
        dispatch(e, e->k_lora_b,
                 args(e, "pppuuuuuu", ab, e->lora_dots, y, s->rank, s->d_in, s->y0, rows, y_stride, n),
                 n * ((rows + 255u) >> 8), 256);
        return;
    }
    if (n <= 1)
        dispatch(e, e->k_lora_mv, args(e, "pppuuuu", ab, x, y, s->rank, s->d_in, s->y0, rows), 1, 64);
    else
        dispatch(e, e->k_lora_mvr,
                 args(e, "pppuuuuuu", ab, x, y, s->rank, s->d_in, s->y0, rows, y_stride, n), n, 64);
}

static void lora_delta(Engine* e, uint32_t layer, uint32_t tidx, uint64_t x, uint64_t y, uint32_t y_stride,
                       uint32_t n) {
    lora_delta_ex(e, layer, tidx, x, y, y_stride, n, n <= 1);
}

void engine_lora_counts(const Engine* e,uint64_t* decode,uint64_t* prefill) {
    *decode=e->lora_decode_dispatches; *prefill=e->lora_prefill_dispatches;
}

#ifdef GARLIC_EXPERIMENTAL_LOOP
// The layer after i in the walk of the layers (loop_layers.h), and the pass it is in (*pass, 0 = the first). Without an
// active loop (passes <= 1) it is i + 1 and the pass stays 0. A layer's state in pass p > 0 is loop_kc/vc[(p - 1) *
// n_layers + i] (engine_loop_begin), not kc/vc[i].
static uint32_t layer_next(const Engine* e, uint32_t i, uint32_t* pass) {
    if (e->loop_passes <= 1) return i + 1;
    LoopCfg cfg = {e->loop_start, e->loop_end, e->loop_passes};
    uint32_t next_layer, next_pass;
    if (!loop_next(&cfg, e->n_layers, i, *pass, &next_layer, &next_pass)) return e->n_layers;
    *pass = next_pass;
    return next_layer;
}
#endif

static void step(Engine* e, uint32_t pos, uint32_t forced, uint32_t slot, int sample, float inv_temp,
                 uint32_t seed) {
    int shared = e->k_delta_ref && !e->delta_legacy;
    const GpuKernel* norm = shared ? e->k_rmsr : e->k_rmsnorm;
    if (e->cpu_embed) {   // the CPU put this token's row in staging slot `slot`
        uint64_t src = e->staging + (uint64_t)slot * e->hidden * 4;
        dispatch(e, e->k_copy, args(e, "ppu", src, e->x, e->hidden), e->hidden / 256, 256);
    } else {
        uint64_t emb = W(e, 0);
        dispatch(e, e->k_embed, args(e, "pppupu", emb, emb + e->t[0].scales, e->last, forced, e->x, e->hidden),
                 1, 256);
    }
#ifdef GARLIC_EXPERIMENTAL_LOOP
    uint32_t pass = 0;
    for (uint32_t i = 0; i < e->n_layers; i = layer_next(e, i, &pass)) {
#else
    for (uint32_t i = 0; i < e->n_layers; i++) {
#endif
        // full attention: attn_norm, mlp_norm, q_norm, k_norm, wqkv, wo, wgu, wdown
        // Gated DeltaNet:  attn_norm, mlp_norm, w_in, conv, A, dt_bias, gnorm, wout, wgu, wdown
        uint32_t b = e->layer_base[i];
        int full = e->full_mask >> i & 1;
        uint32_t mlp = b + (full ? 6 : 8);
        uint64_t kc = e->kc[i], vc = e->vc[i];
#ifdef GARLIC_EXPERIMENTAL_LOOP
        if (pass) kc = e->loop_kc[(pass - 1) * e->n_layers + i], vc = e->loop_vc[(pass - 1) * e->n_layers + i];
        if ((pass || e->loop_euler) && i == e->loop_start && e->loop_snap)   // F0b: the stream entering this extra pass (F0c: every pass)
            dispatch(e, e->k_copy, args(e, "ppu", e->x, e->loop_snap, e->hidden), e->hidden / 256, 256);
#endif
        dispatch(e, norm, args(e, "pppuf", e->x, W(e, b), e->xn, e->hidden, (double)e->eps), 1, 256);
        if (!full) {
            uint32_t vd = e->n_vh * e->dv;
            matvec(e, b + 2, e->xn, e->lin);
            lora_delta(e, i, b + 2, e->xn, e->lin, 0, 1);
#ifdef GARLIC_SPEC
            if (!shared || !spec_conv_single(e,e->lin,W(e,b+3),kc,e->t[b+2].rows))
#endif
            dispatch(e, e->k_conv, args(e, "pppu", e->lin, W(e, b + 3), kc, (uint32_t)e->conv_n),
                     (uint32_t)(e->conv_n + 255) / 256, 256);
            if (e->k_delta_ref && !e->delta_legacy)
                dispatch(e, e->k_delta_ref,
                         args(e, "ppppppuufuupu", e->lin, W(e, b + 4), W(e, b + 5), vc, W(e, b + 6), e->attn,
                              e->n_kh, e->n_vh, (double)e->eps, e->t[b + 2].rows, 1u, (uint64_t)0, 1u),
                         e->n_vh, 256);
            else dispatch(e, e->k_delta,
                     args(e, "ppppppuuf", e->lin, W(e, b + 4), W(e, b + 5), vc, W(e, b + 6), e->attn, e->n_kh,
                          e->n_vh, (double)e->eps),
                     e->n_vh, 256);
            matvec(e, b + 7, e->attn, e->o);
            lora_delta(e, i, b + 7, e->attn, e->o, 0, 1);
            (void)vd;
            goto mlp_block;
        }
        matvec(e, b + 4, e->xn, e->qkv);
        lora_delta(e, i, b + 4, e->xn, e->qkv, 0, 1);
        // attention in blocks of 64 positions (one group per block and kv head), then merge the blocks
        uint32_t blocks = pos / ATT_BLOCK + 1;
        double sc = 1.0 / sqrt((double)e->head_dim);
        if (e->tq) {   // TurboQuant cache: q rotated, k and v in 4 bits; the merge (always) rotates the output back
            // (tq_split: where positions 8192.. are; an older kernels.bin ignores the last argument)
            dispatch(e, e->k_qk_tq,
                     args(e, "pppppppuuufp", e->qkv, W(e, b + 2), W(e, b + 3), e->rope, kc, vc, e->tq_tab, pos,
                          e->n_heads, e->n_kv, (double)e->eps, e->tq_split),
                     e->n_heads + 2 * e->n_kv, 64);
            dispatch(e, e->k_attn_tq,
                     args(e, "pppppuuufp", e->qkv, kc, vc, e->attn_part, e->tq_tab, pos, e->n_heads, e->n_kv, sc,
                          e->tq_split),
                     blocks * e->n_kv, 256);
            dispatch(e, e->k_comb_tq, args(e, "pppuu", e->attn_part, e->attn, e->tq_tab, e->n_heads, blocks),
                     e->n_heads, 256);
        } else {
            // (Qwen3.5: one more argument, where the second half of the cache is)
            dispatch(e, e->k_qk,
                     e->qwen35 ? args(e, "ppppppuuufp", e->qkv, W(e, b + 2), W(e, b + 3), e->rope, kc, vc, pos,
                                      e->n_heads, e->n_kv, (double)e->eps, e->kv_split)
                               : args(e, "ppppppuuuf", e->qkv, W(e, b + 2), W(e, b + 3), e->rope, kc, vc, pos,
                                      e->n_heads, e->n_kv, (double)e->eps),
                     e->n_heads + 2 * e->n_kv, 64);
            // a context of one block is finished by attn_part itself
            dispatch(e, e->k_attn,
                     e->qwen35 ? args(e, "pppppuuufp", e->qkv, kc, vc, e->attn_part, e->attn, pos, e->n_heads, e->n_kv,
                                      sc, e->kv_split)
                               : args(e, "pppppuuuf", e->qkv, kc, vc, e->attn_part, e->attn, pos, e->n_heads, e->n_kv,
                                      sc),
                     blocks * e->n_kv, 256);
            if (blocks > 1)
                dispatch(e, e->k_attn_comb, args(e, "ppuu", e->attn_part, e->attn, e->n_heads, blocks), e->n_heads,
                         e->head_dim);
        }
        if (e->qwen35) {   // output gate: attn *= sigmoid(gate), the gate rows follow q, k, v in the projection
            uint32_t n = e->n_heads * e->head_dim;
            uint64_t gate = e->qkv + (uint64_t)(e->n_heads + 2 * e->n_kv) * e->head_dim * 4;
            if(shared)dispatch(e,e->k_sigr,args(e,"ppuuu",e->attn,gate,n,e->t[b+4].rows,1u),(n+255)/256,256);
            else dispatch(e, e->k_sig, args(e, "ppu", e->attn, gate, n), (n + 255) / 256, 256);
        }
        matvec(e, b + 5, e->attn, e->o);
        lora_delta(e, i, b + 5, e->attn, e->o, 0, 1);
    mlp_block:
        dispatch(e, e->k_add, args(e, "ppu", e->x, e->o, e->hidden), e->hidden / 256, 256);
        dispatch(e, norm, args(e, "pppuf", e->x, W(e, b + 1), e->xn, e->hidden, (double)e->eps), 1, 256);
        matvec(e, mlp, e->xn, e->gu);
        lora_delta(e, i, mlp, e->xn, e->gu, 0, 1);
        if(shared)dispatch(e,e->k_silur,args(e,"ppuu",e->gu,e->hmlp,e->inter,1u),(e->inter+255)/256,256);
        else dispatch(e, e->k_silu, args(e, "ppu", e->gu, e->hmlp, e->inter), (e->inter + 255) / 256, 256);
        matvec(e, mlp + 1, e->hmlp, e->down);
        lora_delta(e, i, mlp + 1, e->hmlp, e->down, 0, 1);
        dispatch(e, e->k_add, args(e, "ppu", e->x, e->down, e->hidden), e->hidden / 256, 256);
#ifdef GARLIC_EXPERIMENTAL_LOOP
        if ((pass || e->loop_euler) && i == e->loop_end && e->loop_snap)   // F0b: x = x_in + alpha * (x - x_in) (F0c: every pass)
            dispatch(e, e->k_lerp, args(e, "ppfu", e->x, e->loop_snap, (double)e->loop_alpha, e->hidden),
                     e->hidden / 256, 256);
#endif
    }
    if (sample) {
        dispatch(e, norm, args(e, "pppuf", e->x, W(e, 1), e->xn, e->hidden, (double)e->eps), 1, 256);
        matvec(e, e->head_idx, e->xn, e->logits);
        // min-p 0.05: drop tokens under 5 % of the top token's probability (gap T * ln 20 in logits)
        double min_gap = inv_temp > 0.0f ? 2.9957 / inv_temp : 0.0;
        dispatch(e, e->k_sample, args(e, "pufuppuf", e->logits, e->vocab, (double)inv_temp, seed, e->last, e->history, 0,
                                      min_gap),
                 1, 256);
    }
}

// ---- the prompt in batches (shaders/prefill.h) -------------------------------------------------------------------
#include "engine_prefill.inc"
// ---- speech to text: Parakeet TDT 0.6B v3 -----------------------------------------------------------------------
#include "engine_stt.inc"
// ---- test: can the GPU use the app's flexible memory (the system RAM that malloc uses)? -------------------------
// Maps 64 MiB with GPU permissions, copies through it with copy_f32 both ways and checks the data, then times a
// 32 MiB copy inside it. Logs everything with say() (main.c).
void say(const char* fmt, ...);

int engine_flex_test(Engine* e) {
    size_t avail = 0;
    ((int32_t(*)(size_t*))sceKernelAvailableFlexibleMemorySize)(&avail);
    say("flex: available %u MiB; GPU memory used %u of %u MiB", (unsigned)(avail >> 20), (unsigned)(e->next >> 20),
        (unsigned)(e->mem_size >> 20));
    const size_t sz = 64ull << 20;
    static const int prots[] = {0x33, 0x13};
    for (int pi = 0; pi < 2; pi++) {
        void* p = NULL;
        int r = sceKernelMapFlexibleMemory(&p, sz, prots[pi], 0);
        say("flex: map 64 MiB prot 0x%02x -> 0x%08x at %p", prots[pi], (unsigned)r, p);
        if (r) continue;
        float* f = p;
        uint32_t n = e->hidden;
        for (uint32_t i = 0; i < n; i++) f[i] = i * 0.5f + 1;
        float* gx = (float*)(uintptr_t)e->x;
        memset(gx, 0, n * 4);
        begin(e);
        dispatch(e, e->k_copy, args(e, "ppu", (uint64_t)(uintptr_t)f, e->x, n), n / 256, 256);
        int ok_read = submit(e) == 0;
        for (uint32_t i = 0; ok_read && i < n; i++)
            if (gx[i] != i * 0.5f + 1) ok_read = 0;
        float* f2 = f + (16u << 20) / 4;
        memset(f2, 0, n * 4);
        int ok_write = 0;
        if (prots[pi] & 0x20) {
            begin(e);
            dispatch(e, e->k_copy, args(e, "ppu", e->x, (uint64_t)(uintptr_t)f2, n), n / 256, 256);
            ok_write = submit(e) == 0;
            for (uint32_t i = 0; ok_write && i < n; i++)
                if (f2[i] != i * 0.5f + 1) ok_write = 0;
        }
        say("flex: GPU read %s, GPU write %s", ok_read ? "OK" : "FAILED", prots[pi] & 0x20 ? (ok_write ? "OK" : "FAILED") : "not tried");
        if (ok_read && ok_write) {   // bandwidth: 32 MiB from the first half to the second
            uint32_t m = (32u << 20) / 4;
            begin(e);
            dispatch(e, e->k_copy, args(e, "ppu", (uint64_t)(uintptr_t)f, (uint64_t)(uintptr_t)(f + m), m), m / 256, 256);
            if (submit(e) == 0)
                say("flex: 32 MiB copy in %.2f ms (%.1f GB/s read+write)", e->last_gpu_seconds * 1e3,
                    64.0 * 1.048576e6 / 1e9 / e->last_gpu_seconds / 1e3 * 1e3);
            begin(e);   // the same inside Garlic memory, for comparison: model weights as the source
            dispatch(e, e->k_copy, args(e, "ppu", e->model, (uint64_t)(uintptr_t)f, m), m / 256, 256);
            if (submit(e) == 0)
                say("flex: 32 MiB Garlic -> flexible in %.2f ms", e->last_gpu_seconds * 1e3);
        }
        sceKernelMunmap(p, sz);
        return ok_read;
    }
    return 0;
}

// Parakeet's weights in system memory (the 9B) are released while Python runs, and come back after (see engine.h).
// With the weights in GPU memory (the 4B, flex_len 0): nothing to do.
// The memory itself stays mapped: Python borrows it (asr_lent: its heap and its thread's stack) and the weights are
// read back into it afterwards. Given back to the system, it would have to be mapped again, and the 338 MiB might no
// longer be free.
void asr_release(Engine* e) {
    Asr* a = &e->asr;
    if (!a->flex_len || a->unloaded) return;
    a->ready = 0;
    a->unloaded = 1;
}

void* asr_lent(Engine* e, uint64_t* size) {
    Asr* a = &e->asr;
    *size = a->flex_len && a->unloaded && a->model ? a->flex_len : 0;
    return *size ? (void*)(uintptr_t)a->model : NULL;
}

int asr_reload(Engine* e) {
    Asr* a = &e->asr;
    if (!a->flex_len || !a->unloaded) return a->ready ? 0 : -1;
    void* fm = (void*)(uintptr_t)a->model;   // (still mapped: see asr_release)
    if (!fm) {
        int r = sceKernelMapFlexibleMemory(&fm, a->flex_len, 0x33, 0);
        if (r) {
            fail(e, "no system memory for the dictation weights (0x%08x)", (unsigned)r);
            return -1;
        }
    }
    int f = open(a->path, O_RDONLY);
    uint64_t done = 0;
    while (f >= 0 && done < a->size) {
        uint64_t n = a->size - done < (32ull << 20) ? a->size - done : 32ull << 20;
        ssize_t got = read(f, (uint8_t*)fm + done, n);
        if (got <= 0) break;
        done += got;
    }
    if (f >= 0) close(f);
    a->model = (uint64_t)(uintptr_t)fm;   // (kept mapped even if the read fails: the next dictation tries again)
    if (done != a->size) {
        fail(e, "cannot read %s", a->path);
        return -1;
    }
    a->unloaded = 0;
    a->ready = 1;
    return 0;
}

#include "engine_t3.inc"
#include "engine_s3g.inc"

#ifdef GARLIC_SPEC
#include "engine_spec.inc"
#endif
