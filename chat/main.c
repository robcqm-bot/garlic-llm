#include "ps_client.h"
// Garlic LLM: chat with Qwen3.5 running on the PS4's own GPU, on the TV, with the controller; speech to text with
// Parakeet. This file is the console side (screen, controller, microphone, the conversation with the engine);
// everything that draws is in ui.c.
//
// Chat: Cross = keyboard, hold Square = talk, Circle = stop the answer, Triangle = new conversation,
// L2 / R2 = temperature, Up / Down = scroll, OPTIONS = system keyboard (e.g. a USB keyboard), R3 / touch pad =
// think before answering on / off, L3 = the OpenAI-compatible API on / off (api.h).
// The model weights live in /data (see model.idx); GPU code, tokenizer and fonts are in the package's assets.

#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <orbis/CommonDialog.h>
#include <orbis/ImeDialog.h>
#include <orbis/Pad.h>
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>

#include <time.h>

#include "api.h"
#include "api_proto.h"
#include "api_memory.h"
#include "input_usb.h"
#include "spec_bench.h"
#include "spec_trace.h"
#include "log_line.h"
#include "engine.h"
#include "firewall.h"
#include "sidecar.h"
#include "sofa_mode.h"
#include "bg_sched.h"
#include "cpu_auditor.h"
#include "memory_rag.h"
#include "worm_archive.h"
#include "tool_runtime.h"
#include "ds4_feedback.h"
#include "capability_router.h"
#include "time_travel.h"
#include "duplex_voice.h"
#include "moe_cache.h"
#include "cluster_coord.h"
#include "game_gen.h"
#include "gameplay_index.h"
#include "disk_rag.h"
#include "lora.h"
#include "lora_profile.h"
#include "expert_catalog.h"
#include "quant_budget.h"
#include "kv_fs_posix.h"
#include "kv_fs_observer.h"
#include "kv_fs_recovery.h"
#include "telemetry.h"
#include "tokenizer.h"
#include "pyrun.h"
#include "ui.h"

#define ASSETS "/app0/assets"
#define IM_START eng.im_start   // <|im_start|> / <|im_end|> of the loaded model (model.idx)
#define IM_END eng.im_end
#define THINK 248068u           // Qwen3.5 <think> and </think>: an empty block = answer without thinking
#define THINK_END 248069u
#define MODEL_NAME (eng.qwen35 ? (eng.hidden >= 4096 ? "Qwen3.5-9B" : "Qwen3.5-4B") : "Qwen3-4B")
#define MAX_REPLY 3000
// One log per app (so that opening the other app does not lose this one's log), and the one before it
#if defined(GARLIC_4B)
#define LOG_NAME "/data/ps4ai_log_4b"
#else
#define LOG_NAME "/data/ps4ai_log"
#endif
#define LOG_FILE LOG_NAME ".txt"
#define LOG_PREV LOG_NAME "_prev.txt"
#define VOICE_FILE "/data/voz.wav"   // used instead of the microphone when there is none (testing)
#define KEYS_FILE "/data/garlic_keys.txt"   // test aid: buttons, questions and screenshots from a file (inj_buttons)

uint32_t* back;

// Log to the kernel log and to LOG_FILE (synced every line, so it survives a crash; read it over FTP).
void say(const char* fmt, ...) {   // a line in the log, with the seconds since the app started
    LogLine line;
    va_list ap;
    va_start(ap, fmt);
    int failed = log_line_format(&line, sceKernelGetProcessTime() / 1e6, fmt, ap);
    va_end(ap);
    if (failed) { log_line_release(&line); return; }
    sceKernelDebugOutText(0, line.text);
    int f = open(LOG_FILE, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (f >= 0) {
        write(f, line.text, line.length);
        fsync(f);
        close(f);
    }
    log_line_release(&line);
}

uint8_t* read_all(const char* path, size_t* size) {
    int f = open(path, O_RDONLY);
    if (f < 0) return NULL;
    off_t n = lseek(f, 0, SEEK_END);
    lseek(f, 0, SEEK_SET);
    uint8_t* buf = malloc(n);
    size_t done = 0;
    while (buf && done < (size_t)n) {
        ssize_t r = read(f, buf + done, n - done);
        if (r <= 0) break;
        done += r;
    }
    close(f);
    *size = done;
    return buf;
}

static double now(void) { return (double)sceKernelReadTsc() / sceKernelGetTscFrequency(); }

// ---- screen ------------------------------------------------------------------------------------------------------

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

// ---- conversation --------------------------------------------------------------------------------------------

static int encode_into(uint32_t* ids, int n, int max, const char* text) { return n + tok_encode(&tok, text, ids + n, max - n); }


// ---- Thinking: the model reasons before it answers (R3 or the touch pad, for the next questions) --------------------
// Qwen3.5's own thinking (its chat template with enable_thinking): the turn opens <think> and the model reasons, at
// temperature 0.7 with min-p 0.05, for up to think_cap tokens (1024; another number in /data/garlic_think.txt, e.g.
// 512). If it has not closed </think> by then, Qwen's closing sentence and </think> are fed and it answers (a forced
// close). Voice mode never thinks; the default is off.
// While it reasons the screen shows the reasoning's last lines, its tokens and seconds; the reply is only the answer.
// Then the reasoning leaves the conversation, as Qwen's template drops it from earlier turns: the DeltaNet state from
// before it was saved (in the dictation's work memory, which nothing uses while the chat generates) and is put back
// when the turn ends, and the answer is read again after an empty <think></think>, like every other turn of the app
// (hist_ids: when idle, a few tokens per frame; whatever is left goes before the next prompt). Without room for the
// copy the reasoning stays in the conversation.

static void think_config(void) {
    size_t sz;
    char* f = (char*)read_all("/data/garlic_think.txt", &sz);
    if (f && sz) {
        char b[16] = {0};
        memcpy(b, f, sz < 15 ? sz : 15);
        int c = atoi(b);
        if (c >= 64 && c <= 4096) think_cap = c;
    }
    free(f);
    uint64_t need = engine_state_size(&eng), have = eng.asr.ws_end ? eng.asr.ws_end - eng.asr.ws_begin : 0;
    say("thinking (R3): up to %d tokens; the state copy takes %.2f of the %.2f MiB of dictation work memory%s", think_cap,
        need / 1048576.0, have / 1048576.0, need <= have ? "" : ": NO ROOM, the reasoning will stay in the history");
}

static void think_toggle(void) {
    think_on = !think_on;
    toast(think_on ? S_THINK_ON_TOAST : S_THINK_OFF_TOAST);
}

static int think_save(void) {
    uint64_t need = engine_state_size(&eng);
    if (!eng.asr.ws_end || eng.asr.ws_end - eng.asr.ws_begin < need) return 0;
    double t0 = now();
    if (engine_state_copy(&eng, eng.asr.ws_begin, 1)) {
        say("thinking: state copy failed (%s): the reasoning stays in the history", eng.error);
        return 0;
    }
    say("thinking: DeltaNet state saved (%.2f MiB) in %.1f ms", need / 1048576.0, (now() - t0) * 1e3);
    return 1;
}

// One token of the reasoning (the thinking screen's thread draws meanwhile, see ts_main). At </think>, at the cap, near
// the end of the context, or if the model tries to end the turn, the answer begins.
static void think_one(void) {
    uint32_t t = next_token;
    int natural = t == THINK_END;
    if (!natural && t != IM_END && t != eng.eos2 && think_n < turn_cap && pos + 96 < (int)eng.ctx_limit) {
        const uint8_t* b;
        int nb = tok_piece(&tok, t, &b);
        if (think_len + nb < sizeof(think_text) - 1) memcpy(think_text + think_len, b, nb), think_len += nb;
        double t0 = now();
#ifdef GARLIC_SPEC
        if (spec_active(&eng) && !in_voice_mode) {   // several tokens per cycle (speculative decoding, engine_spec.inc)
            uint32_t ex[8];
            int ne = 0, cap = turn_cap - think_n, room = (int)eng.ctx_limit - 96 - pos;
            if (cap > room) cap = room;
            if (engine_spec_step(&eng, t, pos, THINK_T, seed++, cap > 1 ? cap : 1, ex, &ne, &next_token))
                show_error(eng.error);
            pos++, think_n++;
            for (int i = 0; i < ne; i++) {
                nb = tok_piece(&tok, ex[i], &b);
                if (think_len + nb < sizeof(think_text) - 1) memcpy(think_text + think_len, b, nb), think_len += nb;
                pos++, think_n++;
            }
            double dt = now() - t0;
            view.tok_per_s = view.tok_per_s ? view.tok_per_s * 0.9 + 0.1 * (1 + ne) / dt : (1 + ne) / dt;
            if (think_len < sizeof(think_text)) think_text[think_len] = 0;
            return;
        }
#endif
        if (engine_run(&eng, &t, 1, pos, THINK_T, seed++, &next_token)) show_error(eng.error);
        double dt = now() - t0;
        view.tok_per_s = view.tok_per_s ? view.tok_per_s * 0.9 + 0.1 / dt : 1.0 / dt;
        pos++, think_n++;
        if (think_len < sizeof(think_text)) think_text[think_len] = 0;
        return;
    }
    // (the thread keeps drawing the answer, see reply_append)
    // </think> as the model wrote it; or the closing sentence, </think> and the blank line
    uint32_t ids[64];
    int n = 0;
    if (!natural) n = encode_into(ids, 0, 56, THINK_CLOSE), think_cut = 1;
    ids[n++] = THINK_END;
    if (!natural) n = encode_into(ids, n, 64, "\n\n");
    if (engine_run(&eng, ids, n, pos, view.temperature, seed++, &next_token)) show_error(eng.error);
    pos += n;
    thinking = 0;
    think_t1 = now();
    Msg* m = &msgs[n_msgs - 1];
    if (ts_run) scePthreadMutexLock(&ts_msg_mu);
    m->think_n = think_n, m->think_s = (float)(think_t1 - think_t0), m->think_cut = think_cut;
    if (ts_run) scePthreadMutexUnlock(&ts_msg_mu);
    say("thinking: %d tokens in %.1f s (%.1f tokens/s), %s", think_n, think_t1 - think_t0,
        think_n / (think_t1 > think_t0 ? think_t1 - think_t0 : 1), natural ? "closed by the model" : "cut: closing sentence fed");
}

// What the conversation keeps of a thought turn: an empty block, as in every other turn, then the answer.
static void hist_begin(void) {
    hist_n = hist_done = 0;
    hist_ids[hist_n++] = THINK;
    hist_n = encode_into(hist_ids, hist_n, MAX_REPLY + 16, "\n\n");
    hist_ids[hist_n++] = THINK_END;
    hist_n = encode_into(hist_ids, hist_n, MAX_REPLY + 16, "\n\n");
}


// The end of a thought turn (finish_turn): timings to the log, and the conversation back to where the reasoning
// began; the answer is then read again from there (hist_ahead / start_turn).
static void think_finish(void) {
    double t_end = now();
    Msg* m = &msgs[n_msgs - 1];
    if (thinking) {   // stopped while it was still reasoning: no answer
        thinking = 0;
        think_t1 = t_end;
        m->think_n = think_n, m->think_s = (float)(t_end - think_t0), m->think_cut = 0;
        if (!m->len) msg_append(m, "\xE2\x80\xA6", 3);
        hist_begin();
    }
    think_turn = 0;
    say("thinking turn: prompt %.2f s, reasoning %d tokens %.1f s%s, answer %d tokens %.1f s: %.1f s from the question "
        "to the end", think_t0 - think_t_ask, think_n, think_t1 - think_t0, think_cut ? " (cut)" : "", reply_tokens,
        t_end - think_t1, t_end - think_t_ask);
    if (!think_saved) {   // no copy: the reasoning stays in the conversation
        hist_n = hist_done = 0;
        return;
    }
    think_saved = 0;
    double t0 = now();
    if (engine_state_copy(&eng, eng.asr.ws_begin, 0)) show_error(eng.error);
    say("thinking: reasoning taken out of the history: back to position %d (from %d) in %.1f ms; %d tokens to read again",
        think_pos0, pos, (now() - t0) * 1e3, hist_n);
    pos = think_pos0;
}


// Idle on the chat screen: a few tokens of the thought turn's answer read again (without the reasoning).
static void hist_ahead(int tokens) {
    if (generating || pos <= 0 || hist_done >= hist_n) return;
    int k = hist_n - hist_done < tokens ? hist_n - hist_done : tokens;
    if (pos + k > (int)eng.ctx_limit) return;   // (start_turn starts over)
    uint32_t next;
    static double t_first;
    if (hist_done == 0) t_first = now();
    if (engine_run(&eng, hist_ids + hist_done, k, pos, 0.0f, 1, &next)) show_error(eng.error);
    pos += k, hist_done += k;
    if (hist_done < hist_n) return;
    say("thinking: the answer read again without the reasoning (%d tokens, %.2f s while idle)", hist_n, now() - t_first);
}


// The system prompt goes through the model ahead of time while nothing else runs (a new conversation then starts
// with pos = its length): a few tokens per call, so the screen keeps moving. sys_pre counts the tokens done.
static uint32_t sys_ids[1024];
static int sys_n, sys_pre;

#define SYSTEM_PROMPT_TEXT tr(S_SYSTEM_PROMPT)
#define GARLIC_TV_PROMPT_RULES                                                                                     \
    "\nPrioritize accuracy, clarity, and thoroughness: give complete, helpful explanations scaled to the "        \
    "question rather than cutting answers short. Tolerate speech/STT typos naturally, match the user's language, " \
    "and state clearly when something is unknown instead of guessing."
#define PY_FIX_MSG_TEXT tr(S_PY_FIX_MSG)
#define PY_FIX_ASK_TEXT tr(S_PY_FIX_ASK)

static int system_ids(uint32_t* ids, int max) {
    int n = 0;
    ids[n++] = IM_START;
    n = encode_into(ids, n, max, "system\n");
    n = encode_into(ids, n, max, SYSTEM_PROMPT_TEXT);
    n = encode_into(ids, n, max, GARLIC_TV_PROMPT_RULES);
    ids[n++] = IM_END;
    n = encode_into(ids, n, max, "\n");
    return n;
}

static void system_ahead(int tokens) {
    if (pos != 0 || generating) {
        sys_pre = 0;
        return;
    }
    if (sys_pre == 0) {
        sys_n = system_ids(sys_ids, 1024);
        engine_reset(&eng);
    }
    int k = sys_n - sys_pre < tokens ? sys_n - sys_pre : tokens;
    uint32_t next;
    if (engine_run(&eng, sys_ids + sys_pre, k, sys_pre, 0.0f, 1, &next)) {
        sys_pre = 0;
        if (eng.gpu_pending) show_error(eng.error);   // (the submit may be unresolved: an engine_run refusal from a
                                                      //  stale flag lands here too, so the idle loop stops hiding it)
        return;
    }
    sys_pre += k;
    if (sys_pre == sys_n) {   // done: the conversation continues after it
        pos = sys_n, need_close = 0, sys_pre = 0;
        say("system prompt read ahead (%d tokens)", sys_n);
    }
}

#include "chat_prompt.inc"

static void start_turn(const char* user_text) {
    static uint32_t ids[8192];   // (with what is left of a thought turn's answer, hist_ids)
    int n = 0, max = 8192, think = think_on && !in_voice_mode && eng.qwen35;
    think_t_ask = now();
    sys_pre = 0;   // (a system prompt half read ahead is read again below)
    if (pos == 0) {
        engine_reset(&eng);   // a new conversation: clear the Gated DeltaNet states
        n = system_ids(ids, max);
    } else
    {
        for (int i = hist_done; i < hist_n; i++) ids[n++] = hist_ids[i];   // the thought turn's answer, still unread
        if (hist_done < hist_n)
            say("thinking: the last %d of the answer's %d tokens are read with this prompt", hist_n - hist_done, hist_n);
    }
    hist_n = hist_done = 0;
    if (pos && need_close)
    {   // the previous answer's end token was sampled but never fed to the model
        // A reply the user stopped (or that reached a limit) ends in "…". A bare <|im_end|> after half a sentence
        // teaches the model that its replies stop like that, and it then tends to end the next replies too early.
        if (cut_close) n = encode_into(ids, n, max, "\xE2\x80\xA6");
        ids[n++] = IM_END;
        n = encode_into(ids, n, max, "\n");
    }
    int head;
    n = chat_user_ids(ids, n, max, user_text, think, eng.qwen35, &head);
    if (n < 0) { show_error("The prompt does not fit the token buffer."); return; }

    int room = 1024 + (think ? think_cap + 64 : 0);
    if (pos + n + room > (int)eng.ctx_limit) {   // a nearly full context starts over (1024 free for the reply)
        pos = 0;
        need_close = 0;
        Msg* note = msg_new(MSG_NOTE);
        msg_append(note, tr(S_CONTEXT_FULL), strlen(tr(S_CONTEXT_FULL)));
        start_turn(user_text);
        return;
    }
    Msg* m = msg_new(MSG_USER);
    msg_append(m, user_text, strlen(user_text));
    msg_new(MSG_AI);
    if (in_voice_mode) tts_new_reply();
    view.scroll = 0;
    view.reading = 1;
    if (in_voice_mode) show_voice(VM_THINK);
    else show_chat();
    double t0 = now();
#ifdef GARLIC_SPEC
    if (!in_voice_mode) spec_generation_begin(&eng, pos);
#endif
    if (think) {   // the prompt up to "assistant\n", the DeltaNet state saved there, then <think>\n
        if (engine_run(&eng, ids, head, pos, view.temperature, seed++, &next_token)) show_error(eng.error);
        think_saved = think_save();
        think_pos0 = pos + head;
        if (engine_run(&eng, ids + head, n - head, pos + head, THINK_T, seed++, &next_token)) show_error(eng.error);
    } else
    {
        if (engine_run(&eng, ids, n, pos, view.temperature, seed++, &next_token)) show_error(eng.error);
    }
    say("prompt of %d tokens in %.2f s (GPU %.2f s), first token %u", n, now() - t0, eng.last_gpu_seconds, next_token);
    view.reading = 0;
    pos += n;
    generating = 1;
    need_close = 0;
    reply_tokens = 0;
    reply_t0 = now();
    n_pending = 0;
    view.tok_per_s = 0;
    think_turn = thinking = think;
    if (think) {
        think_n = think_cut = think_answer = 0, think_len = 0, turn_cap = think_cap;
        think_t0 = now();
        hist_begin();
    }
    if (!in_voice_mode) ts_start();   // (the chat screen's own thread draws the reply; voice mode has its own)
}


// Test of the long context cache (shaders/attn.h ATTN_SPLIT, attn_tq.h), when /data/garlic_kvtest.txt says 1: a
// prompt of more than max_seq / 2 tokens with one fact near the start and one past the middle (and, three >= 1, a
// third past 7600; three = 2, a fourth past 14500, in the second 8K of the 16K TurboQuant cache); the greedy answer
// must have them all. The prompt's ids and the logits after it go to /data/garlic_kvtest_<tokens>.bin, to compare
// with a reference.
static void kv_case(int three) {
    static uint32_t ids[16384];
    int n = 0, max = 16384;
    ids[n++] = IM_START;
    n = encode_into(ids, n, max, "user\nLee este texto con atención. El número secreto es 7351.\n");
    const char* filler = "La lluvia caía despacio sobre los tejados del pueblo mientras los vecinos conversaban en la plaza "
                         "sobre la cosecha, el precio del pan y las fiestas del verano que pronto llegarían. ";
    while (n < 4300) n = encode_into(ids, n, max, filler);
    n = encode_into(ids, n, max, "La palabra secreta es GIRASOL. ");
    if (three) {
        while (n < 7600) n = encode_into(ids, n, max, filler);
        n = encode_into(ids, n, max, "El color secreto es TURQUESA. ");
    }
    if (three == 2) {
        while (n < 14500) n = encode_into(ids, n, max, filler);
        n = encode_into(ids, n, max, "El animal secreto es PELÍCANO. ");
    }
    for (int i = 0; i < 3; i++) n = encode_into(ids, n, max, filler);
    n = encode_into(ids, n, max, three == 2 ? "\n¿Cuál es el número secreto, cuál es la palabra secreta, cuál es el color "
                                              "secreto y cuál es el animal secreto? Responde en una línea."
                                 : three ? "\n¿Cuál es el número secreto, cuál es la palabra secreta y cuál es el color "
                                           "secreto? Responde en una línea."
                                         : "\n¿Cuál es el número secreto y cuál es la palabra secreta? Responde en una línea.");
    ids[n++] = IM_END;
    n = encode_into(ids, n, max, "\n");
    ids[n++] = IM_START;
    n = encode_into(ids, n, max, "assistant\n");
    ids[n++] = THINK;
    n = encode_into(ids, n, max, "\n\n");
    ids[n++] = THINK_END;
    n = encode_into(ids, n, max, "\n\n");
    engine_reset(&eng);
    double t0 = now(), gpu = 0;
    uint32_t next = 0;
    for (int o = 0; o < n; o += 512) {
        int k = n - o < 512 ? n - o : 512;
        if (engine_run(&eng, ids + o, k, o, 0.0f, 1, &next)) {
            say("kv test: %s", eng.error);
            return;
        }
        gpu += eng.last_gpu_seconds;
        loading((void*)"Prueba de contexto largo", (float)(o + k) / n, NULL);
    }
    double dt = now() - t0;
    say("kv test: prompt of %d tokens in %.1f s (%.1f ms per token, GPU %.1f s; %s cache, %s)", n, dt, 1e3 * dt / n, gpu,
        eng.tq ? "TurboQuant 4-bit" : "fp16/int8", eng.pf && !eng.pf_off ? "in batches" : "token by token");
    char path[64];
    snprintf(path, sizeof(path), "/data/garlic_kvtest_%d.bin", n);
    int f = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (f >= 0) {
        write(f, ids, n * 4u);
        write(f, (const void*)(uintptr_t)eng.logits, eng.vocab * 4u);
        close(f);
    }
    char ans[512];
    int al = 0, p = n, steps = 0;
    t0 = now();
    for (int i = 0; i < 48 && next != IM_END && next != eng.eos2; i++) {
        const uint8_t* b;
        int nb = tok_piece(&tok, next, &b);
        if (al + nb < (int)sizeof(ans) - 1) memcpy(ans + al, b, nb), al += nb;
        uint32_t t = next;
#ifdef GARLIC_SPEC
        if (spec_active(&eng)) {   // the answer with the MTP head (its cache filled through the whole prompt)
            uint32_t ex[8];
            int ne = 0;
            if (engine_spec_step(&eng, t, p++, 0.0f, 1, 48 - i, ex, &ne, &next)) break;
            steps++;
            for (int k = 0; k < ne; k++, i++, steps++, p++) {
                nb = tok_piece(&tok, ex[k], &b);
                if (al + nb < (int)sizeof(ans) - 1) memcpy(ans + al, b, nb), al += nb;
            }
            continue;
        }
#endif
        if (engine_run(&eng, &t, 1, p++, 0.0f, 1, &next)) break;
        steps++;
    }
    dt = now() - t0;
    ans[al] = 0;
    say("kv test answer (%d tokens at position %d+, %.1f tokens/s): %s", steps, n, steps / (dt > 0 ? dt : 1), ans);
    engine_reset(&eng);
}

// Speed with a short context: a question, then 64 greedy tokens (the answer goes to the log).
static void speed_case(void) {
    static uint32_t ids[256];
    int n = 0;
    ids[n++] = IM_START;
    n = encode_into(ids, n, 256, "user\n¿Quién es Paolo Guerrero y dónde nació?");
    ids[n++] = IM_END;
    n = encode_into(ids, n, 256, "\n");
    ids[n++] = IM_START;
    n = encode_into(ids, n, 256, "assistant\n");
    ids[n++] = THINK;
    n = encode_into(ids, n, 256, "\n\n");
    ids[n++] = THINK_END;
    n = encode_into(ids, n, 256, "\n\n");
    engine_reset(&eng);
    uint32_t next = 0;
    if (engine_run(&eng, ids, n, 0, 0.0f, 1, &next)) return;
    char ans[600];
    int al = 0, p = n, steps = 0;
    double t0 = now();
    for (int i = 0; i < 64 && next != IM_END && next != eng.eos2; i++) {
        const uint8_t* b;
        int nb = tok_piece(&tok, next, &b);
        if (al + nb < (int)sizeof(ans) - 1) memcpy(ans + al, b, nb), al += nb;
        uint32_t t = next;
        if (engine_run(&eng, &t, 1, p++, 0.0f, 1, &next)) break;
        steps++;
    }
    double dt = now() - t0;
    ans[al] = 0;
    say("speed test (%s cache): %d tokens after a prompt of %d, %.1f tokens/s: %s", eng.tq ? "TurboQuant" : "fp16/int8",
        steps, n, steps / (dt > 0 ? dt : 1), ans);
    engine_reset(&eng);
}


// The start-up tests of the context, run when /data/garlic_kvtest.txt says 1
static void kv_split_test(void) {
    size_t sz;
    char* flag;
    flag = (char*)read_all("/data/garlic_kvtest.txt", &sz);
    int on = flag && sz && flag[0] == '1';
    free(flag);
    if (!on) return;
    speed_case();
    kv_case(0);
    if (eng.ctx_limit >= 8192) kv_case(1);
    if (eng.ctx_limit >= 16384) kv_case(2);
}


static void finish_turn(int ended_by_model) {
    ts_stop();   // (the main loop draws again, and may change the messages)
    generating = 0;
    need_close = 1;   // feed <|im_end|> before the next turn either way
    cut_close = !ended_by_model;
    double t_ans = now() - (think_turn && !thinking ? think_t1 : reply_t0);
    say("reply of %d tokens (%s, %.1f tokens/s in the engine, %.1f on screen, T %.1f): %.300s", reply_tokens,
        ended_by_model ? "ended" : "stopped", view.tok_per_s, t_ans > 0 ? reply_tokens / t_ans : 0.0, view.temperature,
        msgs[n_msgs - 1].text);
#ifdef GARLIC_SPEC
    {
        char sl[300];
        spec_stats(&eng, sl, sizeof(sl));
        say("%s", sl);
        spec_stats_reset();
    }
#endif
    if (think_turn) think_finish();
}

// A token of the reply on screen (only complete UTF-8 characters) and, after a reasoning, in the history.
static void reply_token(uint32_t token) {
    const uint8_t* bytes;
    int nb = tok_piece(&tok, token, &bytes);
    if (think_turn) {   // the answer after the reasoning: not the blank lines after </think>; kept for the history
        if (!think_answer) {
            int blank = 1;
            for (int i = 0; i < nb; i++) blank &= bytes[i] == '\n' || bytes[i] == '\r' || bytes[i] == ' ';
            if (blank) nb = 0;
            else think_answer = 1;
        }
        if (think_answer && hist_n < (int)(sizeof(hist_ids) / sizeof(hist_ids[0]))) hist_ids[hist_n++] = token;
    }
    Msg* m = &msgs[n_msgs - 1];
    for (int i = 0; i < nb; i++) {   // only complete UTF-8 characters go on screen
        pending[n_pending++] = bytes[i];
        uint8_t c0 = pending[0];
        int need = c0 < 0x80 ? 1 : (c0 >> 5) == 6 ? 2 : (c0 >> 4) == 14 ? 3 : (c0 >> 3) == 30 ? 4 : 1;
        if (n_pending >= need || n_pending == 8) {
            reply_append(m, (const char*)pending, n_pending);
            n_pending = 0;
        }
    }
}

// Feeds the sampled token back and adds its text; one token per frame (several with the MTP head, GARLIC_SPEC).
static void generate_one(void) {
    if (thinking) {
        think_one();
        return;
    }
    if (next_token == IM_END || next_token == eng.eos2 || reply_tokens >= MAX_REPLY || pos >= (int)eng.ctx_limit - 1) {
        finish_turn(next_token == IM_END || next_token == eng.eos2);
        return;
    }
    reply_token(next_token);
    uint32_t t = next_token;
    double t0 = now();
#ifdef GARLIC_SPEC
    if (spec_active(&eng) && !in_voice_mode) {   // several tokens per cycle (speculative decoding, engine_spec.inc)
        uint32_t ex[8];
        int ne = 0;
        if (engine_spec_step(&eng, t, pos, view.temperature, seed++, MAX_REPLY - reply_tokens, ex, &ne, &next_token))
            show_error(eng.error);
        pos++;
        reply_tokens++;
        for (int i = 0; i < ne; i++) {
            reply_token(ex[i]);
            pos++;
            reply_tokens++;
        }
        double dt = now() - t0;
        view.tok_per_s = view.tok_per_s ? view.tok_per_s * 0.9 + 0.1 * (1 + ne) / dt : (1 + ne) / dt;
        return;
    }
#endif
    if (engine_run(&eng, &t, 1, pos, view.temperature, seed++, &next_token)) show_error(eng.error);
    double dt = now() - t0;
    view.tok_per_s = view.tok_per_s ? view.tok_per_s * 0.9 + 0.1 / dt : 1.0 / dt;
    pos++;
    reply_tokens++;
}

// ---- microphone (sceAudioIn) -------------------------------------------------------------------------------------
// The controller's headset jack or a USB microphone, 16 kHz mono 16-bit, read by its own thread while a button
// is held. Not declared in the OpenOrbis headers, hence the prototypes here.
int32_t sceAudioInOpen(int32_t userId, uint32_t type, uint32_t index, uint32_t len, uint32_t freq, uint32_t param);
int32_t sceAudioInInput(int32_t handle, void* dest);
int32_t sceAudioInClose(int32_t handle);

#define REC_RATE 16000
#define REC_MAX_S 30
#define N_LEVELS 64
static int16_t rec_buf[REC_RATE * REC_MAX_S];
static volatile int rec_run, rec_n, rec_err, rec_heard, rec_nlev;
static float rec_levels[N_LEVELS];
static int mic = -1, mic_len, mic_decim;
static OrbisPthread rec_thread;

static int mic_open(void) {
    if (mic >= 0) return 0;
    static const struct {
        uint32_t type, len, freq;
    } tries[] = {{0, 256, 16000}, {1, 256, 16000}, {5, 256, 16000}, {1, 768, 48000}};
    for (size_t i = 0; i < sizeof(tries) / sizeof(tries[0]); i++) {
        int h = sceAudioInOpen(user_id, tries[i].type, 0, tries[i].len, tries[i].freq, 0);   // param 0: S16 mono
        say("sceAudioInOpen(type %u, %u Hz) -> 0x%08x", tries[i].type, tries[i].freq, (unsigned)h);
        if (h >= 0) {
            mic = h, mic_len = (int)tries[i].len, mic_decim = (int)(tries[i].freq / REC_RATE);
            return 0;
        }
    }
    return -1;
}

static void* rec_main(void* arg) {
    (void)arg;
    static int16_t chunk[768];
    while (rec_run) {
        int r = sceAudioInInput(mic, chunk);
        if (r < 0) {
            rec_err = r;
            break;
        }
        int n = mic_len / mic_decim;
        double sum = 0;
        for (int i = 0; i < n; i++) {
            int v = 0;
            for (int d = 0; d < mic_decim; d++) v += chunk[i * mic_decim + d];
            v /= mic_decim;
            if (rec_n < REC_RATE * REC_MAX_S) rec_buf[rec_n++] = (int16_t)v;
            if (v) rec_heard = 1;
            sum += (double)v * v;
        }
        float rms = (float)sqrt(sum / n) / 32768.0f;
        float db = rms > 0 ? 20.0f * log10f(rms) : -100.0f;
        float lv = (db + 55.0f) / 45.0f;   // -55 dB .. -10 dB -> 0 .. 1
        rec_levels[rec_nlev % N_LEVELS] = lv < 0 ? 0 : lv > 1 ? 1 : lv;
        rec_nlev++;
    }
    return NULL;
}

static float* read_wav16k(const char* path, int* n) {   // 16 kHz WAV, 16-bit PCM or 32-bit float, mixed to mono
    size_t size;
    uint8_t* d = read_all(path, &size);
    if (!d || size < 44 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) {
        free(d);
        return NULL;
    }
    uint16_t fmt = 0, ch = 0, bits = 0;
    uint32_t rate = 0;
    const uint8_t* data = NULL;
    uint32_t data_size = 0;
    for (size_t o = 12; o + 8 <= size;) {
        uint32_t len;
        memcpy(&len, d + o + 4, 4);
        if (!memcmp(d + o, "fmt ", 4) && len >= 16) {
            memcpy(&fmt, d + o + 8, 2);
            memcpy(&ch, d + o + 10, 2);
            memcpy(&rate, d + o + 12, 4);
            memcpy(&bits, d + o + 22, 2);
        } else if (!memcmp(d + o, "data", 4)) {
            data = d + o + 8;
            data_size = len <= size - o - 8 ? len : (uint32_t)(size - o - 8);
        }
        o += 8 + len + (len & 1);
    }
    if (!data || rate != 16000 || !ch || !((fmt == 1 && bits == 16) || (fmt == 3 && bits == 32))) {
        free(d);
        return NULL;
    }
    int frames = data_size / (bits / 8) / ch;
    float* out = malloc(frames * sizeof(float));
    for (int i = 0; out && i < frames; i++) {
        float v = 0.0f;
        for (int c = 0; c < ch; c++) {
            if (fmt == 1) {
                int16_t s16;
                memcpy(&s16, data + ((size_t)i * ch + c) * 2, 2);
                v += s16 / 32768.0f;
            } else {
                float f;
                memcpy(&f, data + ((size_t)i * ch + c) * 4, 4);
                v += f;
            }
        }
        out[i] = v / ch;
    }
    free(d);
    *n = frames;
    return out;
}

typedef void (*DrawUnder)(void);

// Records while `button` is held (the voice screen over the saved backdrop, plus `under` if given; in voice mode,
// that screen's thread draws), then transcribes. Returns 1 with the text, 0 if there is nothing to send (a toast
// says why).
static void asr_wait(void);

static int voice_to_text(uint32_t button, DrawUnder under, char* text, int max) {
    text[0] = 0;
    asr_wait();   // (after a Python program the dictation weights are read back first)
    if (!eng.asr.ready) {
        toast(S_ASR_OFF);
        return 0;
    }
    float max_s = eng.asr.max_frames * 0.08f - 0.5f;
    if (max_s > REC_MAX_S) max_s = REC_MAX_S;
    int have_mic = mic_open() == 0;
    int vf = open(VOICE_FILE, O_RDONLY);   // (access() always fails on the console)
    int have_file = vf >= 0;
    if (vf >= 0) close(vf);
    if (!have_mic && !have_file) {
        toast(S_NO_MIC);
        return 0;
    }
    rec_n = rec_err = rec_heard = rec_nlev = 0;
    memset(rec_levels, 0, sizeof(rec_levels));
    if (have_mic) {
        rec_run = 1;
        if (scePthreadCreate(&rec_thread, NULL, rec_main, NULL, "garlic_mic")) rec_run = 0, have_mic = 0;
    }
    double t0 = now(), secs = 0;
    float levels[N_LEVELS] = {0};
    while ((read_buttons() & button) && secs < max_s && !rec_err) {
        secs = now() - t0;
        int nl = rec_nlev;
        for (int i = 0; i < N_LEVELS; i++) {
            int k = nl - N_LEVELS + i;
            levels[i] = have_mic && k >= 0 ? rec_levels[k % N_LEVELS] : 0.08f + 0.06f * sinf((float)(secs * 9 + i));
        }
        if (in_voice_mode) {
            vs_publish(0, 1, levels[N_LEVELS - 1]);
            sceKernelUsleep(8000);
        } else {
            ui_backdrop_draw();
            if (under) under(), ui_dim();
            draw_voice(VOICE_RECORDING, levels, N_LEVELS, (float)secs, max_s, now());
            present();
        }
    }
    if (have_mic) {
        rec_run = 0;
        scePthreadJoin(rec_thread, NULL);
    }
    say("recorded %.2f s: %d samples, mic %d, heard %d, error 0x%08x", secs, rec_n, have_mic, rec_heard, (unsigned)rec_err);
    if (secs < 0.4) {
        toast(S_HOLD_LONGER);
        return 0;
    }
    int n = 0;
    float* audio = NULL;
    if (have_mic && !rec_heard) have_mic = 0;   // an open device that only gives zeros: no microphone plugged in
    if (have_mic && rec_n > REC_RATE / 4) {
        audio = malloc(rec_n * sizeof(float));
        for (int i = 0; i < rec_n; i++) audio[i] = rec_buf[i] / 32768.0f;
        n = rec_n;
    } else if (have_file) {   // no microphone (or only silence): the test recording
        audio = read_wav16k(VOICE_FILE, &n);
        say("using %s instead of the microphone", VOICE_FILE);
    }
    if (!audio) {
        toast(have_mic ? S_NO_SPEECH : S_NO_MIC);
        return 0;
    }
    if (in_voice_mode) {
        vs_publish(1, 0, 0);
    } else {
        ui_backdrop_draw();
        if (under) under(), ui_dim();
        draw_voice(VOICE_TRANSCRIBING, levels, N_LEVELS, (float)secs, max_s, now());
        present();
    }
    double t1 = now();
    int r = asr_transcribe(&eng, audio, n, text, max);
    free(audio);
    if (r) {
        say("dictation failed: %s", eng.error);
        if (eng.gpu_pending) show_error(eng.error);   // (a transcribe submit may be unresolved: dictation may not
                                                      //  run again, and the weights may not go to Python below)
        toast(S_NO_SPEECH);
        return 0;
    }
    say("dictation: %.1f s of audio in %.2f s (GPU %.2f s): %s", n / 16000.0, now() - t1, eng.last_gpu_seconds, text);
    char* s = text;   // trim
    while (*s == ' ') s++;
    memmove(text, s, strlen(s) + 1);
    for (size_t k = strlen(text); k > 0 && text[k - 1] == ' '; k--) text[k - 1] = 0;
    if (!text[0]) {
        toast(S_NO_SPEECH);
        return 0;
    }
    return 1;
}

// ---- keyboard ----------------------------------------------------------------------------------------------------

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

// ---- push to talk: hold Square on the chat screen, then confirm --------------------------------------------------

// ---- running the Python code of a reply (pyrun.c) ---------------------------------------------------------------

static uint32_t py_buttons(float* lx, float* ly) {
    OrbisPadData pd;
    memset(&pd, 0, sizeof(pd));
    if (g_pad < 0 || scePadReadState(g_pad, &pd) != 0) memset(&pd, 0, sizeof(pd)), pd.leftStick.x = pd.leftStick.y = 128;
    pd.buttons |= inj_mask;   // (the test file's buttons; the main thread's read_buttons moves through them)
    static const struct {
        uint32_t pad, py;
    } map[] = {{ORBIS_PAD_BUTTON_UP, PB_UP},       {ORBIS_PAD_BUTTON_DOWN, PB_DOWN},     {ORBIS_PAD_BUTTON_LEFT, PB_LEFT},
               {ORBIS_PAD_BUTTON_RIGHT, PB_RIGHT}, {ORBIS_PAD_BUTTON_CROSS, PB_CROSS},   {ORBIS_PAD_BUTTON_CIRCLE, PB_CIRCLE},
               {ORBIS_PAD_BUTTON_SQUARE, PB_SQUARE}, {ORBIS_PAD_BUTTON_TRIANGLE, PB_TRIANGLE}, {ORBIS_PAD_BUTTON_L1, PB_L1},
               {ORBIS_PAD_BUTTON_R1, PB_R1},       {ORBIS_PAD_BUTTON_L2, PB_L2},         {ORBIS_PAD_BUTTON_R2, PB_R2},
               {ORBIS_PAD_BUTTON_OPTIONS, PB_OPTIONS}};
    uint32_t b = 0;
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        if (pd.buttons & map[i].pad) b |= map[i].py;
    if (lx) *lx = (pd.leftStick.x - 128) / 127.0f, *ly = (pd.leftStick.y - 128) / 127.0f;
    return b;
}

static int py_keyboard(char* out, int max) {
    toast_until = 0;
    return keyboard_ex(out, max, 0, 1);
}

// Python's heap straight from the system (flexible memory) and back with munmap after each run: with malloc / free
// the process would keep it.
// With the 9B the heap and the thread's stack are in the dictation weights' memory instead, which stays mapped while
// Python runs (asr_lent; the weights are read back after): a run needs no system RAM of its own.
#define PY_STACK (8u << 20)   // deep recursion in programs (flood fills...)
static uint8_t* py_lent;
static uint64_t py_lent_size;

static void* py_heap_alloc(size_t size) {
    void* p = NULL;
    size = (size + 0x3FFF) & ~(size_t)0x3FFF;
    if (py_lent && size + PY_STACK <= py_lent_size) return py_lent;
    return sceKernelMapFlexibleMemory(&p, size, 0x03 /* CPU read/write */, 0) ? NULL : p;
}

static void py_heap_free(void* p, size_t size) {
    if (p && p != (void*)py_lent) sceKernelMunmap(p, (size + 0x3FFF) & ~(size_t)0x3FFF);
}

static PyHost py_host = {py_buttons, present, now, py_keyboard, ASSETS "/py", 7u << 20, py_heap_alloc, py_heap_free};
static const char* py_code;
static char py_title[64];
static volatile int py_done, py_result;

static void* py_thread(void* arg) {
    (void)arg;
    py_result = py_run(&py_host, py_code, py_title);
    py_done = 1;
    return NULL;
}

static void run_python_once(void) {
    static char code[96 * 1024];
    int m = code_msg();
    if (m < 0 || !py_find_code(msgs[m].text, code, sizeof(code), py_title, sizeof(py_title))) return;
    size_t flex = 0;   // (declared with the wrong type in OpenOrbis: called with a cast, as in engine.c)
    ((int32_t(*)(size_t*))sceKernelAvailableFlexibleMemorySize)(&flex);
    say("running %s (%d bytes); system RAM free: %u MiB", py_title, (int)strlen(code), (unsigned)(flex >> 20));
    view_update();
    draw_chat(&view);
    ui_dim();
    ui_backdrop_save();
    for (double t0 = now(), t = 0; t < 1; t = (now() - t0) / 0.35) {   // a short transition
        ui_backdrop_draw();
        draw_run_intro(py_title, (float)t);
        present();
    }
    for (;;) {
        py_code = code, py_done = 0;
        OrbisPthreadAttr attr;
        OrbisPthread th;
        scePthreadAttrInit(&attr);
        if (py_lent) scePthreadAttrSetstack(&attr, py_lent + py_lent_size - PY_STACK, PY_STACK);
        else scePthreadAttrSetstacksize(&attr, PY_STACK);
        if (scePthreadCreate(&th, &attr, py_thread, NULL, "garlic_py")) {
            say("python thread failed");
            return;
        }
        uint32_t last = read_buttons();
        while (!py_done) {   // ○ also stops a program stuck in a loop that never draws
            sceKernelUsleep(30000);
            uint32_t b = read_buttons();
            if ((b & ~last) & ORBIS_PAD_BUTTON_CIRCLE) py_request_stop();
            last = b;
        }
        scePthreadJoin(th, NULL);
        say("python ended: %d %s", py_result, py_result == PY_ERROR ? py_error() : "");
        ui_backdrop_save();
        uint32_t prev = read_buttons();
        for (;;) {   // the end card: back, again, or ask Garlic to fix the error
            uint32_t b = read_buttons(), pressed = b & ~prev;
            prev = b;
            if (pressed & (ORBIS_PAD_BUTTON_CROSS | ORBIS_PAD_BUTTON_CIRCLE)) return;
            if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) break;
            if ((pressed & ORBIS_PAD_BUTTON_SQUARE) && py_result == PY_ERROR) {
                static char msg[6000];
                snprintf(msg, sizeof(msg), "%s\n```\n%s```\n%s", PY_FIX_MSG_TEXT, py_error(), PY_FIX_ASK_TEXT);
                start_turn(msg);
                return;
            }
            ui_backdrop_draw();
            draw_run_end(py_title, py_result == PY_ERROR ? py_error() : NULL, py_result == PY_STOPPED);
            present();
        }
    }
}

