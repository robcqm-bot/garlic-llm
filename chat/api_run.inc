// OpenAI-compatible API jobs (api.c queues them; included in main.c, so it sees the engine and the conversation).
// A job runs on the model between the chat's turns: the request's messages are the whole conversation, so the
// conversation on screen is cleared, and the reply is written to the connection (whole, or as server-sent events).
// The reply is generated as the chat generates its own: several tokens per step with the MTP head where the app has
// it (GARLIC_SPEC), and Circle on the controller stops it. What the screen shows meanwhile is main.c's part
// (api_chat_begin / _reply / _step / _end).

#ifdef GARLIC_EXPERIMENTAL_LOOP
#include "loop_layers.h"   // P3-13: the "loop" field of a chat request
#endif

#define API_MAX_IDS 16384
static uint32_t api_ids[API_MAX_IDS];   // the prompt of a job (byte-level tokens: at most one per byte of text)
#define API_MAX_TEXT 15000        // bytes of message text a request may carry (the prompt must fit api_ids)

// Figures of the requests so far (P0-01): they go into api_tel (declared by the context around this include, as
// eng and the rest are; telemetry.h comes with it), which GET /v1/stats serves and the log gets as one JSON line
// per request. Nothing here is console-bound: the test gives api_tel a plain one of its own.

// The staged adapters (lora.h, main.c's lora_reg/lora_mu, PR-04): a generation runs with whatever adapter was
// active when it began, to its very end. The locking is context-provided (real mutexes on the console, no-ops in
// the host test, which has no threads).
#ifndef LORA_LOCK
#define LORA_LOCK() ((void)0)
#define LORA_UNLOCK() ((void)0)
#endif
#ifndef API_FILTER_TOOLS
#define API_FILTER_TOOLS(calls, nc, denied_ptr) (*(denied_ptr) = 0, (nc))
#endif

static uint32_t api_live_ids[API_MAX_IDS];
static int api_live_len;
static const void* api_live_lora;
static uint32_t api_live_epoch;   // eng.epoch right after this module's last engine call: any other use of eng since makes the cached ids stale
static ApiPromptCache api_prompt_cache;
static int api_prompt_cache_ready;

static void api_live_invalidate(void) {
    api_live_len = 0;
    api_live_lora = NULL;
}

// How many bytes at the start of p (n) are whole UTF-8 characters (the rest waits for the next token).
static size_t api_utf8_whole(const uint8_t* p, size_t n) {
    size_t i = n;
    for (int back = 1; back <= 4 && i > 0; back++) {
        i--;
        uint8_t c = p[i];
        if ((c & 0xC0) == 0x80) continue;   // a continuation byte: keep looking for its lead byte
        size_t need = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        return back < (int)need ? i : n;
    }
    return n;
}

enum { API_EVENT_OOM = -2 };
// Validate the whole JSON before writing a prefix. Framing itself needs no heap.
// -2: local construction failure; -1: transport failure; 0: complete event.
static int api_send_event(int fd, const Sb* json) {
    if (json->oom || !json->p) return API_EVENT_OOM;
    return api_send_sse(fd, json->p, json->n);
}

