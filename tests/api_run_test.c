// Host test for chat/api_run.inc (the API's model side), with a mock engine and tokenizer, so the job logic runs
// without the PS4. The real file is included as main.c includes it. Every test runs twice: one token per step
// (engine_run), and several per step as with the MTP head (engine_spec_step).
// Build and run: gcc -std=gnu99 -Wall -Wextra -g -fsanitize=address,undefined -I chat tests/api_run_test.c chat/api_proto.c chat/telemetry.c chat/lora.c chat/sha256.c chat/spec_trace.c -o build/api_run_test && build/api_run_test
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <time.h>

#include "api.h"
#include "api_proto.h"
#include "telemetry.h"
#include "spec_bench.h"
#include "spec_trace.h"

// ---- mock model and tokenizer ----------------------------------------------------------------------------------------
#define IM_START 1000u
#define IM_END 1001u
#define THINK 1002u
#define THINK_END 1003u
#define EOS2 1004u

typedef struct {
    int qwen35, ctx_limit;
    uint32_t eos, eos2;
    char error[160];
    const void* lora;   // (the real Engine carries the active adapter's plan; the mock never sets it)
    int gpu_pending;    // (as the real Engine: a submission whose outcome is unknown; the job must halt on it)
    uint32_t epoch;     // (as the real Engine: bumped by every call that changes the model state)
} MockEngine;
static MockEngine eng = {1, 4096, 1005, EOS2, "", NULL, 0, 0};
typedef struct {
    int dummy;
} Tokenizer;
static Tokenizer tok;
static int pos, need_close, hist_n, hist_done, thinking, think_turn, sys_pre, msgs_cleared;
static unsigned seed = 1;
static uint32_t next_token;
typedef struct {
    int scroll;
} ChatView;
static ChatView view;
static int fail_engine_at = -1;   // the engine fails on this call (-1: never)
static int fail_ambiguous;        // the fault leaves a submission unresolved (gpu_pending stays set), as a
                                  // submit refused after arming or a submit_wait timeout would
#define GARLIC_SPEC 1             // (as the 9B app: api_run.inc asks spec_active before every step)
static int spec_on;               // the mock MTP head is on: a step keeps up to spec_keep tokens of its draft
static int spec_keep = 2;
static int next_pos, pos_errors;  // where the next token must go; steps given another position
static int fed;                   // tokens of the reply fed to the model
// what main.c shows of a job: begun and ended (they must pair), and Circle held from stop_at tokens on (-1: never)
static int chat_begun, chat_ended, chat_replies, stop_at = -1;

// Scripted reply: the model emits script[k], then IM_END. Tokens 500/501 are the two halves of "é".
static const uint32_t* script;
static int script_len, script_k, engine_calls, prompt_len_seen, last_prefill_pos0;
static int disconnect_after_call = -1;
static int disconnect_seen;
static double mock_prefill_seconds;
int api_client_gone(int fd) {
    (void)fd;
    if (!disconnect_seen && disconnect_after_call >= 0 && engine_calls >= disconnect_after_call) {
        disconnect_seen=1;
        return 1; // the real socket may clear its error: callers must latch this result
    }
    return 0;
}
static SpecBenchMode bench_mode = SPEC_BENCH_CONFIGURED;
static int bench_invalid, bench_unavailable, bench_applied, bench_order_errors;
static SpecBenchMode applied_mode;
static int spec_step_calls;
static uint64_t lora_decode_count,lora_prefill_count;
static void engine_lora_counts(const MockEngine* e,uint64_t* decode,uint64_t* prefill) {
    (void)e; *decode=lora_decode_count; *prefill=lora_prefill_count;
}
static int api_bench_config(SpecBenchConfig* out) {
    memset(out, 0, sizeof(*out));
    out->mode = bench_mode;
    return bench_invalid;
}
static int spec_bench_apply(MockEngine* e, const SpecBenchConfig* config) {
    (void)e;
    applied_mode=config->mode;
    if (engine_calls) bench_order_errors++;
    bench_applied++;
    return bench_unavailable;
}
static char wire[1 << 16];
static size_t wire_n;
static int wire_fail;   // the client has gone: sends fail
static int sends_left = -1;   // sends that still succeed (-1: all)
static int busy_released, busy_released_before_done;
static size_t wire_n_at_release;
void api_release_busy(ApiJob* job) {
    (void)job;
    if (!busy_released) {
        wire_n_at_release = wire_n;
        busy_released_before_done = strstr(wire, "data: [DONE]\n\n") == NULL;
    }
    busy_released++;
}

int api_send(int fd, const char* p, size_t n) {
    (void)fd;
    if (wire_fail) return -1;
    if (sends_left == 0) return -1;
    if (sends_left > 0) sends_left--;
    if (wire_n + n >= sizeof(wire)) return -1;
    memcpy(wire + wire_n, p, n);
    wire_n += n;
    wire[wire_n] = 0;
    return 0;
}
int api_send_sse(int fd,const char* json,size_t n) {
    if(api_send(fd,"data: ",6) || api_send(fd,json,n)) return -1;
    return api_send(fd,"\n\n",2);
}
const char* api_model(void) { return "Qwen3.5-9B"; }
static char logged_stats[1 << 16];
static char logged_policy[1 << 16];
static int policy_logged_after_reply;
static void say(const char* fmt, ...) {
    if (strcmp(fmt, "%s")) return;
    va_list args;
    va_start(args, fmt);
    const char* text = va_arg(args, const char*);
    if (text && text[0] == '{' && strstr(text, "\"metrics\""))
        snprintf(logged_stats, sizeof(logged_stats), "%s", text);
    if (text && strstr(text, "\"type\":\"spec_policy\"")) {
        snprintf(logged_policy,sizeof(logged_policy),"%s",text);
        policy_logged_after_reply = strstr(wire,"200 OK") != NULL;
    }
    va_end(args);
}
static double now_t;
static double now(void) { return now_t += 0.5; }   // (a fake clock: the request's figures come out nonzero)
// main.c owns api_tel (its clock and mutex); the tests give it a plain one (api_run.inc uses it as it is)
static Telemetry api_tel;
static void api_chat_begin(void) { chat_begun++, msgs_cleared++; }   // (the real one clears the conversation)
static void api_chat_reply(void) { chat_replies++; }
static int api_chat_step(int produced) { return stop_at >= 0 && produced >= stop_at; }
static void api_chat_end(void) { chat_ended++; }
static int tok_encode(const Tokenizer* t, const char* s, uint32_t* out, int max);
// as main.c
static int encode_into(uint32_t* ids, int n, int max, const char* text) { return n + tok_encode(&tok, text, ids + n, max - n); }
static int resets;   // how many times the job reset the engine (the halt must prevent any after the fault)
static void engine_reset(MockEngine* e) { e->epoch++; resets++; }

// one byte per token (id = byte + 1), so prompts are easy to count
static int tok_encode(const Tokenizer* t, const char* s, uint32_t* out, int max) {
    (void)t;
    int n = 0;
    for (const char* p = s; *p && n < max; p++) out[n++] = (uint8_t)*p + 1;
    return n;
}
static int tok_piece(const Tokenizer* t, uint32_t id, const uint8_t** bytes) {
    (void)t;
    static const uint8_t e_lead[] = {0xC3}, e_tail[] = {0xA9};
    if (id == 500) {
        *bytes = e_lead;
        return 1;
    }
    if (id == 501) {
        *bytes = e_tail;
        return 1;
    }
    if (id >= 1000) {
        *bytes = NULL;
        return 0;
    }
    static uint8_t one[1];
    one[0] = (uint8_t)(id - 1);
    *bytes = one;
    return 1;
}

static int engine_run(MockEngine* e, const uint32_t* tokens, int n, int pos0, float temperature, unsigned sd,
                      uint32_t* next) {
    (void)temperature;
    (void)sd;
    e->epoch++;
    engine_calls++;
    if(e->lora) { if(n>1) lora_prefill_count++; else lora_decode_count++; }
    if (n > 1) now_t += mock_prefill_seconds;
    if (engine_calls == fail_engine_at) {
        snprintf(e->error, sizeof(e->error), "mock GPU fault");
        e->gpu_pending = fail_ambiguous;   // (only a submit/timeout-class fault leaves the submission unresolved)
        return -1;
    }
    e->gpu_pending = 0;   // (a completed call observed its completion, as submit_wait's label does)
    if (n > 1 || pos0 == 0) {
        prompt_len_seen = n;
        last_prefill_pos0 = pos0;
        if (pos0 == 0) next_pos = 0;
    }
    if (pos0 > 0 || n == 1) fed += (pos0 == 0 ? 0 : 0);
    if (n == 1 && pos0 > 0) fed++;
    if (pos0 != next_pos) pos_errors++;
    next_pos += n;
    if (script_k < script_len) *next = script[script_k++];
    else *next = IM_END;
    (void)tokens;
    return 0;
}

