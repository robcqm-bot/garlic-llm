// P3-13 (experimental, GARLIC_EXPERIMENTAL_LOOP): which layers the model visits, and in which pass, when a block of
// consecutive layers is run more than once (the residual stream goes back to the block's first layer). Portable C99,
// no console calls: the engine's layer loops (engine.c step(), engine_prefill.inc prefill()) walk it, and
// tests/loop_layers_test.c checks it on the host. Design: docs/design/P3-13-capas-en-bucle-F0.md.
#ifndef LOOP_LAYERS_H
#define LOOP_LAYERS_H

#include <stdint.h>

#define LOOP_MAX_PASSES 3

// Layers start..end (both included) run `passes` times in a row before the layer after `end`. passes == 1 is the
// plain model (no repetition).
typedef struct {
    uint32_t start, end, passes;
} LoopCfg;

// 1 if cfg can run on a model of n_layers layers whose full-attention layers are the set bits of full_mask (bit i =
// layer i; at most 32 layers). Rules: 1 <= passes <= LOOP_MAX_PASSES and start <= end < n_layers. With passes > 1 the
// block must also be a whole number of the model's attention periods: it begins at layer 0 or right after a
// full-attention layer, and its last layer is a full-attention one (so each pass leaves every DeltaNet run followed
// by the attention layer the model was trained with; a block cut in the middle of a period would feed the next pass
// with a state the model never saw). passes == 1 needs no alignment.
int loop_cfg_valid(const LoopCfg* cfg, uint32_t n_layers, uint32_t full_mask);

// 1 if alpha is a valid mixing scalar for the extra passes (F0b): 0 < alpha <= 1 (NaN is not). At the exit of the
// block's last layer in every pass p >= 2 the residual stream becomes x_in + alpha * (x - x_in), x_in being the stream
// that entered the block's first layer in that pass; alpha == 1 is the plain repetition (F0), alpha -> 0 is T = 1.
int loop_alpha_valid(double alpha);

// The visit after (layer, pass) -- pass is 0-based -- for a model of n_layers layers. Returns 1 and the next
// (layer, pass) in *next_layer / *next_pass, or 0 when (layer, pass) was the last visit. The walk begins at
// (0, 0); layers outside the block are only ever visited in pass 0; after the block's last pass the walk goes on
// with end + 1 in pass 0. A cfg with passes <= 1 walks the layers 0..n_layers-1 once. cfg must be valid.
int loop_next(const LoopCfg* cfg, uint32_t n_layers, uint32_t layer, uint32_t pass, uint32_t* next_layer,
              uint32_t* next_pass);

// 1 if `layer` is inside the block start..end of an active cfg (passes > 1).
int loop_in_block(const LoopCfg* cfg, uint32_t layer);

// Bytes of state the extra passes (2..passes) need: per pass, attn_bytes for each full-attention layer of the block
// and delta_bytes for each of the others (the caller passes the sizes already rounded to the allocator's alignment).
// 0 for passes <= 1.
uint64_t loop_extra_bytes(const LoopCfg* cfg, uint32_t full_mask, uint64_t attn_bytes, uint64_t delta_bytes);

#endif
