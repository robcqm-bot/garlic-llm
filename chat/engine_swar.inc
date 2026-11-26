// Shared production dispatch path, also exercised by the host command-capture test.
static const uint32_t swar_waves[5] = {4, 8, 16, 8, 8}, swar_split[5] = {1, 1, 1, 2, 4};

int swar_fixed = -1;   // (tests: >= 0 forces one variant for every shape and token count, so n tokens sum like 1)

static int swar_variant(Engine* e, const Tensor* t, uint32_t n) {
    if (swar_fixed >= 0) return swar_fixed;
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
