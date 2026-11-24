// portable HID snapshot -> bounded UI events; no USB ownership or platform calls.
#ifndef GARLIC_INPUT_MAP_H
#define GARLIC_INPUT_MAP_H
#include <stddef.h>
#include <stdint.h>
#define INPUT_KEYS 32
#define INPUT_EVENTS 40
enum { INPUT_ENTER=1, INPUT_ESCAPE=2, INPUT_BACKSPACE=4, INPUT_UP=8,
       INPUT_DOWN=16, INPUT_LEFT=32, INPUT_RIGHT=64, INPUT_DELETE=128 };
// Abstract pad actions keep shortcut holds testable without platform button values.
enum { INPUT_PAD_CROSS=1u, INPUT_PAD_CIRCLE=2u, INPUT_PAD_SQUARE=4u,
       INPUT_PAD_TRIANGLE=8u, INPUT_PAD_OPTIONS=16u, INPUT_PAD_L1=32u,
       INPUT_PAD_R1=64u, INPUT_PAD_L2=128u, INPUT_PAD_R2=256u,
       INPUT_PAD_L3=512u, INPUT_PAD_R3=1024u, INPUT_PAD_HELP=2048u,
       INPUT_PAD_UP=4096u, INPUT_PAD_DOWN=8192u, INPUT_PAD_LEFT=16384u,
       INPUT_PAD_RIGHT=32768u };
typedef struct { uint16_t key; uint32_t mods, locks; } InputKey;
typedef struct {
    uint8_t held[256];
    uint32_t modifiers;
    uint16_t repeat;
    double repeat_at;
    int x, y, mouse_present;
    uint32_t mouse_buttons;
} InputMap;
typedef struct {
    InputKey keys[INPUT_EVENTS];
    unsigned n;
    int x, y, mouse_present, wheel, left_pressed, right_pressed, middle_pressed;
} InputFrame;
uint32_t input_pad_buttons(const InputMap* state, int editing);
int input_ps_button_held(const InputMap* state);
void input_map_init(InputMap* s, int width, int height);
void input_frame_begin(const InputMap* s, InputFrame* f);
// Invalid snapshots release all keys; return -1, otherwise emit new presses and one timed repeat.
int input_map_keys(InputMap* s, InputFrame* f, const uint16_t* keys, unsigned n,
                   uint32_t mods, uint32_t locks, double seconds);
void input_map_mouse(InputMap* s, InputFrame* f, int connected, uint32_t buttons,
                     int dx, int dy, int wheel, int width, int height);
int input_key_action(unsigned key);
// Conservative US fallback; the platform adapter prefers its native layout conversion when available.
int input_key_text(unsigned key, uint32_t mods, uint32_t locks, char out[5]);
int input_key_text_mx(unsigned key, uint32_t mods, uint32_t locks, uint32_t* accent, char out[5]);
int input_utf8(uint32_t codepoint, char out[5]);
#endif