// Builds the prompt: each message as <|im_start|>role\ncontent<|im_end|>\n, then the assistant's turn with the empty
// thought block (as the chat does, enable_thinking=false). Returns the number of ids, -1 if the text or the ids do
// not fit, or -2 if a message's text could not be completed (the caller answers 500, never a shortened prompt).
static int api_ids_put(int* n, uint32_t id) {
    if (*n >= API_MAX_IDS) return -1;
    api_ids[(*n)++] = id;
    return 0;
}
// tok_encode stops at the cap: a full buffer is a truncated prompt, not a shorter valid one.
static int api_ids_text(int* n, const char* text) {
    *n = encode_into(api_ids, *n, API_MAX_IDS, text);
    return *n >= API_MAX_IDS;
}
static int api_prompt(const JNode* pool, const ChatRequest* cr) {
    int n = 0;
    size_t total = 0;
    Sb tools_sb;
    sb_init(&tools_sb);
    if (api_tools_prompt_sb(pool, cr, &tools_sb) || tools_sb.oom) {
        sb_free(&tools_sb);
        return -2;
    }
    total += tools_sb.n;
    if (total > API_MAX_TEXT) {
        sb_free(&tools_sb);
        return -1;
    }
    int tools_pending = (tools_sb.p && tools_sb.n > 0);
    int first_msg = 1;
    for (int m = pool[cr->messages].first; m >= 0; m = pool[m].next) {
        Sb content;
        sb_init(&content);
        char role[16] = "user";
        int ok = api_message(pool, m, role, sizeof(role), &content) == 0;
        if (ok) total += content.n;
        if (content.oom) {   // (a failed growth leaves a partial text: never build a prompt with it)
            sb_free(&content);
            sb_free(&tools_sb);
            return -2;
        }
        if (!ok || total > API_MAX_TEXT) {
            sb_free(&content);
            sb_free(&tools_sb);
            return -1;
        }
        if (strcmp(role, "system") && strcmp(role, "assistant") && strcmp(role, "user") && strcmp(role, "tool"))
            strcpy(role, "user");
        int is_tool_msg = !strcmp(role, "tool");
        if (tools_pending && first_msg && strcmp(role, "system") != 0) {
            if (api_ids_put(&n, IM_START) || api_ids_text(&n, "system\n") || api_ids_text(&n, tools_sb.p) ||
                api_ids_put(&n, IM_END) || api_ids_text(&n, "\n")) {
                sb_free(&content);
                sb_free(&tools_sb);
                return -1;
            }
            tools_pending = 0;
        }
        int merge_tools = (tools_pending && first_msg && !strcmp(role, "system"));
        if (merge_tools) tools_pending = 0;
        first_msg = 0;
        const char* wire_role = (eng.qwen35 && is_tool_msg) ? "user" : role;
        int add_empty_think = (eng.qwen35 && !strcmp(wire_role, "assistant") &&
                               (!content.p || content.n < 7 || memcmp(content.p, "<think>", 7) != 0));
        if (api_ids_put(&n, IM_START) || api_ids_text(&n, wire_role) || api_ids_text(&n, "\n") ||
            (add_empty_think && (api_ids_put(&n, THINK) || api_ids_text(&n, "\n\n") ||
                                 api_ids_put(&n, THINK_END) || api_ids_text(&n, "\n\n"))) ||
            (is_tool_msg && eng.qwen35 && api_ids_text(&n, "<tool_response>\n")) ||
            (content.p && api_ids_text(&n, content.p)) ||
            (is_tool_msg && eng.qwen35 && api_ids_text(&n, "\n</tool_response>")) ||
            (merge_tools && ((content.p && content.n ? api_ids_text(&n, "\n\n") : 0) || api_ids_text(&n, tools_sb.p))) ||
            api_ids_put(&n, IM_END) || api_ids_text(&n, "\n")) {
            sb_free(&content);
            sb_free(&tools_sb);
            return -1;
        }
        sb_free(&content);
    }
    sb_free(&tools_sb);
    if (api_ids_put(&n, IM_START) || api_ids_text(&n, "assistant\n")) return -1;
    if (eng.qwen35) {
        if (api_ids_put(&n, THINK) || api_ids_text(&n, "\n\n") || api_ids_put(&n, THINK_END) ||
            api_ids_text(&n, "\n\n")) return -1;
    }
    return n;
}

#define API_OOM_JSON "{\"error\":{\"message\":\"Out of memory.\",\"type\":\"server_error\",\"code\":\"out_of_memory\"}}"
// Construction failure must not need another allocation or send partial JSON.
static int api_oom_error(int fd) {
    static const char body[] = API_OOM_JSON;
    char head[256];
    int n = snprintf(head, sizeof(head), "HTTP/1.1 500 Internal Server Error\r\nContent-Type: application/json\r\n"
                     "Content-Length: %zu\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n", sizeof(body)-1);
    if (api_send(fd, head, (size_t)n)) return -1;
    return api_send(fd, body, sizeof(body)-1);
}
static int api_oom_event(int fd) {
    static const char event[] = "data: " API_OOM_JSON "\n\n";
    return api_send(fd, event, sizeof(event)-1);
}
#undef API_OOM_JSON

static int api_error(int fd, const char* status_line, const char* message, const char* type, const char* code) {
    Sb s;
    sb_init(&s);
    api_json_error(&s, message, type, code);
    Sb h;
    sb_init(&h);
    sb_str(&h, status_line);
    sb_str(&h, "\r\nContent-Type: application/json\r\nContent-Length: ");
    sb_int(&h, (long long)s.n);
    sb_str(&h, "\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n");
    int result;
    if (h.oom || s.oom || !h.p || !s.p) result = api_oom_error(fd);
    else { result = api_send(fd, h.p, h.n); if (!result) result = api_send(fd, s.p, s.n); }
    sb_free(&h);
    sb_free(&s);
    return result;
}

