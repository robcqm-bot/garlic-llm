// tests/engine_gpu_pending_test.c -- the s058 residual-GPU entry/tuning guards (chat/engine.c + engine_t3.inc +
// engine_s3g.inc) as a repeatable host test, promoted from the one-shot witness
// build/hardware-s058/gpu-voice-engine/witness_engine_pending.c. Compiles the REAL chat/engine.c (which pulls
// engine_t3.inc and engine_s3g.inc) with GARLIC_4B defined in its own source before engine.h (so
// engine_spec.inc, another owner's in-flight file, stays out of the 4B build); real T3/S3/ASR code, and the
// orbis boundary is fake at the primitives only: tests/mock_engine_orbis (this test's own include path -- NOT
// the SDK, and not tests/mock_orbis, the other tests' mock) plus the sce* definitions below. The boundary
// refuses sceGnmSubmitCommandBuffers AFTER submit_go armed gpu_pending (the ambiguous class, which keeps the
// flag set), or accepts it with the end-of-pipe label written (the observed-completion class, which is what
// lets submit_wait clear it).
//
// A PASS proves the CPU-side orchestration of the real sources: each entry refusal lands before the
// GPU-visible CPU writes and begin(), tuning stops on the ambiguous class before the next candidate, the safe
// (pre-arm) class keeps its fallback without arming anything, and the success path is unchanged. It is NOT GPU
// behavior: no PS4, no sceGnm, no kernels execute, and no 4B hardware or shader behavior is validated here.
//
// Repeatable and portable, unlike the witness: no fixed witness_data directory and no log files -- every check
// and every engine line goes to stdout. The fabricated inputs land in one owned, exclusively-created directory
// (atomic mkdir; never tmpnam) under the system temp dir; the process chdirs into it and every fabricated path
// is a short relative name, so the indexes' 128-byte path fields stay bounded wherever the test runs. The owned
// path is canonicalized to absolute via getcwd immediately after that chdir succeeds (TEMP may be relative, and
// the Windows fallback IS "."): cleanup addresses the files and the dir by that absolute path even if the
// return-to-start chdir fails, and if canonicalization fails the still-empty dir is reported and leaked rather
// than deleted from an uncertain path. Cleanup removes only the files this test created, by name, then the
// directory itself (rmdir): no recursive delete, no pre-existing directory touched. A fixture write failure is
// fatal (FAIL line, exit 1), so a broken fixture can not turn into a pass.
//
// Build (zig 0.13, from the repo root; registered in tests/run.py's TESTS, whose run_one adds
// -I tests/mock_engine_orbis for this test only -- or standalone, preserving this harness line):
//   zig cc -std=c99 -Wall -Wextra -g -I chat -I tests/mock_engine_orbis tests/engine_gpu_pending_test.c
//       chat/lora.c chat/sha256.c chat/api_proto.c chat/telemetry.c chat/spec_trace.c
//       -o build/hardware-s058/engine-test-promotion/codex_candidate.exe

#ifndef GARLIC_4B
#define GARLIC_4B 1   // engine.h must see this before its GARLIC_SPEC default
#endif

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L   // pread (the engine's weights reads) on the POSIX host build
#endif

#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <math.h>

#if !defined(M_PI)
// C99's math.h has no M_PI and a strict build hides the toolchain's (mingw gates it on __STRICT_ANSI__,
// glibc on __USE_MISC, which _POSIX_C_SOURCE does not set); the engine's DFT window code needs it
// (engine.c:1577/1605). Same digits as the toolchains define, so nobody redefines anybody.
#define M_PI 3.14159265358979323846
#endif

#if defined(_WIN32)
#include <direct.h>     // _mkdir, _rmdir, _chdir, _getcwd
#include <io.h>         // _lseek, _read (the pread shim below)
#include <process.h>    // _getpid
#else
#include <sys/stat.h>   // mkdir
#include <unistd.h>     // chdir, getcwd, getpid, pread
#endif

