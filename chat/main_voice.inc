// ---- voice mode: hold Square, talk, Garlic answers; only its words are on screen -----------------------------------
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).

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


