# Native keyboard and mouse inside Garlic

Implemented and host-tested; PS4 device/focus behaviour is still a hardware gate.
This backend uses optional `libSceKeyboard` and `libSceMouse` APIs. It does not use
libusb, detach a kernel driver, claim a USB interface, inject system input, or
install a system-wide service. Missing libraries, symbols or device handles leave
the DualShock controls and the rest of Garlic available.

## Controls

- Type on the chat screen to open Garlic's own keyboard with that text. Enter
  also opens it. Inside it, native keys append text, Enter sends, Backspace
  removes the last UTF-8 character, and Escape/right mouse button cancels.
- Arrow keys navigate the on-screen keys while editing; outside the editor,
  up/down scroll chat. Existing controller controls are preserved.
- Mouse movement controls a pointer while the main thread draws chat or its
  keyboard. Left click chooses a keyboard key (including its Send key).
  Chat footer Write, New chat and Think hints are clickable. Right click
  cancels a modal or stops a reply. The mouse wheel scrolls chat.
- Escape also stops an API reply at the existing main-thread cancellation
  boundary. Neither device is polled from the drawing worker thread.

Mouse pointers during threaded generation, arbitrary text caret positioning,
native shortcuts inside MicroPython canvases and system-wide game control are
not implemented. Voice recording still uses its existing hold-button controls.
The OPTIONS system IME remains available for alternate layouts/input methods.

Native `sceKeyboardGetKey2Char` conversion is used when it returns a valid
character; otherwise a conservative US HID mapping supports letters, numbers,
punctuation and keypad. Shift/Caps are handled, and fallback Ctrl/Alt/Meta
combinations never generate accidental text. Dead-key/AltGr/composition and the
actual Lenovo keyboard layout require validation on the console; this is not a
promise of complete IME support. Only one repeated key is synthesized, bounded
to one repeat per poll after a 400ms initial delay and 60ms interval.

## ABI and lifecycle

`input_map.c/.h` is portable and allocation-free. Its frame bounds event counts,
mouse coordinates and accumulated wheel movement. `input_usb.c` owns native
handles on the main thread, resolves symbols dynamically and attempts device
open again at most once per second when unavailable. It validates keyboard
snapshot lengths and fails closed on invalid data. The application process
owns the loaded modules; no keyboard/mouse import library is required.

OpenOrbis's Keyboard API supplies the declarations; include `stdbool.h` first.
The keyboard snapshot is 96 bytes and its HID usage array begins at byte 32.
The Mouse header has untyped placeholders, so the adapter declares a checked
40-byte snapshot and an 8-byte open parameter with merged flag 1. Mouse buttons
are Left=1, Right=2, Middle=4. These compile-time checks are ABI evidence, not a
test that retail firmware accepts the calls or grants the application focus.

Primary reference implementations consulted:

- [OpenOrbis keyboard types](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/master/include/orbis/_types/keyboard.h)
- [shadPS4 keyboard ABI](https://github.com/shadps4-emu/shadPS4/blob/main/src/core/libraries/keyboard/keyboard.h)
- [shadPS4 mouse ABI](https://github.com/shadps4-emu/shadPS4/blob/main/src/core/libraries/mouse/mouse.h)
- [shadPS4 mouse buttons](https://github.com/shadps4-emu/shadPS4/blob/main/src/core/libraries/mouse/sdl_mouse.cpp)

## Coexistence with an external bridge

Run this native backend with any experimental raw USB bridge stopped. A bridge
that detaches/claims the same HID interfaces can remove the devices from the
native console APIs. This implementation performs no competing claim. A shared
native backend or an explicit IPC/multiplexer would require separate design and
verification; running both claim paths is not a supported configuration.

## Validation and remaining gate

`tests/input_map_test.c` checks HID mapping, modifier suppression, UTF-8 bounds,
key press edges, release/repeat, invalid snapshot lengths, pointer clamping,
wheel bounds and mouse press edges. All 11 host suites passed (980 checks),
including 291 input-mapping checks. The changed `main.c`, `ui.c`, `input_map.c`
and `input_usb.c` compiled to PS4-target objects with the bundled toolchain.
Version1.27 is installed and SHA256-verified. Both modules resolve, both handles open, and the owner confirmed keyboard text and mouse input work. RAW inventory independently confirmed a boot keyboard and Lenovo boot mouse. Version1.28 adds shortcuts/help and is compiled but not installed.

Before claiming native hardware support, test: boot without devices; keyboard
and mouse plugged at boot and after boot; text/Enter/Escape/Backspace/repeat;
Shift/Caps and Spanish layout; keyboard/mouse disconnect and reconnect; pointer
key hitboxes and wheel; controller coexistence; system IME focus return; Escape
while generating/API; and a session with the external raw bridge stopped.

## Coexistence with the external USB-KBM bridge

While `/data/usb_kbm.running` exists (the opt-in raw bridge in `usb-kbm-ps4` owns
the HID boot interfaces), `input_usb_poll` defers all native opens: the bridge
forbids a double claim of the same devices. The marker is re-checked at most once
per second independently of open retries, and the first deferral is logged once.
Previously opened handles are explicitly closed and held events cleared. Errors
other than ENOENT defer opens too. The real adapter is exercised with module/file
and device doubles (13 checks), including denied marker access and module lookup.
With the bridge stopped and its marker removed, the next retry opens natively.
Unvalidated on hardware: the bridge itself has never run on this console.

The marker is not a handoff acknowledgement. Keep the raw bridge stopped until
exclusive ownership and restoration have been validated on hardware.

## Keyboard controller shortcuts (1.28, built; hardware validation pending)

| Key | Chat action / controller equivalent |
|---|---|
| F1 or Enter | Write / Cross |
| F2 (hold) | Dictation / Square |
| F3 | New chat / Triangle |
| F4 | PS4 IME / OPTIONS |
| F5 | Voice / L1 |
| F6 | Run Python / R1 |
| F7 / F8 | Temperature down/up / L2/R2 |
| F9 | Toggle API / L3 |
| F10 | Toggle thinking / R3 |
| F11 | Controls help (idle/editor) |
| Esc or F12 | Cancel/stop / Circle |

Inside the editor, these follow its controller actions: F1 selects the grid key,
F2 deletes, F3 inserts a space, F5 shifts, F6 toggles emoji, F7 holds dictation,
F8 or Enter sends. Backspace deletes and arrows navigate. Help shows the actual
context and returns without reusing the close key as a new action. Held actions
are derived from snapshots, not repeated key events, so dictation stays held.

The help was rendered through the real software UI in all four languages and
both contexts, with Spanish and Russian layouts visually checked. These checks
are not console navigation/focus tests. The installed1.27 remains untouched.
