#pragma once
#include <stdint.h>
typedef struct {uint32_t timestamp;uint8_t padding[12];int32_t unk1,nkeys;uint32_t locks,mods;uint16_t keycodes[32];} OrbisKeyboardData;
typedef struct {int32_t ok,ok2,keycode;char reserved[8];} OrbisKeyboardKey2Char;
