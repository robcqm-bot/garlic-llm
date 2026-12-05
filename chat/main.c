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
#include "thermal_sensor.h"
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
#include "engine_kv_transfer.h"
#include "kvcache_registry.h"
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
#include "main_app_core.inc"
// ---- conversation --------------------------------------------------------------------------------------------
#include "main_chat_ui.inc"
// ---- microphone (sceAudioIn) -------------------------------------------------------------------------------------
#include "main_voice_input.inc"
// ---- keyboard ----------------------------------------------------------------------------------------------------
#include "main_keyboard.inc"
// ---- push to talk: hold Square on the chat screen, then confirm --------------------------------------------------
#include "main_pyrun.inc"
// ---- voice mode: hold Square, talk, Garlic answers; only its words are on screen -----------------------------------
#include "main_voice.inc"
// ---- the OpenAI-compatible API on the chat screen (api.c serves it, api_run.inc answers its requests) -------------
#include "main_api.inc"
// ---- the LoRA adapters (P1-01, PR-03 + PR-04) ----
#include "main_lora.inc"
// ---- Sidecar IPC ingress (P2-04, PR-27): firewall-gated, pure CPU, fail-closed ----
#include "sidecar_api.inc"
// ---- Multi-user Sofa Mode (P2-06): pad identity & session isolation under sofa_mu ----
#include "sofa_api.inc"
// ---- Background Scheduler & Thermal Credits (P2-07): console-on only, under sched_mu ----
#include "bg_sched_api.inc"
// ---- Asymmetric CPU Auditor (P2-09): CPU-only, under aud_mu ----
#include "cpu_auditor_api.inc"
// ---- Isolated Persistent Memory & Hybrid RAG (P2-01/P2-02): CPU-only, under mem_mu ----
#include "memory_rag_api.inc"
// ---- WORM Hash-Chained Audit Archive (P3-03): CPU-only, under worm_mu ----
#include "worm_api.inc"
// ---- Hysteresis Thermal Governor (P1-04): CPU-only, under thermal_mu ----
#include "thermal_gov_api.inc"
// ---- DualShock 4 Semantic Feedback (P1-05): CPU-only, virtual sink pending Exp C ----
#include "ds4_feedback_api.inc"
// ---- Adaptive Capability & LoRA Router (P2-05): CPU-only, under router_mu ----
#include "capability_router_api.inc"
// ---- Time Travel KV Snapshots & Rollback (P2-08): CPU-only, under tt_mu ----
#include "time_travel_api.inc"
// ---- Duplex Voice Controller (P2-10): CPU-only, under duplex_mu, fail-closed D5 gate ----
#include "duplex_api.inc"
// ---- MoE Streaming Expert Cache & Lookahead Prefetch (P3-01): CPU-only, under moe_mu ----
#include "moe_api.inc"
// ---- Heterogeneous PS4 LAN Cluster Planner (P3-07): CPU-only, under cluster_mu ----
#include "cluster_api.inc"
// ---- Sandboxed Real-Time Game Content Generator (P3-12): CPU-only, under ggen_mu ----
#include "game_gen_api.inc"
// ---- Gate-Guarded Gameplay Index (P3-02): CPU-only, under gidx_mu, fail-closed Exp D ----
#include "gameplay_api.inc"
// ---- Native PS4 Disk-Backed Verified BM25 RAG (lastbook.grag): pure CPU, under drag_mu ----
#include "disk_rag_api.inc"
// ---- Unified Hierarchical KV Cache (P1-03): CPU-only under kv_mu ----
#include "kvcache_api.inc"
// ---- Firewall-Gated Tool Runtime (P2-03): CPU-only, under tool_mu ----
#include "tool_runtime_api.inc"
// ---- Garlic Expert Library & Quantization Budget IPC (Phase 3/4, PR-32): pure CPU, never blocks GPU ----
#include "expert_library_api.inc"
