#ifndef LORA_CL_H
#define LORA_CL_H

// The LoRA delta kernels (chat/engine.c's lora_delta, staged adapters, PR-04): one adapted matrix's contribution
// y[y0 .. y0 + rows) += B * (A * x). A is rank x d_in fp16 and B is rows x rank fp16 (block-diagonal for fused
// sets), both inside the staged adapter's block in Garlic memory; x and y are the engine's fp32 activations, so
// the delta reads the same values the base matvec read, never its quantized intermediate. The alpha/rank scale is
// already multiplied into B by pc/import_lora.py (the CPU oracle for this math is chat/lora.c's lora_delta_ref,
// and its tests pin the fused block-diagonal behaviour these kernels must match).
//
// One workgroup of 64: the first `rank` lanes reduce their row of A against x into local dots, BARRIER, then the
// lanes walk the output rows. lora_mv is one row (decode); lora_mvr is one workgroup per prompt row (the batched
// prefill, dispatched with n workgroups, y advancing y_stride per row).

kernel __attribute__((reqd_work_group_size(64, 1, 1)))
void lora_mv(global const half_t* restrict ab, global const float* restrict x, global float* restrict y, uint rank,
             uint d_in, uint y0, uint rows) {
    local float dots[64];
    uint l = LID;
    if (l < rank) {
        float acc = 0;
        global const half_t* a = ab + (ulong)l * d_in;
        for (uint c = 0; c < d_in; c++) acc += (float)a[c] * x[c];
        dots[l] = acc;
    }
    BARRIER();
    global const half_t* b = ab + (ulong)rank * d_in;
    for (uint i = l; i < rows; i += 64) {
        float acc = 0;
        global const half_t* brow = b + (ulong)i * rank;
        for (uint r = 0; r < rank; r++) acc += (float)brow[r] * dots[r];
        y[y0 + i] += acc;
    }
}

kernel __attribute__((reqd_work_group_size(64, 1, 1)))
void lora_mvr(global const half_t* restrict ab, global const float* restrict x, global float* restrict y, uint rank,
              uint d_in, uint y0, uint rows, uint y_stride, uint n) {
    local float dots[64];
    uint l = LID, row = GID;
    if (row >= n) return;
    global const float* xr = x + (ulong)row * d_in;
    global float* yr = y + (ulong)row * y_stride + y0;
    if (l < rank) {
        float acc = 0;
        global const half_t* a = ab + (ulong)l * d_in;
        for (uint c = 0; c < d_in; c++) acc += (float)a[c] * xr[c];
        dots[l] = acc;
    }
    BARRIER();
    global const half_t* b = ab + (ulong)rank * d_in;
    for (uint i = l; i < rows; i += 64) {
        float acc = 0;
        global const half_t* brow = b + (ulong)i * rank;
        for (uint r = 0; r < rank; r++) acc += (float)brow[r] * dots[r];
        yr[i] += acc;
    }
}

// Multi-CU coalesced LoRA delta (PR-38): split A*x across n * rank 256-thread workgroups (coalesced loads along d_in)
// and B*dots across n * ceil(rows / 256) 256-thread workgroups so large projections fan out across all GCN CUs.
kernel __attribute__((reqd_work_group_size(256, 1, 1)))
void lora_a(global const half_t* restrict ab, global const float* restrict x, global float* restrict dots, uint rank,
            uint d_in, uint n) {
    local float red[256];
    uint g = GID;
    if (rank == 0 || g >= n * rank) return;
    uint row = g / rank;
    uint r = g - row * rank;
    global const float* xr = x + (ulong)row * d_in;
    global const half_t* a = ab + (ulong)r * d_in;
    float acc = 0.0f;
    for (uint c = LID; c < d_in; c += 256) acc += (float)a[c] * xr[c];
    float s = group_sum(red, acc);
    if (LID == 0) dots[(ulong)row * rank + r] = s;
}

kernel __attribute__((reqd_work_group_size(256, 1, 1)))
void lora_b(global const half_t* restrict ab, global const float* restrict dots, global float* restrict y, uint rank,
            uint d_in, uint y0, uint rows, uint y_stride, uint n) {
    local float ld[64];
    uint blocks = (rows + 255u) >> 8;
    uint g = GID;
    if (blocks == 0 || rank == 0 || rank > 64 || g >= n * blocks) return;
    uint row = g / blocks;
    uint i = (g - row * blocks) * 256u + LID;
    if (LID < rank) ld[LID] = dots[(ulong)row * rank + LID];
    BARRIER();
    if (i < rows) {
        global const half_t* brow = ab + (ulong)rank * d_in + (ulong)i * rank;
        float acc = 0.0f;
        for (uint r = 0; r < rank; r++) acc += (float)brow[r] * ld[r];
        y[(ulong)row * y_stride + y0 + i] += acc;
    }
}

#endif
