/*
 * cpu_auditor.h - Portable C99 Asymmetric CPU Auditor for P2-09 (PR-16).
 *
 * Splits semantic security auditing on the host/Jaguar CPU into two paths:
 *   1. Synchronous fail-closed gate (aud_check_critical_sync) for critical
 *      structured actions (ALLOW or BLOCK only).
 *   2. Bounded asynchronous content queue (aud_enqueue_content_async +
 *      aud_drain_async) drained under an explicit microsecond CPU budget.
 */
#ifndef CHAT_CPU_AUDITOR_H
#define CHAT_CPU_AUDITOR_H

#include <stddef.h>
#include <stdint.h>

#include "firewall.h"

#define AUD_QUEUE_CAP 32u
#define AUD_MAX_TEXT 512u
#define AUD_MAX_PRINCIPAL 64u
#define AUD_MAX_ACTION 64u
#define AUD_MAX_REASON 128u
#define AUD_MAX_RULES 16u
#define AUD_MAX_PATTERN 48u
#define AUD_LATENCY_SAMPLES 64u

typedef enum AudStatus {
    AUD_OK = 0,
    AUD_ERR_ARG = -1,
    AUD_ERR_QUEUE_FULL = -2,
    AUD_ERR_BOUNDS = -3
} AudStatus;

typedef enum AudKind {
    AUD_KIND_CONTENT = 0,
    AUD_KIND_CRITICAL_ACTION = 1
} AudKind;

typedef enum AudVerdict {
    AUD_VERDICT_ALLOW = 0,
    AUD_VERDICT_FLAG = 1,
    AUD_VERDICT_BLOCK = 2
} AudVerdict;

typedef uint64_t (*AudClockUsFn)(void* ctx);

typedef struct AudConfig {
    int require_valid_json_for_critical;
    uint32_t max_json_depth;
    int block_injection_markers;
    int drop_oldest_on_async_full;
} AudConfig;

typedef struct AudRule {
    char pattern[AUD_MAX_PATTERN];
    AudVerdict on_match;
    int used;
} AudRule;

typedef struct AudItem {
    uint64_t seq;
    AudKind kind;
    char principal[AUD_MAX_PRINCIPAL];
    char action[AUD_MAX_ACTION];
    char payload[AUD_MAX_TEXT];
    size_t payload_len;
    uint64_t enqueued_ms;
} AudItem;

typedef struct AudResult {
    uint64_t seq;
    AudKind kind;
    AudVerdict verdict;
    uint64_t duration_us;
    int redaction_triggered;
    char action[AUD_MAX_ACTION];
    char reason[AUD_MAX_REASON];
} AudResult;

typedef struct AudStats {
    uint64_t sync_checks;
    uint64_t sync_allowed;
    uint64_t sync_blocked;
    uint64_t async_enqueued;
    uint64_t async_dropped;
    uint64_t async_processed;
    uint64_t async_flagged;
    uint64_t async_blocked;
    uint64_t budget_stops;
    uint64_t max_cpu_us;
    uint64_t p95_cpu_us;
} AudStats;

typedef struct CpuAuditor {
    AudConfig cfg;
    const Fw* opt_fw;
    AudClockUsFn clock_us;
    void* clock_ctx;
    AudRule rules[AUD_MAX_RULES];
    uint32_t nrules;
    AudItem queue[AUD_QUEUE_CAP];
    uint32_t q_head;
    uint32_t q_count;
    uint64_t next_seq;
    uint64_t last_ms;
    uint64_t latency_ring[AUD_LATENCY_SAMPLES];
    uint32_t lat_head;
    uint32_t lat_count;
    AudStats stats;
    int initialized;
} CpuAuditor;

const char* aud_status_str(int status);
const char* aud_verdict_str(AudVerdict v);
int aud_init(CpuAuditor* a, const AudConfig* cfg, const Fw* opt_fw,
             AudClockUsFn clock_us, void* clock_ctx);
int aud_add_pattern(CpuAuditor* a, const char* pattern, AudVerdict on_match);
int aud_check_critical_sync(CpuAuditor* a, const char* principal,
                            const char* action, const char* payload,
                            size_t payload_len, AudResult* out);
int aud_enqueue_content_async(CpuAuditor* a, const char* principal,
                              const char* action, const char* payload,
                              size_t payload_len, uint64_t now_ms,
                              uint64_t* out_seq);
int aud_drain_async(CpuAuditor* a, uint32_t budget_us, uint32_t max_items,
                    AudResult* out_results, size_t out_cap, size_t* out_count);
uint32_t aud_pending_count(const CpuAuditor* a);
void aud_get_stats(const CpuAuditor* a, AudStats* out);

#endif /* CHAT_CPU_AUDITOR_H */