// as engine_spec.inc: tok goes in at pos0, up to max_new - 1 tokens of the draft are kept, and the next one is drawn
static int spec_active(const MockEngine* e) {
    return spec_on && !(e->lora && applied_mode==SPEC_BENCH_NORMAL);
}
static int engine_spec_step(MockEngine* e, uint32_t tk, int pos0, float temperature, unsigned sd, int max_new,
                            uint32_t* out, int* n_out, uint32_t* next) {
    spec_step_calls++;
    (void)tk;
    (void)temperature;
    (void)sd;
    e->epoch++;
    engine_calls++;
    if (engine_calls == fail_engine_at) {
        snprintf(e->error, sizeof(e->error), "mock GPU fault");
        e->gpu_pending = fail_ambiguous;
        return -1;
    }
    e->gpu_pending = 0;
    int k = 0;
    while (k < spec_keep && k < max_new - 1 && script_k < script_len) out[k++] = script[script_k++];
    *n_out = k;
    if (pos0 != next_pos) pos_errors++;
    next_pos += 1 + k;
    fed += 1 + k;
    if (script_k < script_len) *next = script[script_k++];
    else *next = IM_END;
    return 0;
}

// the staged adapters (PR-04): the job's begin/end run against an empty registry (nothing active, the base model
// runs), and the control jobs never reach the model here
#include "lora.h"
static LoraRegistry lora_reg;
static void lora_run_job(ApiJob* job) { (void)job; }

// the speculative head's figures (engine.h owns the real struct; the mock feeds controlled values, so the job's
// emission asserts deterministically)
#include "spec_figures.h"
static SpecFigures spec_figures_mock;
static void spec_figures(SpecFigures* f) { *f = spec_figures_mock; }
static int trace_enabled;
static SpecTrace policy_mock;
static int spec_policy_trace(SpecTrace* out) { *out = policy_mock; return trace_enabled; }

// Emulate the decoder contract after a role/content allocation fails.
static int message_oom;
static int pool_oom;
static void* job_malloc(size_t n) { return pool_oom ? NULL : malloc(n); }
static int message_decode(const JNode* pool,int msg,char* role,size_t cap,Sb* out) {
    int result=api_message(pool,msg,role,cap,out);
    if(message_oom) { out->oom=1; return -1; }
    return result;
}

// Inject a partial, already allocated buffer: p!=NULL does not imply success.
static int response_oom;
static int oom_injected;
static int token_appends;
static void partial_oom(Sb* s) { oom_injected++; s->oom=1; if(s->p) { s->n=1; s->p[1]=0; } }
static void completion_oom(Sb* out,const char* id,const char* model,long long created,const char* text,size_t n,
                           const char* finish,int prompt,int completion) {
    api_json_completion(out,id,model,created,text,n,finish,prompt,completion);
    if(response_oom==1) partial_oom(out);
    if(response_oom==5) { sb_free(out); out->oom=1; oom_injected++; }
}
static void error_oom(Sb* out,const char* message,const char* type,const char* code) {
    api_json_error(out,message,type,code);
    if(response_oom==3 || response_oom==10) partial_oom(out);
    if(response_oom==17) { sb_free(out); out->oom=1; oom_injected++; }
}
static void chunk_oom(Sb* out,const char* id,const char* model,long long created,const char* role,
                      const char* text,size_t n,const char* finish) {
    api_json_chunk(out,id,model,created,role,text,n,finish);
    if((role && response_oom==7) || (n && response_oom==8) || (finish && response_oom==9)) partial_oom(out);
    if((role && response_oom==15) || (n && response_oom==14) || (finish && response_oom==16)) {
        sb_free(out); out->oom=1; oom_injected++;
    }
}
static void text_oom(Sb* out,const char* bytes,size_t n) {
    sb_add(out,bytes,n); token_appends++;
    if((response_oom==11 && token_appends==1) || (response_oom==12 && token_appends==2) ||
       (response_oom==13 && token_appends==4)) partial_oom(out);
    if((response_oom==18 && token_appends==1) || (response_oom==19 && token_appends==2)) {
        sb_free(out); out->oom=1; oom_injected++;
    }
}
static void header_oom(Sb* out,const char* text) {
    sb_str(out,text);
    if((response_oom==2 && !strncmp(text,"HTTP/1.1 200 OK",15)) ||
       (response_oom==4 && !strncmp(text,"HTTP/1.1 400",12))) partial_oom(out);
    if(response_oom==6 && !strncmp(text,"HTTP/1.1 200 OK",15)) {
        sb_free(out); out->oom=1; oom_injected++;
    }
}
#define api_message message_decode
#define malloc job_malloc
#define api_json_completion completion_oom
#define api_json_error error_oom
#define api_json_chunk chunk_oom
#define sb_add text_oom
#define sb_str header_oom
// The real show_error (main.c) never returns: it pins the fatal screen, so anything a job would have done after
// it never runs. The stub unwinds the same way (longjmp), and the halt tests then prove what did NOT happen:
// no generation end, no release, no api_chat_end.
static int halts;                // show_error calls (a halted job's chat_begin has no matching chat_end)
static char halt_message[160];
static jmp_buf halt_env;
static volatile int job_halted;  // set by run_job: the job halted (the stub never lets api_job return normally)
static void show_error(const char* what) {
    halts++;
    snprintf(halt_message, sizeof(halt_message), "%s", what ? what : "");
    longjmp(halt_env, 1);
}

static int lora_spec_default = 0;
static int api_lora_spec_default_enabled(void) { return lora_spec_default; }
static int test_filter_calls(ApiToolCall* calls, int nc, int* denied) {
    int kept = 0, d = 0;
    for (int i = 0; i < nc; i++) {
        if (!strcmp(calls[i].name, "shell")) { d++; continue; }
        if (kept != i) calls[kept] = calls[i];
        kept++;
    }
    if (denied) *denied = d;
    return kept;
}
#define API_FILTER_TOOLS test_filter_calls

#include "api_run.inc"
#undef api_message
#undef malloc
#undef api_json_completion
#undef api_json_error
#undef api_json_chunk
#undef sb_add
#undef sb_str

// ---- test helpers --------------------------------------------------------------------------------------------------
static int fails, checks;
#define CHECK(c)                                                              \
    do {                                                                      \
        checks++;                                                             \
        if (!(c)) {                                                           \
            fails++;                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);               \
        }                                                                     \
    } while (0)

static void run_job_ex(const char* body, const uint32_t* sc, int sc_len, int keep_ctx) {
    if (!keep_ctx) api_live_invalidate();
    logged_stats[0] = 0;
    logged_policy[0] = 0;
    policy_logged_after_reply = 0;
    busy_released = 0;
    busy_released_before_done = 0;
    wire_n_at_release = (size_t)-1;
    memset(wire, 0, sizeof(wire));
    wire_n = 0;
    script = sc;
    script_len = sc_len;
    script_k = 0;
    engine_calls = 0;
    token_appends = 0;
    disconnect_seen = 0;
    fed = 0;
    telemetry_init(&api_tel);   // (a fresh registry per job, so its counters assert exactly)
    ApiJob job;
    memset(&job, 0, sizeof(job));
    job.body = (char*)body;
    job.body_len = strlen(body);
    job.fd = 7;
    job_halted = 0;
    if (setjmp(halt_env)) { job_halted = 1; return; }   // (the halt stub unwinds here, as a real halt leaves)
    api_job(&job);
}

static void run_job(const char* body, const uint32_t* sc, int sc_len) {
    run_job_ex(body, sc, sc_len, 0);
}

static const char* body_of(const char* w) {
    const char* b = strstr(w, "\r\n\r\n");
    return b ? b + 4 : w;
}

