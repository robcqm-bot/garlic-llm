// libFuzzer harnesses for the parsers that read untrusted bytes (HTTP/JSON from the LAN API; LoRA manifests,
// expert catalogs, firewall policy, tokenizer, KV journal, memory and WORM snapshots from /data, which the
// console's FTP can write). One file, one target per -DT_<NAME>. Linux + clang with libclang-rt (libFuzzer):
//   cd chat && clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -DT_WORM \
//        -I. ../tests/fuzz/fuzz_parsers.c api_proto.c sha256.c worm_archive.c -lm -o /tmp/f_WORM
//   /tmp/f_WORM -max_total_time=240 -max_len=8192
// Extra sources per target: LORA lora.c | EXPERT expert_catalog.c lora.c | FW firewall.c | TOK tokenizer.c |
// KV kvcache_journal.c | MEM memory_rag.c | WORM worm_archive.c | HTTP/CHAT/TOOLCALLS/JSONSTR none.
// Audit 2026-11-29 (s120): 11 targets x 240 s, ~80 M executions; one real defect (WORM, fixed in worm_archive.c).
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "api_proto.h"
#include "lora.h"
#include "expert_catalog.h"
#include "firewall.h"
#include "tokenizer.h"
#include "kvcache_journal.h"
#include "memory_rag.h"
#include "worm_archive.h"

static JNode pool[API_MAX_NODES];

int LLVMFuzzerTestOneInput(const uint8_t* d, size_t n) {
    char* s = malloc(n + 1); memcpy(s, d, n); s[n] = 0;   // exact-size copy: overreads past n trip ASan
#if defined(T_HTTP)
    HttpRequest req;
    if (api_http_parse(s, n, &req) == 1) { (void)api_auth_ok(&req, "k3y-for-fuzz"); }
    char key[API_KEY_MAX + 1]; (void)api_key_parse(d, n, key);
#elif defined(T_CHAT)
    ChatRequest cr; const char* err;
    if (api_chat_parse(s, n, pool, API_MAX_NODES, &cr, &err) == 0) {
        for (int m = pool[cr.messages].first; m >= 0; m = pool[m].next) {
            char role[16]; Sb out; sb_init(&out);
            (void)api_message(pool, m, role, sizeof role, &out);
            sb_free(&out);
        }
        if (cr.tools >= 0) for (int t = pool[cr.tools].first; t >= 0; t = pool[t].next) (void)api_tool_type_supported(pool, t);
    }
#elif defined(T_TOOLCALLS)
    ApiToolCall calls[4]; size_t clean;
    int k = api_extract_tool_calls(s, n, calls, 4, &clean);
    if (k > 0) { Sb o; sb_init(&o); api_json_completion_tools(&o, "id", "m", 0, s, n, s, clean, calls, k, 1, 1); sb_free(&o); }
#elif defined(T_JSONSTR)
    memset(pool, 0, sizeof pool);   // stale nodes from an earlier input would point into a freed buffer
    int r = json_parse(s, n, pool, API_MAX_NODES);
    if (r >= 0) for (int i = 0; i < API_MAX_NODES; i++) if (pool[i].type == J_STR) { Sb o; sb_init(&o); json_str_sb(pool, i, &o); sb_free(&o); }
#elif defined(T_LORA)
    LoraManifest m; (void)lora_manifest_parse(&m, s, n, pool, API_MAX_NODES);
#elif defined(T_EXPERT)
    static LoraModelInfo mi = {"PMQ5", 32, 4096, 12288, 16, 4, 256, 248070, 64}; static ExpertCatalog cat; uint32_t a, b;
    expert_catalog_init(&cat, &mi, 16u << 20);
    (void)expert_catalog_load_json(&cat, s, n, pool, API_MAX_NODES, &a, &b);
    Sb o; sb_init(&o); expert_catalog_json(&cat, &o); sb_free(&o);
#elif defined(T_FW)
    static Fw fw; memset(&fw, 0, sizeof fw);
    if (fw_load(&fw, s, n) == 0) { char t[256] = "my password is hunter2 and email a@b.com"; size_t l = strlen(t); (void)fw_redact(&fw, t, l, sizeof t); }
#elif defined(T_TOK)
    Tokenizer t; memset(&t, 0, sizeof t);
    if (tok_load(&t, d, n) == 0) { uint32_t ids[256]; (void)tok_encode(&t, "hello world \xc3\xb1 abc", ids, 256); tok_free(&t); }
#elif defined(T_KV)
    static KvManifest km; char err[128]; (void)kv_manifest_parse(d, n, &km, err);
    KvJournalRecord rec; size_t used; (void)kv_journal_record_decode(d, n, &rec, &used);
#elif defined(T_MEM)
    static MemStore st; mem_store_init(&st); (void)mem_deserialize(&st, d, n);
#elif defined(T_WORM)
    static WormArchive w; worm_init(&w); static const uint8_t k[32] = {1};
    (void)worm_deserialize(&w, d, n, k, sizeof k);
#endif
    free(s);
    return 0;
}