static void api_job(ApiJob* job) {
    if (job->kind) {   // a /v1/lora control job: the main loop runs it between generations, which is the frontier
        lora_run_job(job);
        return;
    }
    int client_gone = api_client_gone(job->fd);
    if (client_gone) {
        api_release_busy(job);
        telemetry_add(&api_tel, "api_client_disconnected", 1);
        return; // no conversation or engine state has been touched
    }
    static unsigned api_count;
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) {
        api_release_busy(job);
        api_error(job->fd, "HTTP/1.1 500 Internal Server Error", "Out of memory.", "server_error", "out_of_memory");
        return;
    }
    ChatRequest cr;
    const char* err = NULL;
    if (api_chat_parse(job->body, job->body_len, pool, API_MAX_NODES, &cr, &err)) {
        free(pool);
        api_release_busy(job);
        api_error(job->fd, "HTTP/1.1 400 Bad Request", err ? err : "Out of memory.", "invalid_request_error",
                  "invalid_body");
        return;
    }
    // "loop": {"start", "end", "passes"[, "alpha"]} (P3-13, docs/design/P3-13-capas-en-bucle-F0.md): a request that runs a block of
    // layers more than once. A build without GARLIC_EXPERIMENTAL_LOOP refuses it (loop_unavailable); with it, the block
    // must be valid for the model (invalid_loop). A request with the field, whatever the passes (T=1 is the control),
    // runs without the MTP head, with a context of 8192 and without reusing a prefix: engine_loop_begin below.
    int loop_req = cr.loop_state != 0;
#ifndef GARLIC_EXPERIMENTAL_LOOP
    if (loop_req) {
        free(pool);
        api_release_busy(job);
        api_error(job->fd, "HTTP/1.1 400 Bad Request", "This build has no layer loop (GARLIC_EXPERIMENTAL_LOOP).",
                  "invalid_request_error", "loop_unavailable");
        return;
    }
#else
    LoopCfg loop_cfg = {cr.loop_start, cr.loop_end, cr.loop_passes};
    if (loop_req && (cr.loop_state != 1 || !loop_cfg_valid(&loop_cfg, eng.n_layers, eng.full_mask) ||
                     !loop_alpha_valid(cr.loop_alpha))) {
        free(pool);
        api_release_busy(job);
        api_error(job->fd, "HTTP/1.1 400 Bad Request",
                  "'loop' must be {\"start\", \"end\", \"passes\"}: whole numbers, passes 1 to 3, start <= end < the number "
                  "of layers; with passes > 1 the block begins at layer 0 or right after a full-attention layer and "
                  "ends on one; the optional \"alpha\" is a number, 0 < alpha <= 1; the optional \"euler\" is a boolean.","invalid_request_error", "invalid_loop");
        return;
    }
#endif
    int n = api_prompt(pool, &cr);
    if (n == -2) {   // (a message text that could not be read whole is not a shorter request)
        free(pool);
        api_release_busy(job);
        api_error(job->fd, "HTTP/1.1 500 Internal Server Error", "Out of memory.", "server_error", "out_of_memory");
        return;
    }
    if (n < 0) {
        free(pool);
        api_release_busy(job);
        api_error(job->fd, "HTTP/1.1 400 Bad Request", "The messages are malformed or too long.",
                  "invalid_request_error", "context_length_exceeded");
        return;
    }
    free(pool);
    int ctx_cap = (int)eng.ctx_limit;
    if (loop_req && ctx_cap > 8192) ctx_cap = 8192;   // (the extra passes' state lives in the second half of a 16K context)
    if (n + cr.max_tokens + 2 > ctx_cap) {
        api_release_busy(job);
        api_error(job->fd, "HTTP/1.1 400 Bad Request", "The messages and max_tokens do not fit the context window.",
                  "invalid_request_error", "context_length_exceeded");
        return;
    }
    SpecBenchConfig bench_config;
    if(api_bench_config(&bench_config)) {
        api_release_busy(job);
        api_error(job->fd, "HTTP/1.1 503 Service Unavailable", "The diagnostic mode file is invalid or unreadable.",
                  "server_error", "invalid_bench_config");
        return;
    }
#ifndef GARLIC_SPEC
    if(bench_config.mode > SPEC_BENCH_NORMAL) {
        api_release_busy(job);
        api_error(job->fd, "HTTP/1.1 503 Service Unavailable", "This build has no speculative head.",
                  "server_error", "bench_unavailable");
        return;
    }
