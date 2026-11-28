// isolated research probe, not part of Garlic's runtime or default host suite.
// build against the pinned GGML dependency documented in GGML-ORBIS-PROBE.md.
// upstream public headers require C11; Garlic's portable C99 core is unchanged.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ggml.h"
#include "ggml-cpu.h"

static int checks, failed;
static double worst_conv, worst_norm;
static int negative_control;

static void check_value(float got, double expected, double *worst, double tolerance) {
    double error = fabs((double)got - expected);
    checks++;
    if (!isfinite(got) || error > tolerance * (1.0 + fabs(expected))) failed++;
    if (error > *worst) *worst = error;
}

static void run_case(int stride, int padding, int dilation, int threads) {
    const int w = 6, h = 5, in = 2, out = 4, batch = 2, kw = 3, kh = 3;
    int ow = (w + 2 * padding - dilation * (kw - 1) - 1) / stride + 1;
    int oh = (h + 2 * padding - dilation * (kh - 1) - 1) / stride + 1;
    struct ggml_init_params params = {16u << 20, NULL, false};
    struct ggml_context *ctx = ggml_init(params);
    if (!ctx) { failed++; return; }
    struct ggml_tensor *kernel = ggml_new_tensor_4d(ctx, GGML_TYPE_F16, kw, kh, in, out);
    struct ggml_tensor *input = ggml_new_tensor_4d(ctx, GGML_TYPE_F32, w, h, in, batch);
    float weights[3 * 3 * 2 * 4];
    for (int i = 0; i < kw * kh * in * out; i++) {
        // binary fractions make source values exact in both F16 and F32.
        weights[i] = (float)((i * 7) % 11 - 5) / 16.0f;
        ((ggml_fp16_t *)kernel->data)[i] = ggml_fp32_to_fp16(weights[i]);
    }
    if (negative_control)
        ((ggml_fp16_t *)kernel->data)[0] = ggml_fp32_to_fp16(weights[0] + 1.0f);
    for (int i = 0; i < w * h * in * batch; i++)
        ((float *)input->data)[i] = (float)((i * 5) % 19 - 9) / 8.0f;
    struct ggml_tensor *conv = ggml_conv_2d(ctx, kernel, input, stride, stride,
                                           padding, padding, dilation, dilation);
    struct ggml_tensor *norm = ggml_group_norm(ctx, conv, 2, 1e-5f);
    struct ggml_cgraph *graph = ggml_new_graph(ctx);
    ggml_build_forward_expand(graph, norm);
    if (conv->ne[0] != ow || conv->ne[1] != oh || conv->ne[2] != out || conv->ne[3] != batch ||
        ggml_graph_compute_with_ctx(ctx, graph, threads) != GGML_STATUS_SUCCESS) {
        failed++; ggml_free(ctx); return;
    }
    double reference[6 * 5 * 4 * 2];
    for (int b = 0; b < batch; b++) for (int co = 0; co < out; co++)
    for (int y = 0; y < oh; y++) for (int x = 0; x < ow; x++) {
        double sum = 0;
        for (int ci = 0; ci < in; ci++) for (int ky = 0; ky < kh; ky++) for (int kx = 0; kx < kw; kx++) {
            int ix = x * stride - padding + kx * dilation;
            int iy = y * stride - padding + ky * dilation;
            if (ix >= 0 && ix < w && iy >= 0 && iy < h) {
                int wi = ((co * in + ci) * kh + ky) * kw + kx;
                int xi = ((b * in + ci) * h + iy) * w + ix;
                sum += (double)weights[wi] * ((float *)input->data)[xi];
            }
        }
        int index = ((b * out + co) * oh + y) * ow + x;
        reference[index] = sum;
        check_value(((float *)conv->data)[index], sum, &worst_conv, 1e-4);
    }
    // independent double-precision population statistics over each channel group.
    int group_size = ow * oh * (out / 2);
    for (int b = 0; b < batch; b++) for (int group = 0; group < 2; group++) {
        int offset = b * ow * oh * out + group * group_size;
        double mean = 0, variance = 0;
        for (int i = 0; i < group_size; i++) mean += reference[offset + i];
        mean /= group_size;
        for (int i = 0; i < group_size; i++) {
            double delta = reference[offset + i] - mean;
            variance += delta * delta;
        }
        variance /= group_size;
        for (int i = 0; i < group_size; i++) {
            double expected = (reference[offset + i] - mean) / sqrt(variance + 1e-5);
            check_value(((float *)norm->data)[offset + i], expected, &worst_norm, 5e-4);
        }
    }
    ggml_free(ctx);
}

int main(int argc, char **argv) {
    if (argc > 1) {
        if (argc != 2 || strcmp(argv[1], "--negative-control")) return EXIT_FAILURE;
        negative_control = 1;
    }
    ggml_cpu_init();
    // Include single-thread and real multi-thread scheduling, borders and dilation.
    for (int threads = 1; threads <= 2; threads++) {
        run_case(1, 1, 1, threads);
        run_case(2, 0, 1, threads);
        run_case(1, 2, 2, threads);
    }
    printf("{\"checks\":%d,\"failed\":%d,\"max_conv_abs\":%.9g,\"max_norm_abs\":%.9g}\n",
           checks, failed, worst_conv, worst_norm);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
