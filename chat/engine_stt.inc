// Mel features on the CPU, encoder on the GPU in one submission, then the TDT greedy loop, one GPU step per decision
// (prediction network when a token was emitted, joint, argmax).

static const AsrTensor* at(Engine* e, const char* name) {
    for (uint32_t i = 0; i < e->asr.nt; i++)
        if (!strcmp(e->asr.t[i].name, name)) return &e->asr.t[i];
    return NULL;
}

static uint64_t AW(Engine* e, const char* name) {
    const AsrTensor* t = at(e, name);
    return t ? e->asr.model + t->off : 0;
}

static uint64_t AWf(Engine* e, const char* fmt, int i) {
    char n[32];
    snprintf(n, sizeof(n), fmt, i);
    return AW(e, n);
}

int asr_init(Engine* e, const char* dir) {
    Asr* a = &e->asr;
    memset(a, 0, sizeof(*a));
    char path[256];
    size_t size;
    snprintf(path, sizeof(path), "%s/asr.idx", dir);
    uint8_t* d = read_file(path, &size);
    if (!d || memcmp(d, "PASR", 4)) {
        free(d);
        return -1;
    }
    memcpy(&a->nt, d + 4, 4);
    memcpy(a->path, d + 8, 128);
    a->path[128] = 0;
    weights_locate(a->path);
    memcpy(&a->size, d + 136, 8);
    a->t = calloc(a->nt, sizeof(AsrTensor));
    for (uint32_t i = 0; i < a->nt; i++) {
        const uint8_t* r = d + 144 + i * 64;
        memcpy(a->t[i].name, r, 32);
        a->t[i].name[31] = 0;
        memcpy(&a->t[i].off, r + 32, 8);
        memcpy(&a->t[i].size, r + 40, 8);
        memcpy(&a->t[i].rows, r + 48, 4);
        memcpy(&a->t[i].cols, r + 52, 4);
        memcpy(&a->t[i].scales, r + 56, 8);
    }
    free(d);
    snprintf(path, sizeof(path), "%s/asr_vocab.bin", dir);
    a->vocab = read_file(path, &size);
    if (!a->vocab || memcmp(a->vocab, "PVOC", 4)) return -1;
    a->piece = malloc(8192 * sizeof(uint32_t));
    for (uint32_t i = 0, o = 8; i < 8192; i++) {
        a->piece[i] = o;
        o += 2 + (a->vocab[o] | a->vocab[o + 1] << 8);
    }

    // memory: weights, then a scratch arena sized to what is left (143360 bytes per encoder frame)
    uint64_t in_gpu = a->size;
    uint64_t room = e->mem_size - ((e->next + 255) & ~255ull);
    if (room < a->size + (256 << 10) + 400 * 143360ull) {
        // no room in GPU memory (the 9B with T3): the weights in flexible (system) memory, where the GPU reads them
        // almost as fast; Python borrows that memory (asr_release)
        void* fm = NULL;
        uint64_t len = (a->size + 0x3FFF) & ~0x3FFFull;
        int r = sceKernelMapFlexibleMemory(&fm, len, 0x33, 0);
        say("asr: weights (%u MiB) in flexible memory -> 0x%08x", (unsigned)(len >> 20), (unsigned)r);
        if (r == 0) a->model = (uint64_t)(uintptr_t)fm, in_gpu = 0, a->flex_len = len;
    }
    uint64_t free_bytes = e->mem_size - ((e->next + 255) & ~255ull);
    uint64_t small = 256 << 10;
    if (free_bytes < in_gpu + small + 50 * 143360ull) return -1;   // not even 4 s of audio
    uint64_t mf = (free_bytes - in_gpu - small) / 143360ull;
    a->max_frames = (uint32_t)(mf > 400 ? 400 : mf);
    if (in_gpu) a->model = gpu_alloc(e, a->size);
    int f = open(a->path, O_RDONLY);
    if (f < 0) return -1;
    uint64_t done = 0;
    while (done < a->size) {
        uint64_t n = a->size - done < (32ull << 20) ? a->size - done : 32ull << 20;
        ssize_t r = read(f, (uint8_t*)(uintptr_t)a->model + done, n);
        if (r <= 0) break;
        done += r;
    }
    close(f);
    if (done != a->size) return -1;
    a->mel = malloc(128 * 257 * 4);
    memcpy(a->mel, (void*)(uintptr_t)AW(e, "mel"), 128 * 257 * 4);

    uint32_t MF = a->max_frames;
    uint64_t T2max = 2ull * MF + 2;
    a->sub_a = gpu_alloc(e, T2max * 32 * 256 * 4);      // conv1+dw1 out, then dw2 out; then the encoder buffers
    a->sub_b = gpu_alloc(e, T2max * 32 * 256 * 4);      // pw1 out, then pw2 out
    a->mel_in = gpu_alloc(e, (8ull * MF + 16) * 128 * 4);
    a->pe = gpu_alloc(e, 2ull * MF * 1024 * 4);
    a->ws_begin = a->sub_a, a->ws_end = a->pe + 2ull * MF * 1024 * 4;
    uint64_t p = a->sub_a;
    a->x = p, p += MF * 1024 * 4;
    a->h = p, p += MF * 1024 * 4;
    a->f = p, p += MF * 4096 * 4;
    a->qkv = p, p += MF * 3072 * 4;
    a->r = p, p += 2ull * MF * 1024 * 4;
    a->att = p, p += MF * 1024 * 4;
    a->g2 = p, p += MF * 2048 * 4;
    a->g = p, p += MF * 1024 * 4;
    a->encp = p;
    a->xh0 = gpu_alloc(e, 1280 * 4);
    a->xh1 = gpu_alloc(e, 1280 * 4);
    a->c0 = gpu_alloc(e, 640 * 4);
    a->c1 = gpu_alloc(e, 640 * 4);
    a->gates = gpu_alloc(e, 2560 * 4);
    a->dec = gpu_alloc(e, 640 * 4);
    a->jin = gpu_alloc(e, 640 * 4);
    a->logits = gpu_alloc(e, 8256 * 4);
    a->res = gpu_alloc(e, 256);
    a->dummy = gpu_alloc(e, 640 * 4);
    if (!a->dummy) return -1;
    a->ready = 1;
    return 0;
}