// With the 9B, Parakeet's weights take 338 MiB of system memory, which leaves too little for Python's thread (8 MiB
// of stack) and heap (up to 64 MiB). They are released while the program runs (run_python), and a thread reads them
// back afterwards (~4 s); dictation waits for it if needed.
static OrbisPthread asr_th;
static volatile int asr_th_busy, asr_th_made;

static void* asr_reload_main(void* arg) {
    (void)arg;
    double t0 = now();
    size_t flex = 0;
    ((int32_t(*)(size_t*))sceKernelAvailableFlexibleMemorySize)(&flex);
    int r = asr_reload(&eng);
    say("asr: weights read back in %.2f s (%s); system RAM free before: %u MiB", now() - t0, r ? eng.error : "ok",
        (unsigned)(flex >> 20));
    asr_th_busy = 0;
    return NULL;
}

static void asr_reload_bg(void) {
    if (asr_th_busy || !eng.asr.unloaded) return;
    if (asr_th_made) scePthreadJoin(asr_th, NULL), asr_th_made = 0;
    // the weights need 338 MiB of system memory and only a few MiB more are free: the 8 MB screen copies that a
    // Python run (or anything since) took would leave them out, so they are freed first
    ui_free_caches();
    asr_th_busy = 1;
    if (scePthreadCreate(&asr_th, NULL, asr_reload_main, NULL, "garlic_asr")) asr_th_busy = 0;
    else asr_th_made = 1;
}

static void asr_wait(void) {
    if (eng.asr.unloaded && !asr_th_busy) asr_reload_bg();
    while (asr_th_busy) sceKernelUsleep(10000);   // (started when the program ended: usually done by now)
    if (asr_th_made) scePthreadJoin(asr_th, NULL), asr_th_made = 0;
}

static void run_python(void) {
    if (eng.gpu_pending) show_error(eng.error);   // (an unresolved submission may still be reading the dictation
                                                  //  weights: they may not become Python's heap and stack below)
    asr_wait();   // (a reload still running from the last program)
    asr_release(&eng);
    py_lent = (uint8_t*)asr_lent(&eng, &py_lent_size);
    size_t flex = 0;
    ((int32_t(*)(size_t*))sceKernelAvailableFlexibleMemorySize)(&flex);
    if (py_lent)
        say("python: heap and stack in the dictation weights' memory (%u MiB); system RAM free: %u MiB",
            (unsigned)(py_lent_size >> 20), (unsigned)(flex >> 20));
    run_python_once();
    py_lent = NULL, py_lent_size = 0;
    asr_reload_bg();   // (it first gives back the screen copies the run may have taken)
}

// ---- voice mode: hold Square, talk, Garlic answers; only its words are on screen -----------------------------------

#include "voice_tts.inc"

// ---- the voice screen's own thread -------------------------------------------------------------------------------
// The GPU work comes in chunks of 5-40 ms (a token of the model, six of T3, a stage of S3Gen) and a prompt or a
// dictation takes 0.5-3 s. Drawn from the same loop, the halo and the thinking dots would move only a few times a
// second and stand still while a prompt is read. In voice mode this thread draws every frame instead (60 Hz), from a
// copy of what the main thread publishes after each unit of work; it touches nothing else of the conversation, and
// the main thread draws nothing while it runs. Garlic's loudness, the words already spoken and the time are read
// live, frame by frame.
static struct {
    OrbisPthreadMutex mu;
    OrbisPthread th;
    volatile int run;
    unsigned ver;              // bumped by every publish
    int listen;                // the user is talking (VM_LISTEN, with listen_level)
    float listen_level;
    int busy;                  // Garlic is thinking: the model or the voice has work, or a prompt or dictation is read
    int gen;                   // the model is writing (without the voice: VM_SPEAK while its words come)
    int speak;                 // the voice is on
    int voice_msg, voice_busy; // the reply on screen is the one being spoken / the voice still has work for it
    int len;
    char text[16384];          // the newest reply, whole
    Spoken sp[256];            // which samples say which bytes of it
    int nsp;
    volatile int frames, late; // statistics for the log: frames shown, frames that missed their vertical blank
    volatile double draw_s, frame_max;
} vs;

static void vs_publish(int think, int listen, float level) {
    if (!vs.run) return;
    int i = last_ai(), n = i >= 0 ? (int)msgs[i].len : 0;
    if (n > (int)sizeof(vs.text) - 1) n = sizeof(vs.text) - 1;
    int busy = think || generating || tts_pending(), voice_busy = generating || tts.stage || tts_pending();
    scePthreadMutexLock(&vs.mu);
    vs.listen = listen, vs.listen_level = level;
    vs.busy = busy, vs.gen = generating, vs.speak = tts_loaded;
    vs.voice_msg = tts_loaded && i >= 0 && i == tts.msg, vs.voice_busy = voice_busy;
    if (n) memcpy(vs.text, msgs[i].text, n);
    vs.text[n] = 0, vs.len = n;
    vs.nsp = tts.nsp;
    memcpy(vs.sp, tts.sp, tts.nsp * sizeof(Spoken));
    vs.ver++;
    scePthreadMutexUnlock(&vs.mu);
}

static void* vs_main(void* arg) {
    (void)arg;
    static char text[16384];
    static Spoken sp[256];
    unsigned ver = ~0u;
    int len = 0, nsp = 0, listen = 0, busy = 0, gen = 0, speak = 0, vmsg = 0, vbusy = 0;
    float listen_level = 0, env = 0;
    double prev = now();
    while (vs.run) {
        scePthreadMutexLock(&vs.mu);
        if (vs.ver != ver) {
            ver = vs.ver;
            listen = vs.listen, listen_level = vs.listen_level, busy = vs.busy, gen = vs.gen, speak = vs.speak;
            vmsg = vs.voice_msg, vbusy = vs.voice_busy;
            len = vs.len;
            memcpy(text, vs.text, len + 1);
            nsp = vs.nsp;
            memcpy(sp, vs.sp, nsp * sizeof(Spoken));
        }
        scePthreadMutexUnlock(&vs.mu);
        double t = now(), dt = t - prev;
        prev = t;
        int playing = speak && aout_queued() > aout_played();
        // the voice's loudness, smoothed: the playback thread measures it every 5.3 ms, which flickers at 60 Hz;
        // it follows a rise within ~35 ms and falls back in ~110 ms
        float target = playing ? aout_level() : 0.0f;
        env += (target - env) * (1.0f - expf(-(float)dt / (target > env ? 0.035f : 0.11f)));
        int state;
        float level = 0;
        if (listen) {
            state = VM_LISTEN, level = listen_level;
        } else if (speak) {
            state = playing ? VM_SPEAK : busy ? VM_THINK : VM_IDLE;
            if (state == VM_SPEAK) level = 0.15f + 0.85f * env;
        } else {
            state = gen ? (len ? VM_SPEAK : VM_THINK) : busy ? VM_THINK : VM_IDLE;
            if (state == VM_SPEAK) level = 0.35f + 0.25f * sinf((float)t * 9);
        }
        // Garlic's words: while it speaks, only what has been said
        int n = vmsg && (vbusy || playing) ? spoken_bytes(text, len, sp, nsp, aout_played()) : len;
        char keep = text[n];
        text[n] = 0;
        draw_voice_mode(state, text, level, t);
        text[n] = keep;
        double left = toast_until - t;
        const char* tt = toast_text;
        if (left > 0 && tt) draw_toast(tt, left > 0.4 ? 1.0f : (float)(left / 0.4), 0);
        double t1 = now();
        present();
        vs.draw_s += t1 - t;
        if (dt > vs.frame_max) vs.frame_max = dt;
        if (vs.frames && dt > 0.025) vs.late++;   // more than one vertical blank (16.7 ms) since the last frame
        vs.frames++;
    }
    return NULL;
}

static void vs_start(void) {
    static int init;
    if (!init) scePthreadMutexInit(&vs.mu, NULL, "garlic_screen"), init = 1;
    vs.frames = vs.late = 0, vs.draw_s = vs.frame_max = 0;
    vs.run = 1;
    vs_publish(0, 0, 0);
    OrbisPthreadAttr attr;
    scePthreadAttrInit(&attr);
    scePthreadAttrSetstacksize(&attr, 1 << 20);
    if (scePthreadCreate(&vs.th, &attr, vs_main, NULL, "garlic_screen")) {
        vs.run = 0;
        say("voice screen: no thread, drawing stops");
        return;
    }
    scePthreadSetprio(vs.th, 256 + 128);   // above the GPU loop (normal), below the playback thread (256 + 64)
}

static void vs_stop(void) {
    if (!vs.run) return;
    vs.run = 0;
    scePthreadJoin(vs.th, NULL);
}

static void show_voice(int state) { vs_publish(state == VM_THINK, 0, 0); }

#ifdef GARLIC_SPEC
// The MTP head (speculative decoding, engine_spec.inc) lives in T3's weights memory outside voice mode.
static int spec_lent;

static void spec_lend(void) {
    if (eng.gpu_pending) show_error(eng.error);   // (an unresolved submission halts before anything: the load below
                                                  //  CPU-writes the lent T3 block and tunes over the command buffer)
    if (spec_lent || !eng.t3.ready) return;
    double t0 = now();
    int rc = spec_load(&eng, eng.t3.model, eng.t3.gpu_size, pos);   // (it follows the conversation from here)
    if (eng.gpu_pending) show_error(eng.error);   // (a tune's submit may be unresolved, whatever the rc: fatal before
                                                  //  the mark and the success log -- the weights read stand; a
                                                  //  flag-clear failure stays the normal no-lend path)
    if (rc == 0) {
        spec_lent = 1;
        say("spec: MTP head in T3's memory in %.2f s (following the conversation from position %d)", now() - t0, pos);
    }
}
#endif

static void voice_mode(void) {
    in_voice_mode = 1;
#ifdef GARLIC_SPEC
    if (spec_lent) {   // the MTP head had T3's weights memory: T3 reads its weights again (~3.5 s)
        double t0 = now();
        draw_loading(1.0f, tr(S_VOICE_LOADING));
        present();
        spec_unload(&eng);
        spec_lent = 0;
        int bad = t3_reload(&eng);
        say("voice: T3's weights read again in %.2f s (%s)", now() - t0, bad ? "FAILED" : "ok");
    }
#endif
    int speak = tts_enter();
    if (!speak && tts_ready) toast(S_VOICE_NO_TTS);
    vs_start();
    uint32_t prev = read_buttons();
    double t_stats = now();
    for (;;) {
        uint32_t b = read_buttons(), pressed = b & ~prev;
        prev = b;
        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) {
            if (generating) finish_turn(0);
            break;
        }
        if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) {
            tts_stop();
            if (generating) finish_turn(0);
            msgs_clear();
            pos = 0, need_close = 0, view.scroll = 0;
            tts.msg = -1;
        }
        if (pressed & (ORBIS_PAD_BUTTON_SQUARE | ORBIS_PAD_BUTTON_L2)) {   // talking (□ or L2 held) interrupts Garlic
            tts_stop();
            if (generating) finish_turn(0);
            static char text[2048];
            uint32_t hold = pressed & ORBIS_PAD_BUTTON_SQUARE ? ORBIS_PAD_BUTTON_SQUARE : ORBIS_PAD_BUTTON_L2;
            if (voice_to_text(hold, NULL, text, sizeof(text))) start_turn(text);
            prev = read_buttons();
        }
        // one unit of GPU work: the voice while less than TTS_AHEAD of audio is queued (and a piece is ready for
        // it), else the next token of the reply; then what the screen shows. The screen's thread draws meanwhile.
        if (speak && tts_pending() && (!generating || aout_queued() - aout_played() < TTS_AHEAD)) tts_work();
        else if (generating) generate_one();
        else if (pos == 0) system_ahead(8);   // idle: the system prompt of the next conversation
        else sceKernelUsleep(8000);           // nothing to do: the buttons are read ~100 times a second
        vs_publish(0, 0, 0);
        double tn = now();
        if (tn - t_stats >= 10.0) {   // how smooth the screen is, every 10 s
            int f = vs.frames, late = vs.late;
            say("voice screen: %.1f frames/s, %d of %d late, draw %.1f ms, longest gap %.0f ms", f / (tn - t_stats),
                late, f, f ? 1000 * vs.draw_s / f : 0.0, 1000 * vs.frame_max);
            vs.frames = vs.late = 0, vs.draw_s = vs.frame_max = 0;
            t_stats = tn;
        }
    }
    vs_stop();
    tts_leave();
    in_voice_mode = 0;
#ifdef GARLIC_SPEC
    spec_lend();   // the MTP head back into T3's memory (for the next conversation in the text chat)
#endif
}

static void push_to_talk(void) {
    static char text[2048];
    for (;;) {
        view_update();
        draw_chat(&view);
        ui_dim();
        ui_backdrop_save();
        if (!voice_to_text(ORBIS_PAD_BUTTON_SQUARE, NULL, text, sizeof(text))) return;
        uint32_t prev = read_buttons();
        for (;;) {   // Cross send, Triangle edit, Square again, Circle discard
            uint32_t b = read_buttons(), pressed = b & ~prev;
            prev = b;
            if (pressed & ORBIS_PAD_BUTTON_CROSS) {
                start_turn(text);
                return;
            }
            if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) {
                if (keyboard(text, 1500, 1)) start_turn(text);
                return;
            }
            if (pressed & ORBIS_PAD_BUTTON_CIRCLE) return;
            if (pressed & ORBIS_PAD_BUTTON_SQUARE) break;   // record again (Square is held now)
            ui_backdrop_draw();
            draw_confirm(text);
            present();
        }
    }
}

// The console this runs on, first thing in the log: firmware, PS4 Pro or not, memory. Garlic is only tested on one
// console (FW 11.52); with this line a log from any other one says what it was.
static void boot_report(void) {
    OrbisKernelSwVersion v;
    memset(&v, 0, sizeof(v));
    v.Size = sizeof(v);
    int r = sceKernelGetSystemSwVersion(&v);
    v.VersionString[sizeof(v.VersionString) - 1] = 0;
    const char* fw = v.VersionString;
    while (*fw == ' ' || *fw == '0') fw++;   // " 11.520.001" -> "11.520.001"
    size_t flex = 0;
    ((int32_t(*)(size_t*))sceKernelAvailableFlexibleMemorySize)(&flex);
    const char* app = "stable";
    say("console: firmware %s (0x%08x%s); PS4 Pro hardware %d, Neo mode %d; direct memory %u MiB, system RAM free "
        "%u MiB; CPU TSC %.1f MHz, cpumode %d; app %s", r ? "?" : fw, (unsigned)v.Version, r ? ", query failed" : "",
        sceKernelHasNeoMode(), sceKernelIsNeoMode(), (unsigned)(sceKernelGetDirectMemorySize() >> 20),
        (unsigned)(flex >> 20), sceKernelGetTscFrequency() / 1e6, sceKernelGetCpumode(), app);
}


