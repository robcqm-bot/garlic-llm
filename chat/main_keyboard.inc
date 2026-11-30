// ---- keyboard ----------------------------------------------------------------------------------------------------
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).

static Kb kb;
static const char* kb_text;

static void draw_kb_under(void) { draw_keyboard(&kb, kb_text, now()); }
static int native_kb_result(int result) {native_editing=0;return result;}

// Help owns drawing only on idle/editor paths; it leaves the keyboard backdrop intact.
static void keyboard_controls(void) {
    uint32_t prev=read_buttons();
    for(;;) {
        uint32_t buttons=read_buttons(),pressed=buttons&~prev;prev=buttons;
        if(pressed&(ORBIS_PAD_BUTTON_CIRCLE|PAD_KEYBOARD_HELP))return;
        draw_keyboard_controls(native_editing);present();
    }
}

// The app's own keyboard. Returns 1 with the text in out when the user sends, 0 if they close it. With keep,
// out already holds text to edit.
static int keyboard_ex(char* out, int max, int keep, int over_current) {
    input_usb_reset_text();
    static int ready;
    if (!ready) kb_init(&kb, ui_lang), ready = 1;   // KB_* follow LANG_*: the console's language first
    if (!keep) out[0] = 0;
    kb_text = out;
    native_editing=1;
    if (!over_current) {
        view_update();
        draw_chat(&view);
        ui_dim();
    }
    ui_backdrop_save();
    uint32_t prev = read_buttons();   // the button that opened the keyboard must not type
    // A native key arriving while the backdrop was drawn belongs to this editor, not to the opening pad press.
    for(unsigned i=0;i<native_frame.n;i++) {
        InputKey* key=&native_frame.keys[i];
        char text[5];
        input_usb_set_layout(kb.layout);
        if(input_usb_text(key,text)) kb_append(out,max,text);
        int action=input_key_action(key->key);
        if(action==INPUT_ESCAPE) return native_kb_result(0);
        if(action==INPUT_BACKSPACE) kb_backspace(out);
        if(action==INPUT_UP) kb_move(&kb,0,-1);
        if(action==INPUT_DOWN) kb_move(&kb,0,1);
        if(action==INPUT_LEFT) kb_move(&kb,-1,0);
        if(action==INPUT_RIGHT) kb_move(&kb,1,0);
        if(action==INPUT_ENTER) return native_kb_result(out[0]!=0);
    }
    const uint32_t DIRS = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT;
    double rep_next = 0, rep_start = 0, del_next = 0, del_start = 0;
    for (;;) {
        uint32_t b = read_buttons(), pressed = b & ~prev;
        double t = now();
        if(pressed&PAD_KEYBOARD_HELP) {keyboard_controls();prev=read_buttons();continue;}
        for(unsigned i=0;i<native_frame.n;i++) {
            char text[5];
            input_usb_set_layout(kb.layout);
            if(input_usb_text(&native_frame.keys[i],text)) kb_append(out,max,text);
        }
        // Auto-repeat by time, not by frames: a first step at once, a pause (so a tap moves one key), then
        // steady steps that speed up a little after a second.
        uint32_t dirs = b & DIRS, move = pressed & DIRS;
        if (move) rep_start = t, rep_next = t + 0.30;
        else if (dirs && t >= rep_next) {
            move = dirs;
            rep_next = t + (t - rep_start > 1.3 ? 0.055 : 0.085);
        }
        int del = (pressed & ORBIS_PAD_BUTTON_SQUARE) != 0;
        if (del) del_start = t, del_next = t + 0.40;
        else if ((b & ORBIS_PAD_BUTTON_SQUARE) && t >= del_next) {
            del = 1;
            del_next = t + (t - del_start > 1.5 ? 0.035 : 0.07);
        }
        prev = b;
        if (move & ORBIS_PAD_BUTTON_UP) kb_move(&kb, 0, -1);
        if (move & ORBIS_PAD_BUTTON_DOWN) kb_move(&kb, 0, 1);
        if (move & ORBIS_PAD_BUTTON_LEFT) kb_move(&kb, -1, 0);
        if (move & ORBIS_PAD_BUTTON_RIGHT) kb_move(&kb, 1, 0);
        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) return native_kb_result(0);
        if (del) kb_backspace(out);
        if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) kb_append(out, max, " ");
        if (pressed & ORBIS_PAD_BUTTON_L1) kb.shift = !kb.shift;
        if (pressed & ORBIS_PAD_BUTTON_R1) kb_toggle_emoji(&kb);
        if (pressed & ORBIS_PAD_BUTTON_R2) return native_kb_result(out[0] != 0);
        if (pressed & ORBIS_PAD_BUTTON_L2) {   // dictation: hold L2 and speak, the text is added
            static char spoken[2048];
            if (voice_to_text(ORBIS_PAD_BUTTON_L2, draw_kb_under, spoken, sizeof(spoken))) {
                if (out[0] && out[strlen(out) - 1] != ' ') kb_append(out, max, " ");
                kb_append(out, max, spoken);
            }
            prev = read_buttons();
        }
        if ((pressed & ORBIS_PAD_BUTTON_CROSS) && kb_press(&kb, out, max)) return native_kb_result(out[0] != 0);
        if(native_frame.left_pressed && kb_pointer(&kb,native_frame.x,native_frame.y) && kb_press(&kb,out,max))
            return native_kb_result(out[0]!=0);
        draw_keyboard(&kb, out, now());
        if (toast_until > now()) {   // a dictation problem: show it over the keyboard too
            view_update();
            draw_toast(view.toast, view.toast_alpha, 340);
        }
        if(native_frame.mouse_present) cursor_draw((float)native_frame.x,(float)native_frame.y);
        present();
    }
}

