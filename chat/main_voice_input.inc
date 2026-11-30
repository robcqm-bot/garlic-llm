// ---- microphone (sceAudioIn) -------------------------------------------------------------------------------------
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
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