#if defined(_WIN32)
// the PS4 build has POSIX pread; the Windows host does not (the offsets here stay far below 2 GiB)
static ssize_t pread(int fd, void* buf, size_t n, off_t o) {
    if (_lseek(fd, o, SEEK_SET) == (off_t)-1) return -1;
    return _read(fd, buf, n);
}
#endif

// the file system calls the fixture needs, under the platform's own names (Windows: the CRT's underscore forms)
static int fs_mkdir(const char* path) {
#if defined(_WIN32)
    return _mkdir(path);
#else
    return mkdir(path, 0775);
#endif
}
static int fs_rmdir(const char* path) {
#if defined(_WIN32)
    return _rmdir(path);
#else
    return rmdir(path);
#endif
}
static int fs_chdir(const char* path) {
#if defined(_WIN32)
    return _chdir(path);
#else
    return chdir(path);
#endif
}
static char* fs_getcwd(char* buf, size_t n) {
#if defined(_WIN32)
    return _getcwd(buf, (int)n);
#else
    return getcwd(buf, n);
#endif
}
static unsigned long fs_pid(void) {
#if defined(_WIN32)
    return (unsigned long)_getpid();
#else
    return (unsigned long)getpid();
#endif
}

// ---- the stubbed boundary ----------------------------------------------------------------------------------------

void say(const char* fmt, ...);   // main.c on the device; the test's copy prints to stdout

#include "orbis/GnmDriver.h"
#include "orbis/libkernel.h"

static unsigned long long g_tsc;
static int g_submit_ok;   // 0: refuse after arming (ambiguous); 1: accept and write the end-of-pipe label
static long g_submits;    // sceGnmSubmitCommandBuffers calls: submit_go attempts that armed gpu_pending
static void* g_eng_label; // the engine's label word the stub completes

void say(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fputc('\n', stdout);
}

void sceGnmDrawInitDefaultHardwareState350(uint32_t* state, uint32_t ndw) { memset(state, 0, (size_t)ndw * 4); }

int sceGnmSubmitCommandBuffers(unsigned int n, void** dcbs, unsigned int* sizes, void* acbs, unsigned int* acb_sizes) {
    (void)n; (void)dcbs; (void)sizes; (void)acbs; (void)acb_sizes;
    g_submits++;
    if (g_submit_ok && g_eng_label) *(volatile uint32_t*)g_eng_label = 0x600DF00Du;   // LABEL_DONE (engine.c:42)
    return g_submit_ok ? 0 : (int)0xdead0001u;   // refused after submit_go armed gpu_pending: ambiguous
}

void sceGnmSubmitDone(void) {}

unsigned long long sceKernelGetDirectMemorySize(void) { return 0; }
int sceKernelAllocateDirectMemory(int cpu, unsigned long long size, unsigned long long alignment, unsigned long long max_size, int type, off_t* off) {
    (void)cpu; (void)size; (void)alignment; (void)max_size; (void)type; (void)off; return -1;
}
int sceKernelMapDirectMemory(void** addr, unsigned long long size, int prot, int flags, off_t off, unsigned long long alignment) {
    (void)addr; (void)size; (void)prot; (void)flags; (void)off; (void)alignment; return -1;
}
int sceKernelReleaseDirectMemory(off_t off, unsigned long long size) { (void)off; (void)size; return 0; }
int sceKernelMunmap(void* addr, unsigned long long size) { (void)addr; (void)size; return 0; }
int sceKernelDebugOutText(unsigned int channel, const char* text) { (void)channel; fputs(text, stdout); return 0; }
unsigned long long sceKernelGetTscFrequency(void) { return 1000000000ull; }
unsigned long long sceKernelReadTsc(void) { g_tsc += 1000; return g_tsc; }
int sceKernelUsleep(unsigned int usec) { (void)usec; return 0; }
int sceKernelMapFlexibleMemory(void** addr, unsigned long long len, unsigned int prot, unsigned int flags) {
    (void)addr; (void)len; (void)prot; (void)flags; return -1;
}
int sceKernelAvailableFlexibleMemorySize(size_t* avail) { *avail = 0; return 0; }