static void test_completion(void) {
    static const uint32_t sc[] = {'H' + 1, 'o' + 1, 'l' + 1, 'a' + 1};
    // (PR-05) the head's figures the job will photograph at its end: two cycles keeping 1 and 2 drafts. The
    // mock is internally consistent -- kept == the sum of the prefixes (the engine's own invariant)
    memset(&spec_figures_mock, 0, sizeof(spec_figures_mock));
    if (spec_on) {
        spec_figures_mock.cycles = 2;
        spec_figures_mock.proposed = 4;
        spec_figures_mock.kept = 3;
        spec_figures_mock.gpu_v_ms = 20;
        spec_figures_mock.gpu_d_ms = 10;
        spec_figures_mock.j_seq[0] = 1;
        spec_figures_mock.j_seq[1] = 2;
        spec_figures_mock.j_n = 2;
        spec_figures_mock.w_ms_seq[0] = 40;
        spec_figures_mock.w_ms_seq[1] = 60;
        spec_figures_mock.w_n = 2;
        spec_figures_mock.requested_seq[0] = 2;
        spec_figures_mock.requested_seq[1] = 3;
        spec_figures_mock.k_seq[0] = 1;
        spec_figures_mock.k_seq[1] = 2;
        spec_figures_mock.adaptive_up = 1;
        spec_figures_mock.adaptive_down = 2;
        spec_figures_mock.adaptive_revert = 3;
        spec_figures_mock.adaptive_fallback = 1;
        spec_figures_mock.draft_seq[0] = 0.01;
        spec_figures_mock.draft_seq[1] = 0.03;
        spec_figures_mock.verify_seq[0] = 0.02;
        spec_figures_mock.verify_seq[1] = 0.06;
    }
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"max_tokens\":10}", sc, 4);
    CHECK(strncmp(wire, "HTTP/1.1 200 OK\r\nContent-Type: application/json", 46) == 0);
    CHECK(strstr(wire, "\"content\":\"Hola\"") != NULL);
    CHECK(strstr(wire, "\"finish_reason\":\"stop\"") != NULL);
    // prompt (one id per byte in the mock): <im_start> "user" "\n" "hi" <im_end> "\n" = 10;
    // <im_start> "assistant\n" = 11; <think> "\n\n" </think> "\n\n" = 6 (Qwen3.5 without thinking). Total 27.
    CHECK(prompt_len_seen == 27);
    CHECK(strstr(wire, "\"prompt_tokens\":27") != NULL);
    CHECK(strstr(wire, "\"completion_tokens\":4") != NULL);
    CHECK(pos == 0 && msgs_cleared >= 1);
    // the telemetry of the request (P0-01): what GET /v1/stats serves and the log line carries
    Sb stats;
    sb_init(&stats);
    telemetry_json(&api_tel, &stats);
    CHECK(stats.p && strstr(stats.p, "\"api_prompt_tokens\":{\"count\":27}") != NULL);
    CHECK(strstr(stats.p, "\"api_completion_tokens\":{\"count\":4}") != NULL);
    CHECK(strstr(stats.p, "\"api_decode_seconds\":{\"count\":1") != NULL);
    CHECK(strstr(stats.p, "\"api_tokens_per_second\":{\"count\":1") != NULL);
    CHECK(strstr(stats.p, "\"api_finish_stop\":{\"count\":1}") != NULL);
    // with the MTP head the one drafting step kept 2 of the draft ("o", "l"; "a" was drawn): count 2. Without it
    // nothing was kept, and a zero counter is left out of the JSON altogether.
    CHECK(spec_on ? strstr(stats.p, "\"api_spec_kept\":{\"count\":2}") != NULL
                  : strstr(stats.p, "\"api_spec_kept\"") == NULL);
    // (PR-05) the head's figures reach the registry only when the request speculated: the counters as deltas of
    // the photograph (GPU costs in integer ms: the mean per cycle is ms/cycles over any span), the rate
    // kept/proposed, the prefix distribution in execution order, and each cycle's wall time
    if (spec_on) {
        CHECK(strstr(stats.p, "\"spec_cycles\":{\"count\":2}") != NULL);
        CHECK(strstr(stats.p, "\"spec_proposed\":{\"count\":4}") != NULL);
        CHECK(strstr(stats.p, "\"spec_gpu_verify_ms\":{\"count\":20}") != NULL);
        CHECK(strstr(stats.p, "\"spec_gpu_draft_ms\":{\"count\":10}") != NULL);
        CHECK(strstr(logged_stats, "\"spec_cycles\":{\"count\":2}") != NULL);
        CHECK(strstr(logged_stats, "\"spec_gpu_draft_ms\":{\"count\":10}") != NULL);
        CHECK(strstr(stats.p, "\"spec_k_requested\":{\"count\":2,\"mean\":2.5") != NULL);
        CHECK(strstr(stats.p, "\"spec_k_effective\":{\"count\":2,\"mean\":1.5") != NULL);
        CHECK(strstr(stats.p, "\"spec_k_up\":{\"count\":1}") != NULL);
        CHECK(strstr(stats.p, "\"spec_k_down\":{\"count\":2}") != NULL);
        CHECK(strstr(stats.p, "\"spec_k_revert\":{\"count\":3}") != NULL);
        CHECK(strstr(stats.p, "\"spec_fallback\":{\"count\":1}") != NULL);
        CHECK(strstr(stats.p, "\"spec_draft_seconds\":{\"count\":2,\"mean\":0.02") != NULL);
        CHECK(strstr(stats.p, "\"spec_verify_seconds\":{\"count\":2,\"mean\":0.04") != NULL);
        CHECK(strstr(stats.p, "\"spec_acceptance_rate\":{\"count\":1,\"mean\":0.75") != NULL);
        CHECK(strstr(stats.p, "\"spec_accepted_prefix\":{\"count\":2,\"mean\":1.5") != NULL);
        CHECK(strstr(stats.p, "\"spec_step_seconds\":{\"count\":2,\"mean\":0.05") != NULL);
    } else {
        CHECK(strstr(stats.p, "\"spec_cycles\"") == NULL);
        CHECK(strstr(stats.p, "\"spec_step_seconds\"") == NULL);
    }
    // the metrics come out sorted by name, whatever order they were recorded in
    CHECK(strstr(stats.p, "\"api_token_gap_seconds\":{\"count\":3") != NULL);
    CHECK(strstr(logged_stats, "\"api_completion_tokens\":{\"count\":4}") != NULL);
    const char* ct = strstr(stats.p, "\"api_completion_tokens\"");
    const char* pt = strstr(stats.p, "\"api_prompt_tokens\"");
    const char* tps = strstr(stats.p, "\"api_tokens_per_second\"");
    CHECK(ct && pt && tps && ct < pt && pt < tps);
    sb_free(&stats);
}

static void test_length(void) {
    static const uint32_t sc[] = {'H' + 1, 'e' + 1, 'l' + 1, 'l' + 1, 'o' + 1};
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"max_tokens\":3}", sc, 5);
    CHECK(strstr(wire, "\"content\":\"Hel\"") != NULL);
    CHECK(strstr(wire, "\"finish_reason\":\"length\"") != NULL);
    CHECK(strstr(wire, "\"completion_tokens\":3") != NULL);
}

static void test_stream(void) {
    static const uint32_t sc[] = {'A' + 1, 500, 501, 'B' + 1};
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"stream\":true}", sc, 4);
    CHECK(strstr(wire, "Content-Type: text/event-stream") != NULL);
    const char* role = strstr(wire, "\"delta\":{\"role\":\"assistant\"}");
    CHECK(role != NULL);
    CHECK(strstr(wire, "\"content\":\"A\"") != NULL);
    // the split é arrives as one event, whole
    CHECK(strstr(wire, "\"content\":\"\xc3\xa9\"") != NULL);
    CHECK(strstr(wire, "\"content\":\"B\"") != NULL);
    CHECK(strstr(wire, "\"finish_reason\":\"stop\"") != NULL);
    CHECK(strstr(wire, "data: [DONE]\n\n") != NULL);
    CHECK(strstr(wire, "data: [DONE]\n\n") > strstr(wire, "\"finish_reason\":\"stop\""));
    CHECK(strstr(body_of(wire), "\"content\":\"\xc3\xa9\"") != NULL);
}

static void test_errors(void) {
    int cleared = msgs_cleared, begun = chat_begun;
    run_job("{\"messages\":[]}", NULL, 0);
    CHECK(strncmp(wire, "HTTP/1.1 400 Bad Request", 23) == 0);
    CHECK(strstr(wire, "\"type\":\"invalid_request_error\"") != NULL);

    eng.ctx_limit = 100;
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"max_tokens\":200}", NULL, 0);
    CHECK(strncmp(wire, "HTTP/1.1 400 Bad Request", 23) == 0);
    CHECK(strstr(wire, "context_length_exceeded") != NULL);
    eng.ctx_limit = 4096;
    CHECK(msgs_cleared == cleared && chat_begun == begun);   // a refused request leaves the conversation on screen

    // P3-13: this host build has no GARLIC_EXPERIMENTAL_LOOP, so a request with a "loop" field is refused before the
    // engine is touched (the valid / malformed cases of the field are the parser's and engine's tests)
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"loop\":{\"start\":12,\"end\":23,\"passes\":2}}", NULL, 0);
    CHECK(strncmp(wire, "HTTP/1.1 400 Bad Request", 23) == 0);
    CHECK(strstr(wire, "\"code\":\"loop_unavailable\"") != NULL);
    CHECK(engine_calls == 0 && msgs_cleared == cleared && chat_begun == begun && busy_released == 1);
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"loop\":{}}", NULL, 0);
    CHECK(strstr(wire, "\"code\":\"loop_unavailable\"") != NULL);

    static const uint32_t sc[] = {'A' + 1};
    fail_engine_at = 1;
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}", sc, 1);
    fail_engine_at = -1;
    CHECK(strncmp(wire, "HTTP/1.1 500", 12) == 0);
    CHECK(strstr(wire, "mock GPU fault") != NULL);
    CHECK(pos == 0);
}


static void test_error_reply_disconnect(void) {
    const uint32_t sc[]={'A'+1,'B'+1};
    for(int stage=0;stage<2;stage++) {
        fail_engine_at=2; sends_left=0; response_oom=stage ? 3 : 0;
        run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}",sc,2);
        fail_engine_at=-1; sends_left=-1; response_oom=0;
        CHECK(strstr(logged_stats,"\"api_finish_disconnected\":{\"count\":1}")!=NULL);
        CHECK(strstr(logged_stats,"\"api_client_disconnected\":{\"count\":1}")!=NULL);
    }
}
static void test_stream_error(void) {
    static const uint32_t sc[] = {'A' + 1, 'B' + 1};
    fail_engine_at = 2;   // the second step (after the first token) fails
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"stream\":true}", sc, 2);
    fail_engine_at = -1;
    CHECK(strstr(wire, "\"message\":\"mock GPU fault\"") != NULL);
    CHECK(strstr(wire, "data: [DONE]") == NULL);   // a failed stream does not pretend to finish
}