static void fft512(double* re, double* im) {   // in place, radix 2
    const int n = 512;
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            double t = re[i];
            re[i] = re[j], re[j] = t;
            t = im[i];
            im[i] = im[j], im[j] = t;
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        double ang = -2.0 * M_PI / len, wr = cos(ang), wi = sin(ang);
        for (int i = 0; i < n; i += len) {
            double cr = 1.0, ci = 0.0;
            for (int k = 0; k < len / 2; k++) {
                double ur = re[i + k], ui = im[i + k];
                double vr = re[i + k + len / 2] * cr - im[i + k + len / 2] * ci;
                double vi = re[i + k + len / 2] * ci + im[i + k + len / 2] * cr;
                re[i + k] = ur + vr, im[i + k] = ui + vi;
                re[i + k + len / 2] = ur - vr, im[i + k + len / 2] = ui - vi;
                double t = cr * wr - ci * wi;
                ci = cr * wi + ci * wr, cr = t;
            }
        }
    }
}

// log-mel features as pc/parakeet_ref.py: features() -> out [T = n / 160][128]
static int asr_features(Engine* e, const float* audio, int n, float* out) {
    int T = n / 160;
    float* x = malloc((n + 512) * sizeof(float));
    double* mel = malloc((size_t)T * 128 * sizeof(double));
    if (!x || !mel) {
        free(x), free(mel);
        return -1;
    }
    memset(x, 0, (n + 512) * sizeof(float));
    for (int i = 0; i < n; i++) x[256 + i] = i ? audio[i] - 0.97f * audio[i - 1] : audio[0];
    double win[512] = {0}, re[512], im[512], spec[257];
    for (int k = 0; k < 400; k++) win[56 + k] = 0.5 - 0.5 * cos(2.0 * M_PI * k / 399.0);
    for (int t = 0; t < T; t++) {
        for (int k = 0; k < 512; k++) re[k] = x[t * 160 + k] * win[k], im[k] = 0.0;
        fft512(re, im);
        for (int k = 0; k < 257; k++) spec[k] = re[k] * re[k] + im[k] * im[k];
        for (int m = 0; m < 128; m++) {
            const float* fb = e->asr.mel + m * 257;
            double s = 0.0;
            for (int k = 0; k < 257; k++) s += fb[k] * spec[k];
            mel[t * 128 + m] = log(s + 5.9604644775390625e-8);
        }
    }
    for (int m = 0; m < 128; m++) {
        double mean = 0.0, var = 0.0;
        for (int t = 0; t < T; t++) mean += mel[t * 128 + m];
        mean /= T;
        for (int t = 0; t < T; t++) var += (mel[t * 128 + m] - mean) * (mel[t * 128 + m] - mean);
        double sd = sqrt(var / (T - 1)) + 1e-5;
        for (int t = 0; t < T; t++) out[t * 128 + m] = (float)((mel[t * 128 + m] - mean) / sd);
    }
    free(x), free(mel);
    return 0;
}