// ---- the OpenAI-compatible API on the chat screen (api.c serves it, api_run.inc answers its requests) -------------
// Off until L3 turns it on, and off again; API_FILE keeps the choice for the next start. While it is on the header
// shows where it listens. While the model answers a request the conversation gives way to a note, the header shows
// the speed and Circle stops the reply, as in the chat; with the stick pushed (scrolling) L3 does nothing.

#define API_FILE "/data/garlic_api.txt"   // "1": the API is on when the app starts

// Only the model-owning thread reads this fixture, before taking the screen or acquiring a generation ref.
// Read one byte beyond the limit to reject oversized files without trusting a separate stat.
static int api_bench_read(const char* path, char* text, size_t cap, size_t* n) {
    int fd = open(path, O_RDONLY);
    if(fd < 0) return errno == ENOENT ? 1 : -1;
    *n = 0;
    while(*n <= cap) {
        ssize_t got = read(fd, text + *n, cap + 1 - *n);
        if(got < 0 && errno == EINTR) continue;
        if(got < 0) { close(fd); return -1; }
        if(!got) break;
        *n += (size_t)got;
    }
    close(fd);
    return !*n || *n > cap ? -1 : 0;
}
static int api_bench_config(SpecBenchConfig* out) {
    memset(out, 0, sizeof(*out));
    out->mode = SPEC_BENCH_CONFIGURED;
    char text[4097];
    size_t n = 0;
    int status = api_bench_read("/data/garlic_bench_mode.txt", text, 32, &n);
    if(status == 1) return 0;
    if(status || spec_bench_parse_mode(text, n, &out->mode)) return -1;
    if(out->mode == SPEC_BENCH_ADAPTIVE || out->mode == SPEC_BENCH_ADAPTIVE_UNTRACED) {
        if(api_bench_read("/data/garlic_bench_adaptive.txt", text, 4096, &n) ||
           sc_parse(&out->adaptive, text, n)) return -1;
    }
    return 0;
}
// L3 is a click of the stick that also scrolls: it counts only while the stick and the D-pad are at rest
#define PAD_DIRS (ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT)

static void api_label(void) {
    if (api_enabled()) snprintf(api_chip, sizeof(api_chip), "API · %s", api_address());
    else api_chip[0] = 0;
}

// The semantic firewall (P0-03): its policy loads once, if there is one; without it every capability stays
// denied. Nothing calls fw_check yet (the console has no outbound paths to guard): the gate is in place for
// P2-03's tools and P2-04's sidecar, which will not be able to skip it.
#define FW_FILE "/data/garlic_firewall.txt"

static Fw firewall;

static void fw_config(void) {
    fw_set_clock(&firewall, now);
    size_t n = 0;
    char* text = (char*)read_all(FW_FILE, &n);
    if (!text || !n) {   // (no file, or a zero-byte one: both are a policy that allows nothing)
        fw_load(&firewall, "", 0);
        say("firewall: no %s (or it is empty): every capability stays denied", FW_FILE);
        return;
    }
    if (fw_load(&firewall, text, n))   // (n bytes: read_all's buffer carries no terminator)
        say("firewall: %s; until it is fixed, everything stays denied", firewall.error);
    else
        say("firewall: %d rules, %d redact patterns", firewall.nrules, firewall.nredact);
    free(text);
}

static void api_config(void) {
    size_t sz = 0;
    char* f = (char*)read_all(API_FILE, &sz);
    int on = f && sz && f[0] == '1';
    free(f);
    if (on) api_enable(1);
    api_label();
    say("API (L3): %s", api_enabled() ? api_address() : on ? "on in " API_FILE ", but it could not start" : "off");
}

static void api_toggle(void) {
    static char text[160];
    int on = !api_enabled();
    int failed = api_enable(on) != 0;
    api_label();
    int f = open(API_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (f >= 0) write(f, api_enabled() ? "1" : "0", 1), close(f);
    if (failed) snprintf(text, sizeof(text), "%s", tr(S_API_FAILED));
    else if (!on) snprintf(text, sizeof(text), "%s", tr(S_API_OFF));
    else if (api_address()[0] == ':') snprintf(text, sizeof(text), "%s", tr(S_API_ON));   // (no address to show)
    else snprintf(text, sizeof(text), "%s: http://%s", tr(S_API_ON), api_address());
    toast_text = text;
    toast_until = now() + 3.0;
    say("toast: %s", text);
}

// The chat's side of a request (api_run.inc): the conversation gives way to a note, and one frame shows it before
// the prompt is read (as start_turn does for a question of the chat).
static int api_had_chat, api_step_n;
static double api_step_t;

static void api_chat_begin(void) {
    api_had_chat = n_msgs > 0;
    msgs_clear();
    Msg* note = msg_new(MSG_NOTE);
    msg_append(note, tr(S_API_BUSY), strlen(tr(S_API_BUSY)));
    api_busy = 1;
    show_chat();
}

// The prompt is read and the reply begins: the chat screen's own thread draws meanwhile, as for a reply of the chat.
static void api_chat_reply(void) {
    generating = 1;
    view.tok_per_s = 0;
    api_step_n = 0, api_step_t = now();
    ts_start();
}

// Before each step of the reply, with the tokens written so far: the speed for the header, and 1 if Circle is down.
static int api_chat_step(int produced) {
    double t = now(), dt = t - api_step_t;
    int k = produced - api_step_n;
    if (k > 0 && dt > 0) view.tok_per_s = view.tok_per_s ? view.tok_per_s * 0.9 + 0.1 * k / dt : k / dt;
    api_step_n = produced, api_step_t = t;
    show_chat();
    return (read_buttons() & ORBIS_PAD_BUTTON_CIRCLE) != 0;
}

// The request is answered (or failed): a new conversation. If the request took one off the screen, a note says so.
static void api_chat_end(void) {
    ts_stop();
    generating = 0;
    api_busy = 0;
    msgs_clear();
    if (api_had_chat) {
        Msg* note = msg_new(MSG_NOTE);
        msg_append(note, tr(S_API_DONE), strlen(tr(S_API_DONE)));
    }
#ifdef GARLIC_SPEC
    {   // also reset after economic fallback, when spec_active is already false
        char sl[300];
        spec_stats(&eng, sl, sizeof(sl));
        say("%s", sl);
        spec_stats_reset();
    }
#endif
}

// GET /v1/stats (api.c serves it): the requests' figures so far. The server thread reads api_tel while the main
// thread records into it, so every read and write goes through a mutex of its own.
static OrbisPthreadMutex tel_mu;
static Telemetry api_tel;

static void tel_lock(void* user) {
    (void)user;
    scePthreadMutexLock(&tel_mu);
}

static void tel_unlock(void* user) {
    (void)user;
    scePthreadMutexUnlock(&tel_mu);
}

static int32_t api_direct_total(void* user, uint64_t* bytes) {
    (void)user;
    *bytes = sceKernelGetDirectMemorySize();
    return 0;
}
static int32_t api_flexible_available(void* user, uint64_t* bytes) {
    (void)user;
    size_t available = 0;
    // the SDK declares a size_t instead of size_t*: use the same ABI adapter as
    // the existing startup/voice memory queries, without editing SDK headers.
    int32_t rc = ((int32_t(*)(size_t*))sceKernelAvailableFlexibleMemorySize)(&available);
    if (!rc) *bytes = available;
    return rc;
}
void api_stats_json(Sb* out) {
    static const ApiMemoryIo memory_io = {NULL, api_direct_total, api_flexible_available};
    api_memory_stats_json(out, &api_tel, &memory_io);
}

// Refused requests (api.c's error replies) also count: the figures of P0-01 cover them, not only the generations.
void api_note_reject(void) { telemetry_add(&api_tel, "api_rejected", 1); }

// ---- the LoRA adapters (P1-01, PR-03 + PR-04) ----
// The pair (.lora.json + .lora.bin) is copied to /data like the API key. At start-up every manifest is checked
// against the loaded model and the valid ones are staged into the adapters' arena: one block of Garlic carved once
// (the engine's bump cannot free, and unloading an adapter must return its bytes -- the backlog's 100 cycles).
// Activation publishes one adapter for the next generation (POST /v1/lora/activate; the job runs on the main
// loop, which is the frontier); a generation that began with one keeps it to the end, through the registry's
// refcount. The budget is Calculado (docs/design/P1-01-lora-activacion.md); the real ceiling is Medido on
// hardware only.
#ifdef GARLIC_4B
#define LORA_DEFAULT_MIB 64u
#else
#define LORA_DEFAULT_MIB 16u
#endif

static LoraRegistry lora_reg;
static LoraArena lora_arena;
static LoraView lora_view;          // the engine's tensors as the plan builder sees them (built once)
static OrbisPthreadMutex lora_mu;   // the server thread reads the registry for GET /v1/lora while the main loop mutates it

static void* lora_alloc(void* user, uint64_t bytes) {
    (void)user;
    return lora_arena_alloc(&lora_arena, bytes);
}

static void lora_free(void* user, void* p, uint64_t bytes) {
    (void)user;
    (void)bytes;
    lora_arena_free(&lora_arena, p);
}

// what the loaded model is, against which every manifest is checked (the fingerprint must match field by field)
static void lora_model_info(LoraModelInfo* mi) {
    snprintf(mi->arch, sizeof(mi->arch), "%s", eng.qwen35 ? "PMQ5" : "PMDL");
    mi->layers = eng.n_layers;
    mi->hidden = eng.hidden;
    mi->inter = eng.inter;
    mi->heads = eng.n_heads;
    mi->kv_heads = eng.n_kv;
    mi->head_dim = eng.head_dim;
    mi->vocab = eng.vocab;
    mi->rope_dim = eng.rope_dim;
}

// the plan builder's view of the engine's real tensors: for each matrix class, the first instance anywhere (for
// the shape) and the offset the class takes inside each kind of layer's block -- the two kinds do not agree
// (wgu/wdown sit at different places in a full-attention layer than in a DeltaNet one), so the plan binds per
// layer kind. A class the loaded model lacks (wqkv/w_in on the 4B) is UINT32_MAX: activating an adapter that
// targets it refuses.
static void lora_view_build(void) {
    LoraView* v = &lora_view;
    memset(v, 0, sizeof(*v));
    v->layers = eng.n_layers;
    v->layer_base = eng.layer_base;
    v->full_mask = eng.full_mask;
    static const uint8_t in_full[6] = {6, 7, 5, 0, 4, 0};    // wgu, wdown, wo, -, wqkv, - (0: not in this kind)
    static const uint8_t in_delta[6] = {8, 9, 0, 7, 0, 2};   // wgu, wdown, -, wout, -, w_in
    int first_full = -1, first_delta = -1;
    for (uint32_t i = 0; i < eng.n_layers && (first_full < 0 || first_delta < 0); i++) {
        if (first_full < 0 && (eng.full_mask >> i & 1)) first_full = (int)i;
        if (first_delta < 0 && !(eng.full_mask >> i & 1)) first_delta = (int)i;
    }
    for (int c = 0; c < 6; c++) {
        v->off_full[c] = in_full[c];
        v->off_delta[c] = in_delta[c];
        int layer = (c == 2 || c == 4) ? first_full : (c == 3 || c == 5) ? first_delta
                                            : first_full >= 0 ? first_full : first_delta;   // wgu/wdown live in both
        uint8_t off = 0;
        if (layer >= 0) off = ((eng.full_mask >> layer) & 1) ? in_full[c] : in_delta[c];
        if (off == 0) {
            v->idx[c] = UINT32_MAX;
            continue;
        }
        v->idx[c] = eng.layer_base[layer] + off;
        v->rows[c] = eng.t[v->idx[c]].rows;
        v->cols[c] = eng.t[v->idx[c]].cols;
    }
}

#include "lora_files.inc"   // path validation before any filesystem access

static void lora_config(void) {
    // Production and the opt-in probe have independent configuration and lifecycles.
    FILE* flag=fopen("/data/garlic_lora_validate.txt","rb");
    int validation=flag && fgetc(flag)=='1' && fgetc(flag)==EOF;
    if(flag) fclose(flag);
    uint32_t budget=0;
    FILE* profile=fopen("/data/garlic_lora_arena_mib.txt","rb");
    if(profile) {
        char text[33];size_t n=fread(text,1,sizeof(text),profile);int read_error=ferror(profile);
        int close_error=fclose(profile);
        if(read_error || close_error || lora_profile_parse(text,n,LORA_DEFAULT_MIB,&budget))
            say("lora: invalid/unreadable arena profile; LoRA disabled");
    } else {
        if(errno!=ENOENT)
            say("lora: arena profile cannot be read; LoRA disabled");
        else lora_profile_parse(NULL,0,LORA_DEFAULT_MIB,&budget);
    }
    if(validation) budget=16u<<20;
    scePthreadMutexInit(&lora_mu, NULL, "garlic_lora");
    lora_registry_init(&lora_reg, budget, lora_alloc, lora_free, NULL);
    lora_view_build();
    if(!budget && !validation) { say("lora: disabled by arena profile"); return; }
    void* base = budget ? engine_alloc(&eng, budget) : NULL;
    if (base) {
        lora_arena_init(&lora_arena, base, budget);
        say("lora: arena reserved %u MiB; validation=%d",budget>>20,validation);
    }
    else {
        lora_reg.budget=0; // the API reports actual staging capacity, with policy_budget kept separately
        say("lora: Garlic had no %u MiB left for the arena; no adapter can be staged",budget>>20);
    }
    if(!base && !validation) return;
    DIR* d = opendir("/data");
    if (!d) {
        if(validation) show_error("LoRA validation cannot scan /data.");
        say("lora: /data does not scan; no adapters");
        return;
    }
    struct dirent* de;
    while ((de = readdir(d))) {
        size_t len = strlen(de->d_name);
        if (len <= 10 || strcmp(de->d_name + len - 10, ".lora.json")) continue;   // (the manifest of the pair)
        if(validation && strcmp(de->d_name,"chart-qa-real.lora.json")) continue;
        char base_name[256];
        snprintf(base_name, sizeof(base_name), "%.*s", (int)(len - 10), de->d_name);
        const LoraEntry* e = lora_stage_pair(base_name);
        telemetry_add(&api_tel, e ? "lora_loaded" : "lora_refused", 1);
        if (e)
            say("lora: %s ready, %u of %u MiB of the arena reserved", base_name, (unsigned)(e->reserved >> 20),
                (unsigned)(budget >> 20));
        else
            say("lora: %s refused: %s", base_name, lora_reg.error);
    }
    closedir(d);
    if(validation) {
        char reason[LORA_REASON];
        if(lora_activate(&lora_reg,"chart-qa-real",&lora_view,reason,sizeof(reason)))
            show_error(reason);
        else {
            const LoraPlan* plan=lora_generation_begin(&lora_reg);
            // show_error never returns or submits engine work; an in-flight GPU may still own these buffers.
            int result=engine_lora_selftest(&eng,plan);
            if(result) show_error(result==-2 ? eng.error : "LoRA GPU validation failed; see log before retrying.");
            lora_generation_end(&lora_reg);
            lora_deactivate(&lora_reg,reason,sizeof(reason));
        }
    }
}

// GET /v1/lora (api.c serves it on the server thread): the registry's state as one JSON object. The same deal as
// /v1/stats: the server thread reads while the main loop mutates, so every read goes through lora_mu.
void api_lora_json(Sb* out) {
    scePthreadMutexLock(&lora_mu);
    lora_registry_json(out, &lora_reg, lora_arena.high_water);
    scePthreadMutexUnlock(&lora_mu);
}

// The /v1/lora control jobs (api.c queues them; the main loop runs them between generations, which is exactly the
// frontier the swap is allowed at). The reply goes straight to the connection, then api_done releases it.
static void lora_run_job(ApiJob* job) {
    char reason[LORA_REASON] = "";
    int ok = 0;
    scePthreadMutexLock(&lora_mu);
    uint32_t freed0 = lora_reg.freed;
    if (job->kind == 1) {
        // no kernels, no activation: an adapter that silently applied nothing would be a lie (the base matvecs
        // would run alone while /v1/lora claimed it was active)
        if (!eng.k_lora_mv || !eng.k_lora_mvr)
            snprintf(reason, sizeof(reason), "%s", "this kernels.bin has no LoRA kernels: regenerate the assets");
        else {
            const LoraEntry* staged = NULL;
            for (int i = 0; i < lora_reg.n && !staged; i++)
                if (lora_reg.entry[i].state != LORA_ABSENT && !strcmp(lora_reg.entry[i].manifest.name, job->lora_name))
                    staged = &lora_reg.entry[i];
            if (!staged) staged = lora_stage_pair(job->lora_name);   // (installed while running: stage it now)
            if (staged)
                ok = lora_activate(&lora_reg, job->lora_name, &lora_view, reason, sizeof(reason)) == 0;
            else
                snprintf(reason, sizeof(reason), "%s", lora_reg.error);
        }
        telemetry_add(&api_tel, ok ? "lora_activated" : "lora_refused", 1);
    } else {
        ok = lora_deactivate(&lora_reg, reason, sizeof(reason)) == 0;
        telemetry_add(&api_tel, ok ? "lora_retired" : "lora_refused", 1);
    }
    if (lora_reg.freed != freed0) telemetry_add(&api_tel, "lora_freed", lora_reg.freed - freed0);
    scePthreadMutexUnlock(&lora_mu);
    Sb body;
    sb_init(&body);
    if (ok) {
        const char* nm = lora_reg.active ? lora_reg.active->manifest.name : "";
        sb_str(&body, "{\"ok\":true,\"active\":");
        if (nm[0]) sb_json_str(&body, nm, strlen(nm));
        else sb_str(&body, "null");
        sb_str(&body, "}");
    } else {
        sb_str(&body, "{\"ok\":false,\"error\":");
        sb_json_str(&body, reason, strlen(reason));
        sb_str(&body, "}");
    }
    api_release_busy(job);
    api_reply_control(job->fd, ok, &body);
    sb_free(&body);
}

// ---- Sidecar IPC ingress (P2-04, PR-27): firewall-gated, pure CPU, fail-closed ----
#define SIDECAR_CLIENTS_FILE "/data/garlic_sidecar_clients.txt"
static OrbisPthreadMutex sidecar_mu;
static Sidecar sidecar;
static int sidecar_ready;

static void sidecar_audit(void* ctx, const char* json_line, size_t len) {
    (void)ctx;
    if (!json_line || !len) return;
    say("sidecar audit: %.*s", (int)(len > 256 ? 256 : len), json_line);
}

static int sidecar_dispatch(void* ctx, const char* principal, const char* app_id, SidecarOp op,
                            const char* safe_payload, size_t payload_len, uint32_t max_tokens,
                            char* out_body, size_t out_cap, size_t* out_len) {
    (void)ctx;
    (void)principal;
    (void)app_id;
    (void)safe_payload;
    (void)payload_len;
    (void)max_tokens;
    if (op == SCAR_OP_PING) {
        int n = snprintf(out_body, out_cap, "{\"ok\":true,\"op\":\"ping\",\"version\":%u}", SIDECAR_API_VERSION);
        if (n < 0 || (size_t)n >= out_cap) return -1;
        *out_len = (size_t)n;
        return 0;
    }
    if (op == SCAR_OP_CAPABILITIES) {
        int n = snprintf(out_body, out_cap,
                         "{\"ok\":true,\"op\":\"capabilities\",\"version\":%u,"
                         "\"ops\":[\"ping\",\"capabilities\",\"memory-query\"],\"gpu_queue_isolated\":true}",
                         SIDECAR_API_VERSION);
        if (n < 0 || (size_t)n >= out_cap) return -1;
        *out_len = (size_t)n;
        return 0;
    }
    if (op == SCAR_OP_MEMORY_QUERY) {
        uint64_t direct_b = 0, flex_b = 0;
        int d_rc = api_direct_total(NULL, &direct_b);
        int f_rc = api_flexible_available(NULL, &flex_b);
        int n = snprintf(out_body, out_cap,
                         "{\"ok\":true,\"op\":\"memory-query\",\"version\":%u,"
                         "\"direct_total_bytes\":%llu,\"flex_available_bytes\":%llu,"
                         "\"direct_ok\":%s,\"flex_ok\":%s}",
                         SIDECAR_API_VERSION,
                         (unsigned long long)(d_rc == 0 ? direct_b : 0ull),
                         (unsigned long long)(f_rc == 0 ? flex_b : 0ull),
                         d_rc == 0 ? "true" : "false", f_rc == 0 ? "true" : "false");
        if (n < 0 || (size_t)n >= out_cap) return -1;
        *out_len = (size_t)n;
        return 0;
    }
    return -1;
}

static void sidecar_parse_clients(Sidecar* sc, const char* txt, size_t n, int* out_added, int* out_rejected) {
    int added = 0, rejected = 0;
    size_t i = 0;
    while (i < n) {
        while (i < n && (txt[i] == '\r' || txt[i] == '\n' || txt[i] == ' ' || txt[i] == '\t')) i++;
        size_t start = i;
        while (i < n && txt[i] != '\r' && txt[i] != '\n') i++;
        size_t len = i - start;
        if (!len || txt[start] == '#') continue;
        char line[256];
        if (len >= sizeof(line)) { rejected++; continue; }
        memcpy(line, txt + start, len);
        line[len] = 0;
        char app_id[SIDECAR_MAX_APP_ID], principal[FW_MAX_TEXT], tok_buf[SIDECAR_MAX_TOKEN];
        unsigned ops_mask = 0, max_tok = 0, max_rpm = 0;
        if (sscanf(line, "%47s %95s %63s %x %u %u", app_id, principal, tok_buf, &ops_mask, &max_tok, &max_rpm) == 6 &&
            sidecar_register_client(sc, app_id, principal, tok_buf, ops_mask, max_tok, max_rpm) == SCAR_OK) {
            added++;
        } else {
            rejected++;
        }
        memset(tok_buf, 0, sizeof(tok_buf));
        memset(line, 0, sizeof(line));
    }
    if (out_added) *out_added = added;
    if (out_rejected) *out_rejected = rejected;
}

static void sidecar_config(void) {
    if (scePthreadMutexInit(&sidecar_mu, NULL, "garlic_sidecar")) return;
    if (sidecar_init(&sidecar, &firewall, sidecar_dispatch, NULL, sidecar_audit, NULL) != SCAR_OK) return;
    sidecar_ready = 1;
    size_t n = 0;
    char* txt = (char*)read_all(SIDECAR_CLIENTS_FILE, &n);
    if (!txt || !n) {
        free(txt);
        say("sidecar: no %s (fail-closed 403 default)", SIDECAR_CLIENTS_FILE);
        return;
    }
    int added = 0, rejected = 0;
    sidecar_parse_clients(&sidecar, txt, n, &added, &rejected);
    memset(txt, 0, n);
    free(txt);
    say("sidecar: initialized with %d registered clients (%d rejected)", added, rejected);
}

static int sidecar_parse_op(const char* name, SidecarOp* op) {
    if (!strcmp(name, "ping")) { *op = SCAR_OP_PING; return 0; }
    if (!strcmp(name, "capabilities")) { *op = SCAR_OP_CAPABILITIES; return 0; }
    if (!strcmp(name, "memory-query")) { *op = SCAR_OP_MEMORY_QUERY; return 0; }
    if (!strcmp(name, "completion")) { *op = SCAR_OP_COMPLETION; return 0; }
    if (!strcmp(name, "event-emit")) { *op = SCAR_OP_EVENT_EMIT; return 0; }
    return -1;
}

static void sb_scrub_free(Sb* sb) {
    if (sb && sb->p && sb->n) memset(sb->p, 0, sb->n);
    if (sb) sb_free(sb);
}

static void sidecar_free_staging(Fw* fw, Sidecar* sc) {
    free(fw);
    if (sc) {
        memset(sc, 0, sizeof(*sc));
        free(sc);
    }
}

void api_sidecar_handle(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!sidecar_ready) {
        *http_status = 403;
        api_json_error(out, "Sidecar subsystem disabled (fail-closed).", "permission_error", "sidecar_denied");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) {
        out->oom = 1;
        return;
    }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Sidecar body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    int v_node = json_get(pool, root, "api_version");
    int app_node = json_get(pool, root, "app_id");
    int op_node = json_get(pool, root, "op");
    if (v_node < 0 || pool[v_node].type != J_NUM || app_node < 0 || pool[app_node].type != J_STR ||
        op_node < 0 || pool[op_node].type != J_STR) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Missing api_version, app_id, or op.", "invalid_request_error", "invalid_body");
        return;
    }
    Sb app_sb, op_sb, tok_sb, pay_sb;
    sb_init(&app_sb); sb_init(&op_sb); sb_init(&tok_sb); sb_init(&pay_sb);
    json_str_sb(pool, app_node, &app_sb);
    json_str_sb(pool, op_node, &op_sb);
    int tok_node = json_get(pool, root, "token");
    if (tok_node >= 0 && pool[tok_node].type == J_STR) json_str_sb(pool, tok_node, &tok_sb);
    int pay_node = json_get(pool, root, "payload");
    if (pay_node >= 0 && pool[pay_node].type == J_STR) json_str_sb(pool, pay_node, &pay_sb);
    int max_node = json_get(pool, root, "max_tokens");
    double max_val = (max_node >= 0 && pool[max_node].type == J_NUM) ? pool[max_node].num : 0.0;
    double ver_val = pool[v_node].num;
    free(pool);

    if (app_sb.oom || op_sb.oom || tok_sb.oom || pay_sb.oom) {
        sb_free(&app_sb); sb_free(&op_sb); sb_scrub_free(&tok_sb); sb_free(&pay_sb);
        out->oom = 1;
        return;
    }
    SidecarOp op = SCAR_OP_PING;
    if (!op_sb.p || sidecar_parse_op(op_sb.p, &op) || max_val < 0.0 || max_val > 1e6 || ver_val < 0.0) {
        sb_free(&app_sb); sb_free(&op_sb); sb_scrub_free(&tok_sb); sb_free(&pay_sb);
        *http_status = 400;
        api_json_error(out, "Unsupported sidecar op or numeric field.", "invalid_request_error", "invalid_body");
        return;
    }
    SidecarRequest req;
    req.api_version = (uint32_t)ver_val;
    req.app_id = app_sb.p ? app_sb.p : "";
    req.token = tok_sb.p ? tok_sb.p : "";
    req.op = op;
    req.max_tokens = (uint32_t)max_val;
    req.payload = pay_sb.p ? pay_sb.p : "";
    req.payload_len = pay_sb.n;

    SidecarResponse resp;
    scePthreadMutexLock(&sidecar_mu);
    int rc = (!firewall.loaded || firewall.nrules == 0 || sidecar.client_count == 0)
                 ? SCAR_ERR_DENIED
                 : sidecar_handle(&sidecar, &req, sceKernelGetProcessTime() / 1000u, &resp);
    scePthreadMutexUnlock(&sidecar_mu);

    sb_free(&app_sb); sb_free(&op_sb); sb_scrub_free(&tok_sb); sb_free(&pay_sb);
    if (rc == SCAR_OK) {
        *http_status = 200;
        sb_add(out, resp.body, resp.body_len);
    } else if (rc == SCAR_ERR_AUTH) {
        *http_status = 401;
        api_json_error(out, "Invalid sidecar app credentials.", "invalid_request_error", "sidecar_auth");
    } else if (rc == SCAR_ERR_DENIED) {
        *http_status = 403;
        api_json_error(out, "Sidecar access denied by fail-closed policy.", "permission_error", "sidecar_denied");
    } else if (rc == SCAR_ERR_QUOTA || rc == SCAR_ERR_BOUNDS) {
        *http_status = 413;
        api_json_error(out, "Sidecar quota or payload limit exceeded.", "invalid_request_error", "sidecar_quota");
    } else if (rc == SCAR_ERR_VERSION) {
        *http_status = 426;
        api_json_error(out, "Unsupported sidecar API version.", "invalid_request_error", "sidecar_version");
    } else if (rc == SCAR_ERR_RATE) {
        *http_status = 429;
        api_json_error(out, "Sidecar rate limit exceeded.", "rate_limit_error", "sidecar_rate");
    } else {
        *http_status = 400;
        api_json_error(out, "Sidecar request rejected.", "invalid_request_error", sidecar_status_str(rc));
    }
}