// ---- the real engine (engine_t3.inc + engine_s3g.inc come with it; GARLIC_4B keeps engine_spec.inc out) ----
#include "engine.c"

// ---- checks and the owned fixture directory ----------------------------------------------------------------------

static int checks, failed;
static void ok(const char* what, int cond) {
    checks++;
    if (!cond) {
        failed++;
        printf("FAIL: %s\n", what);
    } else
        printf("ok: %s\n", what);
}

// The fixture: exactly these five files, in one directory this test created exclusively under the system temp
// dir. Cleanup knows the list and touches nothing else (no recursion, nothing pre-existing).
static const char* const fixture_files[] = {"t3.idx", "t3_weights.bin", "s3g.idx", "s3g_weights.bin", "s3g_voice.bin"};

static char g_cwd[1024];     // where the runner started us ("" until saved)
static char g_fixture[1024]; // the fixture dir, canonicalized to absolute once entered ("" = none owned / not ours)
static int g_inside;         // the process is chdir'd into the fixture dir

static void cleanup_fixture(void) {
    if (!g_fixture[0]) return;
    // Best effort, and the removals below never depend on it: g_fixture is absolute (canonicalized in
    // make_fixture), so even if this return chdir fails, the five files and the dir are still addressed from
    // the right place -- a leftover dir (the note below) beats any delete resolved from a wrong cwd.
    // (Windows refuses to rmdir the current directory.)
    if (g_inside && g_cwd[0]) fs_chdir(g_cwd);
    g_inside = 0;
    for (unsigned i = 0; i < sizeof(fixture_files) / sizeof(fixture_files[0]); i++) {
        char p[1200];
        snprintf(p, sizeof(p), "%s/%s", g_fixture, fixture_files[i]);
        if (remove(p) && errno != ENOENT)
            printf("note: cleanup could not remove %s (%s)\n", p, strerror(errno));
    }
    if (fs_rmdir(g_fixture))
        printf("note: cleanup left the fixture dir %s (%s)\n", g_fixture, strerror(errno));
    g_fixture[0] = 0;
}

static void die_fixture(const char* what, const char* why) {
    printf("FAIL: fixture: %s (%s)\n", what, why);
    fflush(stdout);
    cleanup_fixture();
    exit(1);
}

// The system temp dir (the exclusivity comes from mkdir, not from the name's uniqueness: a name in use just
// makes mkdir fail with EEXIST and the next attempt is tried).
static const char* temp_base(void) {
#if defined(_WIN32)
    static const char* vars[] = {"TEMP", "TMP"};
#else
    static const char* vars[] = {"TMPDIR", "TMP", "TEMP"};
#endif
    for (unsigned i = 0; i < sizeof(vars) / sizeof(vars[0]); i++) {
        const char* v = getenv(vars[i]);
        if (v && v[0]) return v;
    }
#if defined(_WIN32)
    return ".";   // (TEMP is set on every Windows system; the exclusive mkdir keeps even this fallback safe)
#else
    return "/tmp";
#endif
}