static int keyboard(char* out, int max, int keep) { return keyboard_ex(out, max, keep, 0); }

static void utf8_to_utf16(const char* s, wchar_t* out, int max) {
    int n = 0;
    while (*s && n < max - 2) {
        const uint8_t* p = (const uint8_t*)s;
        uint32_t c = *p++;
        int extra = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : 0;
        if (extra) c &= 0x3F >> extra;
        for (int k = 0; k < extra && (*p & 0xC0) == 0x80; k++) c = c << 6 | (*p++ & 0x3F);
        s = (const char*)p;
        if (c >= 0x10000) {
            c -= 0x10000;
            out[n++] = (wchar_t)(0xD800 + (c >> 10));
            out[n++] = (wchar_t)(0xDC00 + (c & 0x3FF));
        } else out[n++] = (wchar_t)c;
    }
    out[n] = 0;
}

static void utf16_to_utf8(const uint16_t* in, char* out, int max) {
    int n = 0;
    for (int i = 0; in[i] && n < max - 5; i++) {
        uint32_t c = in[i];
        if (c >= 0xD800 && c < 0xDC00 && in[i + 1] >= 0xDC00 && in[i + 1] < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + (in[++i] - 0xDC00);
        if (c < 0x80) out[n++] = (char)c;
        else if (c < 0x800) out[n++] = 0xC0 | c >> 6, out[n++] = 0x80 | (c & 63);
        else if (c < 0x10000) out[n++] = 0xE0 | c >> 12, out[n++] = 0x80 | (c >> 6 & 63), out[n++] = 0x80 | (c & 63);
        else out[n++] = 0xF0 | c >> 18, out[n++] = 0x80 | (c >> 12 & 63), out[n++] = 0x80 | (c >> 6 & 63),
             out[n++] = 0x80 | (c & 63);
    }
    out[n] = 0;
}

// The system keyboard (OPTIONS), e.g. for a USB keyboard.
static int ask_user(char* out, int max) {
    static wchar_t buf[513], placeholder[80];
    memset(buf, 0, sizeof(buf));
    utf8_to_utf16(tr(S_PLACEHOLDER), placeholder, 80);
    OrbisImeDialogSetting s;
    memset(&s, 0, sizeof(s));
    s.userId = user_id;
    s.type = ORBIS_TYPE_DEFAULT;
    s.enterLabel = ORBIS_BUTTON_LABEL_SEND;
    s.maxTextLength = 512;
    s.inputTextBuffer = buf;
    s.posx = SCREEN_W / 2;
    s.posy = SCREEN_H / 2;
    s.horizontalAlignment = ORBIS_H_CENTER;
    s.verticalAlignment = ORBIS_V_CENTER;
    s.title = L"Garlic LLM";
    s.placeholder = placeholder;
    int r = sceImeDialogInit(&s, NULL);
    if (r < 0) {
        say("sceImeDialogInit -> 0x%08x", (unsigned)r);
        return 0;
    }
    // The dialog can report NONE for a few frames before it is RUNNING; only STOPPED means the user is done.
    int frames = 0, was_running = 0;
    for (;;) {
        OrbisDialogStatus st = sceImeDialogGetStatus();
        if (st == ORBIS_DIALOG_STATUS_STOPPED) break;
        if (st == ORBIS_DIALOG_STATUS_RUNNING) was_running = 1;
        if (st == ORBIS_DIALOG_STATUS_NONE && (was_running || ++frames > 300)) break;
        show_chat();
    }
    OrbisDialogResult res;
    memset(&res, 0, sizeof(res));
    sceImeDialogGetResult(&res);
    sceImeDialogTerm();
    if (res.endstatus != ORBIS_DIALOG_OK || !buf[0]) return 0;
    utf16_to_utf8((const uint16_t*)buf, out, max);
    return out[0] != 0;
}

