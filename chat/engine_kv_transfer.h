// maps the actual Qwen3.5 allocation geometry; no GPU bytes are accessed here.
#ifndef CHAT_ENGINE_KV_TRANSFER_H
#define CHAT_ENGINE_KV_TRANSFER_H
#include "engine.h"
#include "kvcache_transfer.h"
#define KV_TRANSFER_ERR_GPU_PENDING -42

// call under the generation lease. part selects an attention half (0/1); valid
// is local to that half. recurrent layers require part=0; an explicit carry
// address may attach the MTP carry once, never implicitly omit other MTP state.
// caller must establish measured CPU/GPU coherence before using the returned
// views. This is not a complete checkpoint or permission to persist GPU memory.
int engine_kv_transfer_view(const Engine* engine, uint32_t layer, uint32_t part,
                             uint32_t valid, uint64_t carry, KvTransferView* out);
#endif