static void test_client_gone(void) {
    // the header and the role event go out; the client leaves before the first text event
    static const uint32_t sc[] = {'A' + 1, 'B' + 1, 'C' + 1};
    memset(wire, 0, sizeof(wire));
    wire_n = 0;
    sends_left = 4; // header plus role prefix/JSON/delimiter
    script = sc;
    script_len = 3;
    script_k = 0;
    engine_calls = 0;
    ApiJob job;
    memset(&job, 0, sizeof(job));
    const char* body = "{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"stream\":true}";
    job.body = (char*)body;
    job.body_len = strlen(body);
    job.fd = 7;
    api_job(&job);
    sends_left = -1;
    CHECK(engine_calls == 1);                       // the prefill only: no more tokens for a client that left
    CHECK(strstr(wire, "data: [DONE]") == NULL);
    CHECK(pos == 0);
}

static void test_disconnect_boundaries(void) {
    static const uint32_t sc[] = {'A'+1,'B'+1,'C'+1,'D'+1,'E'+1,'F'+1};
    for(int stream=0;stream<=1;stream++) for(int phase=0;phase<=2;phase++) {
        disconnect_after_call=phase; // before entry, during prefill, during a decode step
        int begun=chat_begun, ended=chat_ended;
        char body[160];
        snprintf(body,sizeof(body),"{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"stream\":%s}",
                 stream ? "true" : "false");
        run_job(body,sc,6);
        CHECK(engine_calls==phase && disconnect_seen);
        if(!stream || phase<2) CHECK(wire_n==0);
        CHECK(strstr(wire,"data: [DONE]")==NULL);
        CHECK(pos==0 && eng.lora==NULL && lora_reg.gen==NULL);
        CHECK(chat_begun-begun==(phase ? 1 : 0));
        CHECK(chat_ended-ended==(phase ? 1 : 0));
        Sb stats; sb_init(&stats); telemetry_json(&api_tel,&stats);
        CHECK(strstr(stats.p,"\"api_client_disconnected\":{\"count\":1}")!=NULL);
        CHECK(strstr(stats.p,"api_finish_length")==NULL && strstr(stats.p,"api_finish_stop\"")==NULL);
        if(phase==2) {
            CHECK(strstr(stats.p,"\"api_finish_disconnected\":{\"count\":1}")!=NULL);
            CHECK(strstr(stats.p,"\"api_completion_tokens\":{\"count\":1}")!=NULL);
        }
        sb_free(&stats);
        disconnect_after_call=-1;
    }
    // send failures also classify whole replies and the SSE completion tail as disconnected.
    for(int stream=0;stream<=1;stream++) {
        sends_left=stream ? 7 : 0; // header + role and text (three writes each); final event fails
        char body[180];
        snprintf(body,sizeof(body),"{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"max_tokens\":1,\"stream\":%s}",
                 stream ? "true" : "false");
        run_job(body,sc,6); sends_left=-1;
        CHECK(strstr(wire,"data: [DONE]")==NULL);
        CHECK(strstr(logged_stats,"\"api_client_disconnected\":{\"count\":1}")!=NULL);
        CHECK(strstr(logged_stats,"\"api_finish_disconnected\":{\"count\":1}")!=NULL);
        CHECK(pos==0 && eng.lora==NULL && lora_reg.gen==NULL);
    }
}

static void test_prefill_timing(void) {
    static const uint32_t sc[] = {'A'+1,'B'+1,'C'+1};
    const char* body="{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}";
    const char* names[]={"api_prefill_seconds","api_prefill_failed_seconds","api_prefill_cancel_seconds"};
    mock_prefill_seconds=1.75; // plus 0.5 from the existing fake clock's call increment
    for(int outcome=0;outcome<4;outcome++) {
        fail_engine_at=(outcome==1 || outcome==3) ? 1 : -1;
        disconnect_after_call=(outcome>=2) ? 1 : -1;
        run_job(body,sc,3);
        const char* selected=names[outcome==3 ? 1 : outcome];
        int attempts=0, samples=0;
        for(int i=0;i<api_tel.n;i++) {
            TelemetryMetric* m=&api_tel.m[i];
            if(!strcmp(m->name,"api_prefill_attempts")) { attempts++; CHECK(m->is_counter && m->counter==1); }
            for(int j=0;j<3;j++) if(!strcmp(m->name,names[j])) {
                samples++;
                CHECK(!strcmp(m->name,selected));
                CHECK(m->seen==1 && m->sum==2.25 && m->min==2.25 && m->max==2.25);
            }
        }
        CHECK(attempts==1 && samples==1);
        CHECK(strlen(selected)<TELEMETRY_MAX_NAME);
        CHECK(chat_begun==chat_ended && eng.lora==NULL && lora_reg.gen==NULL);
        if(outcome) CHECK(engine_calls==1);
        if(outcome>=2) CHECK(wire_n==0);
        if(outcome==3) CHECK(strstr(logged_stats,"\"api_client_disconnected\":{\"count\":1}")!=NULL);
    }
    // A later decode failure/reset must not reclassify the already successful prefill.
    for(int later=0;later<2;later++) {
        fail_engine_at=later ? -1 : 2;
        disconnect_after_call=later ? 2 : -1;
        run_job(body,sc,3);
        CHECK(strstr(logged_stats,"\"api_prefill_seconds\":{\"count\":1,\"mean\":2.25")!=NULL);
        CHECK(strstr(logged_stats,"api_prefill_failed_seconds")==NULL);
        CHECK(strstr(logged_stats,"api_prefill_cancel_seconds")==NULL);
    }
    fail_engine_at=-1; disconnect_after_call=0;
    run_job(body,sc,3); // no engine call, no prefill attempt or timing
    for(int i=0;i<api_tel.n;i++) CHECK(strncmp(api_tel.m[i].name,"api_prefill",11)!=0);
    CHECK(engine_calls==0);
    disconnect_after_call=-1;
    run_job("{\"messages\":[]}",NULL,0);
    CHECK(engine_calls==0 && api_tel.n==0);
    mock_prefill_seconds=0;
}

// Several tokens per step: the reply is the same, in fewer steps, and never past max_tokens.
static void test_spec(void) {
    if (!spec_on) return;
    static const uint32_t sc[] = {'H' + 1, 'o' + 1, 'l' + 1, 'a' + 1, ' ' + 1, 'P' + 1, 'S' + 1, '4' + 1};
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"max_tokens\":64}", sc, 8);
    CHECK(strstr(wire, "\"content\":\"Hola PS4\"") != NULL);
    CHECK(strstr(wire, "\"finish_reason\":\"stop\"") != NULL);
    CHECK(strstr(wire, "\"completion_tokens\":8") != NULL);
    CHECK(engine_calls == 1 + 3);   // the prompt, then H + ol, a + " P", S + 4 (8 steps one token at a time)
    CHECK(fed == 8);
    // the draft's tokens the model read: 2 ("ol") + 2 (" P") + 1 ("4") = 5 over the three steps (fed - 3 steps)
    {
        Sb stats;
        sb_init(&stats);
        telemetry_json(&api_tel, &stats);
        CHECK(stats.p && strstr(stats.p, "\"api_spec_kept\":{\"count\":5}") != NULL);
        sb_free(&stats);
    }

    spec_keep = 8;   // the draft would keep more than max_tokens allows
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"max_tokens\":4}", sc, 8);
    spec_keep = 2;
    CHECK(strstr(wire, "\"content\":\"Hola\"") != NULL);
    CHECK(strstr(wire, "\"finish_reason\":\"length\"") != NULL);
    CHECK(strstr(wire, "\"completion_tokens\":4") != NULL);
    CHECK(fed == 4);   // the model read what was written, nothing more

    // a draft never holds the end of the turn; if one did, the reply would end there all the same
    static const uint32_t end_in_draft[] = {'A' + 1, 'B' + 1, IM_END, 'C' + 1};
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}]}", end_in_draft, 4);
    CHECK(strstr(wire, "\"content\":\"AB\"") != NULL);
    CHECK(strstr(wire, "\"finish_reason\":\"stop\"") != NULL);
    CHECK(strstr(wire, "\"completion_tokens\":2") != NULL);
}

