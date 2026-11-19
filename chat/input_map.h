// portable HID snapshot -> bounded UI events; no USB ownership or platform calls.
#ifndef GARLIC_INPUT_MAP_H
#define GARLIC_INPUT_MAP_H
#include <stddef.h>
#include <stdint.h>
#define INPUT_KEYS 32
#define INPUT_EVENTS 40
enum { INPUT_ENTER=1, INPUT_ESCAPE=2, INPUT_BACKSPACE=4, INPUT_UP=8,
       INPUT_DOWN=16, INPUT_LEFT=32, INPUT_RIGHT=64, INPUT_DELETE=128 };
typedef struct { uint16_t key; uint32_t mods, locks; } InputKey;
typedef struct {
    uint8_t held[256];
    uint16_t repeat;
    double repeat_at;
    int x, y, mouse_present;
    uint32_t mouse_buttons;
} InputMap;
typedef struct {
    InputKey keys[INPUT_EVENTS];
    unsigned n;
    int x, y, mouse_present, wheel, left_pressed, right_pressed;
} InputFrame;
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
int input_utf8(uint32_t codepoint, char out[5]);
#endif