void api_sidecar_reload(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!sidecar_ready) {
        *http_status = 503;
        api_json_error(out, "Sidecar subsystem unavailable.", "server_error", "sidecar_unavailable");
        return;
    }
    Fw* next_fw = calloc(1, sizeof(*next_fw));
    Sidecar* next_sc = calloc(1, sizeof(*next_sc));
    if (!next_fw || !next_sc) {
        sidecar_free_staging(next_fw, next_sc);
        out->oom = 1;
        return;
    }
    fw_set_clock(next_fw, now);
    size_t fw_n = 0;
    char* fw_txt = (char*)read_all(FW_FILE, &fw_n);
    int fw_rc = (!fw_txt || !fw_n) ? fw_load(next_fw, "", 0) : fw_load(next_fw, fw_txt, fw_n);
    free(fw_txt);
    if (fw_rc != 0) {
        sidecar_free_staging(next_fw, next_sc);
        *http_status = 400;
        api_json_error(out, "Invalid /data/garlic_firewall.txt; previous policy preserved.",
                       "invalid_request_error", "invalid_firewall_policy");
        return;
    }
    if (sidecar_init(next_sc, &firewall, sidecar_dispatch, NULL, sidecar_audit, NULL) != SCAR_OK) {
        sidecar_free_staging(next_fw, next_sc);
        api_json_error(out, "Sidecar init failed.", "server_error", "sidecar_init_failed");
        return;
    }
    int added = 0, rejected = 0;
    size_t sc_n = 0;
    char* sc_txt = (char*)read_all(SIDECAR_CLIENTS_FILE, &sc_n);
    if (sc_txt && sc_n) sidecar_parse_clients(next_sc, sc_txt, sc_n, &added, &rejected);
    if (sc_txt && sc_n) memset(sc_txt, 0, sc_n);
    free(sc_txt);
    scePthreadMutexLock(&sidecar_mu);
    firewall = *next_fw;
    sidecar = *next_sc;
    sidecar.fw = &firewall;
    sidecar_ready = 1;
    int rules = firewall.nrules, redact = firewall.nredact;
    scePthreadMutexUnlock(&sidecar_mu);
    sidecar_free_staging(next_fw, next_sc);
    char buf[160];
    snprintf(buf, sizeof(buf),
             "{\"ok\":true,\"fw_rules\":%d,\"fw_redact\":%d,\"clients\":%d,\"rejected\":%d}",
             rules, redact, added, rejected);
    sb_str(out, buf);
    *http_status = 200;
}

// ---- Multi-user Sofa Mode (P2-06): pad identity & session isolation under sofa_mu ----
static OrbisPthreadMutex sofa_mu;
static SofaContext sofa_ctx;
static int sofa_ready;

static uint64_t sofa_now_ms(void) {
    return (uint64_t)(now() * 1000.0);
}

static void sofa_config(void) {
    if (scePthreadMutexInit(&sofa_mu, NULL, "garlic_sofa")) return;
    SofaConfig cfg = {
        .idle_lock_ms = 300000u,
        .private_audio_gate_passed = 0,   // Experiment D5 hardware gate remains closed by default
        .single_active_speaker = 1,
    };
    if (sofa_init(&sofa_ctx, &cfg, sofa_now_ms()) == SOFA_OK) {
        sofa_ready = 1;
        say("sofa_mode: initialized (pads=%u, D5_private_audio=%d)",
            (unsigned)SOFA_MAX_PADS, cfg.private_audio_gate_passed);
    }
}

void api_sofa_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!sofa_ready) {
        *http_status = 503;
        api_json_error(out, "Sofa mode subsystem unavailable.", "server_error", "sofa_unavailable");
        return;
    }
    scePthreadMutexLock(&sofa_mu);
    sofa_tick(&sofa_ctx, sofa_now_ms(), NULL);
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"active_pad\":");
    sb_int(out, sofa_ctx.active_pad);
    sb_str(out, ",\"private_audio_gate_passed\":");
    sb_str(out, sofa_ctx.cfg.private_audio_gate_passed ? "true" : "false");
    sb_str(out, ",\"generation\":");
    sb_int(out, (long long)sofa_ctx.generation);
    sb_str(out, ",\"pads\":[");
    int first = 1;
    for (uint8_t i = 0; i < SOFA_MAX_PADS; i++) {
        const SofaPadSlot* s = &sofa_ctx.pads[i];
        if (!s->bound) continue;
        if (!first) sb_str(out, ",");
        first = 0;
        sb_str(out, "{\"pad\":");
        sb_int(out, i);
        sb_str(out, ",\"principal\":");
        sb_json_str(out, s->principal, strlen(s->principal));
        sb_str(out, ",\"session_id\":");
        sb_json_str(out, s->session_id, strlen(s->session_id));
        sb_str(out, ",\"privacy\":");
        sb_json_str(out, s->privacy == SOFA_PRIVACY_PRIVATE ? "private" : "public",
                    s->privacy == SOFA_PRIVACY_PRIVATE ? 7 : 6);
        sb_str(out, ",\"locked\":");
        sb_str(out, s->locked ? "true" : "false");
        sb_str(out, ",\"allow_tools\":");
        sb_str(out, s->allow_tools ? "true" : "false");
        sb_str(out, ",\"allow_shared_memory\":");
        sb_str(out, s->allow_shared_memory ? "true" : "false");
        sb_str(out, "}");
    }
    sb_str(out, "]}");
    scePthreadMutexUnlock(&sofa_mu);
    if (!out->oom) *http_status = 200;
}

static void sofa_jstr(const JNode* pool, int node, char* dst, size_t cap) {
    if (!dst || !cap) return;
    dst[0] = 0;
    if (node < 0 || pool[node].type != J_STR) return;
    Sb s;
    sb_init(&s);
    json_str_sb(pool, node, &s);
    if (!s.oom && s.p && s.n > 0) {
        size_t k = s.n < cap - 1 ? s.n : cap - 1;
        memcpy(dst, s.p, k);
        dst[k] = 0;
    }
    sb_free(&s);
}

void api_sofa_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!sofa_ready) {
        *http_status = 503;
        api_json_error(out, "Sofa mode subsystem unavailable.", "server_error", "sofa_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Sofa body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[32] = "";
    char principal[SOFA_MAX_PRINCIPAL] = "";
    char owner[SOFA_MAX_PRINCIPAL] = "";
    char privacy_s[16] = "public";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "principal"), principal, sizeof(principal));
    sofa_jstr(pool, json_get(pool, root, "owner_principal"), owner, sizeof(owner));
    sofa_jstr(pool, json_get(pool, root, "privacy"), privacy_s, sizeof(privacy_s));
    int pnode = json_get(pool, root, "pad");
    int tnode = json_get(pool, root, "allow_tools");
    int snode = json_get(pool, root, "allow_shared_memory");
    int priv_res_node = json_get(pool, root, "is_private_resource");
    int pad_i = (pnode >= 0 && pool[pnode].type == J_NUM) ? (int)pool[pnode].num : -1;
    int allow_tools = (tnode >= 0 && pool[tnode].type == J_BOOL) ? pool[tnode].b : 1;
    int allow_shared = (snode >= 0 && pool[snode].type == J_BOOL) ? pool[snode].b : 0;
    int is_priv_res = (priv_res_node >= 0 && pool[priv_res_node].type == J_BOOL) ? pool[priv_res_node].b : 1;
    free(pool);

    if (!action[0] || pad_i < 0 || pad_i >= (int)SOFA_MAX_PADS) {
        *http_status = 400;
        api_json_error(out, "Missing or out-of-range 'action' or 'pad' (0..3).", "invalid_request_error", "invalid_body");
        return;
    }
    uint8_t pad = (uint8_t)pad_i;
    uint64_t ts = sofa_now_ms();
    int rc = SOFA_ERR_ARG;

    scePthreadMutexLock(&sofa_mu);
    sofa_tick(&sofa_ctx, ts, NULL);
    if (!strcmp(action, "bind")) {
        SofaPrivacy priv = !strcmp(privacy_s, "private") ? SOFA_PRIVACY_PRIVATE : SOFA_PRIVACY_PUBLIC;
        rc = sofa_bind_pad(&sofa_ctx, pad, principal, priv, allow_tools, allow_shared, ts);
    } else if (!strcmp(action, "unbind")) {
        rc = sofa_unbind_pad(&sofa_ctx, pad, ts);
    } else if (!strcmp(action, "focus")) {
        rc = sofa_focus_pad(&sofa_ctx, pad, ts, NULL);
    } else if (!strcmp(action, "unlock")) {
        rc = sofa_unlock_pad(&sofa_ctx, pad, principal, ts);
    } else if (!strcmp(action, "check_access")) {
        int allow = sofa_can_access_session(&sofa_ctx, pad, owner, is_priv_res);
        scePthreadMutexUnlock(&sofa_mu);
        *http_status = allow ? 200 : 403;
        sb_str(out, allow ? "{\"ok\":true,\"allowed\":true}" : "{\"ok\":false,\"allowed\":false}");
        return;
    } else if (!strcmp(action, "request_private_audio")) {
        rc = sofa_request_private_audio(&sofa_ctx, pad);
    } else {
        scePthreadMutexUnlock(&sofa_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported sofa action.", "invalid_request_error", "invalid_body");
        return;
    }
    int active = sofa_ctx.active_pad;
    scePthreadMutexUnlock(&sofa_mu);

    if (rc == SOFA_OK) {
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"action\":");
        sb_json_str(out, action, strlen(action));
        sb_str(out, ",\"pad\":");
        sb_int(out, pad);
        sb_str(out, ",\"active_pad\":");
        sb_int(out, active);
        sb_str(out, "}");
        return;
    }
    *http_status = (rc == SOFA_ERR_EXISTS) ? 409
                 : (rc == SOFA_ERR_AUTH || rc == SOFA_ERR_LOCKED || rc == SOFA_ERR_AUDIO_GATE) ? 403
                 : 400;
    api_json_error(out, sofa_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "sofa_rejected");
}

// ---- Background Scheduler & Thermal Credits (P2-07): console-on only, under sched_mu ----
static OrbisPthreadMutex sched_mu;
static BgSched bg_sched;
static int sched_ready;

static void sched_config(void) {
    if (scePthreadMutexInit(&sched_mu, NULL, "garlic_sched")) return;
    BgSchedConfig cfg = {
        .max_credits = 100u,
        .initial_credits = 50u,
        .normal_recharge_per_sec = 5u,
        .preventive_recharge_per_sec = 1u,
        .retry_backoff_ms = 5000u,
    };
    if (bg_sched_init(&bg_sched, &cfg, sofa_now_ms()) == BG_OK) {
        sched_ready = 1;
        say("bg_sched: initialized (max_credits=%u, initial=%u)",
            (unsigned)cfg.max_credits, (unsigned)cfg.initial_credits);
    }
}

void api_sched_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!sched_ready) {
        *http_status = 503;
        api_json_error(out, "Background scheduler unavailable.", "server_error", "scheduler_unavailable");
        return;
    }
    scePthreadMutexLock(&sched_mu);
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"credits\":");
    sb_int(out, (long long)bg_sched.credits);
    sb_str(out, ",\"max_credits\":");
    sb_int(out, (long long)bg_sched.cfg.max_credits);
    sb_str(out, ",\"running_job_id\":");
    sb_int(out, (long long)bg_sched.running_job_id);
    sb_str(out, ",\"stats\":{\"submitted\":");
    sb_int(out, (long long)bg_sched.stats.submitted);
    sb_str(out, ",\"dispatched\":");
    sb_int(out, (long long)bg_sched.stats.dispatched);
    sb_str(out, ",\"completed\":");
    sb_int(out, (long long)bg_sched.stats.completed);
    sb_str(out, ",\"failed\":");
    sb_int(out, (long long)bg_sched.stats.failed);
    sb_str(out, ",\"cancelled\":");
    sb_int(out, (long long)bg_sched.stats.cancelled);
    sb_str(out, ",\"deferred_busy\":");
    sb_int(out, (long long)bg_sched.stats.deferred_busy);
    sb_str(out, ",\"deferred_thermal\":");
    sb_int(out, (long long)bg_sched.stats.deferred_thermal);
    sb_str(out, ",\"deferred_credits\":");
    sb_int(out, (long long)bg_sched.stats.deferred_credits);
    sb_str(out, ",\"paused_protect\":");
    sb_int(out, (long long)bg_sched.stats.paused_protect);
    sb_str(out, "}}");
    scePthreadMutexUnlock(&sched_mu);
    if (!out->oom) *http_status = 200;
}

void api_sched_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!sched_ready) {
        *http_status = 503;
        api_json_error(out, "Background scheduler unavailable.", "server_error", "scheduler_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Scheduler body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", name[BG_MAX_NAME] = "", prio_s[16] = "normal", therm_s[16] = "normal";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "name"), name, sizeof(name));
    sofa_jstr(pool, json_get(pool, root, "priority"), prio_s, sizeof(prio_s));
    sofa_jstr(pool, json_get(pool, root, "thermal_state"), therm_s, sizeof(therm_s));
    int n_id = json_get(pool, root, "job_id");
    int n_cost = json_get(pool, root, "credit_cost");
    int n_prev = json_get(pool, root, "allow_in_preventive");
    int n_ret = json_get(pool, root, "max_retries");
    int n_ok = json_get(pool, root, "ok");
    int n_awake = json_get(pool, root, "console_awake");
    int n_busy = json_get(pool, root, "foreground_busy");
    uint64_t job_id = (n_id >= 0 && pool[n_id].type == J_NUM && pool[n_id].num >= 0) ? (uint64_t)pool[n_id].num : 0u;
    uint32_t cost = (n_cost >= 0 && pool[n_cost].type == J_NUM && pool[n_cost].num >= 0) ? (uint32_t)pool[n_cost].num : 10u;
    int allow_prev = (n_prev >= 0 && pool[n_prev].type == J_BOOL) ? pool[n_prev].b : 0;
    uint32_t max_ret = (n_ret >= 0 && pool[n_ret].type == J_NUM && pool[n_ret].num >= 0) ? (uint32_t)pool[n_ret].num : 1u;
    int job_ok = (n_ok >= 0 && pool[n_ok].type == J_BOOL) ? pool[n_ok].b : 1;
    int console_awake = (n_awake >= 0 && pool[n_awake].type == J_BOOL) ? pool[n_awake].b : 1;
    int fg_busy = (n_busy >= 0 && pool[n_busy].type == J_BOOL) ? pool[n_busy].b : api_busy;
    free(pool);

    uint64_t ts = sofa_now_ms();
    int rc = BG_ERR_ARG;
    scePthreadMutexLock(&sched_mu);
    if (!strcmp(action, "submit")) {
        BgPriority prio = !strcmp(prio_s, "high") ? BG_PRIO_HIGH
                        : !strcmp(prio_s, "low")  ? BG_PRIO_LOW : BG_PRIO_NORMAL;
        BgJobSpec spec = {
            .name = name,
            .priority = prio,
            .credit_cost = cost,
            .allow_in_preventive = allow_prev,
            .max_retries = max_ret,
            .not_before_ms = ts,
        };
        uint64_t assigned = 0;
        rc = bg_sched_submit(&bg_sched, &spec, ts, &assigned);
        uint32_t cred = bg_sched.credits;
        scePthreadMutexUnlock(&sched_mu);
        if (rc == BG_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"submit\",\"job_id\":");
            sb_int(out, (long long)assigned);
            sb_str(out, ",\"credits\":");
            sb_int(out, (long long)cred);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "tick")) {
        ThermalState th = !strcmp(therm_s, "protect")    ? THERMAL_STATE_PROTECT
                        : !strcmp(therm_s, "preventive") ? THERMAL_STATE_PREVENTIVE : THERMAL_STATE_NORMAL;
        BgTickInput in = {
            .now_ms = ts,
            .console_awake = console_awake,
            .foreground_busy = fg_busy,
            .thermal_state = th,
        };
        BgTickResult res;
        memset(&res, 0, sizeof(res));
        rc = bg_sched_tick(&bg_sched, &in, &res);
        scePthreadMutexUnlock(&sched_mu);
        if (rc == BG_OK) {
            const char* dec = bg_decision_str(res.decision);
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"tick\",\"decision\":");
            sb_json_str(out, dec, strlen(dec));
            sb_str(out, ",\"job_id\":");
            sb_int(out, (long long)res.job_id);
            sb_str(out, ",\"credits_after\":");
            sb_int(out, (long long)res.credits_after);
            sb_str(out, ",\"should_yield_running\":");
            sb_str(out, res.should_yield_running ? "true" : "false");
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "complete")) {
        rc = bg_sched_complete(&bg_sched, job_id, job_ok, ts);
        uint32_t cred = bg_sched.credits;
        scePthreadMutexUnlock(&sched_mu);
        if (rc == BG_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"complete\",\"job_id\":");
            sb_int(out, (long long)job_id);
            sb_str(out, ",\"credits\":");
            sb_int(out, (long long)cred);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "cancel")) {
        rc = bg_sched_cancel(&bg_sched, job_id, ts);
        uint32_t cred = bg_sched.credits;
        scePthreadMutexUnlock(&sched_mu);
        if (rc == BG_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"cancel\",\"job_id\":");
            sb_int(out, (long long)job_id);
            sb_str(out, ",\"credits\":");
            sb_int(out, (long long)cred);
            sb_str(out, "}");
            return;
        }
    } else {
        scePthreadMutexUnlock(&sched_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported scheduler action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == BG_ERR_NOT_FOUND) ? 404
                 : (rc == BG_ERR_EXISTS || rc == BG_ERR_FULL || rc == BG_ERR_STATE) ? 409 : 400;
    api_json_error(out, bg_status_str(rc), "invalid_request_error", "scheduler_rejected");
}

// ---- Asymmetric CPU Auditor (P2-09): CPU-only, under aud_mu ----
static OrbisPthreadMutex aud_mu;
static CpuAuditor cpu_aud;
static int aud_ready;

static uint64_t aud_clock_us(void* ctx) {
    (void)ctx;
    double t = now();
    return t > 0.0 ? (uint64_t)(t * 1000000.0) : 0u;
}

static void aud_config(void) {
    if (scePthreadMutexInit(&aud_mu, NULL, "garlic_aud")) return;
    AudConfig cfg = {
        .require_valid_json_for_critical = 1,
        .max_json_depth = 8u,
        .block_injection_markers = 1,
        .drop_oldest_on_async_full = 0,
    };
    if (aud_init(&cpu_aud, &cfg, &firewall, aud_clock_us, NULL) == AUD_OK) {
        aud_ready = 1;
        say("cpu_auditor: initialized (max_depth=%u, fail_closed_queue=1)", (unsigned)cfg.max_json_depth);
    }
}

void api_auditor_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!aud_ready) {
        *http_status = 503;
        api_json_error(out, "CPU auditor subsystem unavailable.", "server_error", "auditor_unavailable");
        return;
    }
    AudStats st;
    memset(&st, 0, sizeof(st));
    scePthreadMutexLock(&aud_mu);
    uint32_t pending = aud_pending_count(&cpu_aud);
    uint32_t rules = cpu_aud.nrules;
    aud_get_stats(&cpu_aud, &st);
    int req_json = cpu_aud.cfg.require_valid_json_for_critical;
    uint32_t max_depth = cpu_aud.cfg.max_json_depth;
    int blk_inj = cpu_aud.cfg.block_injection_markers;
    int drop_old = cpu_aud.cfg.drop_oldest_on_async_full;
    scePthreadMutexUnlock(&aud_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"pending\":");
    sb_int(out, (long long)pending);
    sb_str(out, ",\"rules\":");
    sb_int(out, (long long)rules);
    sb_str(out, ",\"require_valid_json_for_critical\":");
    sb_str(out, req_json ? "true" : "false");
    sb_str(out, ",\"max_json_depth\":");
    sb_int(out, (long long)max_depth);
    sb_str(out, ",\"block_injection_markers\":");
    sb_str(out, blk_inj ? "true" : "false");
    sb_str(out, ",\"drop_oldest_on_async_full\":");
    sb_str(out, drop_old ? "true" : "false");
    sb_str(out, ",\"stats\":{\"sync_checks\":");
    sb_int(out, (long long)st.sync_checks);
    sb_str(out, ",\"sync_allowed\":");
    sb_int(out, (long long)st.sync_allowed);
    sb_str(out, ",\"sync_blocked\":");
    sb_int(out, (long long)st.sync_blocked);
    sb_str(out, ",\"async_enqueued\":");
    sb_int(out, (long long)st.async_enqueued);
    sb_str(out, ",\"async_dropped\":");
    sb_int(out, (long long)st.async_dropped);
    sb_str(out, ",\"async_processed\":");
    sb_int(out, (long long)st.async_processed);
    sb_str(out, ",\"async_flagged\":");
    sb_int(out, (long long)st.async_flagged);
    sb_str(out, ",\"async_blocked\":");
    sb_int(out, (long long)st.async_blocked);
    sb_str(out, ",\"budget_stops\":");
    sb_int(out, (long long)st.budget_stops);
    sb_str(out, ",\"p95_cpu_us\":");
    sb_int(out, (long long)st.p95_cpu_us);
    sb_str(out, ",\"max_cpu_us\":");
    sb_int(out, (long long)st.max_cpu_us);
    sb_str(out, "}}");
    if (!out->oom) *http_status = 200;
}

void api_auditor_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!aud_ready) {
        *http_status = 503;
        api_json_error(out, "CPU auditor subsystem unavailable.", "server_error", "auditor_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Auditor body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", principal[AUD_MAX_PRINCIPAL] = "api", target[AUD_MAX_ACTION] = "exec";
    char payload[AUD_MAX_TEXT + 16] = "", pattern[AUD_MAX_PATTERN + 4] = "", verdict_s[16] = "block";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    int n_targ = json_get(pool, root, "target_action");
    if (n_targ < 0) n_targ = json_get(pool, root, "tool_action");
    if (n_targ >= 0) sofa_jstr(pool, n_targ, target, sizeof(target));
    else if (!strcmp(action, "enqueue")) snprintf(target, sizeof(target), "content");
    sofa_jstr(pool, json_get(pool, root, "payload"), payload, sizeof(payload));
    sofa_jstr(pool, json_get(pool, root, "pattern"), pattern, sizeof(pattern));
    int n_verd = json_get(pool, root, "verdict");
    if (n_verd >= 0) sofa_jstr(pool, n_verd, verdict_s, sizeof(verdict_s));
    int n_bud = json_get(pool, root, "budget_us");
    int n_max = json_get(pool, root, "max_items");
    uint32_t budget_us = (n_bud >= 0 && pool[n_bud].type == J_NUM && pool[n_bud].num > 0) ? (uint32_t)pool[n_bud].num : 5000u;
    uint32_t max_items = (n_max >= 0 && pool[n_max].type == J_NUM && pool[n_max].num > 0) ? (uint32_t)pool[n_max].num : 16u;
    if (max_items > 16u) max_items = 16u;
    free(pool);

    int rc = AUD_ERR_ARG;
    scePthreadMutexLock(&aud_mu);
    if (!strcmp(action, "check_critical")) {
        AudResult res;
        rc = aud_check_critical_sync(&cpu_aud, principal, target, payload, strlen(payload), &res);
        scePthreadMutexUnlock(&aud_mu);
        if (rc == AUD_OK) {
            const char* vs = aud_verdict_str(res.verdict);
            *http_status = (res.verdict == AUD_VERDICT_ALLOW) ? 200 : 403;
            sb_str(out, res.verdict == AUD_VERDICT_ALLOW
                            ? "{\"ok\":true,\"action\":\"check_critical\",\"verdict\":"
                            : "{\"ok\":false,\"action\":\"check_critical\",\"verdict\":");
            sb_json_str(out, vs, strlen(vs));
            sb_str(out, ",\"seq\":");
            sb_int(out, (long long)res.seq);
            sb_str(out, ",\"reason\":");
            sb_json_str(out, res.reason, strlen(res.reason));
            sb_str(out, ",\"duration_us\":");
            sb_int(out, (long long)res.duration_us);
            sb_str(out, ",\"redacted\":");
            sb_str(out, res.redaction_triggered ? "true" : "false");
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "enqueue")) {
        uint64_t seq = 0u;
        rc = aud_enqueue_content_async(&cpu_aud, principal, target, payload, strlen(payload), sofa_now_ms(), &seq);
        uint32_t pending = aud_pending_count(&cpu_aud);
        scePthreadMutexUnlock(&aud_mu);
        if (rc == AUD_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"enqueue\",\"seq\":");
            sb_int(out, (long long)seq);
            sb_str(out, ",\"pending\":");
            sb_int(out, (long long)pending);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "drain")) {
        AudResult results[16];
        size_t n = 0u;
        rc = aud_drain_async(&cpu_aud, budget_us, max_items, results, 16u, &n);
        uint32_t pending = aud_pending_count(&cpu_aud);
        scePthreadMutexUnlock(&aud_mu);
        if (rc == AUD_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"drain\",\"drained\":");
            sb_int(out, (long long)n);
            sb_str(out, ",\"pending\":");
            sb_int(out, (long long)pending);
            sb_str(out, ",\"results\":[");
            for (size_t i = 0u; i < n; i++) {
                const char* vs = aud_verdict_str(results[i].verdict);
                if (i > 0u) sb_str(out, ",");
                sb_str(out, "{\"seq\":");
                sb_int(out, (long long)results[i].seq);
                sb_str(out, ",\"verdict\":");
                sb_json_str(out, vs, strlen(vs));
                sb_str(out, ",\"reason\":");
                sb_json_str(out, results[i].reason, strlen(results[i].reason));
                sb_str(out, ",\"duration_us\":");
                sb_int(out, (long long)results[i].duration_us);
                sb_str(out, ",\"redacted\":");
                sb_str(out, results[i].redaction_triggered ? "true" : "false");
                sb_str(out, "}");
            }
            sb_str(out, "]}");
            return;
        }
    } else if (!strcmp(action, "add_pattern")) {
        AudVerdict v = (!strcmp(verdict_s, "flag") || !strcmp(verdict_s, "alert")) ? AUD_VERDICT_FLAG
                     : (!strcmp(verdict_s, "block") || !strcmp(verdict_s, "deny")) ? AUD_VERDICT_BLOCK
                     : (AudVerdict)99;
        rc = (v == AUD_VERDICT_FLAG || v == AUD_VERDICT_BLOCK)
                 ? aud_add_pattern(&cpu_aud, pattern, v)
                 : AUD_ERR_ARG;
        uint32_t rules = cpu_aud.nrules;
        scePthreadMutexUnlock(&aud_mu);
        if (rc == AUD_OK) {
            const char* vs = aud_verdict_str(v);
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"add_pattern\",\"verdict\":");
            sb_json_str(out, vs, strlen(vs));
            sb_str(out, ",\"rules\":");
            sb_int(out, (long long)rules);
            sb_str(out, "}");
            return;
        }
    } else {
        scePthreadMutexUnlock(&aud_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported auditor action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == AUD_ERR_QUEUE_FULL) ? 409 : 400;
    api_json_error(out, aud_status_str(rc), "invalid_request_error", "auditor_rejected");
}

// ---- Isolated Persistent Memory & Hybrid RAG (P2-01/P2-02): CPU-only, under mem_mu ----
#define MEMORY_GMDB_FILE "/data/garlic_memory.gmdb"
static OrbisPthreadMutex mem_mu;
static MemStore mem_store;
static int mem_ready;

static void mem_config(void) {
    if (scePthreadMutexInit(&mem_mu, NULL, "garlic_mem")) return;
    if (mem_store_init(&mem_store) != MEM_OK) return;
    size_t n = 0;
    uint8_t* blob = read_all(MEMORY_GMDB_FILE, &n);
    if (blob && n > 0) {
        if (mem_deserialize(&mem_store, blob, n) == MEM_OK) {
            say("memory_rag: loaded %u entries from %s (%zu bytes)",
                (unsigned)mem_store.active_count, MEMORY_GMDB_FILE, n);
        } else {
            mem_store_init(&mem_store);
            say("memory_rag: invalid %s; started clean fail-closed store", MEMORY_GMDB_FILE);
        }
    } else {
        say("memory_rag: initialized clean store (capacity=%u)", (unsigned)MEM_MAX_ENTRIES);
    }
    free(blob);
    mem_ready = 1;
}

static int mem_err_to_http(int rc) {
    if (rc == MEM_ERR_AUTH) return 403;
    if (rc == MEM_ERR_NOT_FOUND) return 404;
    if (rc == MEM_ERR_FULL) return 409;
    return 400;
}

