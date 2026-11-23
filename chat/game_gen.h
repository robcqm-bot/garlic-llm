/*
 * game_gen.h - Portable P3-12 sandboxed real-time game content generator.
 *
 * Strict C99, zero dynamic allocation. Composes CpuAuditor (synchronous JSON +
 * injection/redaction gate on both input context and generated reply) with the
 * firewall-gated Sidecar runtime under hard token and latency caps.
 */

#ifndef CHAT_GAME_GEN_H
#define CHAT_GAME_GEN_H

#include <stddef.h>
#include <stdint.h>

#include "cpu_auditor.h"
#include "sidecar.h"

typedef enum GameGenKind {
    GGEN_NPC_DIALOG = 0,
    GGEN_QUEST_HOOK = 1,
    GGEN_LORE_ENTRY = 2,
    GGEN_ITEM_DESC = 3
} GameGenKind;

typedef enum GameGenStatus {
    GGEN_OK = 0,
    GGEN_ERR_ARG = -1,
    GGEN_ERR_QUOTA = -2,
    GGEN_ERR_AUDIT_BLOCKED = -3,
    GGEN_ERR_SIDECAR = -4,
    GGEN_ERR_LATENCY = -5,
    GGEN_ERR_CLOCK = -6
} GameGenStatus;

typedef struct GameGenConfig {
    uint32_t max_tokens_cap;
    uint32_t max_latency_ms;
    uint32_t max_prompt_bytes; /* capped strictly < AUD_MAX_TEXT */
} GameGenConfig;

typedef struct GameGenRequest {
    const char* app_id;
    const char* token;
    const char* principal;
    GameGenKind kind;
    uint32_t max_tokens;
    const char* json_context;
    size_t context_len;
} GameGenRequest;

typedef struct GameGenResponse {
    GameGenStatus status;
    SidecarStatus sidecar_status;
    AudVerdict in_verdict;
    AudVerdict out_verdict;
    uint64_t elapsed_ms;
    size_t body_len;
    char body[SIDECAR_MAX_REPLY];
} GameGenResponse;

typedef struct GameGen {
    Sidecar* sc;
    CpuAuditor* aud;
    GameGenConfig cfg;
    int has_clock;
    uint64_t last_ms;
    uint64_t total_ok;
    uint64_t total_blocked;
    uint64_t total_latency_abort;
    uint64_t total_sidecar_err;
    int initialized;
} GameGen;

const char* ggen_status_str(int status);
const char* ggen_kind_str(GameGenKind kind);
int ggen_init(GameGen* g, Sidecar* sc, CpuAuditor* aud, const GameGenConfig* cfg);
int ggen_generate(GameGen* g, const GameGenRequest* req, uint64_t now_ms,
                  uint64_t elapsed_after_ms, GameGenResponse* out);

#endif /* CHAT_GAME_GEN_H */
