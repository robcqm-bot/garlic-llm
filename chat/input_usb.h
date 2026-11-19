// Optional native SceKeyboard/SceMouse backend. Main thread only; never claims USB interfaces.
#ifndef GARLIC_INPUT_USB_H
#define GARLIC_INPUT_USB_H
#include "input_map.h"
void input_usb_init(int user_id);
void input_usb_poll(InputFrame* frame, double seconds, int width, int height);
int input_usb_text(const InputKey* key, char out[5]);
void input_usb_close(void);
#endif