// Circle on the controller: the reply ends there, cut short as by max_tokens, and the client gets what was written.
static void test_stop(void) {
    static const uint32_t sc[] = {'A' + 1, 'B' + 1, 'C' + 1, 'D' + 1, 'E' + 1, 'F' + 1};
    stop_at = 2;
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}", sc, 6);
    // one token per step stops at "AB"; with the MTP head the first step had already given "BCD" (B, C kept; D drawn)
    CHECK(strstr(wire, spec_on ? "\"content\":\"ABCD\"" : "\"content\":\"AB\"") != NULL);
    CHECK(strstr(wire, "\"finish_reason\":\"length\"") != NULL);
    CHECK(strstr(wire, "HTTP/1.1 200 OK") != NULL);

    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"stream\":true}", sc, 6);
    stop_at = -1;
    CHECK(strstr(wire, "\"content\":\"A\"") != NULL);
    CHECK(strstr(wire, "\"content\":\"F\"") == NULL);
    CHECK(strstr(wire, "\"finish_reason\":\"length\"") != NULL);
    CHECK(strstr(wire, "data: [DONE]\n\n") != NULL);   // the stream closes as usual
    CHECK(pos == 0);
}

static void test_utf8(void) {
    CHECK(api_utf8_whole((const uint8_t*)"\xc3", 1) == 0);
    CHECK(api_utf8_whole((const uint8_t*)"a\xc3", 2) == 1);
    CHECK(api_utf8_whole((const uint8_t*)"\xc3\xa9", 2) == 2);
    CHECK(api_utf8_whole((const uint8_t*)"\xf0\x9f\x98", 3) == 0);
    CHECK(api_utf8_whole((const uint8_t*)"ab", 2) == 2);
}

// (audit PR-05) the window must read what the RUN did, not an emission order: the same prefix multiset in two
// opposite execution orders -- 600 cycles keeping 40 early drafts and 560 late duds, then the kept drafts late --
// must give p95 0 and then p95 1 (the engine's ring only keeps the last 512 cycles, which is exactly the case)
static void test_spec_windows(void) {
    static const uint32_t sc[] = {'H' + 1, 'o' + 1};
    const char* body = "{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"max_tokens\":5}";
    const char* body_nospec = "{\"messages\":[{\"role\":\"user\",\"content\":\"y\"}],\"max_tokens\":3}";

    // request A: the kept drafts happened first -- the ring's 512 slots are all duds, so p95 0
    memset(&spec_figures_mock, 0, sizeof(spec_figures_mock));
    spec_figures_mock.cycles = 600;
    spec_figures_mock.proposed = 600;
    spec_figures_mock.kept = 40;
    spec_figures_mock.j_n = spec_figures_mock.w_n = SPEC_FIG_RING;
    for (int i = 0; i < SPEC_FIG_RING; i++) spec_figures_mock.w_ms_seq[i] = 5;
    run_job(body, sc, 2);
    Sb a;
    sb_init(&a);
    telemetry_json(&api_tel, &a);
    CHECK(strstr(a.p, "\"spec_accepted_prefix\":{\"count\":512") != NULL);
    CHECK(strstr(a.p, "\"p95\":0") != NULL);
    sb_free(&a);

    // a request without the head runs no cycle: the head's figures stay exactly as they were
    memset(&spec_figures_mock, 0, sizeof(spec_figures_mock));
    Sb before;
    sb_init(&before);
    telemetry_json(&api_tel, &before);
    ApiJob job;
    memset(&job, 0, sizeof(job));
    static char body_copy[128];
    snprintf(body_copy, sizeof(body_copy), "%s", body_nospec);
    job.body = body_copy;
    job.body_len = strlen(body_copy);
    job.fd = 7;
    memset(wire, 0, sizeof(wire));
    wire_n = 0;
    script = sc;
    script_len = 2;
    script_k = 0;
    engine_calls = 0;
    fed = 0;
    api_job(&job);   // (no telemetry_init: the same registry the previous request filled)
    Sb after;
    sb_init(&after);
    telemetry_json(&api_tel, &after);
    const char* cyc = strstr(before.p, "\"spec_cycles\":{\"count\":");
    size_t n = (size_t)(strstr(cyc, ",") - cyc);
    CHECK(cyc && (size_t)(strstr(after.p, "\"spec_cycles\"") - after.p) < after.n);
    CHECK(!strncmp(strstr(after.p, "\"spec_cycles\":{\"count\":"), cyc, n + 1));   // (same counter text: unchanged)
    sb_free(&before);
    sb_free(&after);

    // request B: the same counts, the kept drafts LAST -- the window flushed A's out, and now it holds them
    memset(&spec_figures_mock, 0, sizeof(spec_figures_mock));
    spec_figures_mock.cycles = 600;
    spec_figures_mock.proposed = 600;
    spec_figures_mock.kept = 40;
    spec_figures_mock.j_n = spec_figures_mock.w_n = SPEC_FIG_RING;
    for (int i = SPEC_FIG_RING - 40; i < SPEC_FIG_RING; i++) spec_figures_mock.j_seq[i] = 1;
    for (int i = 0; i < SPEC_FIG_RING; i++) spec_figures_mock.w_ms_seq[i] = 5;
    run_job(body, sc, 2);
    Sb b;
    sb_init(&b);
    telemetry_json(&api_tel, &b);
    const char* ap = strstr(b.p, "\"spec_accepted_prefix\"");
    CHECK(ap && strstr(ap, "\"count\":512") != NULL && strstr(ap, "\"p95\":1") != NULL);
    CHECK(strstr(b.p, "\"spec_gpu_verify_ms\":{\"count\":") == NULL);   // (the GPU totals were never fed: absent)
    sb_free(&b);
}

static void test_lora_normal_gate(void) {
    const char* body="{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"max_tokens\":3}";
    const uint32_t sc[]={'a'+1,'b'+1};
    memset(&lora_reg,0,sizeof(lora_reg));
    LoraEntry* entry=&lora_reg.entry[0];entry->state=LORA_ACTIVE;lora_reg.active=entry;
    strcpy(entry->manifest.name,"fixture");
    memset(&spec_figures_mock,0,sizeof(spec_figures_mock));
    for(int mode=SPEC_BENCH_CONFIGURED;mode<=SPEC_BENCH_NORMAL;mode++) {
        bench_mode=(SpecBenchMode)mode;int spec_before=spec_step_calls;run_job(body,sc,2);
        CHECK(strstr(wire,"200 OK") && applied_mode==SPEC_BENCH_NORMAL);
        CHECK(spec_step_calls==spec_before);
        CHECK(entry->refs==0 && eng.lora==NULL && lora_reg.gen==NULL);
        Sb stats;sb_init(&stats);telemetry_json(&api_tel,&stats);
        CHECK(strstr(stats.p,"lora_normal_requests") && strstr(stats.p,"api_lora_prefill_dispatches"));sb_free(&stats);
    }
    for(int mode=SPEC_BENCH_FIXED;mode<=SPEC_BENCH_ADAPTIVE_UNTRACED;mode++) {
        bench_mode=(SpecBenchMode)mode;int begun=chat_begun;run_job(body,sc,2);
        CHECK(strstr(wire,"lora_spec_unvalidated") && engine_calls==0 && chat_begun==begun);
        CHECK(entry->refs==0 && lora_reg.gen==NULL);
    }
    int saved_spec_on=spec_on;
    spec_on=1;
    bench_mode=SPEC_BENCH_LORA_SPEC_FIXED;
    int spec_before=spec_step_calls;
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"max_tokens\":4}",sc,2);
    CHECK(strstr(wire,"200 OK") && applied_mode==SPEC_BENCH_LORA_SPEC_FIXED && spec_step_calls>spec_before);
    CHECK(entry->refs==0 && eng.lora==NULL && lora_reg.gen==NULL);
    {
        Sb stats;sb_init(&stats);telemetry_json(&api_tel,&stats);
        CHECK(strstr(stats.p,"lora_spec_requests") && strstr(stats.p,"bench_mode_lora_spec_fixed"));
        sb_free(&stats);
    }
    lora_reg.active=NULL;
    bench_mode=SPEC_BENCH_LORA_SPEC_FIXED;
    {
        int begun=chat_begun;
        run_job(body,sc,2);
        CHECK(strstr(wire,"503 Service Unavailable") && strstr(wire,"lora_spec_requires_adapter") &&
              engine_calls==0 && chat_begun==begun && busy_released>=1);
    }
    lora_reg.active=entry;
    lora_spec_default=1;
    bench_mode=SPEC_BENCH_CONFIGURED;
    spec_before=spec_step_calls;
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"max_tokens\":4}",sc,2);
    CHECK(strstr(wire,"200 OK") && applied_mode==SPEC_BENCH_LORA_SPEC_FIXED && spec_step_calls>spec_before);
    CHECK(entry->refs==0 && eng.lora==NULL && lora_reg.gen==NULL);
    bench_mode=SPEC_BENCH_NORMAL;
    int spec_before_norm=spec_step_calls;
    run_job(body,sc,2);
    CHECK(strstr(wire,"200 OK") && applied_mode==SPEC_BENCH_NORMAL && spec_step_calls==spec_before_norm);
    lora_spec_default=0;
    lora_reg.active=NULL;
    spec_on=saved_spec_on;
    bench_mode=SPEC_BENCH_CONFIGURED;run_job(body,sc,2);
    CHECK(strstr(wire,"200 OK") && applied_mode==SPEC_BENCH_CONFIGURED && eng.lora==NULL);
}

