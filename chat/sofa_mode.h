/*
 * sofa_mode.h - Portable C99 multi-user "Sofa Mode" identity & session isolator
 * for P2-06 (PR-14), integrating with Ds4Feedback (P1-05) and respecting the
 * Experiment D5 private-audio hardware gate.
 */
#ifndef CHAT_SOFA_MODE_H
#define CHAT_SOFA_MODE_H

#include <stddef.h>
#include <stdint.h>

#include "ds4_feedback.h"

#define SOFA_MAX_PADS 4u
#define SOFA_MAX_PRINCIPAL 64u
#define SOFA_MAX_SESSION_ID 64u

typedef enum SofaStatus {
    SOFA_OK = 0,
    SOFA_ERR_ARG = -1,
    SOFA_ERR_AUTH = -2,
    SOFA_ERR_NOT_BOUND = -3,
    SOFA_ERR_EXISTS = -4,
    SOFA_ERR_LOCKED = -5,
    SOFA_ERR_AUDIO_GATE = -6
} SofaStatus;

typedef enum SofaPrivacy {
    SOFA_PRIVACY_PUBLIC = 0,
    SOFA_PRIVACY_PRIVATE = 1
} SofaPrivacy;

typedef struct SofaPadSlot {
    int bound;
    int locked;
    char principal[SOFA_MAX_PRINCIPAL];
    char session_id[SOFA_MAX_SESSION_ID];
    SofaPrivacy privacy;
    int allow_tools;
    int allow_shared_memory;
    uint64_t bound_ms;
    uint64_t last_active_ms;
} SofaPadSlot;

typedef struct SofaConfig {
    uint64_t idle_lock_ms;          /* 0 disables automatic idle lock */
    int private_audio_gate_passed;  /* 0 until Experiment D5 passes on real PS4 */
    int single_active_speaker;      /* nonzero: single focused pad at a time */
} SofaConfig;

typedef struct SofaContext {
    SofaConfig cfg;
    SofaPadSlot pads[SOFA_MAX_PADS];
    int active_pad;                 /* -1 when no pad currently holds focus */
    uint64_t generation;
    uint64_t last_ms;
    int initialized;
} SofaContext;

const char* sofa_status_str(int status);
int sofa_init(SofaContext* ctx, const SofaConfig* cfg, uint64_t now_ms);
int sofa_bind_pad(SofaContext* ctx, uint8_t pad_index, const char* principal,
                  SofaPrivacy privacy, int allow_tools, int allow_shared_memory,
                  uint64_t now_ms);
int sofa_unbind_pad(SofaContext* ctx, uint8_t pad_index, uint64_t now_ms);
int sofa_focus_pad(SofaContext* ctx, uint8_t pad_index, uint64_t now_ms,
                   Ds4Feedback* opt_fb);
int sofa_unlock_pad(SofaContext* ctx, uint8_t pad_index, const char* principal,
                    uint64_t now_ms);
int sofa_tick(SofaContext* ctx, uint64_t now_ms, uint32_t* out_newly_locked);
int sofa_active_identity(const SofaContext* ctx, uint8_t* out_pad,
                         char out_principal[SOFA_MAX_PRINCIPAL],
                         char out_session[SOFA_MAX_SESSION_ID],
                         SofaPrivacy* out_privacy, int* out_allow_tools,
                         int* out_allow_shared);
int sofa_can_access_session(const SofaContext* ctx, uint8_t pad_index,
                            const char* owner_principal,
                            int is_private_resource);
int sofa_request_private_audio(const SofaContext* ctx, uint8_t pad_index);

#endif /* CHAT_SOFA_MODE_H */
