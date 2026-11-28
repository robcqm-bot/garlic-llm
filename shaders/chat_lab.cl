// The 9B's kernel set: everything chat.cl has, plus the SWAR products, the speculative decoding with the MTP
// head (spec.h) and the LoRA deltas of staged adapters (lora.h).

#include "chat.cl"
#include "spec.h"
#include "lora.h"
