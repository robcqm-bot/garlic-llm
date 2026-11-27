// Shared production dispatch path, also exercised by the host command-capture test.
static const uint32_t swar_waves[5] = {4, 8, 16, 8, 8}, swar_split[5] = {1, 1, 1, 2, 4};

int swar_fixed = -1;   // (tests: >= 0 forces one variant for every shape and token count, so n tokens sum like 1)

// profile 1 preserves the measured 1.59 launch, including prefill and draft arithmetic.
// the previous launch is an explicit negative control; timings never choose production reductions.
static int swar_profile_variant(const Tensor* t, uint32_t n, int previous) {
    static const struct { uint32_t fmt, rows, cols; uint8_t v[2][4]; } profile[] = {
    {6u, 12416u, 4096u, {{0, 0, 0, 1}, {0, 0, 0, 1}}},
    {6u, 4096u, 4096u, {{1, 1, 4, 1}, {1, 1, 1, 1}}},
    {8u, 24576u, 4096u, {{1, 0, 1, 0}, {1, 1, 0, 0}}},
    {6u, 4096u, 12288u, {{1, 4, 1, 3}, {1, 1, 1, 1}}},
    {6u, 10240u, 4096u, {{3, 3, 3, 0}, {0, 3, 3, 0}}},
    {6u, 248192u, 4096u, {{0, 0, 1, 0}, {0, 1, 0, 0}}},
    {6u, 32768u, 4096u, {{1, 0, 1, 0}, {0, 0, 1, 0}}},
    {6u, 4096u, 8192u, {{1, 1, 1, 4}, {1, 1, 1, 4}}},
    {6u, 24576u, 4096u, {{2, 1, 0, 0}, {2, 1, 0, 0}}},
    };
    if (n < 1 || n > 4) return -1;
    for (unsigned i = 0; i < sizeof(profile) / sizeof(profile[0]); i++)
        if (profile[i].fmt == t->fmt && profile[i].rows == t->rows && profile[i].cols == t->cols)
            return profile[i].v[previous != 0][n - 1];
    return -1;
}

static int swar_variant(Engine* e, const Tensor* t, uint32_t n) {
    if (swar_fixed >= 0) return swar_fixed;
    if (e->qwen35 && e->hidden == 4096 && e->swar_policy != 1) {
        int v = swar_profile_variant(t, n, e->swar_policy == 2);
        // unknown shapes use the deterministic pre-tuning fallback, never noisy timing.
        return v >= 0 ? v : (t->rows >= 16384 ? 0 : 1);
    }
    for (int i = 0; i < e->swar_n; i++)
        if (e->swar_tab[i].rows == t->rows && e->swar_tab[i].cols == t->cols && e->swar_tab[i].fmt == t->fmt)
            return e->swar_tab[i].v[n - 1];
    return t->rows >= 16384 ? 0 : 1;   // (before swar_tune: w4 for tall matrices, else w8)
}

static void swar_chunk(Engine* e, const Tensor* t, uint64_t w, int v, uint32_t c, uint32_t t0, uint64_t Y,
                       uint32_t acc, uint64_t gate) {
    uint32_t nb = t->cols / 32, S = swar_split[v];
    if (S > 1 && t->rows > e->yp_rows) S = 1, v = 1;
    uint64_t y = Y + (uint64_t)t0 * t->rows * 4;
    dispatch(e, (t->fmt == 8 ? e->k_swar3 : e->k_swar)[c - 1][v],
             args(e, "ppppppuuup", w, w + t->scales, e->x8 + (uint64_t)t0 * t->cols * 4, e->dx8 + (uint64_t)t0 * nb * 4,
                  e->init8 + (uint64_t)t0 * nb * 4, S > 1 ? e->yp : y, t->cols, t->rows, acc, gate),
             t->rows / 128 * S, 64 * swar_waves[v]);
    if (S > 1)
        dispatch(e, e->k_sumsplit, args(e, "ppuuup", e->yp, y, c * t->rows, S, acc, gate), (c * t->rows + 255) / 256, 256);
}

static void swar_mm(Engine* e, uint32_t idx, uint64_t X, uint64_t Y, uint32_t n, uint32_t acc, uint64_t gate) {
    const Tensor* t = &e->t[idx];
    uint64_t w = W(e, idx);
    uint32_t nb = t->cols / 32;
    dispatch(e, e->k_qx8, args(e, "ppppup", X, e->x8, e->dx8, e->init8, n * nb, gate), (n * nb + 255) / 256, 256);
    if (e->swar_reference == 1) {
        // Autotuned multi-row kernels can use another wave/split reduction, changing target logits.
        // Reuse the exact single-row kernel and reduction, not just its nominal precision.
        for (uint32_t t0 = 0; t0 < n; t0++)
            swar_chunk(e, t, w, swar_variant(e, t, 1), 1, t0, Y, acc, gate);
        return;
    }
    for (uint32_t t0 = 0; t0 < n; t0 += 4) {
        uint32_t c = n - t0 < 4 ? n - t0 : 4;
        // Batch the tokens, but keep normal's waves/split topology instead of retuning by count.
        swar_chunk(e, t, w, swar_variant(e, t, e->swar_reference ? 1 : c), c, t0, Y, acc, gate);
    }
}
