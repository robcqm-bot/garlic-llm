// ---- screen ------------------------------------------------------------------------------------------------------
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).

static int video;
static OrbisKernelEqueue flip_queue;
static uint32_t* fb[2];
static int cur, frame = 1;

static int video_init(void) {
    video = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, 0);
    if (video < 0) return -1;
    sceKernelCreateEqueue(&flip_queue, "garlic flip");
    sceVideoOutAddFlipEvent(flip_queue, video, 0);
    size_t size = (2ull * SCREEN_W * SCREEN_H * 4 + 0x1FFFFF) & ~0x1FFFFFull;
    off_t off;
    void* mem = NULL;
    if (sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), size, 0x200000, 3, &off)) return -2;
    if (sceKernelMapDirectMemory(&mem, size, 0x33, 0, off, 0x200000)) return -3;
    fb[0] = mem;
    fb[1] = (uint32_t*)mem + SCREEN_W * SCREEN_H;
    OrbisVideoOutBufferAttribute attr;
    sceVideoOutSetBufferAttribute(&attr, 0x80000000, 1, 0, SCREEN_W, SCREEN_H, SCREEN_W);
    if (sceVideoOutRegisterBuffers(video, 0, (void**)fb, 2, &attr)) return -4;
    sceVideoOutSetFlipRate(video, 0);
    back = ui_screen_buf();   // drawn in cached memory, then copied to the write-combined frame buffer
    return back ? 0 : -5;
}

static void present(void) {
    memcpy(fb[cur], back, SCREEN_W * SCREEN_H * 4);
    sceVideoOutSubmitFlip(video, cur, ORBIS_VIDEO_OUT_FLIP_VSYNC, frame);
    for (;;) {
        OrbisVideoOutFlipStatus st;
        sceVideoOutGetFlipStatus(video, &st);
        if (st.flipArg >= frame) break;
        OrbisKernelEvent ev;
        int count;
        if (sceKernelWaitEqueue(flip_queue, &ev, 1, &count, 0)) break;
    }
    cur ^= 1;
    frame++;
}

// ---- controller --------------------------------------------------------------------------------------------------

static int g_pad = -1;

// Test aid: /data/garlic_keys.txt drives the app without a controller. One command per line: a button
// (X O SQ TRI L1 L2 L3 R1 R2 R3 OPT TOUCH UP DOWN LEFT RIGHT), held for 0.15 s or ":seconds"
// ("SQ:3" records 3 s of dictation, from /data/voz.wav without a microphone); "wait <seconds>"; "ask <text>" (sent as
// if typed, when the chat screen is idle); "shot" (the screen -> /data/garlic_shot.bmp, 960x540) or "shot full" (1920x1080, garlic_shot_full.bmp); "#" a comment.
// The file is renamed garlic_keys.done.txt when read; the next one is read when this one is done.
static char* inj_buf;
static size_t inj_len, inj_at;
static uint32_t inj_mask;
static double inj_until, inj_check;
static char inj_ask[2048];
static volatile int inj_ask_ready;

static OrbisPthreadMutex ts_mu, ts_msg_mu;   // (the chat screen's thread, below: it draws while it holds ts_msg_mu)
static volatile int ts_run;

static void screenshot(void) {   // `back` (the last frame drawn), halved -> BMP
    enum { W = 960, H = 540 };
    int locked = ts_run && scePthreadMutexLock(&ts_msg_mu) == 0;   // (not half drawn)
    static uint8_t img[54 + W * H * 3];
    uint8_t* h = img;
    memset(h, 0, 54);
    h[0] = 'B', h[1] = 'M';
    uint32_t v[] = {sizeof(img), 0, 54, 40, W, (uint32_t)-H};
    memcpy(h + 2, &v[0], 4), memcpy(h + 10, &v[2], 4), memcpy(h + 14, &v[3], 4), memcpy(h + 18, &v[4], 4);
    memcpy(h + 22, &v[5], 4);
    h[26] = 1, h[28] = 24;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const uint32_t* s = back + (2 * y) * SCREEN_W + 2 * x;
            uint32_t p[4] = {s[0], s[1], s[SCREEN_W], s[SCREEN_W + 1]};
            uint8_t* d = img + 54 + (y * W + x) * 3;
            for (int c = 0; c < 3; c++)
                d[c] = (uint8_t)((((p[0] >> 8 * c) & 255) + ((p[1] >> 8 * c) & 255) + ((p[2] >> 8 * c) & 255) +
                                  ((p[3] >> 8 * c) & 255) + 2) / 4);
        }
    if (locked) scePthreadMutexUnlock(&ts_msg_mu);
    int f = open("/data/garlic_shot.bmp", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (f >= 0) write(f, img, sizeof(img)), close(f);
    say("keys: screenshot in /data/garlic_shot.bmp");
}