static void make_fixture(void) {
    if (!fs_getcwd(g_cwd, sizeof(g_cwd))) die_fixture("getcwd", strerror(errno));
    const char* base = temp_base();
    for (int attempt = 0;; attempt++) {
        char suffix[16] = "";
        if (attempt) snprintf(suffix, sizeof(suffix), "_%d", attempt);
        int need = snprintf(g_fixture, sizeof(g_fixture), "%s/engine_gpu_pending_test_%lu%s", base, fs_pid(),
                            suffix);
        if (need < 0 || (size_t)need >= sizeof(g_fixture)) {
            g_fixture[0] = 0;
            die_fixture("fixture path too long", base);
        }
        int made = fs_mkdir(g_fixture);
        if (made == 0) break;   // exclusively ours
        if (errno != EEXIST) {
            g_fixture[0] = 0;
            die_fixture("mkdir", strerror(errno));
        }
        if (attempt == 63) {
            g_fixture[0] = 0;
            die_fixture("mkdir", "no free fixture name (EEXIST 64 times)");
        }
    }
    if (fs_chdir(g_fixture)) {
        g_fixture[0] = 0;
        die_fixture("chdir into the fixture dir", strerror(errno));
    }
    // The name built above is only guaranteed relative (TEMP may be relative, and the Windows fallback IS
    // "."), while g_fixture's contract with cleanup is absolute. The cwd we just entered IS the owned dir, so
    // canonicalize through it and keep the copy only on success. On failure, report and leak the still-empty
    // dir (g_fixture zeroed) rather than leave cleanup an uncertain path it could act on from a wrong cwd.
    char abs[1024];
    if (!fs_getcwd(abs, sizeof(abs))) {
        g_fixture[0] = 0;
        die_fixture("canonicalize the fixture dir", strerror(errno));
    }
    memcpy(g_fixture, abs, strlen(abs) + 1);   // bounded: fs_getcwd wrote at most sizeof(g_fixture) bytes incl. NUL
    g_inside = 1;
}

static void wr32(FILE* f, uint32_t v) { fwrite(&v, 4, 1, f); }
static void wr64(FILE* f, uint64_t v) { fwrite(&v, 8, 1, f); }
static void wrstr(FILE* f, const char* s, int n) {
    char z[128];
    memset(z, 0, sizeof(z));
    snprintf(z, sizeof(z), "%s", s);
    fwrite(z, 1, (size_t)n, f);
}

static void checked(FILE* f, const char* path) {   // every fixture write must have landed, or the test dies
    if (ferror(f) || fclose(f)) die_fixture(path, ferror(f) ? "write failed" : strerror(errno));
}

static void make_blob(const char* path, size_t bytes, unsigned char fill) {
    FILE* f = fopen(path, "wb");
    if (!f) die_fixture(path, strerror(errno));
    void* b = malloc(bytes);
    if (!b) {
        fclose(f);
        die_fixture(path, "out of memory");
    }
    memset(b, fill, bytes);
    fwrite(b, 1, bytes, f);
    free(b);
    checked(f, path);
}

// t3.idx: PT3I, 187 tensors (30 layers x 6 + 7 tables), the weights path, then 32 inv_freq floats
static void make_t3_idx(const char* path) {
    FILE* f = fopen(path, "wb");
    if (!f) die_fixture(path, strerror(errno));
    static const char* per[6] = {"%d.qkv", "%d.o", "%d.gu", "%d.down", "%d.in_norm", "%d.post_norm"};
    static const char* top[7] = {"norm", "head", "text_emb", "text_pos", "speech_emb", "speech_pos", "prefix"};
    fwrite("PT3I", 4, 1, f);
    wr32(f, (uint32_t)(T3_LAYERS * 6 + 7));   // nt
    wrstr(f, "t3_weights.bin", 128);   // relative to the fixture dir (the cwd): 14 bytes, the field takes 128
    wr64(f, 65536);                           // size
    wr64(f, 65536);                           // gpu_size
    char nm[32];
    for (int i = 0; i < T3_LAYERS; i++)
        for (int j = 0; j < 6; j++) {
            snprintf(nm, sizeof(nm), per[j], i);
            wrstr(f, nm, 32); wr64(f, 0); wr64(f, 0); wr32(f, 1024); wr32(f, 64); wr64(f, 0);
        }
    for (int j = 0; j < 7; j++) { wrstr(f, top[j], 32); wr64(f, 0); wr64(f, 0); wr32(f, 1024); wr32(f, 64); wr64(f, 0); }
    for (int j = 0; j < 32; j++) {
        float v = 0.001f * (j + 1);
        fwrite(&v, 4, 1, f);
    }
    checked(f, path);
}