static void amm(Engine* e, const char* key, uint64_t X, uint64_t Y, uint32_t n, const char* bias, uint32_t act,
                double alpha, double beta) {
    const AsrTensor* t = at(e, key);
    uint64_t w = e->asr.model + t->off;
    dispatch(e, kernel(e, "mm_q4i"),
             args(e, "pppppuuuuuuff", w, w + t->scales, bias ? AW(e, bias) : (uint64_t)0, X, Y, t->cols, t->rows, n,
                  t->cols, t->rows, act, alpha, beta),
             t->rows / 64 * ((n + 7) / 8), 256);
}

static void ammf(Engine* e, const char* fmt, int i, uint64_t X, uint64_t Y, uint32_t n, uint32_t act, double alpha,
                 double beta) {
    char k[32];
    snprintf(k, sizeof(k), fmt, i);
    amm(e, k, X, Y, n, NULL, act, alpha, beta);
}

static void dec_update(Engine* e, uint32_t token) {
    Asr* a = &e->asr;
    const AsrTensor* em = at(e, "dec_emb");
    uint64_t w = a->model + em->off;
    dispatch(e, kernel(e, "embed_q4i"), args(e, "pppupu", w, w + em->scales, a->res, token, a->xh0, 640u), 1, 256);
    amm(e, "lstm0", a->xh0, a->gates, 1, "lstm0_b", 0, 1.0, 0.0);
    dispatch(e, kernel(e, "lstm_cell"), args(e, "pppp", a->gates, a->c0, a->xh0 + 640 * 4, a->xh1), 10, 64);
    amm(e, "lstm1", a->xh1, a->gates, 1, "lstm1_b", 0, 1.0, 0.0);
    dispatch(e, kernel(e, "lstm_cell"), args(e, "pppp", a->gates, a->c1, a->xh1 + 640 * 4, a->dummy), 10, 64);
    amm(e, "dec_proj", a->xh1 + 640 * 4, a->dec, 1, "dec_proj_b", 0, 1.0, 0.0);
}

int asr_transcribe(Engine* e, const float* audio, int n, char* text, int max) {
    Asr* a = &e->asr;
    if (e->gpu_pending) {   // (a submission is unresolved: the mel / relative-position writes below are CPU writes
        fail(e, "GPU submission unresolved; refusing to transcribe");   //  into buffers it may still be reading)
        return -1;
    }
    text[0] = 0;
    if (!a->ready) {
        fail(e, "speech to text not loaded");
        return -1;
    }
    int Tm = n / 160;
    uint32_t T1 = (Tm - 1) / 2 + 1, T2 = (T1 - 1) / 2 + 1, T3 = (T2 - 1) / 2 + 1, T = T3;
    if (Tm < 16 || T3 > a->max_frames) {
        fail(e, "audio too short or too long (%d ms, max %u ms)", n / 16, a->max_frames * 80);
        return -1;
    }
    if (asr_features(e, audio, n, (float*)(uintptr_t)a->mel_in)) {
        fail(e, "out of memory for the audio features");
        return -1;
    }
    float* pe = (float*)(uintptr_t)a->pe;   // relative positions T-1 .. -(T-1), interleaved sin / cos
    for (uint32_t p = 0; p < 2 * T - 1; p++) {
        float pos = (float)((int)T - 1 - (int)p);
        for (int k = 0; k < 512; k++) {
            float ang = pos * (float)pow(10000.0, -2.0 * k / 1024.0);
            pe[p * 1024 + 2 * k] = sinf(ang);
            pe[p * 1024 + 2 * k + 1] = cosf(ang);
        }
    }

    begin(e);
    dispatch(e, kernel(e, "sub_conv1_dw1"),
             args(e, "ppppppuuu", a->mel_in, AW(e, "sub0_w"), AW(e, "sub0_b"), AW(e, "sub1_dw"), AW(e, "sub1_dwb"),
                  a->sub_a, (uint32_t)Tm, T1, T2),
             (T2 * 32 * 256 + 255) / 256, 256);
    dispatch(e, kernel(e, "mm_f32t"),
             args(e, "ppppuuuu", AW(e, "sub1_pwt"), AW(e, "sub1_pwb"), a->sub_a, a->sub_b, 256u, 256u, T2 * 32, 2u),
             T2 * 32 * 4, 64);
    dispatch(e, kernel(e, "sub_dwconv"),
             args(e, "ppppuuuu", a->sub_b, AW(e, "sub2_dw"), AW(e, "sub2_dwb"), a->sub_a, T2, 32u, T3, 16u),
             (T3 * 16 * 256 + 255) / 256, 256);
    dispatch(e, kernel(e, "mm_f32t"),
             args(e, "ppppuuuu", AW(e, "sub2_pwt"), AW(e, "sub2_pwb"), a->sub_a, a->sub_b, 256u, 256u, T3 * 16, 2u),
             T3 * 16 * 4, 64);
    amm(e, "sub_lin", a->sub_b, a->x, T, "sub_lin_b", 0, 1.0, 0.0);
    const GpuKernel* k_ln = kernel(e, "layernorm_rows");
    for (int i = 0; i < 24; i++) {
#define LN(nm, src, dst) dispatch(e, k_ln, args(e, "ppppu", src, AWf(e, "%d." nm ".w", i), AWf(e, "%d." nm ".b", i), \
                                                 dst, 1024u), T, 256)
        LN("norm_feed_forward1", a->x, a->h);
        ammf(e, "%d.feed_forward1.1", i, a->h, a->f, T, 1, 1.0, 0.0);
        ammf(e, "%d.feed_forward1.2", i, a->f, a->x, T, 0, 0.5, 1.0);
        LN("norm_self_att", a->x, a->h);
        ammf(e, "%d.wqkv", i, a->h, a->qkv, T, 0, 1.0, 0.0);
        ammf(e, "%d.wpos", i, a->pe, a->r, 2 * T - 1, 0, 1.0, 0.0);
        dispatch(e, kernel(e, "relattn"),
                 args(e, "pppppu", a->qkv, a->r, AWf(e, "%d.bias_u", i), AWf(e, "%d.bias_v", i), a->att, T), T * 8, 128);
        ammf(e, "%d.wo", i, a->att, a->x, T, 0, 1.0, 1.0);
        LN("norm_conv", a->x, a->h);
        ammf(e, "%d.pw1", i, a->h, a->g2, T, 0, 1.0, 0.0);
        dispatch(e, kernel(e, "glu_rows"), args(e, "ppu", a->g2, a->g, T), (T * 1024 + 255) / 256, 256);
        dispatch(e, kernel(e, "dwconv9_bn_silu"),
                 args(e, "pppppu", a->g, AWf(e, "%d.dw", i), AWf(e, "%d.bn_scale", i), AWf(e, "%d.bn_shift", i), a->h, T),
                 (T * 1024 + 255) / 256, 256);
        ammf(e, "%d.pw2", i, a->h, a->x, T, 0, 1.0, 1.0);
        LN("norm_feed_forward2", a->x, a->h);
        ammf(e, "%d.feed_forward2.1", i, a->h, a->f, T, 1, 1.0, 0.0);
        ammf(e, "%d.feed_forward2.2", i, a->f, a->x, T, 0, 0.5, 1.0);
        LN("norm_out", a->x, a->x);
