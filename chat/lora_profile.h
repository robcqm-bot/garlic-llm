#ifndef CHAT_LORA_PROFILE_H
#define CHAT_LORA_PROFILE_H
#include <stddef.h>
#include <stdint.h>
// NULL/0 means no override. Invalid overrides disable LoRA, never silently request a larger pool.
int lora_profile_parse(const char* text,size_t n,uint32_t default_mib,uint32_t* bytes);
#endif