void api_memory_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!mem_ready) {
        *http_status = 503;
        api_json_error(out, "Memory RAG subsystem unavailable.", "server_error", "memory_unavailable");
        return;
    }
    scePthreadMutexLock(&mem_mu);
    uint32_t active = mem_store.active_count;
    uint64_t gen = mem_store.generation;
    size_t snap_bytes = mem_snapshot_size(&mem_store);
    scePthreadMutexUnlock(&mem_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"active_count\":");
    sb_int(out, (long long)active);
    sb_str(out, ",\"capacity\":");
    sb_int(out, (long long)MEM_MAX_ENTRIES);
    sb_str(out, ",\"generation\":");
    sb_int(out, (long long)gen);
    sb_str(out, ",\"snapshot_bytes\":");
    sb_int(out, (long long)snap_bytes);
    sb_str(out, ",\"persistence_file\":");
    sb_json_str(out, MEMORY_GMDB_FILE, strlen(MEMORY_GMDB_FILE));
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_memory_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!mem_ready) {
        *http_status = 503;
        api_json_error(out, "Memory RAG subsystem unavailable.", "server_error", "memory_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Memory body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", principal[MEM_MAX_PRINCIPAL] = "api";
    char key[MEM_MAX_KEY] = "", text[MEM_MAX_TEXT + 16] = "", query[MEM_MAX_TEXT] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    sofa_jstr(pool, json_get(pool, root, "key"), key, sizeof(key));
    sofa_jstr(pool, json_get(pool, root, "text"), text, sizeof(text));
    sofa_jstr(pool, json_get(pool, root, "query"), query, sizeof(query));
    int n_id = json_get(pool, root, "id");
    int n_priv = json_get(pool, root, "is_private");
    int n_shared = json_get(pool, root, "include_shared");
    int n_ttl = json_get(pool, root, "ttl_ms");
    int n_topk = json_get(pool, root, "top_k");
    int n_alpha = json_get(pool, root, "alpha");
    uint64_t id = (n_id >= 0 && pool[n_id].type == J_NUM && pool[n_id].num > 0) ? (uint64_t)pool[n_id].num : 0u;
    int is_private = (n_priv >= 0 && pool[n_priv].type == J_BOOL) ? pool[n_priv].b : 1;
    int include_shared = (n_shared >= 0 && pool[n_shared].type == J_BOOL) ? pool[n_shared].b : 0;
    uint64_t ttl_ms = (n_ttl >= 0 && pool[n_ttl].type == J_NUM && pool[n_ttl].num > 0) ? (uint64_t)pool[n_ttl].num : 0u;
    size_t top_k = (n_topk >= 0 && pool[n_topk].type == J_NUM && pool[n_topk].num > 0) ? (size_t)pool[n_topk].num : 5u;
    if (top_k > 16u) top_k = 16u;
    float alpha = (n_alpha >= 0 && pool[n_alpha].type == J_NUM && pool[n_alpha].num >= 0.0 && pool[n_alpha].num <= 1.0)
                ? (float)pool[n_alpha].num : 0.0f;
    free(pool);

    MemCaller caller;
    memset(&caller, 0, sizeof(caller));
    snprintf(caller.principal, sizeof(caller.principal), "%s", principal);
    caller.authenticated = principal[0] ? 1 : 0;
    uint64_t ts = sofa_now_ms();
    int rc = MEM_ERR_ARG;

    if (!strcmp(action, "put")) {
        MemPutReq req;
        memset(&req, 0, sizeof(req));
        req.key = key[0] ? key : NULL;
        req.text = text;
        req.text_len = strlen(text);
        req.is_private = is_private;
        req.ttl_ms = ttl_ms;
        uint64_t assigned = 0u;
        scePthreadMutexLock(&mem_mu);
        rc = mem_put(&mem_store, &caller, &req, ts, &assigned);
        uint32_t active = mem_store.active_count;
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"put\",\"id\":");
            sb_int(out, (long long)assigned);
            sb_str(out, ",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "get")) {
        MemEntry entry;
        memset(&entry, 0, sizeof(entry));
        scePthreadMutexLock(&mem_mu);
        rc = mem_get(&mem_store, &caller, id, ts, include_shared, &entry);
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"get\",\"entry\":{\"id\":");
            sb_int(out, (long long)entry.id);
            sb_str(out, ",\"owner\":");
            sb_json_str(out, entry.owner, strlen(entry.owner));
            sb_str(out, ",\"key\":");
            sb_json_str(out, entry.key, strlen(entry.key));
            sb_str(out, ",\"text\":");
            sb_json_str(out, entry.text, entry.text_len);
            sb_str(out, ",\"is_private\":");
            sb_str(out, entry.is_private ? "true" : "false");
            sb_str(out, ",\"updated_ms\":");
            sb_int(out, (long long)entry.updated_ms);
            sb_str(out, "}}");
            return;
        }
    } else if (!strcmp(action, "delete")) {
        scePthreadMutexLock(&mem_mu);
        rc = mem_delete(&mem_store, &caller, id, ts);
        uint32_t active = mem_store.active_count;
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"delete\",\"id\":");
            sb_int(out, (long long)id);
            sb_str(out, ",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "search")) {
        MemQuery q;
        memset(&q, 0, sizeof(q));
        q.text = query[0] ? query : (text[0] ? text : NULL);
        q.alpha = alpha;
        q.include_shared = include_shared;
        q.top_k = top_k;
        MemHit hits[16];
        size_t n = 0u;
        MemSearchStats stats;
        memset(&stats, 0, sizeof(stats));
        scePthreadMutexLock(&mem_mu);
        rc = mem_search(&mem_store, &caller, &q, ts, hits, 16u, &n, &stats);
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"search\",\"count\":");
            sb_int(out, (long long)n);
            sb_str(out, ",\"stats\":{\"candidates_scanned\":");
            sb_int(out, (long long)stats.candidates_scanned);
            sb_str(out, ",\"expired_skipped\":");
            sb_int(out, (long long)stats.expired_skipped);
            sb_str(out, ",\"isolated_skipped\":");
            sb_int(out, (long long)stats.isolated_skipped);
            sb_str(out, ",\"hits_returned\":");
            sb_int(out, (long long)stats.hits_returned);
            sb_str(out, "},\"hits\":[");
            for (size_t i = 0u; i < n; i++) {
                char sbuf[32], lbuf[32], dbuf[32];
                snprintf(sbuf, sizeof(sbuf), "%.4f", (double)hits[i].score);
                snprintf(lbuf, sizeof(lbuf), "%.4f", (double)hits[i].lexical_score);
                snprintf(dbuf, sizeof(dbuf), "%.4f", (double)hits[i].dense_score);
                if (i > 0u) sb_str(out, ",");
                sb_str(out, "{\"id\":");
                sb_int(out, (long long)hits[i].id);
                sb_str(out, ",\"owner\":");
                sb_json_str(out, hits[i].owner, strlen(hits[i].owner));
                sb_str(out, ",\"key\":");
                sb_json_str(out, hits[i].key, strlen(hits[i].key));
                sb_str(out, ",\"score\":");
                sb_str(out, sbuf);
                sb_str(out, ",\"lexical_score\":");
                sb_str(out, lbuf);
                sb_str(out, ",\"dense_score\":");
                sb_str(out, dbuf);
                sb_str(out, ",\"is_private\":");
                sb_str(out, hits[i].is_private ? "true" : "false");
                sb_str(out, "}");
            }
            sb_str(out, "]}");
            return;
        }
    } else if (!strcmp(action, "purge")) {
        uint32_t purged = 0u;
        scePthreadMutexLock(&mem_mu);
        rc = mem_purge_principal(&mem_store, &caller, ts, &purged);
        uint32_t active = mem_store.active_count;
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"purge\",\"purged\":");
            sb_int(out, (long long)purged);
            sb_str(out, ",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "gc")) {
        uint32_t reclaimed = 0u;
        scePthreadMutexLock(&mem_mu);
        rc = mem_gc_expired(&mem_store, ts, &reclaimed);
        uint32_t active = mem_store.active_count;
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"gc\",\"reclaimed\":");
            sb_int(out, (long long)reclaimed);
            sb_str(out, ",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "save")) {
        scePthreadMutexLock(&mem_mu);
        size_t cap = mem_snapshot_size(&mem_store);
        uint8_t* buf = cap ? malloc(cap) : NULL;
        size_t out_len = 0u;
        rc = buf ? mem_serialize(&mem_store, buf, cap, &out_len) : MEM_ERR_ARG;
        scePthreadMutexUnlock(&mem_mu);
        if (rc == MEM_OK && buf && out_len > 0u) {
            FILE* f = fopen(MEMORY_GMDB_FILE, "wb");
            size_t wrote = f ? fwrite(buf, 1u, out_len, f) : 0u;
            int cerr = f ? fclose(f) : -1;
            free(buf);
            if (wrote == out_len && cerr == 0) {
                *http_status = 200;
                sb_str(out, "{\"ok\":true,\"action\":\"save\",\"bytes\":");
                sb_int(out, (long long)out_len);
                sb_str(out, "}");
                return;
            }
            *http_status = 500;
            api_json_error(out, "Failed to write memory snapshot.", "server_error", "memory_save_failed");
            return;
        }
        free(buf);
    } else if (!strcmp(action, "reload")) {
        size_t n = 0u;
        uint8_t* blob = read_all(MEMORY_GMDB_FILE, &n);
        if (!blob || n == 0u) {
            free(blob);
            *http_status = 404;
            api_json_error(out, "No saved memory snapshot found.", "invalid_request_error", "memory_not_found");
            return;
        }
        MemStore* tmp = malloc(sizeof(MemStore));
        if (!tmp) { free(blob); out->oom = 1; return; }
        rc = mem_deserialize(tmp, blob, n);
        free(blob);
        if (rc == MEM_OK) {
            scePthreadMutexLock(&mem_mu);
            mem_store = *tmp;
            uint32_t active = mem_store.active_count;
            scePthreadMutexUnlock(&mem_mu);
            free(tmp);
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"reload\",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
        free(tmp);
    } else {
        *http_status = 400;
        api_json_error(out, "Unsupported memory action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = mem_err_to_http(rc);
    api_json_error(out, mem_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "memory_rejected");
}

// ---- WORM Hash-Chained Audit Archive (P3-03): CPU-only, under worm_mu ----
#define WORM_ARCHIVE_FILE "/data/garlic_worm.gwrm"
static OrbisPthreadMutex worm_mu;
static WormArchive worm_arch;
static int worm_ready;

static void worm_hex(const uint8_t d[SHA256_DIGEST], char out[65]) {
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < SHA256_DIGEST; i++) {
        out[i * 2] = hx[(d[i] >> 4) & 0xF];
        out[i * 2 + 1] = hx[d[i] & 0xF];
    }
    out[64] = 0;
}

static void worm_config(void) {
    if (scePthreadMutexInit(&worm_mu, NULL, "garlic_worm")) return;
    if (worm_init(&worm_arch) == WORM_OK) {
        worm_ready = 1;
        say("worm_archive: initialized (capacity=%u)", (unsigned)WORM_MAX_ENTRIES);
    }
}

void api_worm_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!worm_ready) {
        *http_status = 503;
        api_json_error(out, "WORM archive subsystem unavailable.", "server_error", "worm_unavailable");
        return;
    }
    char head_hex[65];
    scePthreadMutexLock(&worm_mu);
    uint32_t count = worm_arch.count;
    int sealed = worm_arch.sealed;
    worm_hex(worm_arch.chain_head, head_hex);
    scePthreadMutexUnlock(&worm_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"count\":");
    sb_int(out, (long long)count);
    sb_str(out, ",\"capacity\":");
    sb_int(out, (long long)WORM_MAX_ENTRIES);
    sb_str(out, ",\"sealed\":");
    sb_str(out, sealed ? "true" : "false");
    sb_str(out, ",\"chain_head\":");
    sb_json_str(out, head_hex, 64u);
    sb_str(out, ",\"persistence_file\":");
    sb_json_str(out, WORM_ARCHIVE_FILE, strlen(WORM_ARCHIVE_FILE));
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_worm_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!worm_ready) {
        *http_status = 503;
        api_json_error(out, "WORM archive subsystem unavailable.", "server_error", "worm_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "WORM body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", principal[WORM_MAX_PRINCIPAL] = "api", kind[WORM_MAX_KIND] = "event";
    char payload[WORM_MAX_PAYLOAD + 16] = "", hkey[WORM_KEY_MAX + 16] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    int n_kind = json_get(pool, root, "kind");
    if (n_kind >= 0) sofa_jstr(pool, n_kind, kind, sizeof(kind));
    sofa_jstr(pool, json_get(pool, root, "payload"), payload, sizeof(payload));
    sofa_jstr(pool, json_get(pool, root, "hmac_key"), hkey, sizeof(hkey));
    free(pool);

    size_t hkey_len = strlen(hkey);
    uint64_t ts = sofa_now_ms();
    int rc = WORM_ERR_ARG;
    char head_hex[65] = "";

    if (!strcmp(action, "append")) {
        scePthreadMutexLock(&worm_mu);
        rc = worm_append(&worm_arch, ts, principal, kind, payload, strlen(payload),
                         (const uint8_t*)hkey, hkey_len);
        uint32_t cnt = worm_arch.count;
        worm_hex(worm_arch.chain_head, head_hex);
        scePthreadMutexUnlock(&worm_mu);
        memset(hkey, 0, sizeof(hkey));
        if (rc == WORM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"append\",\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, ",\"chain_head\":");
            sb_json_str(out, head_hex, 64u);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "seal")) {
        scePthreadMutexLock(&worm_mu);
        rc = worm_seal(&worm_arch, (const uint8_t*)hkey, hkey_len);
        uint32_t cnt = worm_arch.count;
        worm_hex(worm_arch.seal_mac, head_hex);
        scePthreadMutexUnlock(&worm_mu);
        memset(hkey, 0, sizeof(hkey));
        if (rc == WORM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"seal\",\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, ",\"seal_mac\":");
            sb_json_str(out, head_hex, 64u);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "verify")) {
        scePthreadMutexLock(&worm_mu);
        rc = worm_verify(&worm_arch, (const uint8_t*)hkey, hkey_len);
        uint32_t cnt = worm_arch.count;
        int sealed = worm_arch.sealed;
        scePthreadMutexUnlock(&worm_mu);
        memset(hkey, 0, sizeof(hkey));
        if (rc == WORM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"verify\",\"valid\":true,\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, ",\"sealed\":");
            sb_str(out, sealed ? "true" : "false");
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "save")) {
        memset(hkey, 0, sizeof(hkey));
        uint8_t* buf = malloc(WORM_MAX_BLOB);
        if (!buf) { out->oom = 1; return; }
        size_t out_len = 0u;
        scePthreadMutexLock(&worm_mu);
        rc = worm_serialize(&worm_arch, buf, WORM_MAX_BLOB, &out_len);
        scePthreadMutexUnlock(&worm_mu);
        if (rc == WORM_OK && out_len > 0u) {
            FILE* f = fopen(WORM_ARCHIVE_FILE, "wb");
            size_t wrote = f ? fwrite(buf, 1u, out_len, f) : 0u;
            int cerr = f ? fclose(f) : -1;
            free(buf);
            if (wrote == out_len && cerr == 0) {
                *http_status = 200;
                sb_str(out, "{\"ok\":true,\"action\":\"save\",\"bytes\":");
                sb_int(out, (long long)out_len);
                sb_str(out, "}");
                return;
            }
            *http_status = 500;
            api_json_error(out, "Failed to write WORM archive.", "server_error", "worm_save_failed");
            return;
        }
        free(buf);
    } else if (!strcmp(action, "reload")) {
        size_t n = 0u;
        uint8_t* blob = read_all(WORM_ARCHIVE_FILE, &n);
        if (!blob || n == 0u) {
            free(blob);
            memset(hkey, 0, sizeof(hkey));
            *http_status = 404;
            api_json_error(out, "No saved WORM archive found.", "invalid_request_error", "worm_not_found");
            return;
        }
        WormArchive* tmp = malloc(sizeof(WormArchive));
        if (!tmp) { free(blob); memset(hkey, 0, sizeof(hkey)); out->oom = 1; return; }
        rc = worm_deserialize(tmp, blob, n, (const uint8_t*)hkey, hkey_len);
        free(blob);
        memset(hkey, 0, sizeof(hkey));
        if (rc == WORM_OK) {
            scePthreadMutexLock(&worm_mu);
            worm_arch = *tmp;
            uint32_t cnt = worm_arch.count;
            int sealed = worm_arch.sealed;
            scePthreadMutexUnlock(&worm_mu);
            free(tmp);
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"reload\",\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, ",\"sealed\":");
            sb_str(out, sealed ? "true" : "false");
            sb_str(out, "}");
            return;
        }
        free(tmp);
    } else if (!strcmp(action, "reset")) {
        memset(hkey, 0, sizeof(hkey));
        scePthreadMutexLock(&worm_mu);
        rc = worm_init(&worm_arch);
        scePthreadMutexUnlock(&worm_mu);
        if (rc == WORM_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"reset\"}");
            return;
        }
    } else {
        memset(hkey, 0, sizeof(hkey));
        *http_status = 400;
        api_json_error(out, "Unsupported WORM action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == WORM_ERR_SEALED || rc == WORM_ERR_AUTH || rc == WORM_ERR_CORRUPT) ? 403
                 : (rc == WORM_ERR_FULL) ? 409 : 400;
    api_json_error(out, worm_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "worm_rejected");
}

// ---- Hysteresis Thermal Governor (P1-04): CPU-only, under thermal_mu ----
static OrbisPthreadMutex thermal_mu;
static ThermalGov thermal_gov;
static int thermal_ready;

static void thermal_config(void) {
    if (scePthreadMutexInit(&thermal_mu, NULL, "garlic_therm")) return;
    ThermalGovConfig cfg = {
        .temp_preventive_mc = 72000,
        .temp_protect_mc = 82000,
        .hysteresis_mc = 3000,
        .min_hold_ms = 5000u,
        .max_sensor_errors = 3u,
        .normal_max_k = 2u,
        .preventive_max_k = 1u,
    };
    if (thermal_gov_init(&thermal_gov, &cfg) == THERMAL_OK) {
        thermal_ready = 1;
        say("thermal_gov: initialized (prev=%d mC, prot=%d mC)",
            (int)cfg.temp_preventive_mc, (int)cfg.temp_protect_mc);
    }
}

void api_thermal_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!thermal_ready) {
        *http_status = 503;
        api_json_error(out, "Thermal governor unavailable.", "server_error", "thermal_unavailable");
        return;
    }
    scePthreadMutexLock(&thermal_mu);
    ThermalState st = thermal_gov.state;
    int has_s = thermal_gov.has_sample;
    uint32_t trans = thermal_gov.transitions;
    uint32_t errs = thermal_gov.consecutive_sensor_errors;
    ThermalGovConfig cfg = thermal_gov.cfg;
    scePthreadMutexUnlock(&thermal_mu);

    const char* sname = thermal_state_str(st);
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"state\":");
    sb_json_str(out, sname, strlen(sname));
    sb_str(out, ",\"has_sample\":");
    sb_str(out, has_s ? "true" : "false");
    sb_str(out, ",\"transitions\":");
    sb_int(out, (long long)trans);
    sb_str(out, ",\"consecutive_sensor_errors\":");
    sb_int(out, (long long)errs);
    sb_str(out, ",\"cfg\":{\"temp_preventive_mc\":");
    sb_int(out, (long long)cfg.temp_preventive_mc);
    sb_str(out, ",\"temp_protect_mc\":");
    sb_int(out, (long long)cfg.temp_protect_mc);
    sb_str(out, ",\"hysteresis_mc\":");
    sb_int(out, (long long)cfg.hysteresis_mc);
    sb_str(out, ",\"min_hold_ms\":");
    sb_int(out, (long long)cfg.min_hold_ms);
    sb_str(out, "}}");
    if (!out->oom) *http_status = 200;
}

void api_thermal_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!thermal_ready) {
        *http_status = 503;
        api_json_error(out, "Thermal governor unavailable.", "server_error", "thermal_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Thermal body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "update";
    int n_act = json_get(pool, root, "action");
    if (n_act >= 0) sofa_jstr(pool, n_act, action, sizeof(action));
    int n_ok = json_get(pool, root, "sensor_ok");
    int n_temp = json_get(pool, root, "temp_mc");
    int n_hw = json_get(pool, root, "hw_throttle_flag");
    int n_tps = json_get(pool, root, "tok_per_s");
    int n_p95 = json_get(pool, root, "p95_inter_token_ms");
    int sensor_ok = (n_ok >= 0 && pool[n_ok].type == J_BOOL) ? pool[n_ok].b : 1;
    int32_t temp_mc = (n_temp >= 0 && pool[n_temp].type == J_NUM) ? (int32_t)pool[n_temp].num : 55000;
    uint8_t hw_flag = (n_hw >= 0 && pool[n_hw].type == J_BOOL) ? (uint8_t)(pool[n_hw].b ? 1u : 0u) : 0u;
    double tps = (n_tps >= 0 && pool[n_tps].type == J_NUM && pool[n_tps].num >= 0.0) ? pool[n_tps].num : 0.0;
    double p95 = (n_p95 >= 0 && pool[n_p95].type == J_NUM && pool[n_p95].num >= 0.0) ? pool[n_p95].num : 0.0;
    free(pool);

    if (strcmp(action, "update") != 0) {
        *http_status = 400;
        api_json_error(out, "Unsupported thermal action (expected 'update').", "invalid_request_error", "invalid_body");
        return;
    }

    ThermalSample sample = {
        .sensor_ok = sensor_ok,
        .temp_mc = temp_mc,
        .now_ms = sofa_now_ms(),
        .hw_throttle_flag = hw_flag,
        .tok_per_s = tps,
        .p95_inter_token_ms = p95,
    };
    ThermalDecision dec;
    memset(&dec, 0, sizeof(dec));
    scePthreadMutexLock(&thermal_mu);
    int rc = thermal_gov_update(&thermal_gov, &sample, &dec);
    scePthreadMutexUnlock(&thermal_mu);

    if (rc != THERMAL_OK) {
        *http_status = 400;
        api_json_error(out, "Thermal sample rejected.", "invalid_request_error", "thermal_rejected");
        return;
    }
    const char* sname = thermal_state_str(dec.state);
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"action\":\"update\",\"state\":");
    sb_json_str(out, sname, strlen(sname));
    sb_str(out, ",\"allow_background\":");
    sb_str(out, dec.allow_background ? "true" : "false");
    sb_str(out, ",\"pause_non_critical\":");
    sb_str(out, dec.pause_non_critical ? "true" : "false");
    sb_str(out, ",\"throttle_generation\":");
    sb_int(out, (long long)dec.throttle_generation);
    sb_str(out, ",\"max_spec_k\":");
    sb_int(out, (long long)dec.max_spec_k);
    sb_str(out, ",\"transitions\":");
    sb_int(out, (long long)dec.transitions);
    sb_str(out, ",\"consecutive_sensor_errors\":");
    sb_int(out, (long long)dec.consecutive_sensor_errors);
    sb_str(out, "}");
}

// ---- Firewall-Gated Tool Runtime (P2-03): CPU-only, under tool_mu ----
static OrbisPthreadMutex tool_mu;
static ToolRuntime tool_rt;
static int tool_ready;

static void tool_audit_cb(void* ctx, const char* json_line, size_t len) {
    (void)ctx;
    if (json_line && len > 0) say("tool_audit: %.*s", (int)(len < 240u ? len : 240u), json_line);
}

static int tool_echo_fn(void* ctx, const char* principal, const char* target, const char* args_json,
                        char* out_buf, size_t out_cap, size_t* out_len) {
    (void)ctx; (void)principal; (void)target;
    if (!out_buf || !out_cap || !out_len) return -1;
    const char* src = args_json ? args_json : "{}";
    size_t n = strlen(src);
    if (n >= out_cap) n = out_cap - 1u;
    memcpy(out_buf, src, n);
    out_buf[n] = 0;
    *out_len = n;
    return 0;
}

static int tool_console_info_fn(void* ctx, const char* principal, const char* target, const char* args_json,
                                char* out_buf, size_t out_cap, size_t* out_len) {
    (void)ctx; (void)principal; (void)target; (void)args_json;
    if (!out_buf || !out_cap || !out_len) return -1;
    int n = snprintf(out_buf, out_cap, "{\"model\":\"%s\",\"busy\":%s}", MODEL_NAME, api_busy ? "true" : "false");
    if (n < 0 || (size_t)n >= out_cap) return -1;
    *out_len = (size_t)n;
    return 0;
}

static void tool_config(void) {
    if (scePthreadMutexInit(&tool_mu, NULL, "garlic_tool")) return;
    if (tool_rt_init(&tool_rt, &firewall, tool_audit_cb, NULL) != TOOL_OK) return;
    ToolSpec s_echo = { .name = "echo", .handler = tool_echo_fn, .ctx = NULL, .requires_confirm = 0, .max_calls = 100u };
    ToolSpec s_info = { .name = "console_info", .handler = tool_console_info_fn, .ctx = NULL, .requires_confirm = 1, .max_calls = 100u };
    tool_rt_register(&tool_rt, &s_echo);
    tool_rt_register(&tool_rt, &s_info);
    tool_ready = 1;
    say("tool_runtime: initialized (echo, console_info)");
}

void api_tools_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!tool_ready) {
        *http_status = 503;
        api_json_error(out, "Tool runtime unavailable.", "server_error", "tools_unavailable");
        return;
    }
    scePthreadMutexLock(&tool_mu);
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"total_allowed\":");
    sb_int(out, (long long)tool_rt.total_allowed);
    sb_str(out, ",\"total_denied\":");
    sb_int(out, (long long)tool_rt.total_denied);
    sb_str(out, ",\"total_executed\":");
    sb_int(out, (long long)tool_rt.total_executed);
    sb_str(out, ",\"tools\":[");
    int first = 1;
    for (uint32_t i = 0u; i < TOOL_MAX_TOOLS; i++) {
        const ToolEntry* e = &tool_rt.tools[i];
        if (!e->in_use) continue;
        if (!first) sb_str(out, ",");
        first = 0;
        sb_str(out, "{\"name\":");
        sb_json_str(out, e->name, strlen(e->name));
        sb_str(out, ",\"requires_confirm\":");
        sb_str(out, e->requires_confirm ? "true" : "false");
        sb_str(out, ",\"max_calls\":");
        sb_int(out, (long long)e->max_calls);
        sb_str(out, ",\"calls_used\":");
        sb_int(out, (long long)e->calls_used);
        sb_str(out, "}");
    }
    sb_str(out, "]}");
    scePthreadMutexUnlock(&tool_mu);
    if (!out->oom) *http_status = 200;
}

void api_tools_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!tool_ready) {
        *http_status = 503;
        api_json_error(out, "Tool runtime unavailable.", "server_error", "tools_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Tools body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char principal[FW_MAX_TEXT] = "api", tname[TOOL_MAX_NAME] = "", target[TOOL_MAX_TARGET] = "*";
    char* args_buf = malloc(TOOL_MAX_ARGS + 16u);
    char* out_buf = malloc(TOOL_MAX_OUTPUT);
    if (!args_buf || !out_buf) {
        free(args_buf); free(out_buf); free(pool);
        out->oom = 1;
        return;
    }
    snprintf(args_buf, TOOL_MAX_ARGS + 16u, "{}");
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    int n_name = json_get(pool, root, "tool_name");
    if (n_name < 0) n_name = json_get(pool, root, "tool");
    if (n_name >= 0) sofa_jstr(pool, n_name, tname, sizeof(tname));
    int n_targ = json_get(pool, root, "target");
    if (n_targ >= 0) sofa_jstr(pool, n_targ, target, sizeof(target));
    int n_args = json_get(pool, root, "args_json");
    if (n_args < 0) n_args = json_get(pool, root, "args");
    if (n_args >= 0) sofa_jstr(pool, n_args, args_buf, TOOL_MAX_ARGS + 16u);
    int n_conf = json_get(pool, root, "confirm_granted");
    int confirm = (n_conf >= 0 && pool[n_conf].type == J_BOOL) ? pool[n_conf].b : 0;
    free(pool);

    ToolCaller caller;
    memset(&caller, 0, sizeof(caller));
    snprintf(caller.principal, sizeof(caller.principal), "%s", principal);
    caller.authenticated = principal[0] ? 1 : 0;

    ToolCallReq req = {
        .tool_name = tname,
        .target = target,
        .args_json = args_buf,
        .args_len = strlen(args_buf),
        .confirm_granted = confirm,
    };
    ToolCallResult res;
    memset(&res, 0, sizeof(res));
    memset(out_buf, 0, TOOL_MAX_OUTPUT);

    scePthreadMutexLock(&tool_mu);
    int rc = tool_rt_invoke(&tool_rt, &caller, &req, out_buf, TOOL_MAX_OUTPUT, &res);
    scePthreadMutexUnlock(&tool_mu);
    free(args_buf);

    if (rc == TOOL_OK) {
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"tool\":");
        sb_json_str(out, tname, strlen(tname));
        sb_str(out, ",\"output\":");
        sb_json_str(out, out_buf, res.out_len);
        sb_str(out, "}");
        free(out_buf);
        return;
    }
    free(out_buf);
    *http_status = (rc == TOOL_ERR_AUTH || rc == TOOL_ERR_DENIED) ? 403
                 : (rc == TOOL_ERR_NOT_FOUND) ? 404
                 : (rc == TOOL_ERR_CONFIRM_REQUIRED || rc == TOOL_ERR_QUOTA) ? 409 : 400;
    api_json_error(out, tool_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "tool_rejected");
}

// ---- DualShock 4 Semantic Feedback (P1-05): CPU-only, virtual sink pending Exp C ----
static OrbisPthreadMutex ds4_mu;
static Ds4Feedback ds4_fb;
static int ds4_ready;

static int ds4_noop_rumble(void* ctx, uint8_t s, uint8_t l) { (void)ctx; (void)s; (void)l; return 0; }
static int ds4_noop_lightbar(void* ctx, uint8_t r, uint8_t g, uint8_t b) { (void)ctx; (void)r; (void)g; (void)b; return 0; }