#undef LN
    }
    amm(e, "enc_proj", a->x, a->encp, T, "enc_proj_b", 0, 1.0, 0.0);
    if (submit(e)) return -1;
    double gpu = e->last_gpu_seconds;

    memset((void*)(uintptr_t)a->xh0, 0, 1280 * 4);
    memset((void*)(uintptr_t)a->xh1, 0, 1280 * 4);
    memset((void*)(uintptr_t)a->c0, 0, 640 * 4);
    memset((void*)(uintptr_t)a->c1, 0, 640 * 4);
    int len = 0, at_frame = 0, steps = 0, update = 1;
    uint32_t token = 8192, t = 0;
    while (t < T && steps < 10 * (int)T) {
        begin(e);
        if (update) dec_update(e, token);
        dispatch(e, kernel(e, "joint_in"), args(e, "pppu", a->encp, a->dec, a->jin, t), 10, 64);
        amm(e, "joint", a->jin, a->logits, 1, "joint_b", 0, 1.0, 0.0);
        dispatch(e, kernel(e, "argmax_tdt"), args(e, "ppuu", a->logits, a->res, 8193u, 5u), 1, 256);
        if (submit(e)) return -1;
        gpu += e->last_gpu_seconds;
        steps++;
        volatile uint32_t* res = (volatile uint32_t*)(uintptr_t)a->res;
        uint32_t tok = res[0], dur = res[1];
        update = tok != 8192;
        if (update) {
            token = tok;
            const uint8_t* p = a->vocab + a->piece[tok];
            int l = p[0] | p[1] << 8;
            if (len + l < max - 1) {
                memcpy(text + len, p + 2, l);
                len += l;
            }
            at_frame++;
        }
        if (!update && dur == 0) dur = 1;
        if (dur == 0 && at_frame >= 10) dur = 1;
        if (dur > 0) at_frame = 0;
        t += dur;
    }
    text[len] = 0;
    if (text[0] == ' ') memmove(text, text + 1, len);   // Metaspace: the first piece starts with a space
    e->last_gpu_seconds = gpu;
    return 0;
}

