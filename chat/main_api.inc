// ---- the OpenAI-compatible API on the chat screen (api.c serves it, api_run.inc answers its requests) -------------
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
// Off until L3 turns it on, and off again; API_FILE keeps the choice for the next start. While it is on the header
// shows where it listens. While the model answers a request the conversation gives way to a note, the header shows
// the speed and Circle stops the reply, as in the chat; with the stick pushed (scrolling) L3 does nothing.

#define API_FILE "/data/garlic_api.txt"   // "1": the API is on when the app starts

// Shared by the API glue of every P2/P3 section below (core and experimental alike) -- named
// after Sofa Mode, the first section to need them, not because they are sofa-specific. Kept
// here (core, never gated by GARLIC_EXPERIMENTAL_*) so disabling any one experimental section
// never breaks another section's build.
static uint64_t sofa_now_ms(void) {
    return (uint64_t)(now() * 1000.0);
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