// ---- s058 (host review, build/hardware-s058/gpu-lifetime-review): the engine's gpu_pending marks a submission
// whose outcome is unknown (a submit refused after arming, or a submit_wait timeout); the mock sets it exactly
// so (fail_ambiguous). Nothing here classifies by the error's text: the flag alone decides. On it, the job must
// keep the generation's ref and every allocation and halt before ANY cleanup; with the flag clear, the safe
// pre-submit failures end the generation exactly as before.

static char fixture_mem[256];
static int fixture_frees;
static void fixture_free(void* user, void* p, uint64_t bytes) {
    (void)user;
    (void)bytes;
    if (p == fixture_mem) fixture_frees++;
}

// one live, active adapter with its memory resident, as production stages one (main.c wires the arena's free)
static LoraEntry* fixture_adapter(void) {
    memset(&lora_reg, 0, sizeof(lora_reg));
    fixture_frees = 0;
    lora_registry_init(&lora_reg, sizeof(fixture_mem), NULL, fixture_free, NULL);
    LoraEntry* entry = &lora_reg.entry[0];
    entry->state = LORA_ACTIVE;
    strcpy(entry->manifest.name, "fixture");
    entry->mem = fixture_mem;
    entry->reserved = sizeof(fixture_mem);
    lora_reg.used = entry->reserved;
    lora_reg.n = 1;
    lora_reg.active = entry;
    return entry;
}

// An ambiguous prefill failure with a live adapter: the client still gets the 500, then the CPU halts with the
// ref taken, the plan pointer, the memory and the screen's busy state exactly as the fault left them.
static void test_gpu_lifetime_ambiguous_adapter(void) {
    static const uint32_t sc[] = {'A' + 1};
    LoraEntry* entry = fixture_adapter();
    fail_engine_at = 1;
    fail_ambiguous = 1;
    int begun = chat_begun, ended = chat_ended, halted0 = halts, resets0 = resets;
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}", sc, 1);
    fail_engine_at = -1;
    fail_ambiguous = 0;
    CHECK(job_halted && halts == halted0 + 1);         // the CPU stopped (the real show_error never returns)
    CHECK(!strcmp(halt_message, "mock GPU fault"));    // (the halt carries the engine's error as it is)
    CHECK(strncmp(wire, "HTTP/1.1 500", 12) == 0);     // (the client was told before the halt)
    CHECK(resets == resets0 + 1);                      // (the job's own reset ran; nothing ran after the fault)
    CHECK(eng.lora != NULL);                           // the plan pointer stays
    CHECK(lora_reg.gen == entry && entry->refs == 1);  // the generation's ref is NOT released
    CHECK(entry->state == LORA_ACTIVE);                // and the adapter was not retired
    CHECK(fixture_frees == 0 && lora_reg.freed == 0);  // no memory went back to the arena
    CHECK(busy_released == 0);
    CHECK(chat_begun == begun + 1 && chat_ended == ended);   // api_chat_end never ran: the API stays busy

    // What the main loop would find if it could run (it cannot: the CPU is stopped): the retained ref still
    // pins the memory, so even the deactivate frontier cannot free what the GPU may be reading.
    char reason[LORA_REASON];
    CHECK(lora_deactivate(&lora_reg, reason, sizeof(reason)) == 0);
    CHECK(fixture_frees == 0 && entry->mem != NULL && entry->state == LORA_RETIRING);
    // (teardown of the simulated registry only: in production nothing runs after the halt)
    lora_generation_end(&lora_reg);
    CHECK(fixture_frees == 1 && lora_reg.freed == 1 && entry->state == LORA_ABSENT && entry->refs == 0);
    lora_reg.active = NULL;
}

// A safe failure (refused before any submission) with a live adapter must end the generation exactly as before:
// the ref goes back at the normal boundary, the adapter stays active and resident, and no halt happens.
static void test_gpu_lifetime_safe_adapter(void) {
    static const uint32_t sc[] = {'A' + 1};
    LoraEntry* entry = fixture_adapter();
    int begun = chat_begun, ended = chat_ended, halted0 = halts;
    fail_engine_at = 1;   // (fail_ambiguous 0: the plain fault, as a refusal before any submission)
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}", sc, 1);
    fail_engine_at = -1;
    CHECK(!job_halted && halts == halted0);
    CHECK(strncmp(wire, "HTTP/1.1 500", 12) == 0);
    CHECK(eng.lora == NULL && lora_reg.gen == NULL && entry->refs == 0);   // (released, as before the guard)
    CHECK(entry->state == LORA_ACTIVE && entry->mem == fixture_mem);       // (still active, nothing freed)
    CHECK(fixture_frees == 0 && lora_reg.freed == 0);
    CHECK(busy_released >= 1 && wire_n_at_release == 0);
    CHECK(chat_begun == begun + 1 && chat_ended == ended + 1);   // (the screen got its turn back)
    lora_reg.active = NULL;
}

// The base model (no adapter) is protected the same way: nothing to retain, but the halt still precedes every
// cleanup and the screen stays busy.
static void test_gpu_lifetime_ambiguous_base(void) {
    static const uint32_t sc[] = {'A' + 1};
    memset(&lora_reg, 0, sizeof(lora_reg));
    int begun = chat_begun, ended = chat_ended, halted0 = halts;
    fail_engine_at = 1;
    fail_ambiguous = 1;
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}", sc, 1);
    fail_engine_at = -1;
    fail_ambiguous = 0;
    CHECK(job_halted && halts == halted0 + 1);
    CHECK(strncmp(wire, "HTTP/1.1 500", 12) == 0);
    CHECK(eng.lora == NULL && lora_reg.gen == NULL);   // (there was never an adapter to retain)
    CHECK(busy_released == 0);
    CHECK(chat_begun == begun + 1 && chat_ended == ended);
}

// Success with a live adapter: the whole request is unchanged, and the ref is released at the normal boundary
// only.
static void test_gpu_lifetime_success_adapter(void) {
    static const uint32_t sc[] = {'A' + 1, 'B' + 1, 'C' + 1};
    LoraEntry* entry = fixture_adapter();
    int begun = chat_begun, ended = chat_ended, halted0 = halts;
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"max_tokens\":3}", sc, 3);
    CHECK(!job_halted && halts == halted0);
    CHECK(strstr(wire, "HTTP/1.1 200 OK") != NULL && strstr(wire, "\"content\":\"ABC\"") != NULL);
    CHECK(eng.lora == NULL && lora_reg.gen == NULL && entry->refs == 0);
    CHECK(entry->state == LORA_ACTIVE && entry->mem == fixture_mem && fixture_frees == 0);
    CHECK(busy_released >= 1 && wire_n_at_release == 0);
    CHECK(chat_begun == begun + 1 && chat_ended == ended + 1);
    lora_reg.active = NULL;
}

static void test_bench(void) {
    const char* body = "{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"max_tokens\":1}";
    const uint32_t sc[] = {'a'+1};
    for (int i=0;i<4;i++) {
        bench_mode=(SpecBenchMode)i;
        int applied=bench_applied;
        run_job(body,sc,1);
        CHECK(strstr(wire,"200 OK")!=NULL);
        CHECK(bench_applied==applied+1 && engine_calls==1);
        CHECK(bench_order_errors==0);
        Sb stats; sb_init(&stats); telemetry_json(&api_tel,&stats);
        const char* names[]={"bench_mode_normal","bench_mode_fixed","bench_mode_adaptive","bench_mode_adapt_untraced"};
        for(int j=0;j<4;j++) CHECK((strstr(stats.p,names[j])!=NULL)==(i==j));
        sb_free(&stats);
    }
    bench_invalid=1;
    int begun=chat_begun, applied=bench_applied;
    run_job(body,sc,1);
    CHECK(strstr(wire,"invalid_bench_config")!=NULL);
    CHECK(chat_begun==begun && bench_applied==applied && engine_calls==0);
    bench_invalid=0;
    bench_unavailable=1;
    trace_enabled=1;
    run_job(body,sc,1);
    CHECK(strstr(wire,"bench_unavailable")!=NULL);
    CHECK(engine_calls==0 && chat_begun==chat_ended);
    CHECK(eng.lora==NULL && lora_reg.gen==NULL);
    CHECK(!logged_policy[0]);
    trace_enabled=0;
    bench_unavailable=0;
    bench_mode=SPEC_BENCH_CONFIGURED;
    trace_enabled=1;
    memset(&policy_mock,0,sizeof(policy_mock));
    policy_mock.warm_n=1; policy_mock.warm[0]=0.03125;
    run_job(body,sc,1); // trace must survive even when no speculative cycle completed
    CHECK(strstr(logged_policy,"\"warmup_seconds\":[0.03125]")!=NULL);
    CHECK(strstr(logged_policy,"\"request_id\":\"chatcmpl-")!=NULL);
    CHECK(policy_logged_after_reply);
    trace_enabled=0;
    run_job(body,sc,1);
    CHECK(!logged_policy[0]); // fixed requests cannot inherit the previous trace
}

