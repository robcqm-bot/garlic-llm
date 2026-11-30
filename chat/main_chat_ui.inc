// ---- conversation --------------------------------------------------------------------------------------------
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).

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

