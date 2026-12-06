// P3-13: the layer walk of a looped block (loop_layers.h). Portable C99.
#include "loop_layers.h"

#include <stddef.h>

static int is_full(uint32_t full_mask, uint32_t layer) { return layer < 32 && (full_mask >> layer & 1u); }

int loop_cfg_valid(const LoopCfg* cfg, uint32_t n_layers, uint32_t full_mask) {
    if (!cfg || n_layers == 0 || n_layers > 32) return 0;
    if (cfg->passes < 1 || cfg->passes > LOOP_MAX_PASSES) return 0;
    if (cfg->start > cfg->end || cfg->end >= n_layers) return 0;
    if (cfg->passes > 1) {
        if (cfg->start > 0 && !is_full(full_mask, cfg->start - 1)) return 0;
        if (!is_full(full_mask, cfg->end)) return 0;
    }
    return 1;
}

int loop_alpha_valid(double alpha) { return alpha > 0.0 && alpha <= 1.0; }

int loop_in_block(const LoopCfg* cfg, uint32_t layer) {
    return cfg && cfg->passes > 1 && layer >= cfg->start && layer <= cfg->end;
}

int loop_next(const LoopCfg* cfg, uint32_t n_layers, uint32_t layer, uint32_t pass, uint32_t* next_layer,
              uint32_t* next_pass) {
    if (cfg && cfg->passes > 1 && layer == cfg->end && pass + 1 < cfg->passes) {
        *next_layer = cfg->start;   // the residual stream goes back to the block's first layer
        *next_pass = pass + 1;
        return 1;
    }
    if (layer + 1 >= n_layers) return 0;
    *next_layer = layer + 1;
    *next_pass = cfg && cfg->passes > 1 && layer == cfg->end ? 0 : pass;   // (leaving the block: back to pass 0)
    return 1;
}

uint64_t loop_extra_bytes(const LoopCfg* cfg, uint32_t full_mask, uint64_t attn_bytes, uint64_t delta_bytes) {
    if (!cfg || cfg->passes <= 1) return 0;
    uint64_t per_pass = 0;
    for (uint32_t i = cfg->start; i <= cfg->end; i++) per_pass += is_full(full_mask, i) ? attn_bytes : delta_bytes;
    return per_pass * (cfg->passes - 1);
}