static void screenshot_full(void) {   // `back` at its full size -> BMP, written row by row (no large buffer)
    int locked = ts_run && scePthreadMutexLock(&ts_msg_mu) == 0;
    int f = open("/data/garlic_shot_full.bmp", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (f >= 0) {
        uint8_t h[54] = {0};
        static uint8_t row[SCREEN_W * 3];
        uint32_t v[] = {54 + SCREEN_W * SCREEN_H * 3, 0, 54, 40, SCREEN_W, (uint32_t)-SCREEN_H};
        h[0] = 'B', h[1] = 'M';
        memcpy(h + 2, &v[0], 4), memcpy(h + 10, &v[2], 4), memcpy(h + 14, &v[3], 4), memcpy(h + 18, &v[4], 4);
        memcpy(h + 22, &v[5], 4);
        h[26] = 1, h[28] = 24;
        write(f, h, 54);
        for (int y = 0; y < SCREEN_H; y++) {
            const uint32_t* s = back + y * SCREEN_W;
            for (int x = 0; x < SCREEN_W; x++) row[3 * x] = s[x] & 255, row[3 * x + 1] = (s[x] >> 8) & 255, row[3 * x + 2] = (s[x] >> 16) & 255;
            write(f, row, sizeof(row));
        }
        close(f);
    }
    if (locked) scePthreadMutexUnlock(&ts_msg_mu);
    say("keys: screenshot in /data/garlic_shot_full.bmp");
}

static uint32_t inj_buttons(void) {
    double t = now();
    if (inj_until) {
        if (t < inj_until) return inj_mask;
        if (inj_mask) {   // released a moment before the next command
            inj_mask = 0, inj_until = t + 0.15;
            return 0;
        }
        inj_until = 0;
    }
    if (inj_ask_ready) return 0;   // (the main loop sends it)
    if (!inj_buf) {
        if (t < inj_check) return 0;
        inj_check = t + 0.5;
        size_t n = 0;
        char* f = (char*)read_all(KEYS_FILE, &n);
        if (!f) return 0;
        rename(KEYS_FILE, "/data/garlic_keys.done.txt");
        if (!n) {
            free(f);
            return 0;
        }
        inj_buf = f, inj_len = n, inj_at = 0;
    }
    static const struct {
        const char* name;
        uint32_t bit;
    } names[] = {{"X", ORBIS_PAD_BUTTON_CROSS},     {"O", ORBIS_PAD_BUTTON_CIRCLE},  {"SQ", ORBIS_PAD_BUTTON_SQUARE},
                 {"TRI", ORBIS_PAD_BUTTON_TRIANGLE}, {"L1", ORBIS_PAD_BUTTON_L1},     {"L2", ORBIS_PAD_BUTTON_L2},
                 {"L3", ORBIS_PAD_BUTTON_L3},        {"R1", ORBIS_PAD_BUTTON_R1},     {"R2", ORBIS_PAD_BUTTON_R2},
                 {"R3", ORBIS_PAD_BUTTON_R3},        {"OPT", ORBIS_PAD_BUTTON_OPTIONS}, {"TOUCH", ORBIS_PAD_BUTTON_TOUCH_PAD},
                 {"UP", ORBIS_PAD_BUTTON_UP},        {"DOWN", ORBIS_PAD_BUTTON_DOWN}, {"LEFT", ORBIS_PAD_BUTTON_LEFT},
                 {"RIGHT", ORBIS_PAD_BUTTON_RIGHT}};
    while (inj_at < inj_len) {
        size_t e = inj_at;
        while (e < inj_len && inj_buf[e] != '\n') e++;
        char line[2048];
        size_t l = e - inj_at < sizeof(line) - 1 ? e - inj_at : sizeof(line) - 1;
        memcpy(line, inj_buf + inj_at, l);
        inj_at = e + 1;
        while (l && (line[l - 1] == '\r' || line[l - 1] == ' ')) l--;
        line[l] = 0;
        if (!l || line[0] == '#') continue;
        say("keys: %.200s", line);
        if (!strncmp(line, "wait", 4)) {
            inj_until = t + atof(line + 4);
            return 0;
        }
        if (!strncmp(line, "ask ", 4)) {
            snprintf(inj_ask, sizeof(inj_ask), "%s", line + 4);
            inj_ask_ready = 1;
            return 0;
        }
        if (!strcmp(line, "shot full")) {
            screenshot_full();
            continue;
        }
        if (!strcmp(line, "shot")) {
            screenshot();
            continue;
        }
        char* colon = strchr(line, ':');
        double hold = colon ? atof(colon + 1) : 0.15;
        if (colon) *colon = 0;
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
            if (!strcmp(line, names[i].name)) {
                inj_mask = names[i].bit, inj_until = t + (hold > 0 ? hold : 0.15);
                return inj_mask;
            }
        say("keys: unknown command");
    }
    free(inj_buf);
    inj_buf = NULL;
    say("keys: done");
    return 0;
}

#define PAD_KEYBOARD_HELP (1u<<31)
static void keyboard_controls(void);
static InputFrame native_frame;
static int native_ready, native_editing;
static uint32_t native_buttons(void) {
    if(!native_ready) return 0;
    input_usb_poll(&native_frame,(double)sceKernelReadTsc()/sceKernelGetTscFrequency(),SCREEN_W,SCREEN_H);
    ps_client_poll(input_usb_ps_held(),(double)sceKernelReadTsc()/sceKernelGetTscFrequency());
    uint32_t b=native_frame.right_pressed?ORBIS_PAD_BUTTON_CIRCLE:0;
    uint32_t shortcuts=input_usb_buttons(native_editing);
    static const struct {uint32_t input,pad;} buttons[]={
        {INPUT_PAD_CROSS,ORBIS_PAD_BUTTON_CROSS},{INPUT_PAD_CIRCLE,ORBIS_PAD_BUTTON_CIRCLE},
        {INPUT_PAD_SQUARE,ORBIS_PAD_BUTTON_SQUARE},{INPUT_PAD_TRIANGLE,ORBIS_PAD_BUTTON_TRIANGLE},
        {INPUT_PAD_OPTIONS,ORBIS_PAD_BUTTON_OPTIONS},{INPUT_PAD_L1,ORBIS_PAD_BUTTON_L1},
        {INPUT_PAD_R1,ORBIS_PAD_BUTTON_R1},{INPUT_PAD_L2,ORBIS_PAD_BUTTON_L2},
        {INPUT_PAD_R2,ORBIS_PAD_BUTTON_R2},{INPUT_PAD_L3,ORBIS_PAD_BUTTON_L3},
        {INPUT_PAD_R3,ORBIS_PAD_BUTTON_R3},{INPUT_PAD_HELP,PAD_KEYBOARD_HELP},
        {INPUT_PAD_UP,ORBIS_PAD_BUTTON_UP},{INPUT_PAD_DOWN,ORBIS_PAD_BUTTON_DOWN},
        {INPUT_PAD_LEFT,ORBIS_PAD_BUTTON_LEFT},{INPUT_PAD_RIGHT,ORBIS_PAD_BUTTON_RIGHT}
    };
    for(unsigned i=0;i<sizeof(buttons)/sizeof(buttons[0]);i++)if(shortcuts&buttons[i].input)b|=buttons[i].pad;
    return b;
}
static uint32_t read_buttons(void) {
    OrbisPadData pd;
    memset(&pd, 0, sizeof(pd));
    uint32_t inj = inj_buttons() | native_buttons();
    if (g_pad < 0 || scePadReadState(g_pad, &pd) != 0) return inj;
    uint32_t b = pd.buttons | inj;
    if (pd.leftStick.x < 50) b |= ORBIS_PAD_BUTTON_LEFT;   // the left stick moves like the D-pad
    if (pd.leftStick.x > 205) b |= ORBIS_PAD_BUTTON_RIGHT;
    if (pd.leftStick.y < 50) b |= ORBIS_PAD_BUTTON_UP;
    if (pd.leftStick.y > 205) b |= ORBIS_PAD_BUTTON_DOWN;
    return b;
}

// ---- state -------------------------------------------------------------------------------------------------------

static Engine eng;
static Tokenizer tok;
static ChatView view;
static int pos, generating, need_close, reply_tokens, user_id;
static double reply_t0;   // when the reply's first token came (wall clock: the speed as seen, screen included)
static int cut_close;   // the reply to close was stopped, not ended by the model: close it with "…"
static uint32_t next_token, seed = 12345;
static uint8_t pending[8];
static int n_pending;
static const char* toast_text;
static int in_voice_mode;   // the voice mode screen is showing (its own thread draws it, see vs_main)
static char api_chip[48];   // the API's label in the header while it is on ("" = off), see api_toggle
static int api_busy;        // the model is answering an API request (api_run.inc)
static void show_voice(int state);
static void tts_new_reply(void);
static void vs_publish(int think, int listen, float level);
static void vs_stop(void);
static double toast_until;
#define THINK_T 0.7f
#define THINK_CLOSE "\n\nConsidering the limited time by the user, I have to give the solution based on the thinking directly now.\n"
static int think_on, think_cap = 1024;
static int think_turn;     // the reply in progress began with reasoning...
static int thinking;       // ...and is still reasoning (think_n tokens so far, up to turn_cap)
static int think_n, turn_cap, think_cut, think_saved, think_pos0, think_answer;
static double think_t_ask, think_t0, think_t1;
static char think_text[32768];
static size_t think_len;
static uint32_t hist_ids[MAX_REPLY + 16];   // the turn as the model keeps it: an empty <think></think>, the answer
static int hist_n, hist_done;
static void start_turn(const char* user_text);

static void toast(StrId id) {
    toast_text = tr(id);
    toast_until = now() + 3.0;
    say("toast: %s", toast_text);
}

// The newest reply with a complete ```python block (R1 runs it); -1 if none.
static int code_msg(void) {
    for (int i = n_msgs - 1; i >= 0 && i >= n_msgs - 6; i--) {
        if (msgs[i].who != MSG_AI) continue;
        const char* t = msgs[i].text;
        const char* f = strstr(t, "```py");
        if (f && strstr(f + 5, "\n```")) return i;
    }
    return -1;
}

static void view_update(void) {
    view.keyboard_controls=input_usb_keyboard_ready();
    view.model = MODEL_NAME;
    view.pos = pos;
    view.max_seq = (int)eng.max_seq;
    view.can_run = !generating && code_msg() >= 0;
    view.generating = generating;
    view.time = now();
    double left = toast_until - view.time;
    view.toast = left > 0 ? toast_text : NULL;
    view.toast_alpha = left > 0.4 ? 1.0f : left > 0 ? (float)(left / 0.4) : 0.0f;
    view.think_avail = eng.qwen35;
    view.think_on = think_on;
    view.think_cap = thinking ? turn_cap : think_cap;
    view.thinking = thinking;
    view.think_n = think_n;
    view.think_s = thinking ? view.time - think_t0 : 0;
    view.think_text = think_text;
    view.think_len = think_len;
    view.api = api_chip[0] ? api_chip : NULL;
    view.api_busy = api_busy;
    if (!generating) view.pos = pos + (hist_n - hist_done);   // (the answer still to read again counts)
}

// While a reply is generated on the chat screen (the reasoning and the answer), a thread of its own draws the screen,
// as in voice mode (vs_main). Drawn by the main loop, one token per frame, every token would also wait for a frame's
// drawing and flip, which slows the generation down; several tokens per frame would make the screen stutter.
// Meanwhile the main loop only publishes the view (show_chat) under ts_mu, the reasoning is only appended (past the
// published think_len).
// The reply's text changes meanwhile (msg_append may realloc it), so the thread draws holding ts_msg_mu, and the main
// loop adds the new text under it only when the lock is free (reply_append: trylock, else the bytes wait in ts_text
// for the next token); ts_stop adds what is left. The main loop never waits for a frame.
static OrbisPthreadMutex ts_mu, ts_msg_mu;
static OrbisPthread ts_th;
static volatile int ts_run;
static char ts_text[16384];   // reply bytes not yet in the message (the thread was drawing)
static int ts_text_n;

static void* ts_main(void* arg) {
    (void)arg;
    double prev = now(), t_stats = prev, draw_s = 0, gap_max = 0;
    int frames = 0;
    while (ts_run) {
        scePthreadMutexLock(&ts_mu);
        ChatView v = view;
        scePthreadMutexUnlock(&ts_mu);
        double t = now(), dt = t - prev;
        prev = t;
        v.time = t;
        if (v.thinking) v.think_s = t - think_t0;
        double left = toast_until - t;
        v.toast = left > 0 ? toast_text : NULL;
        v.toast_alpha = left > 0.4 ? 1.0f : left > 0 ? (float)(left / 0.4) : 0.0f;
        int scroll = v.scroll;
        scePthreadMutexLock(&ts_msg_mu);   // (the messages stay as they are while drawn)
        draw_chat(&v);
        scePthreadMutexUnlock(&ts_msg_mu);
        double t1 = now();
        present();
        scePthreadMutexLock(&ts_mu);
        if (view.scroll == scroll) view.scroll = v.scroll;   // (draw_chat keeps it in range)
        scePthreadMutexUnlock(&ts_mu);
        draw_s += t1 - t, frames++;
        if (frames > 1 && dt > gap_max) gap_max = dt;
        if (t - t_stats >= 10.0) {
            say("chat screen thread: %.1f frames/s, draw %.1f ms, longest gap %.0f ms", frames / (t - t_stats),
                1000 * draw_s / frames, 1000 * gap_max);
            t_stats = t, frames = 0, draw_s = gap_max = 0;
        }
    }
    return NULL;
}

static void ts_start(void) {
    static int init;
    if (!init) {
        scePthreadMutexInit(&ts_mu, NULL, "garlic_think_screen");
        scePthreadMutexInit(&ts_msg_mu, NULL, "garlic_think_msgs");
        init = 1;
    }
    ts_text_n = 0;
    view_update();
    ts_run = 1;
    OrbisPthreadAttr attr;
    scePthreadAttrInit(&attr);
    scePthreadAttrSetstacksize(&attr, 1 << 20);
    if (scePthreadCreate(&ts_th, &attr, ts_main, NULL, "garlic_think_screen")) {
        ts_run = 0;
        say("thinking screen: no thread, the main loop draws");
        return;
    }
    scePthreadSetprio(ts_th, 256 + 128);   // above the GPU loop (normal), as the voice screen
}

static void ts_stop(void) {
    if (!ts_run) return;
    double t0 = now();
    ts_run = 0;
    scePthreadJoin(ts_th, NULL);
    if (ts_text_n && n_msgs) msg_append(&msgs[n_msgs - 1], ts_text, ts_text_n);   // (what waited for the lock)
    ts_text_n = 0;
    say("chat screen thread stopped in %.1f ms", (now() - t0) * 1e3);
}

// New text of the reply: straight into the message, or (while the thread draws the chat screen) when it is not drawing.
static void reply_append(Msg* m, const char* s, int n) {
    if (!ts_run) {
        msg_append(m, s, n);
        return;
    }
    if (ts_text_n + n > (int)sizeof(ts_text)) {   // (only if the lock stayed busy for ~16 KB: wait for it)
        scePthreadMutexLock(&ts_msg_mu);
        msg_append(m, ts_text, ts_text_n), ts_text_n = 0;
        scePthreadMutexUnlock(&ts_msg_mu);
    }
    memcpy(ts_text + ts_text_n, s, n), ts_text_n += n;
    if (scePthreadMutexTrylock(&ts_msg_mu) == 0) {
        msg_append(m, ts_text, ts_text_n), ts_text_n = 0;
        scePthreadMutexUnlock(&ts_msg_mu);
    }
}

static void show_chat(void) {
    static int frames;
    if (ts_run) {   // (the thinking screen's thread draws: the view is only published)
        scePthreadMutexLock(&ts_mu);
        view_update();
        scePthreadMutexUnlock(&ts_mu);
        return;
    }
    view_update();
    double t0 = now();
    draw_chat(&view);
    if(native_frame.mouse_present) cursor_draw((float)native_frame.x,(float)native_frame.y);
    double t1 = now();
    present();
    if (generating && ++frames % 300 == 0)   // drawing time on the console's CPU, now and then
        say("frame: draw %.1f ms, present %.1f ms", (t1 - t0) * 1000, (now() - t1) * 1000);
}

static void loading(void* user, float frac, const char* what) {
    static double last;
    double t = now();
    if (frac < 1.0f && t - last < 0.05) return;
    last = t;
    draw_loading(frac, user ? (const char*)user : what);
    present();
}

static void show_error(const char* what) {
    say("fatal: %s", what);
    vs_stop();   // (the voice screen's thread no longer draws)
    ts_stop();
    for (;;) {
        draw_error(what);
        present();
    }
}