static void ds4_config(void) {
    if (scePthreadMutexInit(&ds4_mu, NULL, "garlic_ds4")) return;
    Ds4DeviceOps dev = { .ctx = NULL, .set_rumble = ds4_noop_rumble, .set_lightbar = ds4_noop_lightbar };
    Ds4FeedbackConfig cfg = { .rumble_enabled = 1, .lightbar_enabled = 1, .max_motor = 128u, .pulse_ms = 250u };
    if (ds4_fb_init(&ds4_fb, &dev, &cfg, 0) == DS4_OK) {
        ds4_ready = 1;
        say("ds4_feedback: initialized (virtual sink pending Exp C)");
    }
}

static void ds4_append_state_locked(Sb* out) {
    static const char* const act_names[4] = { "off", "low", "medium", "high" };
    const char* lstate = ds4_light_state_str(ds4_fb.light_state);
    const char* lev = ds4_event_str(ds4_fb.last_event);
    const char* act = (ds4_fb.activity >= 0 && ds4_fb.activity <= 3) ? act_names[ds4_fb.activity] : "unknown";
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"hardware_driver\":\"virtual_pending_exp_c\",\"light_state\":");
    sb_json_str(out, lstate, strlen(lstate));
    sb_str(out, ",\"rgb\":{\"r\":");
    sb_int(out, ds4_fb.current_rgb.r);
    sb_str(out, ",\"g\":");
    sb_int(out, ds4_fb.current_rgb.g);
    sb_str(out, ",\"b\":");
    sb_int(out, ds4_fb.current_rgb.b);
    sb_str(out, "},\"rumble\":{\"small\":");
    sb_int(out, ds4_fb.current_rumble.small_motor);
    sb_str(out, ",\"large\":");
    sb_int(out, ds4_fb.current_rumble.large_motor);
    sb_str(out, "},\"activity\":");
    sb_json_str(out, act, strlen(act));
    sb_str(out, ",\"last_event\":");
    sb_json_str(out, lev, strlen(lev));
    sb_str(out, ",\"is_private_session\":");
    sb_str(out, ds4_fb.is_private_session ? "true" : "false");
    sb_str(out, ",\"pending_confirm\":");
    sb_str(out, ds4_fb.pending_confirm ? "true" : "false");
    sb_str(out, ",\"error_active\":");
    sb_str(out, ds4_fb.error_active ? "true" : "false");
    sb_str(out, ",\"rumble_active\":");
    sb_str(out, ds4_fb.rumble_active ? "true" : "false");
    sb_str(out, ",\"event_count\":");
    sb_int(out, (long long)ds4_fb.event_count);
    sb_str(out, "}");
}

void api_ds4_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!ds4_ready) {
        *http_status = 503;
        api_json_error(out, "DS4 feedback subsystem unavailable.", "server_error", "ds4_unavailable");
        return;
    }
    scePthreadMutexLock(&ds4_mu);
    ds4_append_state_locked(out);
    scePthreadMutexUnlock(&ds4_mu);
    if (!out->oom) *http_status = 200;
}

void api_ds4_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!ds4_ready) {
        *http_status = 503;
        api_json_error(out, "DS4 feedback subsystem unavailable.", "server_error", "ds4_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "DS4 body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", ev_s[24] = "", lvl_s[16] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "event"), ev_s, sizeof(ev_s));
    sofa_jstr(pool, json_get(pool, root, "level"), lvl_s, sizeof(lvl_s));
    int n_priv = json_get(pool, root, "is_private");
    int is_priv = (n_priv >= 0 && pool[n_priv].type == J_BOOL) ? pool[n_priv].b : 0;
    free(pool);

    uint64_t ts = sofa_now_ms();
    int rc = DS4_ERR_ARG;

    scePthreadMutexLock(&ds4_mu);
    if (!strcmp(action, "emit")) {
        Ds4Event ev = !strcmp(ev_s, "idle") ? DS4_EV_IDLE
                    : !strcmp(ev_s, "gen_start") ? DS4_EV_GEN_START
                    : !strcmp(ev_s, "tool_run") ? DS4_EV_TOOL_RUN
                    : !strcmp(ev_s, "confirm_req") ? DS4_EV_CONFIRM_REQ
                    : !strcmp(ev_s, "error") ? DS4_EV_ERROR
                    : !strcmp(ev_s, "gen_done") ? DS4_EV_GEN_DONE : (Ds4Event)99;
        if ((int)ev <= (int)DS4_EV_GEN_DONE) rc = ds4_fb_emit(&ds4_fb, ev, ts);
    } else if (!strcmp(action, "activity")) {
        Ds4ActivityLevel lvl = !strcmp(lvl_s, "off") ? DS4_ACT_OFF
                             : !strcmp(lvl_s, "low") ? DS4_ACT_LOW
                             : !strcmp(lvl_s, "medium") ? DS4_ACT_MEDIUM
                             : !strcmp(lvl_s, "high") ? DS4_ACT_HIGH : (Ds4ActivityLevel)99;
        if ((int)lvl <= (int)DS4_ACT_HIGH) rc = ds4_fb_set_activity(&ds4_fb, lvl, ts);
    } else if (!strcmp(action, "privacy")) {
        rc = ds4_fb_set_privacy(&ds4_fb, is_priv, ts);
    } else if (!strcmp(action, "clear_error")) {
        rc = ds4_fb_clear_error(&ds4_fb, ts);
    } else if (!strcmp(action, "tick")) {
        rc = ds4_fb_tick(&ds4_fb, ts);
    } else if (!strcmp(action, "silence")) {
        rc = ds4_fb_silence(&ds4_fb, ts);
    } else {
        scePthreadMutexUnlock(&ds4_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported DS4 action.", "invalid_request_error", "invalid_body");
        return;
    }

    if (rc == DS4_OK) {
        ds4_append_state_locked(out);
        scePthreadMutexUnlock(&ds4_mu);
        if (!out->oom) *http_status = 200;
        return;
    }
    scePthreadMutexUnlock(&ds4_mu);
    *http_status = (rc == DS4_ERR_STATE) ? 409 : 400;
    api_json_error(out, rc == DS4_ERR_STATE ? "Invalid DS4 state transition." : "Invalid DS4 arguments.",
                   "invalid_request_error", "ds4_rejected");
}

// ---- Adaptive Capability & LoRA Router (P2-05): CPU-only, under router_mu ----
static OrbisPthreadMutex router_mu;
static CapabilityRouter cap_router;
static int router_ready;

static void router_config(void) {
    if (scePthreadMutexInit(&router_mu, NULL, "garlic_rtr")) return;
    CapRuntimeProfile rt;
    memset(&rt, 0, sizeof(rt));
    snprintf(rt.base_arch, sizeof(rt.base_arch), "PMQ5");
    rt.arena_budget_bytes = (16u << 20);
    rt.supported_mod_mask = CAP_MOD_VALID_MASK;
    if (cap_router_init(&cap_router, &rt) == CAP_OK) {
        router_ready = 1;
        say("capability_router: initialized (arch=%s, arena=16MiB)", rt.base_arch);
    }
}

void api_router_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!router_ready) {
        *http_status = 503;
        api_json_error(out, "Capability router unavailable.", "server_error", "router_unavailable");
        return;
    }
    scePthreadMutexLock(&router_mu);
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"base_arch\":");
    sb_json_str(out, cap_router.runtime.base_arch, strlen(cap_router.runtime.base_arch));
    sb_str(out, ",\"arena_budget_bytes\":");
    sb_int(out, (long long)cap_router.runtime.arena_budget_bytes);
    sb_str(out, ",\"count\":");
    sb_int(out, (long long)cap_router.count);
    sb_str(out, ",\"routed_base\":");
    sb_int(out, (long long)cap_router.routed_base);
    sb_str(out, ",\"routed_lora\":");
    sb_int(out, (long long)cap_router.routed_lora);
    sb_str(out, ",\"routed_rag\":");
    sb_int(out, (long long)cap_router.routed_rag);
    sb_str(out, ",\"routed_tool\":");
    sb_int(out, (long long)cap_router.routed_tool);
    sb_str(out, ",\"rejected_registrations\":");
    sb_int(out, (long long)cap_router.rejected_registrations);
    sb_str(out, "}");
    scePthreadMutexUnlock(&router_mu);
    if (!out->oom) *http_status = 200;
}

void api_router_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!router_ready) {
        *http_status = 503;
        api_json_error(out, "Capability router unavailable.", "server_error", "router_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Router body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", name[CAP_MAX_NAME] = "", domain[CAP_MAX_DOMAIN] = "", arch[16] = "PMQ5";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "name"), name, sizeof(name));
    sofa_jstr(pool, json_get(pool, root, "domain"), domain, sizeof(domain));
    int n_arch = json_get(pool, root, "base_arch");
    if (n_arch >= 0) sofa_jstr(pool, n_arch, arch, sizeof(arch));
    int n_bin = json_get(pool, root, "bin_bytes");
    int n_ar = json_get(pool, root, "arena_bytes");
    int n_rank = json_get(pool, root, "rank");
    int n_mask = json_get(pool, root, "target_mod_mask");
    int n_unsup = json_get(pool, root, "has_unsupported_modules");
    int n_prio = json_get(pool, root, "priority");
    int n_en = json_get(pool, root, "enabled");
    int n_rag = json_get(pool, root, "needs_memory_rag");
    int n_tool = json_get(pool, root, "suggests_tool_call");
    int n_lat = json_get(pool, root, "max_latency_ms");

    uint64_t bin_b = (n_bin >= 0 && pool[n_bin].type == J_NUM && pool[n_bin].num > 0) ? (uint64_t)pool[n_bin].num : 1048576u;
    uint64_t ar_b = (n_ar >= 0 && pool[n_ar].type == J_NUM && pool[n_ar].num > 0) ? (uint64_t)pool[n_ar].num : 1048576u;
    uint32_t rank = (n_rank >= 0 && pool[n_rank].type == J_NUM && pool[n_rank].num > 0) ? (uint32_t)pool[n_rank].num : 8u;
    uint32_t mask = (n_mask >= 0 && pool[n_mask].type == J_NUM && pool[n_mask].num > 0) ? (uint32_t)pool[n_mask].num : CAP_MOD_WQKV;
    int unsup = (n_unsup >= 0 && pool[n_unsup].type == J_BOOL) ? pool[n_unsup].b : 0;
    uint32_t prio = (n_prio >= 0 && pool[n_prio].type == J_NUM && pool[n_prio].num >= 0) ? (uint32_t)pool[n_prio].num : 10u;
    int enabled = (n_en >= 0 && pool[n_en].type == J_BOOL) ? pool[n_en].b : 1;
    int needs_rag = (n_rag >= 0 && pool[n_rag].type == J_BOOL) ? pool[n_rag].b : 0;
    int suggests_tool = (n_tool >= 0 && pool[n_tool].type == J_BOOL) ? pool[n_tool].b : 0;
    uint64_t max_lat = (n_lat >= 0 && pool[n_lat].type == J_NUM && pool[n_lat].num > 0) ? (uint64_t)pool[n_lat].num : 0u;
    free(pool);

    int rc = CAP_ERR_ARG;
    scePthreadMutexLock(&router_mu);
    if (!strcmp(action, "register")) {
        CapExpertSpec spec;
        memset(&spec, 0, sizeof(spec));
        snprintf(spec.name, sizeof(spec.name), "%s", name);
        snprintf(spec.domain, sizeof(spec.domain), "%s", domain);
        snprintf(spec.base_arch, sizeof(spec.base_arch), "%s", arch);
        spec.bin_bytes = bin_b;
        spec.arena_bytes = ar_b;
        spec.rank = rank;
        spec.target_mod_mask = mask;
        spec.has_unsupported_modules = unsup;
        spec.priority = prio;
        spec.enabled = enabled;
        rc = cap_register_expert(&cap_router, &spec);
        uint32_t cnt = cap_router.count;
        scePthreadMutexUnlock(&router_mu);
        if (rc == CAP_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"register\",\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "set_enabled")) {
        rc = cap_set_expert_enabled(&cap_router, name, enabled);
        scePthreadMutexUnlock(&router_mu);
        if (rc == CAP_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"set_enabled\",\"enabled\":");
            sb_str(out, enabled ? "true" : "false");
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "route")) {
        CapRouteReq req = {
            .domain = domain[0] ? domain : NULL,
            .needs_memory_rag = needs_rag,
            .suggests_tool_call = suggests_tool,
            .max_latency_ms = max_lat,
        };
        CapRouteDecision dec;
        memset(&dec, 0, sizeof(dec));
        rc = cap_route(&cap_router, &req, &dec);
        scePthreadMutexUnlock(&router_mu);
        if (rc == CAP_OK) {
            const char* ks = cap_route_kind_str(dec.kind);
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"route\",\"kind\":");
            sb_json_str(out, ks, strlen(ks));
            sb_str(out, ",\"expert_name\":");
            sb_json_str(out, dec.expert_name, strlen(dec.expert_name));
            sb_str(out, ",\"requires_firewall_gate\":");
            sb_str(out, dec.requires_firewall_gate ? "true" : "false");
            sb_str(out, ",\"requires_rag_lookup\":");
            sb_str(out, dec.requires_rag_lookup ? "true" : "false");
            sb_str(out, ",\"fell_back_to_base\":");
            sb_str(out, dec.fell_back_to_base ? "true" : "false");
            sb_str(out, "}");
            return;
        }
    } else {
        scePthreadMutexUnlock(&router_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported router action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == CAP_ERR_NOT_FOUND) ? 404
                 : (rc == CAP_ERR_EXISTS || rc == CAP_ERR_FULL || rc == CAP_ERR_BASE_MISMATCH ||
                    rc == CAP_ERR_ARENA_BUDGET || rc == CAP_ERR_UNSUPPORTED) ? 409 : 400;
    api_json_error(out, cap_status_str(rc), "invalid_request_error", "router_rejected");
}

// ---- Time Travel KV Snapshots & Rollback (P2-08): CPU-only, under tt_mu ----
static OrbisPthreadMutex tt_mu;
static KvReg tt_kv_reg;
static TtStore tt_store;
static int tt_ready;

static int tt_lease_acquire(void* ctx) { (void)ctx; return 0; }
static void tt_lease_release(void* ctx) { (void)ctx; }
static int tt_lease_gpu_pending(void* ctx) { (void)ctx; return 0; }
static void tt_free_cb(void* ctx, const char* id, uint64_t bytes) { (void)ctx; (void)id; (void)bytes; }

static void tt_current_version(TtModelVersion* v) {
    memset(v, 0, sizeof(*v));
    snprintf(v->model_id, sizeof(v->model_id), "%s", MODEL_NAME);
    snprintf(v->tokenizer_id, sizeof(v->tokenizer_id), "qwen35-bpe");
    snprintf(v->arch, sizeof(v->arch), "PMQ5");
    v->weights_crc32 = 1u;
    v->quant_mode = 4u;
}

static void tt_config(void) {
    if (scePthreadMutexInit(&tt_mu, NULL, "garlic_tt")) return;
    KvRegLeaseOps lease = { .ctx = NULL, .acquire = tt_lease_acquire, .release = tt_lease_release, .gpu_pending = tt_lease_gpu_pending };
    KvRegFreeOps free_ops = { .ctx = NULL, .on_free = tt_free_cb };
    if (kv_reg_init(&tt_kv_reg, 4u << 20, &lease, &free_ops) != KV_REG_OK) return;
    if (tt_init(&tt_store, &tt_kv_reg) == TT_OK) {
        tt_ready = 1;
        say("time_travel: initialized (capacity=%u)", (unsigned)TT_MAX_SNAPSHOTS);
    }
}

void api_tt_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!tt_ready) {
        *http_status = 503;
        api_json_error(out, "Time travel subsystem unavailable.", "server_error", "tt_unavailable");
        return;
    }
    scePthreadMutexLock(&tt_mu);
    uint32_t active = tt_store.active_count;
    uint64_t next_id = tt_store.next_id;
    uint64_t kv_used = tt_kv_reg.used_bytes;
    scePthreadMutexUnlock(&tt_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"active_count\":");
    sb_int(out, (long long)active);
    sb_str(out, ",\"capacity\":");
    sb_int(out, (long long)TT_MAX_SNAPSHOTS);
    sb_str(out, ",\"next_id\":");
    sb_int(out, (long long)next_id);
    sb_str(out, ",\"kv_used_bytes\":");
    sb_int(out, (long long)kv_used);
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_tt_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!tt_ready) {
        *http_status = 503;
        api_json_error(out, "Time travel subsystem unavailable.", "server_error", "tt_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Time travel body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", principal[KV_REG_MAX_PRINCIPAL] = "api", session[KV_REG_MAX_SESSION] = "s0";
    char label[TT_MAX_LABEL] = "snap", block_id[KV_REG_MAX_ID] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    int n_sess = json_get(pool, root, "session");
    if (n_sess >= 0) sofa_jstr(pool, n_sess, session, sizeof(session));
    int n_lbl = json_get(pool, root, "label");
    if (n_lbl >= 0) sofa_jstr(pool, n_lbl, label, sizeof(label));
    sofa_jstr(pool, json_get(pool, root, "block_id"), block_id, sizeof(block_id));
    int n_sid = json_get(pool, root, "snap_id");
    int n_pid = json_get(pool, root, "parent_id");
    int n_ppos = json_get(pool, root, "prompt_pos");
    int n_refuse = json_get(pool, root, "refuse_if_parent");
    uint64_t snap_id = (n_sid >= 0 && pool[n_sid].type == J_NUM && pool[n_sid].num > 0) ? (uint64_t)pool[n_sid].num : 0u;
    uint64_t parent_id = (n_pid >= 0 && pool[n_pid].type == J_NUM && pool[n_pid].num > 0) ? (uint64_t)pool[n_pid].num : 0u;
    uint32_t prompt_pos = (n_ppos >= 0 && pool[n_ppos].type == J_NUM && pool[n_ppos].num >= 0) ? (uint32_t)pool[n_ppos].num : 4u;
    int refuse_parent = (n_refuse >= 0 && pool[n_refuse].type == J_BOOL) ? pool[n_refuse].b : 1;
    free(pool);

    KvRegCaller caller;
    memset(&caller, 0, sizeof(caller));
    snprintf(caller.principal, sizeof(caller.principal), "%s", principal);
    snprintf(caller.session, sizeof(caller.session), "%s", session);
    caller.authenticated = principal[0] ? 1 : 0;

    TtModelVersion cur_ver;
    tt_current_version(&cur_ver);
    uint64_t ts = sofa_now_ms();
    char err_msg[128] = "";
    int rc = TT_ERR_ARG;

    if (!strcmp(action, "create")) {
        char bid_buf[KV_REG_MAX_ID];
        if (!block_id[0]) snprintf(bid_buf, sizeof(bid_buf), "blk_%llu", (unsigned long long)ts);
        else snprintf(bid_buf, sizeof(bid_buf), "%s", block_id);
        uint8_t dummy_pay[64];
        uint8_t id_sha[SHA256_DIGEST];
        uint8_t pre_sha[SHA256_DIGEST];
        memset(dummy_pay, 0x42, sizeof(dummy_pay));
        sha256(bid_buf, strlen(bid_buf), id_sha);
        memset(pre_sha, 0x22, sizeof(pre_sha));
        KvRegBlockIn bin = {
            .block_id = bid_buf,
            .identity_sha = id_sha,
            .prefix_id_sha = pre_sha,
            .layer = 0u,
            .pos_first = 0u,
            .pos_last = 3u,
            .valid_len = 4u,
            .bytes_per_pos = 16u,
            .bytes = 64u,
            .is_private = 1u,
            .payload = dummy_pay,
            .payload_len = 64u,
        };
        TtSamplerState samp;
        memset(&samp, 0, sizeof(samp));
        samp.rng_seed = ts;
        samp.temperature = 0.7f;
        samp.top_p = 0.9f;
        samp.top_k = 40u;
        samp.prompt_pos = prompt_pos;
        const char* blks[1] = { bid_buf };
        TtCreateReq req = {
            .parent_id = parent_id,
            .label = label,
            .version = &cur_ver,
            .sampler = &samp,
            .recurrent_state_sha = id_sha,
            .block_ids = blks,
            .block_count = 1u,
        };
        uint64_t out_id = 0u;
        scePthreadMutexLock(&tt_mu);
        int ins_rc = kv_reg_insert(&tt_kv_reg, &caller, &bin, err_msg);
        if (ins_rc == KV_REG_OK || ins_rc == KV_REG_ERR_EXISTS) {
            rc = tt_create_snapshot(&tt_store, &caller, &req, ts, &out_id, err_msg);
        } else {
            rc = TT_ERR_KV;
        }
        uint32_t active = tt_store.active_count;
        scePthreadMutexUnlock(&tt_mu);
        if (rc == TT_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"create\",\"snap_id\":");
            sb_int(out, (long long)out_id);
            sb_str(out, ",\"block_id\":");
            sb_json_str(out, bid_buf, strlen(bid_buf));
            sb_str(out, ",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "list")) {
        uint64_t ids[TT_MAX_SNAPSHOTS];
        size_t n = 0u;
        scePthreadMutexLock(&tt_mu);
        rc = tt_list_principal(&tt_store, &caller, ids, TT_MAX_SNAPSHOTS, &n);
        scePthreadMutexUnlock(&tt_mu);
        if (rc == TT_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"list\",\"ids\":[");
            for (size_t i = 0u; i < n; i++) {
                if (i > 0u) sb_str(out, ",");
                sb_int(out, (long long)ids[i]);
            }
            sb_str(out, "]}");
            return;
        }
    } else if (!strcmp(action, "restore")) {
        TtSnapshot* snap = malloc(sizeof(TtSnapshot));
        if (!snap) { out->oom = 1; return; }
        scePthreadMutexLock(&tt_mu);
        rc = tt_restore_snapshot(&tt_store, &caller, snap_id, &cur_ver, snap, err_msg);
        scePthreadMutexUnlock(&tt_mu);
        if (rc == TT_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"restore\",\"id\":");
            sb_int(out, (long long)snap->id);
            sb_str(out, ",\"parent_id\":");
            sb_int(out, (long long)snap->parent_id);
            sb_str(out, ",\"label\":");
            sb_json_str(out, snap->label, strlen(snap->label));
            sb_str(out, ",\"block_count\":");
            sb_int(out, (long long)snap->block_count);
            sb_str(out, ",\"prompt_pos\":");
            sb_int(out, (long long)snap->sampler.prompt_pos);
            sb_str(out, "}");
            free(snap);
            return;
        }
        free(snap);
    } else if (!strcmp(action, "delete")) {
        scePthreadMutexLock(&tt_mu);
        rc = tt_delete_snapshot(&tt_store, &caller, snap_id, refuse_parent, ts, err_msg);
        uint32_t active = tt_store.active_count;
        scePthreadMutexUnlock(&tt_mu);
        if (rc == TT_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"delete\",\"snap_id\":");
            sb_int(out, (long long)snap_id);
            sb_str(out, ",\"active_count\":");
            sb_int(out, (long long)active);
            sb_str(out, "}");
            return;
        }
    } else {
        *http_status = 400;
        api_json_error(out, "Unsupported time travel action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == TT_ERR_AUTH) ? 403
                 : (rc == TT_ERR_NOT_FOUND) ? 404
                 : (rc == TT_ERR_FULL || rc == TT_ERR_HAS_CHILDREN || rc == TT_ERR_INCOMPAT) ? 409 : 400;
    api_json_error(out, err_msg[0] ? err_msg : tt_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "tt_rejected");
}

// ---- Duplex Voice Controller (P2-10): CPU-only, under duplex_mu, fail-closed D5 gate ----
static OrbisPthreadMutex duplex_mu;
static DuplexController duplex_ctl;
static int duplex_ready;

static void duplex_config(void) {
    if (scePthreadMutexInit(&duplex_mu, NULL, "garlic_dup")) return;
    DuplexConfig cfg;
    duplex_default_config(&cfg);
    cfg.audio_route_verified = 0; /* Exp D5 hardware audio route gate: fail-closed until verified */
    if (duplex_init(&duplex_ctl, &cfg) == DUPLEX_OK) {
        duplex_ready = 1;
        say("duplex_voice: initialized (D5_audio_gate=%d)", cfg.audio_route_verified);
    }
}

void api_duplex_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!duplex_ready) {
        *http_status = 503;
        api_json_error(out, "Duplex voice controller unavailable.", "server_error", "duplex_unavailable");
        return;
    }
    scePthreadMutexLock(&duplex_mu);
    const char* st_s = duplex_state_str(duplex_ctl.state);
    int verified = duplex_ctl.cfg.audio_route_verified;
    uint64_t turns = duplex_ctl.total_turns;
    uint64_t barges = duplex_ctl.total_barge_ins;
    uint64_t aborts = duplex_ctl.total_budget_aborts;
    uint64_t false_t = duplex_ctl.total_false_triggers;
    scePthreadMutexUnlock(&duplex_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"state\":");
    sb_json_str(out, st_s, strlen(st_s));
    sb_str(out, ",\"audio_route_verified\":");
    sb_str(out, verified ? "true" : "false");
    sb_str(out, ",\"total_turns\":");
    sb_int(out, (long long)turns);
    sb_str(out, ",\"total_barge_ins\":");
    sb_int(out, (long long)barges);
    sb_str(out, ",\"total_budget_aborts\":");
    sb_int(out, (long long)aborts);
    sb_str(out, ",\"total_false_triggers\":");
    sb_int(out, (long long)false_t);
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_duplex_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!duplex_ready) {
        *http_status = 503;
        api_json_error(out, "Duplex voice controller unavailable.", "server_error", "duplex_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Duplex body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_ver = json_get(pool, root, "verified");
    int n_mic = json_get(pool, root, "mic_db");
    int n_aec = json_get(pool, root, "aec_residual_db");
    int n_tts = json_get(pool, root, "tts_active");
    int verified = (n_ver >= 0 && pool[n_ver].type == J_BOOL) ? pool[n_ver].b : 0;
    float mic_db = (n_mic >= 0 && pool[n_mic].type == J_NUM) ? (float)pool[n_mic].num : -60.0f;
    float aec_db = (n_aec >= 0 && pool[n_aec].type == J_NUM) ? (float)pool[n_aec].num : -60.0f;
    int tts_active = (n_tts >= 0 && pool[n_tts].type == J_BOOL) ? pool[n_tts].b : 0;
    free(pool);

    uint64_t ts = sofa_now_ms();
    DuplexStepOut step;
    memset(&step, 0, sizeof(step));
    int rc = DUPLEX_ERR_ARG;

    scePthreadMutexLock(&duplex_mu);
    if (!strcmp(action, "step")) {
        DuplexFrame f = { .now_ms = ts, .mic_db = mic_db, .aec_residual_db = aec_db, .tts_active = tts_active };
        rc = duplex_step(&duplex_ctl, &f, &step);
    } else if (!strcmp(action, "asr_ready")) {
        rc = duplex_notify_asr_ready(&duplex_ctl, ts, &step);
    } else if (!strcmp(action, "tts_begin")) {
        rc = duplex_notify_tts_begin(&duplex_ctl, ts, &step);
    } else if (!strcmp(action, "tts_end")) {
        rc = duplex_notify_tts_end(&duplex_ctl, ts, &step);
    } else if (!strcmp(action, "reset")) {
        rc = duplex_reset(&duplex_ctl);
        step.state = duplex_ctl.state;
    } else if (!strcmp(action, "set_audio_verified")) {
        rc = duplex_set_audio_verified(&duplex_ctl, verified);
        step.state = duplex_ctl.state;
    } else {
        scePthreadMutexUnlock(&duplex_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported duplex action.", "invalid_request_error", "invalid_body");
        return;
    }
    scePthreadMutexUnlock(&duplex_mu);

    if (rc == DUPLEX_OK) {
        const char* st_s = duplex_state_str(step.state);
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"action\":");
        sb_json_str(out, action, strlen(action));
        sb_str(out, ",\"state\":");
        sb_json_str(out, st_s, strlen(st_s));
        sb_str(out, ",\"actions_mask\":");
        sb_int(out, (long long)step.actions);
        sb_str(out, ",\"turn_elapsed_ms\":");
        sb_int(out, (long long)step.turn_elapsed_ms);
        sb_str(out, ",\"barge_in_triggered\":");
        sb_str(out, step.barge_in_triggered ? "true" : "false");
        sb_str(out, "}");
        return;
    }
    *http_status = (rc == DUPLEX_ERR_AUDIO_GATE) ? 403
                 : (rc == DUPLEX_ERR_STATE || rc == DUPLEX_ERR_BUDGET) ? 409 : 400;
    api_json_error(out, duplex_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "duplex_rejected");
}

// ---- MoE Streaming Expert Cache & Lookahead Prefetch (P3-01): CPU-only, under moe_mu ----
static OrbisPthreadMutex moe_mu;
static MoeCache moe_cache;
static int moe_ready;

static void moe_config(void) {
    if (scePthreadMutexInit(&moe_mu, NULL, "garlic_moe")) return;
    MoeConfig cfg = {
        .budget_bytes = (32u << 20),
        .prefetch_step_budget_bytes = (8u << 20),
        .max_slots = 32u,
    };
    if (moe_init(&moe_cache, &cfg) == MOE_OK) {
        moe_ready = 1;
        say("moe_cache: initialized (budget=32MiB, step=8MiB, max_slots=32)");
    }
}

void api_moe_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!moe_ready) {
        *http_status = 503;
        api_json_error(out, "MoE cache subsystem unavailable.", "server_error", "moe_unavailable");
        return;
    }
    MoeStats st;
    memset(&st, 0, sizeof(st));
    scePthreadMutexLock(&moe_mu);
    moe_stats(&moe_cache, &st);
    uint64_t bud = moe_cache.cfg.budget_bytes;
    scePthreadMutexUnlock(&moe_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"budget_bytes\":");
    sb_int(out, (long long)bud);
    sb_str(out, ",\"used_bytes\":");
    sb_int(out, (long long)st.used_bytes);
    sb_str(out, ",\"resident_slots\":");
    sb_int(out, (long long)st.resident_slots);
    sb_str(out, ",\"queued_prefetches\":");
    sb_int(out, (long long)st.queued_prefetches);
    sb_str(out, ",\"hits\":");
    sb_int(out, (long long)st.hits);
    sb_str(out, ",\"misses\":");
    sb_int(out, (long long)st.misses);
    sb_str(out, ",\"evictions\":");
    sb_int(out, (long long)st.evictions);
    sb_str(out, ",\"prefetches_hit\":");
    sb_int(out, (long long)st.prefetches_hit);
    sb_str(out, ",\"stall_count\":");
    sb_int(out, (long long)st.stall_count);
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_moe_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!moe_ready) {
        *http_status = 503;
        api_json_error(out, "MoE cache subsystem unavailable.", "server_error", "moe_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "MoE body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_lay = json_get(pool, root, "layer_id");
    int n_exp = json_get(pool, root, "expert_id");
    int n_byt = json_get(pool, root, "bytes");
    int n_pin = json_get(pool, root, "pin");
    int n_max = json_get(pool, root, "max_items");
    uint32_t layer_id = (n_lay >= 0 && pool[n_lay].type == J_NUM && pool[n_lay].num >= 0) ? (uint32_t)pool[n_lay].num : 0u;
    uint32_t expert_id = (n_exp >= 0 && pool[n_exp].type == J_NUM && pool[n_exp].num >= 0) ? (uint32_t)pool[n_exp].num : 0u;
    uint64_t bytes = (n_byt >= 0 && pool[n_byt].type == J_NUM && pool[n_byt].num > 0) ? (uint64_t)pool[n_byt].num : (1u << 20);
    int pin = (n_pin >= 0 && pool[n_pin].type == J_BOOL) ? pool[n_pin].b : 0;
    uint32_t max_items = (n_max >= 0 && pool[n_max].type == J_NUM && pool[n_max].num > 0) ? (uint32_t)pool[n_max].num : 4u;
    free(pool);

    int rc = MOE_ERR_ARG;
    scePthreadMutexLock(&moe_mu);
    if (!strcmp(action, "request")) {
        int hit = 0;
        rc = moe_request_expert(&moe_cache, layer_id, expert_id, bytes, pin, &hit);
        uint32_t slots = moe_cache.resident_slots;
        uint64_t used = moe_cache.used_bytes;
        scePthreadMutexUnlock(&moe_mu);
        if (rc == MOE_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"request\",\"hit\":");
            sb_str(out, hit ? "true" : "false");
            sb_str(out, ",\"resident_slots\":");
            sb_int(out, (long long)slots);
            sb_str(out, ",\"used_bytes\":");
            sb_int(out, (long long)used);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "unpin")) {
        rc = moe_unpin_expert(&moe_cache, layer_id, expert_id);
        scePthreadMutexUnlock(&moe_mu);
        if (rc == MOE_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"unpin\"}");
            return;
        }
    } else if (!strcmp(action, "queue_prefetch")) {
        rc = moe_queue_prefetch(&moe_cache, layer_id, expert_id, bytes);
        uint32_t qcnt = moe_cache.q_count;
        scePthreadMutexUnlock(&moe_mu);
        if (rc == MOE_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"queue_prefetch\",\"queued\":");
            sb_int(out, (long long)qcnt);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "prefetch_step")) {
        uint32_t loaded = 0u;
        rc = moe_prefetch_step(&moe_cache, max_items, &loaded);
        uint32_t qcnt = moe_cache.q_count;
        scePthreadMutexUnlock(&moe_mu);
        if (rc == MOE_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"prefetch_step\",\"loaded\":");
            sb_int(out, (long long)loaded);
            sb_str(out, ",\"queued\":");
            sb_int(out, (long long)qcnt);
            sb_str(out, "}");
            return;
        }
    } else {
        scePthreadMutexUnlock(&moe_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported MoE action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == MOE_ERR_NOT_FOUND) ? 404
                 : (rc == MOE_ERR_BUDGET || rc == MOE_ERR_FULL || rc == MOE_ERR_STATE) ? 409 : 400;
    api_json_error(out, moe_status_str(rc), "invalid_request_error", "moe_rejected");
}