#endif
    LORA_LOCK();
    int uses_lora=lora_reg.active!=NULL;
    LORA_UNLOCK();
    if(!uses_lora && bench_config.mode==SPEC_BENCH_LORA_SPEC_FIXED) {
        api_release_busy(job);
        api_error(job->fd,"HTTP/1.1 503 Service Unavailable","lora_spec_fixed requires an active LoRA adapter.",
                  "server_error","lora_spec_requires_adapter");
        return;
    }
    if(uses_lora && bench_config.mode>SPEC_BENCH_NORMAL && bench_config.mode!=SPEC_BENCH_LORA_SPEC_FIXED) {
        api_release_busy(job);
        api_error(job->fd,"HTTP/1.1 503 Service Unavailable","LoRA requires normal decoding until speculative integration is validated.",
                  "server_error","lora_spec_unvalidated");
        return;
    }
#ifdef GARLIC_SPEC
    if(uses_lora && bench_config.mode==SPEC_BENCH_CONFIGURED) {
        bench_config.mode=api_lora_spec_default_enabled() ? SPEC_BENCH_LORA_SPEC_FIXED : SPEC_BENCH_NORMAL;
    }
#else
    if(uses_lora && bench_config.mode==SPEC_BENCH_CONFIGURED) bench_config.mode=SPEC_BENCH_NORMAL;
#endif
#ifdef GARLIC_EXPERIMENTAL_LOOP
    if (loop_req) {   // (a refusal leaves the engine as it was; success is undone at done: engine_loop_end)
        int lrc = engine_loop_begin(&eng, loop_cfg.start, loop_cfg.end, loop_cfg.passes, (float)cr.loop_alpha,
                                    cr.loop_euler);
        if (lrc) {
            if (!eng.gpu_pending) api_release_busy(job);
            if (lrc == ENGINE_LOOP_INVALID)
                api_error(job->fd, "HTTP/1.1 400 Bad Request", eng.error, "invalid_request_error", "invalid_loop");
            else if (lrc == ENGINE_LOOP_LENT)
                api_error(job->fd, "HTTP/1.1 409 Conflict", eng.error, "invalid_request_error", "loop_memory_lent");
            else
                api_error(job->fd, "HTTP/1.1 503 Service Unavailable", eng.error, "server_error",
                          "loop_memory_unavailable");
            return;
        }
        say("api: layer loop %u..%u, %u passes, alpha %g%s (experimental), context %u", loop_cfg.start, loop_cfg.end,
            loop_cfg.passes, cr.loop_alpha, cr.loop_euler ? " euler" : "", eng.ctx_limit);
    }
#endif
    // the model answers this request: the conversation on screen starts again from nothing (a request refused
    // above leaves it as it was)
    pos = 0;
    need_close = 0;
    hist_n = hist_done = 0;
    thinking = think_turn = 0;
    sys_pre = 0;
    view.scroll = 0;
    api_chat_begin();   // (clears the conversation: a note says that a request is being answered)
    if (cr.has_seed) seed = cr.seed;
    char id[32];
    snprintf(id, sizeof(id), "chatcmpl-%u", ++api_count);
    const char* model = api_model();
    long long created = (long long)time(NULL);
    say("api: prompt of %d tokens, up to %d new, T %.2f%s", n, cr.max_tokens, cr.temperature,
        cr.stream ? ", streamed" : "");
    // the generation begins: it runs with whatever adapter was active now, to its very end (the swap frontier).
    // Its end releases the registry's ref and may free a retiring adapter, so the figures take the delta too
    uint32_t lora_freed0;
    LORA_LOCK();
    eng.lora = lora_generation_begin(&lora_reg);
    lora_freed0 = lora_reg.freed;
    LORA_UNLOCK();
    uint64_t lora_decode0,lora_prefill0;
    engine_lora_counts(&eng,&lora_decode0,&lora_prefill0);
    say("api: generation %s adapter=%s mode=%d",id,eng.lora ? lora_reg.gen->manifest.name : "base",(int)bench_config.mode);
#ifdef GARLIC_SPEC
    int policy_trace_allowed = 0;
#endif
    if (!api_prompt_cache_ready) {
        api_prompt_cache_init(&api_prompt_cache);
        api_prompt_cache_ready = 1;
    }
    int prefill_start = 0;
    int reuse_hit = (api_live_len > 0 && api_live_len < n && api_live_lora == eng.lora &&
                     memcmp(api_ids, api_live_ids, (size_t)api_live_len * sizeof(uint32_t)) == 0);
    if (loop_req) reuse_hit = 0;   // (the caches' prefix was not made with this block looping: a full prefill, and
                                   //  nothing of this request is kept for the next one)
    if (reuse_hit && api_live_epoch != eng.epoch) {   // the console UI or voice used the engine since: its state is not ours
        telemetry_add(&api_tel, "api_prompt_cache_stale", 1);
        reuse_hit = 0;
    }
    if (reuse_hit) {
        prefill_start = api_live_len;
        telemetry_add(&api_tel, "api_prompt_cache_hits", 1);
        telemetry_add(&api_tel, "api_prompt_cache_reused_tokens", (uint64_t)prefill_start);
    } else {
        api_live_invalidate();
        engine_reset(&eng);
    }
    if(eng.lora && bench_config.mode==SPEC_BENCH_LORA_SPEC_FIXED) {
        telemetry_add(&api_tel,"lora_spec_requests",1);
    } else if(eng.lora) {
        // The speculative verifier's adapted target path has not passed its integration Gate unless opted into lora_spec_fixed.
        telemetry_add(&api_tel,"lora_normal_requests",1);
    }