// s3g.idx: PS3G, 0 tensor records (s3t is not reached before the refusals), the weights path, g->size; the
// reader demands at least 148 bytes even with nt = 0 (engine_s3g.inc:81), so 4 zero bytes trail the header
static void make_s3g_idx(const char* path) {
    FILE* f = fopen(path, "wb");
    if (!f) die_fixture(path, strerror(errno));
    fwrite("PS3G", 4, 1, f);
    wr32(f, 0);
    wrstr(f, "s3g_weights.bin", 128);
    wr64(f, 65536);   // g->size (engine_s3g.inc:89)
    wr32(f, 0);       // the 148-byte floor
    checked(f, path);
}

// s3g_voice.bin: PS3V, np = 1, nmel = 2 (12 + 1*4 + 2*320 + 320 = 976 bytes, no gain record;
// engine_s3g.inc:47 demands np*4 prompt tokens + nmel*320 mel bytes + a 320-byte speaker vector)
static void make_s3g_voice(const char* path) {
    FILE* f = fopen(path, "wb");
    if (!f) die_fixture(path, strerror(errno));
    fwrite("PS3V", 4, 1, f);
    wr32(f, 1);
    wr32(f, 2);
    char body[4 + 640 + 320];
    memset(body, 0x33, sizeof(body));
    fwrite(body, 1, sizeof(body), f);   // prompt token + mel + speaker vector
    checked(f, path);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);   // survive a crash: every line lands before the fault
    printf("engine_gpu_pending_test: real chat/engine.c + engine_t3.inc + engine_s3g.inc "
           "(GARLIC_4B), boundary stubbed (refused-after-arming = ambiguous, label write = observed)\n");

    make_fixture();
    make_t3_idx("t3.idx");
    make_blob("t3_weights.bin", (1ull << 20) + 65536, 0x41);   // speech_pos pread: 512*2048 = 1 MiB
    make_s3g_idx("s3g.idx");
    make_blob("s3g_weights.bin", 65536, 0x77);
    make_s3g_voice("s3g_voice.bin");

    Engine e;
    memset(&e, 0, sizeof(e));
    uint8_t* garlic = malloc(256ull << 20);
    if (!garlic) die_fixture("the 256 MiB arena", strerror(errno));
    e.mem = garlic;
    e.mem_size = 256ull << 20;
    // (the unbatched prefill writes ~224K dwords per submission -- engine_t3.inc:377, no t3_scratch here --
    // so the command buffer and the kernel-argument area are sized for it; the PS4 build maps real ones)
    static uint32_t dcb_buf[1 << 19];
    static uint8_t kargs_buf[1 << 21];
    static volatile uint32_t label_var;
    static volatile uint64_t stamps_var[4];
    e.dcb = dcb_buf;
    e.dcb_cap = (uint32_t)(sizeof(dcb_buf) / 4);
    e.kargs = kargs_buf;
    e.kargs_cap = sizeof(kargs_buf);
    e.label = &label_var;
    e.stamps = stamps_var;
    e.tsc_freq = 1000000000ull;
    g_eng_label = (void*)&label_var;

    // the kernel names t3_init / s3g_init look up (t3: 13, s3: 17 + 2 optional) plus the engine-level copy_f32
    // the t3 prefill and step dispatch to move staging rows into x (engine_t3.inc:389/394/444)
    static const char* kn[] = {"copy_f32", "qk_rope_cache_t3", "attn_part_t3", "attn_combine_t3", "t3_rmsnorm_bs",
                               "t3_mv", "t3_attn", "t3_silu_bs", "t3_mvk", "t3_sample", "t3_mv_b", "t3_mvk_b",
                               "t3_rope_b", "t3_attn_b", "s3_mm_q4i", "s3_mm_f16i", "s3_mm_f32t", "s3_ln",
                               "s3_embed_q4i", "s3_relpos", "s3_relbias", "s3_relattn2", "s3_attn", "s3_mix",
                               "s3_snake", "s3_cfm_init", "s3_f0", "s3_nsf_phase", "s3_nsf_source", "s3_stft",
                               "s3_istft", "s3_attn_s", "s3_attn_s2"};
    for (unsigned i = 0; i < sizeof(kn) / sizeof(kn[0]); i++) {
        GpuKernel* k = &e.k[e.nk++];
        snprintf(k->name, sizeof(k->name), "%s", kn[i]);
        k->addr = 0x1000 * (i + 1);
    }
    // load_kernels would cache these pointers (engine.c:192); the t3 path dispatches k_copy (staging -> x),
    // everything else it dispatches comes from t3_init's own lookups
    e.k_copy = kernel(&e, "copy_f32");

    // F4, T3 half: t3_init -> t3_tune -> t3_time: the ambiguous submit must stop the tune at the first
    // candidate and t3_init must report -1 (the old code kept tuning -- 14 submits -- and returned 0)
    g_submit_ok = 0;
    g_submits = 0;
    int r = t3_init(&e, ".");
    ok("t3_init reports -1 after the ambiguous tune submit", r == -1);
    ok("t3_init leaves gpu_pending set", e.gpu_pending == 1);
    ok("t3_tune stopped at the first unresolved submit (1, the old code did 14)", g_submits == 1);
    ok("t3_init retains the T3 weights allocation (nothing freed)", e.t3.model != 0);

    // entry refusals with gpu_pending set: before the GPU-visible CPU writes
    uint8_t* g_seen = (uint8_t*)(uintptr_t)e.t3.g_seen;
    memset(g_seen, 0xAA, 6563);
    uint16_t text[2] = {10, 20};
    r = t3_start(&e, text, 2, 8, 42, 1);
    ok("t3_start refuses while pending (-1)", r == -1);
    ok("t3_start's refusal precedes the g_seen memset (bytes still 0xAA)", g_seen[0] == 0xAA && g_seen[6561] == 0xAA);
    ok("t3_start's refusal sets the message", strstr(e.error, "unresolved") != NULL);

    uint8_t* staging = (uint8_t*)(uintptr_t)e.t3.staging;
    memset(staging, 0xBB, 32 * 1024 * 4);
    e.t3.max_out = 10;
    e.t3.k = 0;
    r = t3_next(&e);
    ok("t3_next refuses with the submit-failure code -2 (not the stop -1)", r == -2);
    ok("t3_next's refusal precedes the staging write (bytes still 0xBB)", staging[0] == 0xBB && staging[4096] == 0xBB);
    ok("t3_next's refusal does not advance k", e.t3.k == 0);

    e.asr.ready = 1;
    // the engine's gpu_alloc hands out absolute addresses (engine.c:700); the fabricated mel buffer follows
    e.asr.mel_in = (uint64_t)(uintptr_t)(garlic + e.mem_size) - 8 * 1024;
    memset((void*)(uintptr_t)e.asr.mel_in, 0x5C, 4096);
    float audio[6400];
    char text8[256];
    r = asr_transcribe(&e, audio, 6400, text8, 256);
    ok("asr_transcribe refuses while pending (-1)", r == -1);
    ok("asr_transcribe's refusal precedes the mel write (bytes still 0x5C)",
       ((uint8_t*)(uintptr_t)e.asr.mel_in)[0] == 0x5C && ((uint8_t*)(uintptr_t)e.asr.mel_in)[4095] == 0x5C);

    // F4, S3G half: s3g_load -> s3_attn_tune (its submit failure already returns before the next variant) ->
    // the load must report failure with loaded standing and nothing freed; then the entry refusals
    e.gpu_pending = 0;   // as submit_wait leaves it after an observed completion
    r = s3g_init(&e, ".");
    ok("s3g_init is ready on the fabricated index", r == 0 && e.s3.ready == 1);

    // the weights land in the last quarter of the arena (absolute addresses, as engine.c's gpu_alloc gives);
    // s3g_load reads g->size bytes there and the tune CPU-writes its inputs into the scratch (5.7 MiB of it)
    uint64_t w = (uint64_t)(uintptr_t)(garlic + (192ull << 20)), scratch = (uint64_t)(uintptr_t)(garlic + (200ull << 20));
    uint8_t* wbuf = garlic + (192ull << 20);
    memset(wbuf, 0xA5, 128 * 1024);
    g_submit_ok = 0;
    g_submits = 0;
    r = s3g_load(&e, w, 128 * 1024, scratch, 8 * 1024 * 1024);
    ok("s3g_load reports -1 after the ambiguous attention tune", r == -1);
    ok("s3g_load leaves gpu_pending set", e.gpu_pending == 1);
    ok("s3_attn_tune stopped at the first unresolved submit (1)", g_submits == 1);
    ok("s3g_load keeps loaded = 1 and the weights in place (no unwind)", e.s3.loaded == 1 && e.s3.model == w);

    memset(wbuf, 0xA5, 128 * 1024);
    r = s3g_load(&e, w, 128 * 1024, scratch, 8 * 1024 * 1024);
    ok("s3g_load refuses at entry while pending (-1)", r == -1);
    ok("s3g_load's refusal precedes the weight read: the lent kv_hi block is untouched (still 0xA5)",
       wbuf[0] == 0xA5 && wbuf[70000] == 0xA5);

    uint16_t tok[4] = {1, 2, 3, 4};
    float out[1024];
    r = s3g_begin(&e, tok, 4, 7);
    ok("s3g_begin refuses while pending (-1)", r == -1);
    ok("s3g_begin's refusal precedes the token / noise writes (top untouched)", e.s3.top == 0);
    r = s3g_step(&e, out, 1024);
    ok("s3g_step refuses with the submit-failure code -2 (not the done -1)", r == -2);
    ok("s3g_step's refusal does not advance the step counter", e.s3.step == 0);

    // safe class: a pre-arm overflow (command buffer too small) keeps gpu_pending clear, so tuning falls back
    // and never arms a submission
    e.gpu_pending = 0;
    g_submit_ok = 1;
    g_submits = 0;
    uint32_t saved_cap = e.dcb_cap;
    e.dcb_cap = 8;
    t3_tune(&e, 0);
    ok("safe pre-arm refusals keep the fallback (pending clear, all candidates tried, nks = 1)",
       e.gpu_pending == 0 && e.t3.nks == 1);
    ok("safe refusals never arm a submission (0 submit attempts)", g_submits == 0);
    e.dcb_cap = saved_cap;

    // success path unchanged: with the boundary completing (label written), prefill + step run as before
    g_submits = 0;
    r = t3_start(&e, text, 2, 8, 42, 1);
    ok("t3_start succeeds as before on the observed-completion path", r == 0);
    ok("t3_start's prefill submissions completed (pending clear)", e.gpu_pending == 0);
    r = t3_next(&e);
    ok("t3_next runs as before (g_res = 0 -> draws token 0)", r == 0);
    ok("t3_next's submission completed", e.gpu_pending == 0);
    ok("2 prefill submissions + 1 step submission", g_submits == 3);

    printf("%d checks, %d failed\n", checks, failed);
    // t3_init keeps the weights file open by design (nothing is freed on the ambiguous path, and the fd is part
    // of that retention); Windows will not unlink an open file, so the teardown closes it before the fixture
    // cleanup. A fd of 0 means t3_init never opened anything (stdin, which this test never reads): left alone.
    if (e.t3.fd > 0) {
        close(e.t3.fd);
        e.t3.fd = -1;
    }
    cleanup_fixture();
    free(garlic);
    return failed ? 1 : 0;
}