// ---- Heterogeneous PS4 LAN Cluster Planner (P3-07): CPU-only, under cluster_mu ----
static OrbisPthreadMutex cluster_mu;
static ClusterCoord cluster_coord;
static int cluster_ready;

static void cluster_config(void) {
    if (scePthreadMutexInit(&cluster_mu, NULL, "garlic_clu")) return;
    if (cluster_init(&cluster_coord, 10000u, 25u) != CLUSTER_OK) return;
    cluster_register_node(&cluster_coord, "ps4-local", CLUSTER_NODE_PS4_BASE, 4608u, 1, sofa_now_ms());
    cluster_ready = 1;
    say("cluster_coord: initialized (local node=ps4-local, vram=4608MiB)");
}

void api_cluster_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!cluster_ready) {
        *http_status = 503;
        api_json_error(out, "Cluster coordinator unavailable.", "server_error", "cluster_unavailable");
        return;
    }
    scePthreadMutexLock(&cluster_mu);
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"node_count\":");
    sb_int(out, (long long)cluster_coord.count);
    sb_str(out, ",\"heartbeat_timeout_ms\":");
    sb_int(out, (long long)cluster_coord.heartbeat_timeout_ms);
    sb_str(out, ",\"max_sync_overhead_ms\":");
    sb_int(out, (long long)cluster_coord.max_sync_overhead_ms);
    sb_str(out, ",\"nodes\":[");
    int first = 1;
    for (uint32_t i = 0u; i < CLUSTER_MAX_NODES; i++) {
        const ClusterNode* nd = &cluster_coord.nodes[i];
        if (!nd->active) continue;
        if (!first) sb_str(out, ",");
        first = 0;
        const char* rname = nd->role == CLUSTER_NODE_PS4_PRO ? "ps4_pro"
                          : nd->role == CLUSTER_NODE_PS4_SLIM ? "ps4_slim" : "ps4_base";
        sb_str(out, "{\"node_id\":");
        sb_json_str(out, nd->node_id, strlen(nd->node_id));
        sb_str(out, ",\"role\":");
        sb_json_str(out, rname, strlen(rname));
        sb_str(out, ",\"usable_vram_mb\":");
        sb_int(out, (long long)nd->usable_vram_mb);
        sb_str(out, ",\"rtt_ms\":");
        sb_int(out, (long long)nd->rtt_ms);
        sb_str(out, ",\"is_local\":");
        sb_str(out, nd->is_local ? "true" : "false");
        sb_str(out, "}");
    }
    sb_str(out, "]}");
    scePthreadMutexUnlock(&cluster_mu);
    if (!out->oom) *http_status = 200;
}

void api_cluster_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!cluster_ready) {
        *http_status = 503;
        api_json_error(out, "Cluster coordinator unavailable.", "server_error", "cluster_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Cluster body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", node_id[CLUSTER_MAX_NODE_ID] = "", role_s[16] = "ps4_base";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "node_id"), node_id, sizeof(node_id));
    sofa_jstr(pool, json_get(pool, root, "role"), role_s, sizeof(role_s));
    int n_vram = json_get(pool, root, "usable_vram_mb");
    int n_loc = json_get(pool, root, "is_local");
    int n_rtt = json_get(pool, root, "rtt_ms");
    int n_tlay = json_get(pool, root, "total_layers");
    int n_lvram = json_get(pool, root, "layer_vram_mb");
    int n_hop = json_get(pool, root, "per_hop_sync_ms");
    uint32_t vram_mb = (n_vram >= 0 && pool[n_vram].type == J_NUM && pool[n_vram].num > 0) ? (uint32_t)pool[n_vram].num : 4608u;
    int is_local = (n_loc >= 0 && pool[n_loc].type == J_BOOL) ? pool[n_loc].b : 0;
    uint32_t rtt_ms = (n_rtt >= 0 && pool[n_rtt].type == J_NUM && pool[n_rtt].num >= 0) ? (uint32_t)pool[n_rtt].num : 1u;
    uint32_t tlay = (n_tlay >= 0 && pool[n_tlay].type == J_NUM && pool[n_tlay].num > 0) ? (uint32_t)pool[n_tlay].num : 32u;
    uint32_t lvram = (n_lvram >= 0 && pool[n_lvram].type == J_NUM && pool[n_lvram].num > 0) ? (uint32_t)pool[n_lvram].num : 120u;
    uint32_t hop_ms = (n_hop >= 0 && pool[n_hop].type == J_NUM && pool[n_hop].num >= 0) ? (uint32_t)pool[n_hop].num : 2u;
    free(pool);

    uint64_t ts = sofa_now_ms();
    int rc = CLUSTER_ERR_ARG;

    scePthreadMutexLock(&cluster_mu);
    if (!strcmp(action, "register")) {
        ClusterRole role = !strcmp(role_s, "ps4_pro") ? CLUSTER_NODE_PS4_PRO
                         : !strcmp(role_s, "ps4_slim") ? CLUSTER_NODE_PS4_SLIM : CLUSTER_NODE_PS4_BASE;
        rc = cluster_register_node(&cluster_coord, node_id, role, vram_mb, is_local, ts);
        uint32_t cnt = cluster_coord.count;
        scePthreadMutexUnlock(&cluster_mu);
        if (rc == CLUSTER_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"register\",\"node_count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "heartbeat")) {
        rc = cluster_heartbeat(&cluster_coord, node_id, ts, rtt_ms, vram_mb);
        scePthreadMutexUnlock(&cluster_mu);
        if (rc == CLUSTER_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"heartbeat\"}");
            return;
        }
    } else if (!strcmp(action, "plan")) {
        ClusterPlan plan;
        memset(&plan, 0, sizeof(plan));
        rc = cluster_plan_layers(&cluster_coord, tlay, lvram, hop_ms, ts, &plan);
        scePthreadMutexUnlock(&cluster_mu);
        if (rc == CLUSTER_OK) {
            const char* mname = (plan.mode == CLUSTER_MODE_DISTRIBUTED) ? "distributed" : "local_fallback";
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"plan\",\"mode\":");
            sb_json_str(out, mname, strlen(mname));
            sb_str(out, ",\"node_count\":");
            sb_int(out, (long long)plan.node_count);
            sb_str(out, ",\"total_layers\":");
            sb_int(out, (long long)plan.total_layers);
            sb_str(out, ",\"estimated_sync_ms\":");
            sb_int(out, (long long)plan.estimated_sync_ms);
            sb_str(out, ",\"assignments\":[");
            for (uint32_t i = 0u; i < plan.node_count && i < CLUSTER_MAX_NODES; i++) {
                if (i > 0u) sb_str(out, ",");
                sb_str(out, "{\"node_id\":");
                sb_json_str(out, plan.nodes[i].node_id, strlen(plan.nodes[i].node_id));
                sb_str(out, ",\"start_layer\":");
                sb_int(out, (long long)plan.nodes[i].start_layer);
                sb_str(out, ",\"end_layer\":");
                sb_int(out, (long long)plan.nodes[i].end_layer);
                sb_str(out, ",\"layer_count\":");
                sb_int(out, (long long)plan.nodes[i].layer_count);
                sb_str(out, "}");
            }
            sb_str(out, "]}");
            return;
        }
    } else {
        scePthreadMutexUnlock(&cluster_mu);
        *http_status = 400;
        api_json_error(out, "Unsupported cluster action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == CLUSTER_ERR_NOT_FOUND) ? 404
                 : (rc == CLUSTER_ERR_EXISTS || rc == CLUSTER_ERR_FULL || rc == CLUSTER_ERR_CAPACITY) ? 409 : 400;
    api_json_error(out, cluster_status_str(rc), "invalid_request_error", "cluster_rejected");
}

// ---- Sandboxed Real-Time Game Content Generator (P3-12): CPU-only, under ggen_mu ----
static OrbisPthreadMutex ggen_mu;
static GameGen game_gen;
static int ggen_ready;

static void ggen_config(void) {
    if (scePthreadMutexInit(&ggen_mu, NULL, "garlic_ggen")) return;
    GameGenConfig cfg = {
        .max_tokens_cap = 128u,
        .max_latency_ms = 2500u,
        .max_prompt_bytes = 384u,
    };
    if (ggen_init(&game_gen, &sidecar, &cpu_aud, &cfg) == GGEN_OK) {
        ggen_ready = 1;
        say("game_gen: initialized (cap=%u tok, max_lat=%u ms)",
            (unsigned)cfg.max_tokens_cap, (unsigned)cfg.max_latency_ms);
    }
}

void api_ggen_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!ggen_ready) {
        *http_status = 503;
        api_json_error(out, "GameGen subsystem unavailable.", "server_error", "ggen_unavailable");
        return;
    }
    scePthreadMutexLock(&ggen_mu);
    uint64_t ok = game_gen.total_ok, blk = game_gen.total_blocked;
    uint64_t lat = game_gen.total_latency_abort, serr = game_gen.total_sidecar_err;
    uint32_t mtok = game_gen.cfg.max_tokens_cap, mlat = game_gen.cfg.max_latency_ms;
    scePthreadMutexUnlock(&ggen_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"total_ok\":");
    sb_int(out, (long long)ok);
    sb_str(out, ",\"total_blocked\":");
    sb_int(out, (long long)blk);
    sb_str(out, ",\"total_latency_abort\":");
    sb_int(out, (long long)lat);
    sb_str(out, ",\"total_sidecar_err\":");
    sb_int(out, (long long)serr);
    sb_str(out, ",\"max_tokens_cap\":");
    sb_int(out, (long long)mtok);
    sb_str(out, ",\"max_latency_ms\":");
    sb_int(out, (long long)mlat);
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_ggen_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!ggen_ready) {
        *http_status = 503;
        api_json_error(out, "GameGen subsystem unavailable.", "server_error", "ggen_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "GameGen body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "generate", app_id[64] = "", token[64] = "", principal[64] = "api";
    char kind_s[24] = "npc_dialog", ctx[AUD_MAX_TEXT] = "";
    int n_act = json_get(pool, root, "action");
    if (n_act >= 0) sofa_jstr(pool, n_act, action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "app_id"), app_id, sizeof(app_id));
    sofa_jstr(pool, json_get(pool, root, "token"), token, sizeof(token));
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    int n_kind = json_get(pool, root, "kind");
    if (n_kind >= 0) sofa_jstr(pool, n_kind, kind_s, sizeof(kind_s));
    sofa_jstr(pool, json_get(pool, root, "json_context"), ctx, sizeof(ctx));
    int n_mtok = json_get(pool, root, "max_tokens");
    int n_el = json_get(pool, root, "elapsed_after_ms");
    uint32_t max_tok = (n_mtok >= 0 && pool[n_mtok].type == J_NUM && pool[n_mtok].num > 0) ? (uint32_t)pool[n_mtok].num : 64u;
    uint64_t extra_ms = (n_el >= 0 && pool[n_el].type == J_NUM && pool[n_el].num >= 0) ? (uint64_t)pool[n_el].num : 10u;
    free(pool);

    if (strcmp(action, "generate") != 0) {
        *http_status = 400;
        api_json_error(out, "Unsupported game-gen action (expected 'generate').", "invalid_request_error", "invalid_body");
        return;
    }
    GameGenKind kind = !strcmp(kind_s, "quest_hook") ? GGEN_QUEST_HOOK
                     : !strcmp(kind_s, "lore_entry") ? GGEN_LORE_ENTRY
                     : !strcmp(kind_s, "item_desc")  ? GGEN_ITEM_DESC
                     : !strcmp(kind_s, "npc_dialog") ? GGEN_NPC_DIALOG : (GameGenKind)99;
    if ((int)kind > (int)GGEN_ITEM_DESC) {
        *http_status = 400;
        api_json_error(out, "Unsupported GameGen kind.", "invalid_request_error", "invalid_body");
        return;
    }

    GameGenResponse* resp = malloc(sizeof(GameGenResponse));
    if (!resp) { out->oom = 1; return; }
    memset(resp, 0, sizeof(*resp));
    uint64_t ts = sofa_now_ms();
    GameGenRequest req = {
        .app_id = app_id,
        .token = token,
        .principal = principal,
        .kind = kind,
        .max_tokens = max_tok,
        .json_context = ctx,
        .context_len = strlen(ctx),
    };
    scePthreadMutexLock(&ggen_mu);
    scePthreadMutexLock(&aud_mu);
    scePthreadMutexLock(&sidecar_mu);
    int rc = ggen_generate(&game_gen, &req, ts, ts + extra_ms, resp);
    scePthreadMutexUnlock(&sidecar_mu);
    scePthreadMutexUnlock(&aud_mu);
    scePthreadMutexUnlock(&ggen_mu);

    if (rc == GGEN_OK) {
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"kind\":");
        sb_json_str(out, kind_s, strlen(kind_s));
        sb_str(out, ",\"elapsed_ms\":");
        sb_int(out, (long long)resp->elapsed_ms);
        sb_str(out, ",\"body\":");
        sb_json_str(out, resp->body, resp->body_len);
        sb_str(out, "}");
        free(resp);
        return;
    }
    free(resp);
    *http_status = (rc == GGEN_ERR_AUDIT_BLOCKED || rc == GGEN_ERR_SIDECAR) ? 403
                 : (rc == GGEN_ERR_QUOTA || rc == GGEN_ERR_LATENCY) ? 409 : 400;
    api_json_error(out, ggen_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "ggen_rejected");
}

// ---- Gate-Guarded Gameplay Index (P3-02): CPU-only, under gidx_mu, fail-closed Exp D ----
static OrbisPthreadMutex gidx_mu;
static GameplayIndex gidx_store;
static int gidx_ready;

static void gidx_config(void) {
    if (scePthreadMutexInit(&gidx_mu, NULL, "garlic_gidx")) return;
    if (gidx_init(&gidx_store, 0) == GIDX_OK) {
        gidx_ready = 1;
        say("gameplay_index: initialized (capacity=%u, ExpD_capture_gate=0)", (unsigned)GIDX_MAX_ENTRIES);
    }
}

void api_gidx_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!gidx_ready) {
        *http_status = 503;
        api_json_error(out, "Gameplay index unavailable.", "server_error", "gidx_unavailable");
        return;
    }
    scePthreadMutexLock(&gidx_mu);
    uint32_t cnt = gidx_store.count;
    int cap_ok = gidx_store.capture_route_verified;
    uint64_t nid = gidx_store.next_id;
    scePthreadMutexUnlock(&gidx_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":true,\"count\":");
    sb_int(out, (long long)cnt);
    sb_str(out, ",\"capacity\":");
    sb_int(out, (long long)GIDX_MAX_ENTRIES);
    sb_str(out, ",\"next_id\":");
    sb_int(out, (long long)nid);
    sb_str(out, ",\"capture_route_verified\":");
    sb_str(out, cap_ok ? "true" : "false");
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_gidx_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!gidx_ready) {
        *http_status = 503;
        api_json_error(out, "Gameplay index unavailable.", "server_error", "gidx_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Gameplay body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "", principal[GIDX_MAX_PRINCIPAL] = "api", title_id[GIDX_MAX_TITLE] = "PSAI00001";
    char tag[GIDX_MAX_TAG] = "note", summary[GIDX_MAX_TEXT] = "";
    sofa_jstr(pool, json_get(pool, root, "action"), action, sizeof(action));
    int n_prin = json_get(pool, root, "principal");
    if (n_prin >= 0) sofa_jstr(pool, n_prin, principal, sizeof(principal));
    int n_tit = json_get(pool, root, "title_id");
    if (n_tit >= 0) sofa_jstr(pool, n_tit, title_id, sizeof(title_id));
    int n_tag = json_get(pool, root, "tag");
    if (n_tag >= 0) sofa_jstr(pool, n_tag, tag, sizeof(tag));
    sofa_jstr(pool, json_get(pool, root, "summary"), summary, sizeof(summary));
    int n_priv = json_get(pool, root, "is_private");
    int n_sh = json_get(pool, root, "include_shared");
    int n_id = json_get(pool, root, "id");
    int n_ver = json_get(pool, root, "verified");
    int n_max = json_get(pool, root, "max_hits");
    int is_private = (n_priv >= 0 && pool[n_priv].type == J_BOOL) ? pool[n_priv].b : 1;
    int inc_shared = (n_sh >= 0 && pool[n_sh].type == J_BOOL) ? pool[n_sh].b : 0;
    uint64_t id = (n_id >= 0 && pool[n_id].type == J_NUM && pool[n_id].num > 0) ? (uint64_t)pool[n_id].num : 0u;
    int verified = (n_ver >= 0 && pool[n_ver].type == J_BOOL) ? pool[n_ver].b : 0;
    size_t max_hits = (n_max >= 0 && pool[n_max].type == J_NUM && pool[n_max].num > 0) ? (size_t)pool[n_max].num : 16u;
    if (max_hits > 16u) max_hits = 16u;
    free(pool);

    uint64_t ts = sofa_now_ms();
    int rc = GIDX_ERR_ARG;

    if (!strcmp(action, "record_offline") || !strcmp(action, "ingest_live")) {
        uint64_t out_id = 0u;
        scePthreadMutexLock(&gidx_mu);
        rc = !strcmp(action, "record_offline")
                 ? gidx_record_offline(&gidx_store, principal, title_id, tag, summary, ts, is_private, &out_id)
                 : gidx_ingest_live_capture(&gidx_store, principal, title_id, tag, summary, ts, is_private, &out_id);
        uint32_t cnt = gidx_store.count;
        scePthreadMutexUnlock(&gidx_mu);
        if (rc == GIDX_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":");
            sb_json_str(out, action, strlen(action));
            sb_str(out, ",\"id\":");
            sb_int(out, (long long)out_id);
            sb_str(out, ",\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "query")) {
        GidxEntry* hits = malloc(sizeof(GidxEntry) * 16u);
        if (!hits) { out->oom = 1; return; }
        GidxQuery q = {
            .principal = principal,
            .opt_title_id = (n_tit >= 0 && title_id[0]) ? title_id : NULL,
            .opt_tag = (n_tag >= 0 && tag[0]) ? tag : NULL,
            .opt_text = summary[0] ? summary : NULL,
            .from_ms = 0u,
            .to_ms = 0u,
            .include_shared = inc_shared,
            .max_hits = max_hits,
        };
        size_t n = 0u;
        scePthreadMutexLock(&gidx_mu);
        rc = gidx_query(&gidx_store, &q, hits, &n);
        scePthreadMutexUnlock(&gidx_mu);
        if (rc == GIDX_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"query\",\"count\":");
            sb_int(out, (long long)n);
            sb_str(out, ",\"hits\":[");
            for (size_t i = 0u; i < n; i++) {
                if (i > 0u) sb_str(out, ",");
                sb_str(out, "{\"id\":");
                sb_int(out, (long long)hits[i].id);
                sb_str(out, ",\"title_id\":");
                sb_json_str(out, hits[i].title_id, strlen(hits[i].title_id));
                sb_str(out, ",\"tag\":");
                sb_json_str(out, hits[i].tag, strlen(hits[i].tag));
                sb_str(out, ",\"summary\":");
                sb_json_str(out, hits[i].summary, strlen(hits[i].summary));
                sb_str(out, "}");
            }
            sb_str(out, "]}");
            free(hits);
            return;
        }
        free(hits);
    } else if (!strcmp(action, "delete")) {
        scePthreadMutexLock(&gidx_mu);
        rc = gidx_delete(&gidx_store, principal, id);
        uint32_t cnt = gidx_store.count;
        scePthreadMutexUnlock(&gidx_mu);
        if (rc == GIDX_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"delete\",\"id\":");
            sb_int(out, (long long)id);
            sb_str(out, ",\"count\":");
            sb_int(out, (long long)cnt);
            sb_str(out, "}");
            return;
        }
    } else if (!strcmp(action, "set_capture_verified")) {
        scePthreadMutexLock(&gidx_mu);
        rc = gidx_set_capture_verified(&gidx_store, verified);
        scePthreadMutexUnlock(&gidx_mu);
        if (rc == GIDX_OK) {
            *http_status = 200;
            sb_str(out, "{\"ok\":true,\"action\":\"set_capture_verified\",\"verified\":");
            sb_str(out, verified ? "true" : "false");
            sb_str(out, "}");
            return;
        }
    } else {
        *http_status = 400;
        api_json_error(out, "Unsupported gameplay index action.", "invalid_request_error", "invalid_body");
        return;
    }

    *http_status = (rc == GIDX_ERR_CAPTURE_GATE || rc == GIDX_ERR_AUTH) ? 403
                 : (rc == GIDX_ERR_NOT_FOUND) ? 404
                 : (rc == GIDX_ERR_FULL) ? 409 : 400;
    api_json_error(out, gidx_status_str(rc),
                   *http_status == 403 ? "permission_error" : "invalid_request_error",
                   "gidx_rejected");
}

// ---- Native PS4 Disk-Backed Verified BM25 RAG (lastbook.grag): pure CPU, under drag_mu ----
static OrbisPthreadMutex drag_mu;
static DiskRag g_disk_rag;
static int drag_mu_ready;

static int drag_path_allowed(const char* p) {
    if (!p || !p[0] || strstr(p, "..") != NULL) return 0;
    return strncmp(p, "/data/rag/", 10) == 0 || strncmp(p, "/app0/assets/rag/", 17) == 0;
}

static void drag_config(void) {
    if (scePthreadMutexInit(&drag_mu, NULL, "garlic_drag")) return;
    drag_mu_ready = 1;
    drag_init_struct(&g_disk_rag);
    const char* candidates[2] = {"/data/rag/lastbook.grag", ASSETS "/rag/lastbook.grag"};
    for (int i = 0; i < 2; i++) {
        if (drag_open(&g_disk_rag, candidates[i]) == DRAG_OK) {
            say("disk_rag: loaded %u docs from %s (sha256 %.16s...)",
                (unsigned)g_disk_rag.doc_count, g_disk_rag.path, g_disk_rag.sha256_hex);
            return;
        }
    }
    say("disk_rag: no verified pack loaded at boot");
}

void api_rag_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!drag_mu_ready) {
        *http_status = 503;
        api_json_error(out, "Disk RAG subsystem unavailable.", "server_error", "rag_unavailable");
        return;
    }
    scePthreadMutexLock(&drag_mu);
    int init = g_disk_rag.initialized;
    uint32_t docs = g_disk_rag.doc_count;
    uint64_t bytes = g_disk_rag.total_bytes;
    char path[256], sha[65];
    snprintf(path, sizeof(path), "%s", g_disk_rag.path);
    snprintf(sha, sizeof(sha), "%s", g_disk_rag.sha256_hex);
    scePthreadMutexUnlock(&drag_mu);

    sb_str(out, "{\"ok\":true,\"initialized\":");
    sb_str(out, init ? "true" : "false");
    sb_str(out, ",\"doc_count\":");
    sb_int(out, (long long)docs);
    sb_str(out, ",\"total_bytes\":");
    sb_int(out, (long long)bytes);
    sb_str(out, ",\"path\":");
    sb_json_str(out, path, strlen(path));
    sb_str(out, ",\"sha256\":");
    sb_json_str(out, sha, strlen(sha));
    sb_str(out, "}");
    if (!out->oom) *http_status = 200;
}

