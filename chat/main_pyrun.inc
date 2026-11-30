// ---- push to talk: hold Square on the chat screen, then confirm --------------------------------------------------
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).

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