#ifdef GARLIC_SPEC
    if(spec_bench_apply(&eng, &bench_config)) {
        api_live_invalidate();
        if (!eng.gpu_pending) api_release_busy(job);
        api_error(job->fd, "HTTP/1.1 503 Service Unavailable", eng.error, "server_error", "bench_unavailable");
        goto done;
    }
    policy_trace_allowed = 1;
#endif
    if(bench_config.mode >= SPEC_BENCH_NORMAL && bench_config.mode <= SPEC_BENCH_FIXED_PREV) {
        static const char* const metrics[] = {
            [SPEC_BENCH_NORMAL] = "bench_mode_normal",
            [SPEC_BENCH_FIXED] = "bench_mode_fixed",
            [SPEC_BENCH_ADAPTIVE] = "bench_mode_adaptive",
            [SPEC_BENCH_ADAPTIVE_UNTRACED] = "bench_mode_adapt_untraced",
            [SPEC_BENCH_LORA_SPEC_FIXED] = "bench_mode_lora_spec_fixed",
            [SPEC_BENCH_FIXED_LEGACY] = "bench_mode_fixed_legacy",
            [SPEC_BENCH_FIXED_PROBE] = "bench_mode_fixed_probe",
            [SPEC_BENCH_NORMAL_LEGACY] = "bench_mode_normal_legacy",
            [SPEC_BENCH_FIXED_157] = "bench_mode_fixed_157",
            [SPEC_BENCH_FIXED_SERIAL] = "bench_mode_fixed_serial",
            [SPEC_BENCH_NORMAL_TUNED] = "bench_mode_normal_tuned",
            [SPEC_BENCH_FIXED_TUNED] = "bench_mode_fixed_tuned",
            [SPEC_BENCH_NORMAL_PREV] = "bench_mode_normal_prev",
            [SPEC_BENCH_FIXED_PREV] = "bench_mode_fixed_prev",
        };
        telemetry_add(&api_tel, metrics[bench_config.mode], 1);
    }
    if ((client_gone = api_client_gone(job->fd))) { api_live_invalidate(); goto done; }
    telemetry_add(&api_tel, "api_prefill_attempts", 1);
    double prefill_t0 = now();
    int prefill_error = engine_run(&eng, api_ids + prefill_start, n - prefill_start, prefill_start,
                                   (float)cr.temperature, seed++, &next_token);
    double prefill_seconds = now() - prefill_t0;
    // engine_run is synchronous: observe cancellation only after GPU work has returned.
    client_gone = api_client_gone(job->fd);
    // Failure takes precedence if the engine failed and the connection reset.
    // Distribution counts partition attempts; successful timings stay uncontaminated.
    telemetry_record(&api_tel, prefill_error ? "api_prefill_failed_seconds"
                              : client_gone ? "api_prefill_cancel_seconds" : "api_prefill_seconds", prefill_seconds);
    if (client_gone) { api_live_invalidate(); goto done; }
    if (prefill_error) {
        api_live_invalidate();
        if (!eng.gpu_pending) api_release_busy(job);
        api_error(job->fd, "HTTP/1.1 500 Internal Server Error", eng.error, "server_error", NULL);
        goto done;   // (the tail gives the screen back and releases the generation's ref)
    }
    pos = n;
    int live_n = n;
    memcpy(api_live_ids, api_ids, (size_t)n * sizeof(uint32_t));
    say("api: prefill next_token=%u (start=%d), bench_mode=%d", next_token, prefill_start, (int)bench_config.mode);

    int fd = job->fd, streamed = 0, error = 0, oom = 0;
    if (cr.stream) {
        const char* h = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\n"
                        "Access-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n";
        if (api_send(fd, h, strlen(h))) client_gone = 1;
        streamed = 1;
        Sb first;
        sb_init(&first);
        api_json_chunk(&first, id, model, created, "assistant", "", 0, NULL);
        if (!client_gone) {
            int rc = api_send_event(fd, &first);
            if (rc == API_EVENT_OOM) oom = 1;
            else if (rc) client_gone = 1;
        }
        sb_free(&first);
    }

    Sb text, pend;   // the reply (all of it), and the bytes of the last tokens not yet a whole character
    sb_init(&text);
    sb_init(&pend);
    int produced = 0, stopped = 0, kept = 0, in_think = 0;   // kept: tokens a step wrote from the MTP head's draft
    const char* finish = "length";
    // The tokens to write: the one a step drew, after those it kept from the MTP head's draft (the model has read
    // these already). Without the head a step is one token.
    uint32_t q[9];
    int nq = 1, iq = 0;
    q[0] = next_token;
    double t0 = now();
    double previous_token_at = 0;
    api_chat_reply();
    while (produced < cr.max_tokens) {
        if (oom || client_gone || (client_gone = api_client_gone(fd))) break;
        uint32_t t = q[iq++];
        if (t == IM_END || t == eng.eos2 || t == eng.eos) {
            finish = "stop";
            break;
        }
        if (t == THINK) {
            in_think = 1;
        } else if (t == THINK_END) {
            in_think = 0;
        }
        const uint8_t* bytes = NULL;
        int nb = tok_piece(&tok, t, &bytes);
        double token_at = now();
        if (produced) telemetry_record(&api_tel, "api_token_gap_seconds", token_at - previous_token_at);
        previous_token_at = token_at;
        produced++;
        if (nb > 0) {
            sb_add(&text, (const char*)bytes, nb);
            sb_add(&pend, (const char*)bytes, nb);
            if (text.oom || pend.oom) { oom = 1; break; }
        }
        if (streamed && pend.n) {
            size_t whole = api_utf8_whole((const uint8_t*)pend.p, pend.n);
            if (whole) {
                Sb ev;
                sb_init(&ev);
                if (in_think) api_json_chunk_ex(&ev, id, model, created, NULL, pend.p, whole, NULL, 0, NULL);
                else api_json_chunk(&ev, id, model, created, NULL, pend.p, whole, NULL);
                int rc = api_send_event(fd, &ev);
                if (rc == API_EVENT_OOM) oom = 1;
                else if (rc) client_gone = 1;
                sb_free(&ev);
                if (oom || client_gone) break;
                memmove(pend.p, pend.p + whole, pend.n - whole);
                pend.n -= whole;
                pend.p[pend.n] = 0;
            }
        }
        if (client_gone || produced == cr.max_tokens) break;
        if (iq < nq) continue;   // (the next token is one the last step kept)
        if (api_chat_step(produced)) {   // Circle: the reply ends here, cut short as by max_tokens
            stopped = 1;
            break;
        }
        if ((client_gone = api_client_gone(fd))) break;
        int ne = 0;   // tokens of the draft this step keeps
#ifdef GARLIC_SPEC
        if (!loop_req && spec_active(&eng)) {   // (never more than max_tokens: the step keeps at most what is left of them)
            // (the block's wall time is the engine's own, per completed cycle: an api-side timer would also
            // time the head's plain-decode fallback steps, which are not speculative blocks)
            if (engine_spec_step(&eng, t, pos, (float)cr.temperature, seed++, cr.max_tokens - produced + 1, q, &ne,
                                 &next_token)) {
                error = 1;
                break;
            }
        } else
#endif
        if (engine_run(&eng, &t, 1, pos, (float)cr.temperature, seed++, &next_token)) {
            error = 1;
            break;
        }
        if (live_n < API_MAX_IDS) api_live_ids[live_n++] = t;
        for (int qi = 0; qi < ne && live_n < API_MAX_IDS; qi++) api_live_ids[live_n++] = q[qi];
        pos += 1 + ne;
        kept += ne;
        q[ne] = next_token;
        nq = ne + 1, iq = 0;
    }
    if (!client_gone) client_gone = api_client_gone(fd);
    if (!error && !oom && !client_gone && !stopped && !eng.gpu_pending && live_n > 0 && !loop_req) {
        api_live_len = live_n;
        api_live_lora = eng.lora;
        api_live_epoch = eng.epoch;
        api_prompt_cache_store(&api_prompt_cache, api_ids, n);
    } else {
        api_live_invalidate();
    }
    double dt = now() - t0;
    say("api: %d tokens in %.1f s (%.1f tokens/s), %s", produced, dt, dt > 0 ? produced / dt : 0.0,
        client_gone ? "client disconnected" : oom ? "out of memory" : error ? "engine error"
                                                             : stopped ? "stopped on the console" : finish);
    telemetry_add(&api_tel, "api_prompt_tokens", (uint64_t)n);
    telemetry_add(&api_tel, "api_completion_tokens", (uint64_t)produced);
    telemetry_add(&api_tel, "api_spec_kept", (uint64_t)kept);   // (draft tokens the model read; a reply cut short
                                                                // may have read more than it wrote)
    if (dt > 0) {   // (dt is the decoding phase only: the prefill above is not in it)
        telemetry_record(&api_tel, "api_tokens_per_second", produced / dt);
        telemetry_record(&api_tel, "api_decode_seconds", dt);
    }
    if (!eng.gpu_pending) api_release_busy(job);
    if (streamed) {
        if (!client_gone) {
            if (!oom) {
                Sb last;
                sb_init(&last);
                if (error) api_json_error(&last, eng.error, "server_error", NULL);
                else api_json_chunk(&last, id, model, created, NULL, "", 0, finish);
                int rc = api_send_event(fd, &last);
                if (rc == API_EVENT_OOM) oom = 1;
                else if (rc) client_gone = 1;
                sb_free(&last);
            }
            if (!client_gone && !oom && !error && cr.include_usage) {
                Sb uev;
                sb_init(&uev);
                api_json_usage_chunk(&uev, id, model, created, n, produced);
                int rc = api_send_event(fd, &uev);
                if (rc == API_EVENT_OOM) oom = 1;
                else if (rc) client_gone = 1;
                sb_free(&uev);
            }
            // Once SSE headers are out, failure is one error event, never HTTP 500.
            if (!client_gone && oom) {
                if (api_oom_event(fd)) client_gone = 1;
            } else if (!client_gone && !error && api_send(fd, "data: [DONE]\n\n", 14)) client_gone = 1;
        }
    } else if (!client_gone && oom) {
        if (api_oom_error(fd)) client_gone = 1;
    } else if (!client_gone && error) {
        if (api_error(fd, "HTTP/1.1 500 Internal Server Error", eng.error, "server_error", NULL)) client_gone = 1;
    } else if (!client_gone) {
        const char* raw_txt = text.p ? text.p : "";
        size_t raw_len = text.n;
        const char* reasoning = NULL;
        size_t rlen = 0;
        const char* content = raw_txt;
        size_t clen = raw_len;
        if (raw_len >= 7 && !memcmp(raw_txt, "<think>", 7)) {
            const char* th_end = NULL;
            for (size_t k = 7; k + 8 <= raw_len; k++) {
                if (!memcmp(raw_txt + k, "</think>", 8)) { th_end = raw_txt + k; break; }
            }
            if (th_end) {
                reasoning = raw_txt + 7;
                rlen = (size_t)(th_end - reasoning);
                content = th_end + 8;
                clen = raw_len - (size_t)(content - raw_txt);
                while (clen && (*content == '\n' || *content == '\r')) { content++; clen--; }
            }
        }
        ApiToolCall calls[8];
        int kept_calls = 0;
        size_t clean_len = clen;
        if (cr.tools >= 0 && cr.tool_choice != API_TOOL_CHOICE_NONE) {
            int nc = api_extract_tool_calls(content, clen, calls, 8, &clean_len);
            if (nc > 0) {
                int denied = 0;
                kept_calls = API_FILTER_TOOLS(calls, nc, &denied);
                telemetry_add(&api_tel, "api_tool_calls_allowed", (uint64_t)kept_calls);
                telemetry_add(&api_tel, "api_tool_calls_denied", (uint64_t)denied);
            }
        }
        Sb body, head;
        sb_init(&body);
        sb_init(&head);
        if (kept_calls > 0) {
            api_json_completion_tools(&body, id, model, created, reasoning, rlen, content, clean_len,
                                      calls, kept_calls, n, produced);
        } else if (rlen > 0) {
            api_json_completion_ex(&body, id, model, created, reasoning, rlen, content, clean_len,
                                   finish, n, produced);
        } else {
            api_json_completion(&body, id, model, created, content, clean_len, finish, n, produced);
        }
        sb_str(&head, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: ");
        sb_int(&head, (long long)body.n);
        sb_str(&head, "\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n");
        if (head.oom || body.oom || !head.p || !body.p) {
            error = 1;
            if (api_oom_error(fd)) client_gone = 1;
        } else {
            if (api_send(fd, head.p, head.n) || api_send(fd, body.p, body.n)) client_gone = 1;
        }
        sb_free(&body);
        sb_free(&head);
    }
    telemetry_add(&api_tel, client_gone ? "api_finish_disconnected" : (error || oom) ? "api_finish_error"
                           : stopped ? "api_finish_stopped" : finish[0] == 's' ? "api_finish_stop"
                                                                                 : "api_finish_length", 1);
    sb_free(&text);
    sb_free(&pend);
done:
#ifdef GARLIC_EXPERIMENTAL_LOOP
    if (loop_req) {
        api_live_invalidate();   // (the engine's state is the loop's: the next request prefills in full)
        engine_loop_end(&eng);
    }
#endif
    // An unresolved GPU submission (engine.c's gpu_pending: a submit refused after arming, or a submit_wait
    // timeout) means the command buffer, the staging, the caches and the adapter's memory may still be owned by
    // hardware. Nothing may be freed, recycled or reset, and no further engine work may run: keep the
    // generation's ref and every allocation, leave the API busy (api_chat_end and api_done never run), and stop
    // the CPU here -- the show_error halt the UI and the LoRA probe already use. Failures refused before any
    // submission leave gpu_pending clear and take the normal path below; their release is safe as before.
    if (eng.gpu_pending) show_error(eng.error);
    api_release_busy(job);
    if (client_gone) telemetry_add(&api_tel, "api_client_disconnected", 1);
    // the speculative figures of this request: api_chat_end (just below) prints and RESETS the engine's head
    // counters once per reply, so this photograph is exactly the request's own -- it goes into the figures only
    // when the request completed at least one speculative cycle. The per-cycle samples go out in execution
    // order (the rings carry it): the window's percentiles then mean what the run did, not what the emission
    // order was
#ifdef GARLIC_SPEC
    {
        SpecFigures f;
        spec_figures(&f);
        if (f.cycles) {
            telemetry_add(&api_tel, "spec_cycles", f.cycles);
            telemetry_add(&api_tel, "spec_proposed", f.proposed);   // (the kept drafts are api_spec_kept already)
            telemetry_add(&api_tel, "spec_k_up", f.adaptive_up);
            telemetry_add(&api_tel, "spec_k_down", f.adaptive_down);
            telemetry_add(&api_tel, "spec_k_revert", f.adaptive_revert);
            telemetry_add(&api_tel, "spec_fallback", f.adaptive_fallback);
            for (uint32_t i = 0; i < f.j_n; i++) {
                telemetry_record(&api_tel, "spec_k_requested", f.requested_seq[i]);
                telemetry_record(&api_tel, "spec_k_effective", f.k_seq[i]);
                telemetry_record(&api_tel, "spec_draft_seconds", f.draft_seq[i]);
                telemetry_record(&api_tel, "spec_verify_seconds", f.verify_seq[i]);
            }
            if (f.proposed)
                telemetry_record(&api_tel, "spec_acceptance_rate", (double)f.kept / (double)f.proposed);
            for (uint32_t i = 0; i < f.j_n; i++)
                telemetry_record(&api_tel, "spec_accepted_prefix", (double)f.j_seq[i]);
            telemetry_add(&api_tel, "spec_gpu_verify_ms", f.gpu_v_ms);
            telemetry_add(&api_tel, "spec_gpu_draft_ms", f.gpu_d_ms);
            for (uint32_t i = 0; i < f.w_n; i++)
                telemetry_record(&api_tel, "spec_step_seconds", (double)f.w_ms_seq[i] / 1e3);
        }
    }
#endif
    LORA_LOCK();
    if(eng.lora) {
        uint64_t decode,prefill;engine_lora_counts(&eng,&decode,&prefill);
        telemetry_add(&api_tel,"api_lora_decode_dispatches",decode-lora_decode0);
        telemetry_add(&api_tel,"api_lora_prefill_dispatches",prefill-lora_prefill0);
    }
    eng.lora = NULL;
    lora_generation_end(&lora_reg);
    if (lora_reg.freed != lora_freed0) telemetry_add(&api_tel, "lora_freed", lora_reg.freed - lora_freed0);
    LORA_UNLOCK();
    // publish the log only after THIS request's head and retirement figures joined the registry.
    // Logging above done used to pair current token counts with the previous request's speculative figures.
    Sb line;
    sb_init(&line);
    telemetry_json_line(&api_tel, &line);
    say("%s", line.p && !line.oom ? line.p : "");
    sb_free(&line);
    // One bounded photograph after the response, never synchronous logging inside the decode loop.
#ifdef GARLIC_SPEC
    {
        SpecTrace trace;
        if (policy_trace_allowed && spec_policy_trace(&trace)) {
            Sb policy;
            sb_init(&policy);
            if (!spec_trace_json(&policy, id, &trace) && !policy.oom) say("%s", policy.p);
            else say("api: policy trace unavailable");
            sb_free(&policy);
        }
    }
#endif
    // the engine's state is this request's; the conversation on screen starts again at position 0
    pos = 0;
    need_close = 0;
    api_chat_end();
}
