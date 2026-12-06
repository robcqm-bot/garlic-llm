// Host test for chat/loop_layers.c (P3-13, looped layer block): the visit order, the validity rules and the state sizes.
// gcc -std=c99 -Wall -Wextra -I chat tests/loop_layers_test.c chat/loop_layers.c -o build/loop_layers_test
#include "loop_layers.h"
#include <stdio.h>
#include <string.h>

static int checks, fails;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

// the 9B: 32 layers, full attention at 3, 7, ..., 31
static uint32_t nine_b_mask(void) {
    uint32_t m = 0;
    for (uint32_t i = 3; i < 32; i += 4) m |= 1u << i;
    return m;
}

// every visit of the walk as (layer, pass) pairs; returns how many (-1 if it does not end within `cap`)
static int walk(const LoopCfg* cfg, uint32_t n_layers, uint32_t (*out)[2], int cap) {
    int n = 0;
    uint32_t l = 0, p = 0;
    for (;;) {
        if (n >= cap) return -1;
        out[n][0] = l, out[n][1] = p, n++;
        if (!loop_next(cfg, n_layers, l, p, &l, &p)) return n;
    }
}

int main(void) {
    const uint32_t mask = nine_b_mask();
    static uint32_t v[256][2];

    // T = 1: the plain model, every layer once in pass 0
    LoopCfg c1 = {12, 23, 1};
    CHECK(loop_cfg_valid(&c1, 32, mask));
    int n = walk(&c1, 32, v, 256);
    CHECK(n == 32);
    for (int i = 0; i < n; i++) CHECK(v[i][0] == (uint32_t)i && v[i][1] == 0);
    // no cfg at all walks the same
    CHECK(walk(NULL, 32, v, 256) == 32);
    // T = 1 needs no alignment (any block in range)
    LoopCfg c1x = {5, 9, 1};
    CHECK(loop_cfg_valid(&c1x, 32, mask));
    CHECK(walk(&c1x, 32, v, 256) == 32);

    // T = 2 and 3 on the proposed block 12..23 (12 layers): 32 + 12 * (T - 1) visits
    for (uint32_t T = 2; T <= 3; T++) {
        LoopCfg c = {12, 23, T};
        CHECK(loop_cfg_valid(&c, 32, mask));
        n = walk(&c, 32, v, 256);
        CHECK(n == (int)(32 + 12 * (T - 1)));
        int k = 0;
        for (uint32_t l = 0; l < 12; l++, k++) CHECK(v[k][0] == l && v[k][1] == 0);
        for (uint32_t p = 0; p < T; p++)
            for (uint32_t l = 12; l <= 23; l++, k++) CHECK(v[k][0] == l && v[k][1] == p);
        for (uint32_t l = 24; l < 32; l++, k++) CHECK(v[k][0] == l && v[k][1] == 0);
        CHECK(k == n);
    }

    // a block at the very start (0..3) and at the very end (28..31): the walk starts / ends inside the block
    LoopCfg head = {0, 3, 2};
    CHECK(loop_cfg_valid(&head, 32, mask));
    n = walk(&head, 32, v, 256);
    CHECK(n == 36 && v[0][0] == 0 && v[3][0] == 3 && v[4][0] == 0 && v[4][1] == 1 && v[7][0] == 3 && v[8][0] == 4 &&
          v[8][1] == 0);
    LoopCfg tail = {28, 31, 3};
    CHECK(loop_cfg_valid(&tail, 32, mask));
    n = walk(&tail, 32, v, 256);
    CHECK(n == 32 + 8 && v[n - 1][0] == 31 && v[n - 1][1] == 2 && v[27][0] == 27 && v[28][0] == 28 && v[28][1] == 0);

    // a single-layer block (a full-attention layer after another one): 4..7 is a whole period, 7..7 is one layer
    LoopCfg one = {7, 7, 2};
    CHECK(!loop_cfg_valid(&one, 32, mask));      // 7 is attention but 6 is not: does not start after an attention layer
    LoopCfg two = {4, 7, 2};
    CHECK(loop_cfg_valid(&two, 32, mask));
    // a model with two attention layers in a row would allow a one-layer block
    CHECK(loop_cfg_valid(&one, 8, 0xC0u));       // layers 6 and 7 are attention
    n = walk(&one, 8, v, 256);
    CHECK(n == 9 && v[7][0] == 7 && v[7][1] == 0 && v[8][0] == 7 && v[8][1] == 1);

    // invalid: passes out of 1..3
    LoopCfg p0 = {12, 23, 0}, p4 = {12, 23, 4};
    CHECK(!loop_cfg_valid(&p0, 32, mask));
    CHECK(!loop_cfg_valid(&p4, 32, mask));
    // invalid: start > end, end >= n_layers
    LoopCfg rev = {23, 12, 2}, past = {12, 32, 2}, past1 = {12, 32, 1}, rev1 = {5, 4, 1};
    CHECK(!loop_cfg_valid(&rev, 32, mask));
    CHECK(!loop_cfg_valid(&past, 32, mask));
    CHECK(!loop_cfg_valid(&past1, 32, mask));
    CHECK(!loop_cfg_valid(&rev1, 32, mask));
    // invalid: not aligned to the attention layers (passes > 1)
    LoopCfg mid_start = {13, 23, 2}, mid_end = {12, 22, 2};
    CHECK(!loop_cfg_valid(&mid_start, 32, mask));
    CHECK(!loop_cfg_valid(&mid_end, 32, mask));
    // invalid: no cfg, no layers, more layers than the mask has bits
    CHECK(!loop_cfg_valid(NULL, 32, mask));
    CHECK(!loop_cfg_valid(&c1, 0, mask));
    CHECK(!loop_cfg_valid(&c1, 33, mask));

    // loop_in_block: only with passes > 1
    LoopCfg c3 = {12, 23, 3};
    CHECK(loop_in_block(&c3, 12) && loop_in_block(&c3, 23) && !loop_in_block(&c3, 11) && !loop_in_block(&c3, 24));
    CHECK(!loop_in_block(&c1, 12) && !loop_in_block(NULL, 12));

    // extra state: the 9B's block 12..23 has 3 attention layers and 9 DeltaNet layers
    const uint64_t attn = 8650752, delta = 98304 + 2097152;   // TurboQuant K+V of 8192 positions; conv (x12) + state
    uint64_t per_pass = 3 * attn + 9 * delta;
    LoopCfg c2 = {12, 23, 2};
    CHECK(loop_extra_bytes(&c2, mask, attn, delta) == per_pass);
    CHECK(loop_extra_bytes(&c3, mask, attn, delta) == 2 * per_pass);
    CHECK(loop_extra_bytes(&c1, mask, attn, delta) == 0 && loop_extra_bytes(NULL, mask, attn, delta) == 0);
    CHECK(per_pass < (uint64_t)45 << 20 && 2 * per_pass < (uint64_t)90 << 20);   // ~44 MiB per pass, as the design says

    // F0b: alpha, 0 < alpha <= 1 (1 = plain repetition); NaN, 0, negatives, > 1 and infinity are not
    CHECK(loop_alpha_valid(1.0) && loop_alpha_valid(0.5) && loop_alpha_valid(0.25) && loop_alpha_valid(1e-9));
    CHECK(!loop_alpha_valid(0.0) && !loop_alpha_valid(-0.5) && !loop_alpha_valid(1.0000001) && !loop_alpha_valid(2.0));
    CHECK(!loop_alpha_valid(0.0 / 0.0) && !loop_alpha_valid(1.0 / 0.0) && !loop_alpha_valid(-1.0 / 0.0));

    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