static void test_busy_release_order(void) {
    static const uint32_t sc[] = {'O' + 1, 'K' + 1};
    int saved_spec = spec_on;
    spec_on = 0;
    trace_enabled = 1;
    memset(&policy_mock, 0, sizeof(policy_mock));
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"max_tokens\":4}", sc, 2);
    CHECK(!job_halted && busy_released >= 1);
    CHECK(wire_n_at_release == 0);
    CHECK(strstr(wire, "HTTP/1.1 200 OK") != NULL && policy_logged_after_reply);
    trace_enabled = 0;

    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"max_tokens\":4,\"stream\":true}", sc, 2);
    CHECK(!job_halted && busy_released >= 1);
    CHECK(busy_released_before_done);
    CHECK(strstr(wire, "data: [DONE]\n\n") != NULL);
    spec_on = saved_spec;
}

static void test_response_oom(void) {
    static const uint32_t sc[]={'A'+1,'B'+1};
    for(int stage=1;stage<=6;stage++) {
        response_oom=stage; oom_injected=0;
        int generation=stage<=2 || stage>=5;
        run_job(generation ? "{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}" : "{\"messages\":[]}",sc,2);
        response_oom=0;
        const char* status="HTTP/1.1 500 Internal Server Error";
        CHECK(!strncmp(wire,status,strlen(status)));
        CHECK(oom_injected>0);
        CHECK(strstr(wire,"out_of_memory")!=NULL);
        JNode p[64]; CHECK(json_parse(body_of(wire),strlen(body_of(wire)),p,64)>=0);
        const char* length=strstr(wire,"Content-Length: ");
        CHECK(length && strtoul(length+16,NULL,10)==strlen(body_of(wire)));
        if(generation) {
            CHECK(strstr(logged_stats,"\"api_finish_error\":{\"count\":1}")!=NULL);
            CHECK(strstr(logged_stats,"api_client_disconnected")==NULL);
        }
        CHECK(pos==0 && eng.lora==NULL && lora_reg.gen==NULL);
    }
    response_oom=1; wire_fail=1;
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}",sc,2);
    response_oom=wire_fail=0;
    CHECK(wire_n==0 && strstr(logged_stats,"\"api_finish_disconnected\":{\"count\":1}")!=NULL);
    CHECK(pos==0 && eng.lora==NULL && lora_reg.gen==NULL);
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}",sc,2);
    CHECK(strstr(wire,"HTTP/1.1 200 OK")!=NULL && strstr(wire,"out_of_memory")==NULL);
}

static void test_buffer_sse_oom(void) {
    static const uint32_t sc[]={500,501,'A'+1,'B'+1};
    for(int stage=7;stage<=19;stage++) {
        response_oom=stage; oom_injected=0;
        fail_engine_at=(stage==10 || stage==17) ? 2 : -1;
        run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"stream\":true}",sc,4);
        response_oom=0; fail_engine_at=-1;
        CHECK(oom_injected>0);
        CHECK(strstr(wire,"HTTP/1.1 200 OK")!=NULL);
        CHECK(strstr(wire,"HTTP/1.1 500")==NULL && strstr(wire,"[DONE]")==NULL);
        CHECK(strstr(wire,"out_of_memory")!=NULL);
        int errors=0, events=0;
        const char* p=body_of(wire);
        while((p=strstr(p,"data: "))!=NULL) {
            p+=6; const char* end=strchr(p,'\n'); CHECK(end!=NULL); if(!end) break;
            JNode nodes[128]; int root=json_parse(p,(size_t)(end-p),nodes,128);
            CHECK(root>=0); if(root>=0 && json_get(nodes,root,"error")>=0) errors++;
            events++; p=end+1;
        }
        CHECK(errors==1 && events>0);
        CHECK(strstr(logged_stats,"\"api_finish_error\":{\"count\":1}")!=NULL);
        CHECK(strstr(logged_stats,"api_client_disconnected")==NULL);
        CHECK(pos==0 && eng.lora==NULL && lora_reg.gen==NULL);
        if(stage!=9 && stage!=16) CHECK(engine_calls<=2);
    }
    const int stages[]={11,12,13,18,19};
    for(unsigned i=0;i<sizeof(stages)/sizeof(stages[0]);i++) {
        response_oom=stages[i]; oom_injected=0;
        run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}]}",sc,4);
        response_oom=0;
        CHECK(oom_injected>0 && strstr(wire,"HTTP/1.1 500 Internal Server Error")!=NULL);
        CHECK(strstr(wire,"out_of_memory")!=NULL);
        JNode nodes[64]; CHECK(json_parse(body_of(wire),strlen(body_of(wire)),nodes,64)>=0);
        CHECK(strstr(logged_stats,"\"api_finish_error\":{\"count\":1}")!=NULL);
        CHECK(pos==0 && eng.lora==NULL && lora_reg.gen==NULL);
    }
    // Local OOM is only a disconnect if sending the static error actually fails.
    response_oom=7; sends_left=1; // the SSE header succeeds, the OOM event fails
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"stream\":true}",sc,4);
    response_oom=0; sends_left=-1;
    CHECK(engine_calls==1 && strstr(wire,"[DONE]")==NULL);
    CHECK(strstr(logged_stats,"\"api_finish_disconnected\":{\"count\":1}")!=NULL);
    CHECK(pos==0 && eng.lora==NULL && lora_reg.gen==NULL);
    // The next stream is intact, including a UTF-8 code point split over two tokens.
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"x\"}],\"stream\":true}",sc,4);
    CHECK(strstr(wire,"\xc3\xa9")!=NULL && strstr(wire,"[DONE]")!=NULL);
    CHECK(strstr(wire,"out_of_memory")==NULL);
}

// The prompt is built in api_ids[16384]: a body whose text fits API_MAX_TEXT but whose ids do not fit the buffer
// must be refused (400) and never built past the array. The mock tokenizer copies one id per byte and stops at
// max, as tok_encode does, so the byte count is the id count.
static void test_prompt_budget(void) {
    enum { MESSAGES = 330, TEXT = 40 };
    const char* content = "0123456789012345678901234567890123456789";
    size_t cap = 64 + (size_t)MESSAGES * (TEXT + 48);
    char* body = malloc(cap);
    CHECK(body != NULL);
    if (!body) return;
    int ctx=eng.ctx_limit, qwen=eng.qwen35;
    eng.ctx_limit=32768;
    for(int thought=0;thought<=1;thought++) {
        int lo = thought ? 270 : 300, hi = thought ? 300 : 330;
        for(int count=lo;count<=hi;count+=30) {
            eng.qwen35=thought;
            int n=snprintf(body,cap,"{\"messages\":[");
            for(int m=0;m<count;m++)
                n+=snprintf(body+n,cap-(size_t)n,"%s{\"role\":\"assistant\",\"content\":\"%s\"}",m ? "," : "",content);
            snprintf(body+n,cap-(size_t)n,"],\"max_tokens\":1}");
            CHECK((size_t)count*TEXT<=15000);
            prompt_len_seen=0;
            run_job(body,(const uint32_t[]){'x'+1},1);
            if(count==lo) {
                CHECK(prompt_len_seen>0 && prompt_len_seen<API_MAX_IDS);
                CHECK(strstr(wire,"200 OK")!=NULL);
            } else {
                CHECK(prompt_len_seen==0 && engine_calls==0);
                CHECK(strstr(wire,"400 Bad Request")!=NULL);
                CHECK(strstr(wire,"context_length_exceeded")!=NULL);
            }
            CHECK(pos==0 && eng.lora==NULL && lora_reg.gen==NULL);
        }
    }
    // Reach capacity in the assistant suffix and in the optional thought suffix.
    const int tails_plain[]={25,30,36,40};
    const int tails_qwen[]={1,4,5,10};
    for(int thought=0;thought<=1;thought++) for(int t=0;t<4;t++) {
        int msg_cnt = thought ? 278 : 309;
        int tail = thought ? tails_qwen[t] : tails_plain[t];
        int per_msg = thought ? 59 : 53;
        eng.qwen35=thought;
        int n=snprintf(body,cap,"{\"messages\":[");
        for(int m=0;m<msg_cnt;m++)
            n+=snprintf(body+n,cap-(size_t)n,"%s{\"role\":\"assistant\",\"content\":\"%.*s\"}",
                        m ? "," : "",m==msg_cnt-1 ? tail : TEXT,content);
        snprintf(body+n,cap-(size_t)n,"],\"max_tokens\":1}");
        int expected=msg_cnt*per_msg+tail-40+11+thought*6;
        prompt_len_seen=0;
        run_job(body,(const uint32_t[]){'x'+1},1);
        if(expected<API_MAX_IDS) {
            CHECK(prompt_len_seen==expected && strstr(wire,"200 OK")!=NULL);
        } else {
            CHECK(prompt_len_seen==0 && engine_calls==0);
            CHECK(strstr(wire,"context_length_exceeded")!=NULL);
        }
    }
    eng.ctx_limit=ctx; eng.qwen35=qwen;
    free(body);
    // Exhaustion on the next special id and within encoded text must both stop.
    int n=API_MAX_IDS-1;
    CHECK(!api_ids_put(&n,IM_END) && n==API_MAX_IDS);
    CHECK(api_ids_put(&n,IM_START)==-1 && n==API_MAX_IDS);
    n=API_MAX_IDS-1;
    CHECK(api_ids_text(&n,"ab") && n==API_MAX_IDS);
}