void api_rag_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!drag_mu_ready) {
        *http_status = 503;
        api_json_error(out, "Disk RAG subsystem unavailable.", "server_error", "rag_unavailable");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "RAG body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "query", query[512] = "", topic[DRAG_MAX_TOPIC] = "", path[256] = "";
    int n_act = json_get(pool, root, "action");
    if (n_act >= 0) sofa_jstr(pool, n_act, action, sizeof(action));
    sofa_jstr(pool, json_get(pool, root, "query"), query, sizeof(query));
    int n_top = json_get(pool, root, "topic");
    if (n_top >= 0) sofa_jstr(pool, n_top, topic, sizeof(topic));
    sofa_jstr(pool, json_get(pool, root, "path"), path, sizeof(path));
    int n_max = json_get(pool, root, "max_hits");
    size_t max_hits = (n_max >= 0 && pool[n_max].type == J_NUM && pool[n_max].num > 0) ? (size_t)pool[n_max].num : 3u;
    if (max_hits > 8u) max_hits = 8u;
    free(pool);

    if (!strcmp(action, "query")) {
        if (!query[0]) {
            *http_status = 400;
            api_json_error(out, "RAG query must not be empty.", "invalid_request_error", "invalid_body");
            return;
        }
        DragHit* hits = calloc(8u, sizeof(DragHit));
        if (!hits) { out->oom = 1; return; }
        size_t n = 0u;
        scePthreadMutexLock(&drag_mu);
        int rc = drag_query(&g_disk_rag, query, (n_top >= 0 && topic[0]) ? topic : NULL, hits, max_hits, &n);
        scePthreadMutexUnlock(&drag_mu);
        if (rc != DRAG_OK) {
            free(hits);
            *http_status = (rc == DRAG_ERR_NOT_OPEN) ? 503 : 400;
            api_json_error(out, drag_status_str(rc),
                           *http_status == 503 ? "server_error" : "invalid_request_error",
                           "rag_rejected");
            return;
        }
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"action\":\"query\",\"count\":");
        sb_int(out, (long long)n);
        sb_str(out, ",\"hits\":[");
        for (size_t i = 0u; i < n; i++) {
            if (i > 0u) sb_str(out, ",");
            sb_str(out, "{\"id\":");
            sb_json_str(out, hits[i].id, strlen(hits[i].id));
            sb_str(out, ",\"topic\":");
            sb_json_str(out, hits[i].topic, strlen(hits[i].topic));
            sb_str(out, ",\"title\":");
            sb_json_str(out, hits[i].title, strlen(hits[i].title));
            sb_str(out, ",\"score_x1000\":");
            sb_int(out, (long long)hits[i].score_x1000);
            sb_str(out, ",\"text\":");
            sb_json_str(out, hits[i].text, strlen(hits[i].text));
            sb_str(out, "}");
        }
        sb_str(out, "]}");
        free(hits);
        return;
    } else if (!strcmp(action, "reload")) {
        const char* target = path[0] ? path : ASSETS "/rag/lastbook.grag";
        if (!drag_path_allowed(target)) {
            *http_status = 403;
            api_json_error(out, "RAG pack path outside allowed directories.", "permission_error", "rag_path_forbidden");
            return;
        }
        DiskRag next_dr;
        drag_init_struct(&next_dr);
        int rc = drag_open(&next_dr, target);
        if (rc != DRAG_OK) {
            *http_status = (rc == DRAG_ERR_IO) ? 404 : 400;
            api_json_error(out, drag_status_str(rc), "invalid_request_error", "rag_reload_failed");
            return;
        }
        scePthreadMutexLock(&drag_mu);
        drag_close(&g_disk_rag);
        g_disk_rag = next_dr;
        uint32_t docs = g_disk_rag.doc_count;
        char rpath[256], sha[65];
        snprintf(rpath, sizeof(rpath), "%s", g_disk_rag.path);
        snprintf(sha, sizeof(sha), "%s", g_disk_rag.sha256_hex);
        scePthreadMutexUnlock(&drag_mu);
        *http_status = 200;
        sb_str(out, "{\"ok\":true,\"action\":\"reload\",\"doc_count\":");
        sb_int(out, (long long)docs);
        sb_str(out, ",\"path\":");
        sb_json_str(out, rpath, strlen(rpath));
        sb_str(out, ",\"sha256\":");
        sb_json_str(out, sha, strlen(sha));
        sb_str(out, "}");
        return;
    }
    *http_status = 400;
    api_json_error(out, "Unsupported RAG action (expected 'query' or 'reload').", "invalid_request_error", "invalid_body");
}

// the registry mutates only on the main loop; lora_mu keeps the server thread's GET /v1/lora out of the mutating
// sections (api_run.inc below). The host test has no threads at all, so it gets no-ops.
#define LORA_LOCK() scePthreadMutexLock(&lora_mu)
#define LORA_UNLOCK() scePthreadMutexUnlock(&lora_mu)

// ---- Garlic Expert Library & Quantization Budget IPC (Phase 3/4, PR-32): pure CPU, never blocks GPU ----
#define EXPERTS_CATALOG_FILE "/data/garlic_experts.json"
static ExpertCatalog g_experts;
static int g_experts_ready;
static uint32_t g_experts_rejected;

static int experts_load_file_into(ExpertCatalog* dst, const LoraModelInfo* mi, uint64_t budget, int* out_present,
                                      uint32_t* out_loaded, uint32_t* out_rejected) {
    *out_present = 0;
    *out_loaded = 0u;
    *out_rejected = 0u;
    if (expert_catalog_init(dst, mi, budget) != ECAT_OK) return -3;
    size_t n = 0;
    char* txt = (char*)read_all(EXPERTS_CATALOG_FILE, &n);
    if (!txt || !n) {
        free(txt);
        return 0;
    }
    *out_present = 1;
    JNode* pool = malloc(sizeof(JNode) * 2048u);
    if (!pool) {
        free(txt);
        return -2;
    }
    int parse_rc = expert_catalog_load_json(dst, txt, n, pool, 2048, out_loaded, out_rejected);
    free(pool);
    free(txt);
    return parse_rc == ECAT_OK ? 0 : -1;
}

static void experts_config(void) {
    LoraModelInfo mi;
    lora_model_info(&mi);
    uint64_t budget = lora_reg.budget ? (uint64_t)lora_reg.budget
                    : lora_reg.policy_budget ? (uint64_t)lora_reg.policy_budget
                    : ((uint64_t)LORA_DEFAULT_MIB << 20);
    int present = 0;
    uint32_t loaded = 0u, rejected = 0u;
    int rc = experts_load_file_into(&g_experts, &mi, budget, &present, &loaded, &rejected);
    if (rc == -3) {
        say("experts: catalog init failed");
        return;
    }
    g_experts_ready = 1;
    g_experts_rejected = rejected;
    if (!present) {
        say("experts: no %s (empty catalog)", EXPERTS_CATALOG_FILE);
        return;
    }
    if (rc == -1) say("experts: invalid JSON catalog in %s", EXPERTS_CATALOG_FILE);
    say("experts: catalog ready (%u loaded, %u rejected)", (unsigned)loaded, (unsigned)rejected);
}

static void sync_experts_with_lora_locked(void) {
    for (uint32_t i = 0u; i < g_experts.count; i++) {
        ExpertEntry* e = &g_experts.entries[i];
        int res = 0;
        int is_active = 0;
        for (int j = 0; j < lora_reg.n; j++) {
            const LoraEntry* le = &lora_reg.entry[j];
            if ((le->state == LORA_READY || le->state == LORA_ACTIVE) &&
                strcmp(le->manifest.name, e->name) == 0) {
                res = 1;
                if (lora_reg.active == le || le->state == LORA_ACTIVE) is_active = 1;
                break;
            }
        }
        if (res != e->resident || (res && is_active)) {
            expert_catalog_mark_used(&g_experts, e->name, res);
        }
    }
}

void api_experts_json(Sb* out) {
    if (!out) return;
    if (!g_experts_ready) {
        sb_str(out, "{\"error\":\"experts catalog uninitialized\"}");
        return;
    }
    QbConfig qcfg;
    QbPlan qplan;
#ifdef GARLIC_4B
    qb_default_4b(&qcfg);
#else
    qb_default_9b_149(&qcfg);
#endif
    LORA_LOCK();
    sync_experts_with_lora_locked();
    qcfg.lora_arena_bytes = g_experts.arena_budget;
    int qb_rc = qb_plan(&qcfg, &qplan);
    sb_str(out, "{\"catalog\":");
    expert_catalog_json(&g_experts, out);
    char qbuf[320];
    snprintf(qbuf, sizeof(qbuf),
             ",\"rejected_on_load\":%u,\"quant_budget\":{\"status\":\"%s\",\"fits_budget\":%s,"
             "\"direct_limit_mib\":%llu,\"direct_used_mib\":%llu,\"headroom_mib\":%llu,"
             "\"lora_arena_mib\":%llu,\"q3s_layer_count\":%u,\"perf_benchmark_pending\":%s}}",
             (unsigned)g_experts_rejected, qb_status_str(qb_rc), qplan.fits_budget ? "true" : "false",
             (unsigned long long)(qplan.direct_limit_bytes >> 20),
             (unsigned long long)(qplan.direct_used_bytes >> 20),
             (unsigned long long)(qplan.headroom_bytes >> 20),
             (unsigned long long)(qplan.lora_arena_bytes >> 20),
             (unsigned)qplan.q3s_layer_count, qplan.perf_benchmark_pending ? "true" : "false");
    sb_str(out, qbuf);
    LORA_UNLOCK();
}

void api_experts_route(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!g_experts_ready) {
        api_json_error(out, "Experts catalog uninitialized.", "server_error", "experts_uninitialized");
        return;
    }
    JNode pool[64];
    int root = json_parse(body ? body : "", body_len, pool, 64);
    if (root < 0 || pool[root].type != J_OBJ) {
        *http_status = 400;
        api_json_error(out, "Route body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char domain[EXPERT_DOMAIN_MAX] = "";
    int dnode = json_get(pool, root, "domain");
    if (dnode >= 0) {
        if (pool[dnode].type != J_STR || pool[dnode].slen == 0u || pool[dnode].slen >= sizeof(domain) ||
            memchr(pool[dnode].s, '\\', pool[dnode].slen) != NULL) {
            *http_status = 400;
            api_json_error(out, "Invalid domain filter.", "invalid_request_error", "invalid_body");
            return;
        }
        memcpy(domain, pool[dnode].s, pool[dnode].slen);
        domain[pool[dnode].slen] = '\0';
    }
    int req_hw = 0;
    int hnode = json_get(pool, root, "require_hw_validated");
    if (hnode >= 0) {
        if (pool[hnode].type == J_BOOL) req_hw = pool[hnode].b ? 1 : 0;
        else if (pool[hnode].type == J_NUM && (pool[hnode].num == 0.0 || pool[hnode].num == 1.0)) req_hw = (int)pool[hnode].num;
        else {
            *http_status = 400;
            api_json_error(out, "Invalid require_hw_validated flag.", "invalid_request_error", "invalid_body");
            return;
        }
    }
    int32_t min_qbps = -1000000;
    int qnode = json_get(pool, root, "min_quality_delta_bps");
    if (qnode >= 0) {
        if (pool[qnode].type != J_NUM || !(pool[qnode].num >= -1000000.0 && pool[qnode].num <= 1000000.0) ||
            (double)(int32_t)pool[qnode].num != pool[qnode].num) {
            *http_status = 400;
            api_json_error(out, "Invalid min_quality_delta_bps.", "invalid_request_error", "invalid_body");
            return;
        }
        min_qbps = (int32_t)pool[qnode].num;
    }
    uint64_t max_arena = 0u;
    int anode = json_get(pool, root, "max_arena_bytes");
    if (anode >= 0) {
        if (pool[anode].type != J_NUM || !(pool[anode].num >= 0.0 && pool[anode].num <= 9007199254740991.0) ||
            (double)(uint64_t)pool[anode].num != pool[anode].num) {
            *http_status = 400;
            api_json_error(out, "Invalid max_arena_bytes.", "invalid_request_error", "invalid_body");
            return;
        }
        max_arena = (uint64_t)pool[anode].num;
    }

    LORA_LOCK();
    sync_experts_with_lora_locked();
    uint32_t best_idx = 0u;
    int sel_rc = expert_catalog_select(&g_experts, domain, req_hw, min_qbps, max_arena, &best_idx);
    if (sel_rc == ECAT_ERR_NOT_FOUND) {
        LORA_UNLOCK();
        *http_status = 404;
        api_json_error(out, "No matching expert satisfies routing constraints.", "invalid_request_error", "expert_not_found");
        return;
    }
    if (sel_rc != ECAT_OK) {
        LORA_UNLOCK();
        *http_status = 400;
        api_json_error(out, "Expert selection failed.", "invalid_request_error", expert_catalog_status_str(sel_rc));
        return;
    }
    const ExpertEntry* best = &g_experts.entries[best_idx];
    uint32_t evict[EXPERT_CATALOG_MAX];
    uint32_t nevict = 0u;
    uint64_t after_bytes = 0u;
    int plan_rc = expert_catalog_plan_swap(&g_experts, best->name, evict, &nevict, &after_bytes);
    if (plan_rc != ECAT_OK) {
        LORA_UNLOCK();
        *http_status = 409;
        api_json_error(out, "Expert exceeds arena budget.", "invalid_request_error", expert_catalog_status_str(plan_rc));
        return;
    }
    sb_str(out, "{\"ok\":true,\"selected\":");
    sb_json_str(out, best->name, strlen(best->name));
    sb_str(out, ",\"domain\":");
    sb_json_str(out, best->domain, strlen(best->domain));
    sb_str(out, ",\"already_resident\":");
    sb_str(out, best->resident ? "true" : "false");
    sb_str(out, ",\"arena_bytes\":");
    sb_int(out, (long long)best->arena_bytes);
    sb_str(out, ",\"quality_delta_bps\":");
    sb_int(out, (long long)best->quality_delta_bps);
    sb_str(out, ",\"hw_validated\":");
    sb_str(out, best->hw_validated ? "true" : "false");
    sb_str(out, ",\"evict\":[");
    for (uint32_t i = 0u; i < nevict; i++) {
        const char* ename = g_experts.entries[evict[i]].name;
        if (i > 0u) sb_str(out, ",");
        sb_json_str(out, ename, strlen(ename));
    }
    sb_str(out, "],\"resident_after_bytes\":");
    sb_int(out, (long long)after_bytes);
    sb_str(out, "}");
    LORA_UNLOCK();
    *http_status = 200;
}

void api_experts_reload(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    ExpertCatalog* next_cat = calloc(1, sizeof(*next_cat));
    if (!next_cat) {
        api_json_error(out, "Out of memory.", "server_error", "out_of_memory");
        return;
    }
    LoraModelInfo mi;
    lora_model_info(&mi);
    LORA_LOCK();
    uint64_t budget = lora_reg.budget ? (uint64_t)lora_reg.budget
                    : lora_reg.policy_budget ? (uint64_t)lora_reg.policy_budget
                    : ((uint64_t)LORA_DEFAULT_MIB << 20);
    LORA_UNLOCK();
    int present = 0;
    uint32_t loaded = 0u, rejected = 0u;
    int rc = experts_load_file_into(next_cat, &mi, budget, &present, &loaded, &rejected);
    if (rc == -2 || rc == -3) {
        free(next_cat);
        api_json_error(out, rc == -2 ? "Out of memory." : "Experts catalog init failed.", "server_error",
                       rc == -2 ? "out_of_memory" : "experts_init_failed");
        return;
    }
    if (rc == -1) {
        free(next_cat);
        *http_status = 400;
        api_json_error(out, "Invalid JSON in /data/garlic_experts.json; previous catalog preserved.",
                       "invalid_request_error", "invalid_experts_catalog");
        return;
    }
    LORA_LOCK();
    g_experts = *next_cat;
    free(next_cat);
    g_experts_rejected = rejected;
    g_experts_ready = 1;
    sync_experts_with_lora_locked();
    char hdr[192];
    snprintf(hdr, sizeof(hdr),
             "{\"ok\":true,\"source\":\"%s\",\"file_present\":%s,\"loaded\":%u,\"rejected\":%u,\"catalog\":",
             EXPERTS_CATALOG_FILE, present ? "true" : "false", (unsigned)loaded, (unsigned)rejected);
    sb_str(out, hdr);
    expert_catalog_json(&g_experts, out);
    sb_str(out, "}");
    LORA_UNLOCK();
    *http_status = 200;
}

static int api_lora_spec_default_enabled(void) {
    size_t n = 0;
    char* txt = (char*)read_all("/data/garlic_lora_spec.txt", &n);
    int off = txt && n > 0 && txt[0] == '0';
    free(txt);
    return !off;
}

#define API_FILTER_TOOLS(calls, nc, denied_ptr) fw_filter_tool_calls(&firewall, "api", (calls), (nc), (denied_ptr))
#include "api_run.inc"   // the OpenAI-compatible API's jobs on the model (api.c serves the requests)

static void kv_fs_probe_config(void) {
    FILE* flag = fopen("/data/garlic_kv_fs_probe.txt", "rb");
    int enabled, mode, read_error, close_error;
    KvFsPosix ctx;
    KvFsProbeOps ops;
    KvFsProbeReport report;
    char json[512];
    if (!flag) return;
    // exact opt-in, before GPU/device work; never probe the live KV namespace.
    mode = fgetc(flag);
    enabled = (mode == '1' || mode == '2') && fgetc(flag) == EOF;
    read_error = ferror(flag);
    close_error = fclose(flag);
    if (!enabled || read_error || close_error) {
        say("kv fs probe: invalid/unreadable opt-in; skipped");
        return;
    }
    if (kv_fs_posix_init(&ctx, "/data/garlic-kv-fs-probe", &ops)) return;
    kv_fs_probe_run(&ops, &report);
    if (kv_fs_probe_json(&report, json, sizeof(json)) >= 0)
        say("kv fs probe: %s", json);
    if (mode == '2' && report.io_passed) {
        KvFsObserverReport control, observation;
        char observation_json[768];
        kv_fs_observer_run("/data/garlic-kv-fs-observer-control", 2, 1, &control);
        if (kv_fs_observer_json(&control, observation_json, sizeof(observation_json)) >= 0)
            say("kv fs observation control: %s", observation_json);
        // A reader that did not detect the deliberately missing pointer cannot
        // support a passing observation of the real replacement operation.
        if (!control.error_code && !control.cleanup_error && control.missing && control.replacements == 2) {
            kv_fs_observer_run("/data/garlic-kv-fs-observer", KV_FS_OBSERVER_ROUNDS, 0, &observation);
            if (kv_fs_observer_json(&observation, observation_json, sizeof(observation_json)) >= 0)
                say("kv fs observation: %s", observation_json);
        }
    }
}

static void kv_fs_recovery_config(void) {
    FILE* flag=fopen("/data/garlic_kv_recovery.txt","rb");
    char bytes[36],id[33],json[768];KvFsRecoveryReport report;
    if (!flag) return;
    size_t size=fread(bytes,1,sizeof(bytes),flag);
    int bad=ferror(flag),closed=fclose(flag);
    // P/V + 32 lower-case hex digits + boundary 1..4 + schema byte 1.
    // A single boundary per boot avoids later probe writes washing it out.
    if (size!=35 || bad || closed || (bytes[0]!='P' && bytes[0]!='V') ||
        bytes[33]<'1' || bytes[33]>'4' || bytes[34]!='1') {
        say("kv fs recovery: skipped invalid opt-in");return;
    }
    memcpy(id,bytes+1,32);id[32]=0;
    if (!kv_fs_recovery_id(id)) { say("kv fs recovery: skipped invalid run id");return; }
    kv_fs_recovery_native("/data",id,(unsigned)(bytes[33]-'0'),bytes[0]=='V',&report);
    if (kv_fs_recovery_json(&report,json,sizeof(json))>=0) say("kv fs recovery: %s",json);
}

// Enable Newlib/FreeBSD libc malloc/FILE spin locks before spawning scePthreadCreate threads.
extern struct { int can_do_threads, threaded, secure; volatile int threads_minus_1; } __libc;

int main(void) {
    __libc.threads_minus_1 = 1;
    if (rename(LOG_FILE, LOG_PREV)) unlink(LOG_FILE);   // the last log of this app is kept, as LOG_PREV
    say("starting");
    boot_report();
    kv_fs_probe_config();
    kv_fs_recovery_config();
    scePthreadMutexInit(&tel_mu, NULL, "garlic_tel");
    telemetry_set_clock(&api_tel, now);   // (now(): the TSC in seconds, the same clock the requests are timed with)
    telemetry_set_lock(&api_tel, tel_lock, tel_unlock, NULL);
    fw_config();
    sidecar_config();
    sofa_config();
    sched_config();
    aud_config();
    mem_config();
    worm_config();
    thermal_config();
    tool_config();
    ds4_config();
    router_config();
    tt_config();
    duplex_config();
    moe_config();
    cluster_config();
    ggen_config();
    gidx_config();
    drag_config();
    sceSysmoduleLoadModule(ORBIS_SYSMODULE_IME_DIALOG);
    sceCommonDialogInitialize();
    int user_init_rc=sceUserServiceInitialize(NULL);
    user_id=-1;
    int user_initial_rc=sceUserServiceGetInitialUser(&user_id);
    int user_foreground_rc=0, user_list_rc=0;
    if(user_initial_rc || user_id<=0 || user_id==255) {
        user_id=-1;
        user_foreground_rc=sceUserServiceGetForegroundUser(&user_id);
        if(user_foreground_rc || user_id<=0 || user_id==255) {
            OrbisUserServiceLoginUserIdList users={{-1,-1,-1,-1}};
            user_list_rc=sceUserServiceGetLoginUserIdList(&users);
            int unique=-1, count=0;
            if(!user_list_rc) for(int i=0;i<4;i++) {
                int candidate=users.userId[i];
                if(candidate>0 && candidate!=255 && candidate!=unique) {unique=candidate;count++;}
            }
            user_id=count==1?unique:-1;
        }
    }
    say("user service: init 0x%x initial 0x%x foreground 0x%x list 0x%x selected %d",
        user_init_rc,user_initial_rc,user_foreground_rc,user_list_rc,user_id);
    if(user_id<=0 || user_id==255) {
        // A remotely launched app can lack a user context. Do not trap the owner
        // in a fatal screen with no usable controller or initialize devices as -1.
        say("fatal: no valid active user; returning before device/GPU initialization");
        return 1;
    }
    input_usb_init(user_id);
    native_ready=1;
    scePadInit();
    g_pad = scePadOpen(user_id, 0, 0, NULL);
    int lang = 1;
    sceSystemServiceParamGetInt(ORBIS_SYSTEM_SERVICE_PARAM_ID_LANG, &lang);
    ui_lang = lang_from_system(lang);
    say("user %d, pad %d, system language %d -> ui %d", user_id, g_pad, lang, ui_lang);
    int vr = video_init();
    if (vr) {
        say("video init failed: %d", vr);
        for (;;) sceKernelUsleep(1000000);
    }
    if (ui_init(ASSETS)) {
        say("ui assets missing: %s", ui_error);
        for (;;) sceKernelUsleep(1000000);
    }
    sceSystemServiceHideSplashScreen();   // the system shows pic1.png until the app says it is drawing
    say("video and fonts ready");
    loading((void*)tr(S_PREPARING), 0.0f, NULL);
    size_t tsize;
    uint8_t* tdata = read_all(ASSETS "/tokenizer.bin", &tsize);
    if (!tdata || tok_load(&tok, tdata, tsize)) show_error("tokenizer.bin");
    say("tokenizer: %u tokens", tok.n_vocab);
    eng_margin_mb = 64 - ui_screen_pool_mb();   // (the screen block came out of the system's 64 MiB)
    const char* eng_assets = ASSETS;
    if (engine_init(&eng, eng_assets, loading, (void*)tr(S_LOADING_MODEL))) show_error(eng.error);
    say("language model ready; GPU memory used %u of %u MiB; context cache %s, %u tokens (%u while voice mode "
        "borrows %u MiB)", (unsigned)(eng.next >> 20), (unsigned)(eng.mem_size >> 20),
        eng.tq ? "TurboQuant 4-bit" : "fp16 k + int8 v", eng.max_seq, eng.lend_ctx, (unsigned)(eng.kv_split >> 20));
    if (t3_init(&eng, ASSETS) == 0) {   // text to speech, first half (Chatterbox T3)
        say("T3 ready; GPU memory used %u of %u MiB", (unsigned)(eng.next >> 20), (unsigned)(eng.mem_size >> 20));
    } else {
        say("T3 not loaded: %s", eng.error);
    }
    if (eng.gpu_pending) show_error(eng.error);   // (belt: t3_init reports an unresolved tune itself now -- the flag
                                                  //  here means it was set elsewhere; no further engine work runs)
    loading((void*)tr(S_LOADING_VOICE), 0.99f, NULL);
    if (asr_init(&eng, ASSETS) == 0)
        say("speech to text ready: up to %u s of audio", eng.asr.max_frames * 8 / 100);
    else
        say("speech to text not available (missing or no GPU memory left)");
    if (eng.gpu_pending) show_error(eng.error);   // (as before: the inits are optional, an unresolved submission is not)
    size_t flex0 = 0;   // system memory left (the 9B's dictation weights live there; Python borrows them)
    ((int32_t(*)(size_t*))sceKernelAvailableFlexibleMemorySize)(&flex0);
    say("GPU memory used: %u of %u MiB; system RAM free: %u MiB", (unsigned)(eng.next >> 20),
        (unsigned)(eng.mem_size >> 20), (unsigned)(flex0 >> 20));
#ifdef GARLIC_SPEC
    if (spec_init(&eng, eng_assets) == 0) spec_lend();   // (before the start-up tests: they use it)
    else say("spec: no MTP head (mtp.idx, the q4s model or a kernel missing)");
#endif
    lora_config();   // (outside GARLIC_SPEC: the 4B stages adapters too, and after every Garlic consumer)
    experts_config();
    kv_split_test();
    tts_boot();
    size_t flex1 = 0;
    ((int32_t(*)(size_t*))sceKernelAvailableFlexibleMemorySize)(&flex1);
    say("voice %s; system RAM free: %u MiB", tts_ready ? "ready" : "not available", (unsigned)(flex1 >> 20));
    view.temperature = 0.7f;
    think_config();
    api_set_model(MODEL_NAME);
    api_config();   // the OpenAI-compatible API (api.h), if it was left on; its jobs run in the loop below

    uint32_t prev = 0;
    int scroll_held = 0;
    for (;;) {
        ApiJob* api_job_now = !generating && !in_voice_mode ? api_take() : NULL;
        if (api_job_now) {   // an API request: the model answers it now, the chat waits
            api_job(api_job_now);
            api_done(api_job_now);
            prev = read_buttons();   // (a button still held from the wait is not a new press)
        }
        uint32_t buttons = read_buttons();
        uint32_t pressed = buttons & ~prev;
        prev = buttons;
        static char native_text[2048];
        native_text[0]=0;
        if(!generating) {
            for(unsigned i=0;i<native_frame.n;i++) {
                char text[5];
                input_usb_set_layout(kb.layout);
            if(input_usb_text(&native_frame.keys[i],text)) kb_append(native_text,sizeof(native_text),text);
            }
            // Footer geometry belongs to the last frame; main owns drawing only while not generating.
            if(native_frame.left_pressed) {
                int hit=ui_footer_hit(native_frame.x,native_frame.y);
                if(hit==BTN_CROSS) pressed|=ORBIS_PAD_BUTTON_CROSS;
                if(hit==BTN_TRIANGLE) pressed|=ORBIS_PAD_BUTTON_TRIANGLE;
                if(hit==BTN_R3) pressed|=ORBIS_PAD_BUTTON_R3;
            }
        }
        if(native_frame.wheel) {
            int scroll=view.scroll+native_frame.wheel*80;
            view.scroll=scroll>0?scroll:0;
        }
        if (generating) {
            if (pressed & ORBIS_PAD_BUTTON_CIRCLE) finish_turn(0);
            else generate_one();
        } else if (pressed&PAD_KEYBOARD_HELP) {
            keyboard_controls();prev=read_buttons();
        } else if (native_text[0] || (pressed & (ORBIS_PAD_BUTTON_CROSS | ORBIS_PAD_BUTTON_OPTIONS))) {
            static char text[2048];
            int cross = (pressed & ORBIS_PAD_BUTTON_CROSS) != 0;
            int accepted;
            if(native_text[0]) {
                snprintf(text,sizeof(text),"%s",native_text);
                accepted=keyboard(text,1500,1);
            } else accepted=cross?keyboard(text,1500,0):ask_user(text,sizeof(text));
            if (accepted) {
                say("user wrote %d bytes", (int)strlen(text));
                start_turn(text);
            }
            prev = read_buttons();
        } else if (pressed & ORBIS_PAD_BUTTON_L1) {
            voice_mode();
            prev = read_buttons();
        } else if ((pressed & ORBIS_PAD_BUTTON_R1) && code_msg() >= 0) {
            run_python();
            prev = read_buttons();
        } else if (pressed & ORBIS_PAD_BUTTON_SQUARE) {
            push_to_talk();
            prev = read_buttons();
        } else if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) {
            msgs_clear();
            pos = 0;
            need_close = 0;
            view.scroll = 0;
        }
        else if (pressed & (ORBIS_PAD_BUTTON_R3 | ORBIS_PAD_BUTTON_TOUCH_PAD)) think_toggle();
        else if ((pressed & ORBIS_PAD_BUTTON_L3) && !(buttons & PAD_DIRS)) api_toggle();   // (not while scrolling)
        if (!generating && !(buttons & (ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN))) hist_ahead(8);
        if (!generating && inj_ask_ready) {   // (test aid: "ask" in /data/garlic_keys.txt)
            say("user wrote %d bytes (test file)", (int)strlen(inj_ask));
            start_turn(inj_ask);
            inj_ask_ready = 0;
        }
        if (pressed & ORBIS_PAD_BUTTON_L2) view.temperature = view.temperature > 0.05f ? view.temperature - 0.1f : 0.0f;
        if (pressed & ORBIS_PAD_BUTTON_R2) view.temperature = view.temperature < 1.45f ? view.temperature + 0.1f : 1.5f;
        int up = (buttons & ORBIS_PAD_BUTTON_UP) != 0, down = (buttons & ORBIS_PAD_BUTTON_DOWN) != 0;
        scroll_held = up || down ? scroll_held + 1 : 0;
        int step = 14 + (scroll_held > 40 ? 40 : scroll_held);   // speeds up while held
        if (up) view.scroll += step;
        if (down) view.scroll = view.scroll > step ? view.scroll - step : 0;
        show_chat();
    }
}