// A text buffer that could not grow leaves a partial message: api_message must say so, not report success.
static void test_message_partial(void) {
    const char* body = "{\"messages\":[{\"role\":\"user\",\"content\":\"hola\"}]}";
    JNode pool[64];
    ChatRequest cr;
    const char* err = NULL;
    CHECK(api_chat_parse(body, strlen(body), pool, 64, &cr, &err) == 0);
    int msg = pool[cr.messages].first;
    char role[16];
    Sb whole;
    sb_init(&whole);
    CHECK(api_message(pool, msg, role, sizeof(role), &whole) == 0);
    CHECK(whole.n == 4 && !strcmp(whole.p, "hola"));
    sb_free(&whole);
    Sb partial;
    sb_init(&partial);
    partial.oom = 1;   // (the growth failed: what is in the buffer is not the message's text)
    CHECK(api_message(pool, msg, role, sizeof(role), &partial) == -1);
    sb_free(&partial);
    for(int stream=0;stream<=1;stream++) {
        message_oom=1;
        run_job(stream ? "{\"messages\":[{\"role\":\"user\",\"content\":\"hola\"}],\"stream\":true}" : body,
                (const uint32_t[]){'x'+1},1);
        message_oom=0;
        CHECK(strstr(wire,"500 Internal Server Error")!=NULL);
        CHECK(strstr(wire,"out_of_memory")!=NULL);
        CHECK(engine_calls==0 && strstr(wire,"200 OK")==NULL);
    }
    pool_oom=1;
    run_job(body,(const uint32_t[]){'x'+1},1);
    pool_oom=0;
    CHECK(strstr(wire,"500 Internal Server Error")!=NULL && strstr(wire,"out_of_memory")!=NULL);
    CHECK(engine_calls==0);
}

static void test_agent_api_run_features(void) {
    // 1. keepctx append-only prefix reuse across 2 turns for BOTH plain and Qwen3.5 think modes
    int qwen = eng.qwen35;
    const uint32_t ok1[] = {'o' + 1, 'k' + 1};
    for (int qm = 0; qm <= 1; qm++) {
        eng.qwen35 = qm;
        int r0 = resets;
        run_job_ex("{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}]}", ok1, 2, 0);
        CHECK(resets == r0 + 1);
        CHECK(last_prefill_pos0 == 0);
        run_job_ex("{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"},{\"role\":\"assistant\",\"content\":\"ok\"},{\"role\":\"user\",\"content\":\"2\"}]}",
                   ok1, 2, 1);
        CHECK(resets == r0 + 1);   // engine_reset skipped on append-only hit!
        CHECK(last_prefill_pos0 > 0);
        CHECK(strstr(logged_stats, "\"api_prompt_cache_hits\":{\"count\":1}") != NULL);
    }
    eng.qwen35 = 0;

    // 1b. an outside user of the engine (console UI / voice) between two requests: no reuse; without it, reuse holds
    for (int outside = 0; outside <= 1; outside++) {
        const char* first = "{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}]}";
        const char* second = "{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"},{\"role\":\"assistant\",\"content\":\"ok\"},{\"role\":\"user\",\"content\":\"2\"}]}";
        int r0 = resets;
        run_job_ex(first, ok1, 2, 0);
        if (outside) { uint32_t nx; uint32_t tkn = 1; engine_run(&eng, &tkn, 1, 0, 0.0f, 0, &nx); }
        run_job_ex(second, ok1, 2, 1);
        if (outside) {
            CHECK(resets == r0 + 2);
            CHECK(last_prefill_pos0 == 0);
            CHECK(strstr(logged_stats, "\"api_prompt_cache_stale\":{\"count\":1}") != NULL);
            CHECK(strstr(logged_stats, "\"api_prompt_cache_hits\"") == NULL);
        } else {
            CHECK(resets == r0 + 1);
            CHECK(last_prefill_pos0 > 0);
            CHECK(strstr(logged_stats, "\"api_prompt_cache_stale\"") == NULL);
            CHECK(strstr(logged_stats, "\"api_prompt_cache_hits\":{\"count\":1}") != NULL);
        }
    }

    // 2. stream_options.include_usage + THINK/THINK_END reasoning_content split
    const uint32_t stream_think[] = {THINK, 'w' + 1, 'h' + 1, 'y' + 1, THINK_END, 'o' + 1, 'k' + 1};
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}],\"stream\":true,\"stream_options\":{\"include_usage\":true}}",
            stream_think, 7);
    CHECK(strstr(wire, "\"reasoning_content\":\"w\"") != NULL);
    CHECK(strstr(wire, "\"content\":\"o\"") != NULL);
    CHECK(strstr(wire, "\"choices\":[]") != NULL && strstr(wire, "\"total_tokens\":") != NULL);

    // 3. Non-streaming <think>...</think> + firewall-filtered <tool_call> (shell denied, calculator allowed)
    const char* tc_str =
        "<think>plan</think>"
        "<tool_call><function=shell><parameter=cmd>rm</parameter></function></tool_call>"
        "<tool_call><function=calculator><parameter=expr>2+2</parameter></function></tool_call>";
    uint32_t tc_toks[256];
    int tc_n = tok_encode(&tok, tc_str, tc_toks, 256);
    run_job("{\"messages\":[{\"role\":\"user\",\"content\":\"calc\"}],"
            "\"tools\":[{\"type\":\"function\",\"function\":{\"name\":\"calculator\"}}]}",
            tc_toks, tc_n);
    CHECK(strstr(body_of(wire), "\"reasoning_content\":\"plan\"") != NULL);
    CHECK(strstr(body_of(wire), "\"finish_reason\":\"tool_calls\"") != NULL);
    CHECK(strstr(body_of(wire), "\"name\":\"calculator\"") != NULL);
    CHECK(strstr(body_of(wire), "\"name\":\"shell\"") == NULL);
    CHECK(strstr(logged_stats, "\"api_tool_calls_allowed\":{\"count\":1}") != NULL);
    CHECK(strstr(logged_stats, "\"api_tool_calls_denied\":{\"count\":1}") != NULL);

    // 4. P2-03: tools schema injected into prompt (leading synthetic system + tool_response turn)
    eng.qwen35 = 1;
    uint32_t captured_ids[1024];
    int cap_n = 0;
    {
        JNode tpool[API_MAX_NODES];
        ChatRequest tcr;
        const char* terr = NULL;
        const char* tbody =
            "{\"messages\":[{\"role\":\"user\",\"content\":\"status?\"},"
            "{\"role\":\"tool\",\"content\":\"{\\\"active\\\":null}\"}],"
            "\"tools\":[{\"type\":\"function\",\"function\":{\"name\":\"lora_status\"}}]}";
        CHECK(api_chat_parse(tbody, strlen(tbody), tpool, API_MAX_NODES, &tcr, &terr) == 0);
        cap_n = api_prompt(tpool, &tcr);
        CHECK(cap_n > 0 && cap_n < 1024);
        char decoded[1024];
        int dn = 0;
        for (int i = 0; i < cap_n && dn < (int)sizeof(decoded) - 1; i++) {
            if (api_ids[i] < 1000 && api_ids[i] > 0) decoded[dn++] = (char)(api_ids[i] - 1);
        }
        decoded[dn] = 0;
        CHECK(strstr(decoded, "system\n# Tools") != NULL);
        CHECK(strstr(decoded, "\"lora_status\"") != NULL);
        CHECK(strstr(decoded, "<tool_response>") != NULL);
        (void)captured_ids;
    }

    eng.qwen35 = qwen;
}

int main(void) {
    test_utf8();
    for (spec_on = 0; spec_on <= 1; spec_on++) {
        test_prompt_budget();
        test_message_partial();
        test_completion();
        test_length();
        test_stream();
        test_errors();
        test_stream_error();
        test_error_reply_disconnect();
        test_client_gone();
        test_disconnect_boundaries();
        test_prefill_timing();
        test_response_oom();
        test_buffer_sse_oom();
        test_spec();
        test_stop();
        if (spec_on) test_spec_windows();
        CHECK(pos_errors == 0);            // every token went in at the position after the one before
        CHECK(chat_begun == chat_ended);   // every request that took the screen gave it back
        CHECK(chat_replies <= chat_begun);
    }
    test_bench();
    test_busy_release_order();
    test_lora_normal_gate();
    test_gpu_lifetime_safe_adapter();
    test_gpu_lifetime_ambiguous_adapter();
    test_gpu_lifetime_ambiguous_base();
    test_gpu_lifetime_success_adapter();
    test_agent_api_run_features();
    // (the ambiguous failures above leave their screen "busy" on purpose: a halted job never reaches
    // api_chat_end, so every begun job either ended or halted)
    CHECK(chat_begun - chat_ended == halts);
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
