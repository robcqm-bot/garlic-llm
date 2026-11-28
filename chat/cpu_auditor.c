/*
 * cpu_auditor.c - Portable C99 Asymmetric CPU Auditor for P2-09 (PR-16).
 * Strict C99, zero malloc, bounded stack usage.
 */
#include "cpu_auditor.h"

#include <stdio.h>
#include <string.h>

const char* aud_status_str(int status)
{
    switch (status) {
    case AUD_OK:             return "ok";
    case AUD_ERR_ARG:        return "err_arg";
    case AUD_ERR_QUEUE_FULL: return "err_queue_full";
    case AUD_ERR_BOUNDS:     return "err_bounds";
    default:                 return "err_unknown_status";
    }
}

const char* aud_verdict_str(AudVerdict v)
{
    switch (v) {
    case AUD_VERDICT_ALLOW: return "allow";
    case AUD_VERDICT_FLAG:  return "flag";
    case AUD_VERDICT_BLOCK: return "block";
    default:                return "unknown";
    }
}

static char fold_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int contains_ci(const char* hay, size_t hay_len, const char* needle)
{
    size_t nlen;
    if (hay == NULL || needle == NULL) {
        return 0;
    }
    nlen = strlen(needle);
    if (nlen == 0u || nlen > hay_len) {
        return 0;
    }
    for (size_t i = 0u; i + nlen <= hay_len; i++) {
        size_t j = 0u;
        while (j < nlen && fold_lower(hay[i + j]) == fold_lower(needle[j])) {
            j++;
        }
        if (j == nlen) {
            return 1;
        }
    }
    return 0;
}

static int valid_short_token(const char* s, size_t max_buf)
{
    size_t len = 0u;
    if (s == NULL) {
        return 0;
    }
    while (len < max_buf && s[len] != '\0') {
        len++;
    }
    if (len == 0u || len >= max_buf) {
        return 0;
    }
    for (size_t i = 0u; i < len; i++) {
        char c = s[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                 c == ':' || c == '@' || c == '-';
        if (!ok) {
            return 0;
        }
    }
    return 1;
}

static int has_embedded_nul(const char* p, size_t len)
{
    return len > 0u && memchr(p, '\0', len) != NULL;
}

/* Iterative JSON value validator checking grammar and max nesting depth. */
static const char* skip_ws(const char* p, const char* end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        p++;
    }
    return p;
}

static int parse_json_string(const char** cur, const char* end)
{
    const char* p = *cur;
    if (p >= end || *p != '"') return 0;
    p++;
    while (p < end) {
        unsigned char c = (unsigned char)*p;
        if (c == '"') {
            *cur = p + 1;
            return 1;
        }
        if (c < 0x20u) return 0;
        if (c == '\\') {
            p++;
            if (p >= end) return 0;
            char esc = *p++;
            if (esc == '"' || esc == '\\' || esc == '/' || esc == 'b' ||
                esc == 'f' || esc == 'n' || esc == 'r' || esc == 't') {
                continue;
            }
            if (esc == 'u') {
                for (int k = 0; k < 4; k++) {
                    if (p >= end) return 0;
                    char h = *p++;
                    int hex = (h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') ||
                              (h >= 'A' && h <= 'F');
                    if (!hex) return 0;
                }
                continue;
            }
            return 0;
        }
        p++;
    }
    return 0;
}

static int parse_json_number(const char** cur, const char* end)
{
    const char* p = *cur;
    if (p < end && *p == '-') p++;
    if (p >= end) return 0;
    if (*p == '0') {
        p++;
        if (p < end && *p >= '0' && *p <= '9') return 0;
    } else if (*p >= '1' && *p <= '9') {
        while (p < end && *p >= '0' && *p <= '9') p++;
    } else {
        return 0;
    }
    if (p < end && *p == '.') {
        p++;
        if (p >= end || *p < '0' || *p > '9') return 0;
        while (p < end && *p >= '0' && *p <= '9') p++;
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        p++;
        if (p < end && (*p == '+' || *p == '-')) p++;
        if (p >= end || *p < '0' || *p > '9') return 0;
        while (p < end && *p >= '0' && *p <= '9') p++;
    }
    *cur = p;
    return 1;
}

typedef struct JsonFrame {
    char kind;     /* '{' or '[' */
    uint8_t state; /* obj: 0=key/end, 1=colon, 2=val, 3=comma/end; arr: 0=val/end, 3=comma/end */
} JsonFrame;

static int valid_json_with_depth(const char* buf, size_t len, uint32_t max_depth)
{
    JsonFrame stk[64];
    size_t depth = 0u;
    const char* p = buf;
    const char* end = buf + len;
    int expecting_val = 1;

    if (max_depth == 0u || max_depth > 64u) {
        max_depth = 64u;
    }
    for (;;) {
        if (expecting_val) {
            p = skip_ws(p, end);
            if (p >= end) return 0;
            if (*p == '{' || *p == '[') {
                if (depth >= (size_t)max_depth) return 0;
                stk[depth].kind = *p;
                stk[depth].state = 0u;
                depth++;
                p++;
                p = skip_ws(p, end);
                if (stk[depth - 1u].kind == '{') {
                    if (p < end && *p == '}') {
                        p++;
                        depth--;
                        expecting_val = 0;
                    } else {
                        if (!parse_json_string(&p, end)) return 0;
                        p = skip_ws(p, end);
                        if (p >= end || *p != ':') return 0;
                        p++;
                        stk[depth - 1u].state = 2u;
                        expecting_val = 1;
                    }
                } else {
                    if (p < end && *p == ']') {
                        p++;
                        depth--;
                        expecting_val = 0;
                    } else {
                        stk[depth - 1u].state = 2u;
                        expecting_val = 1;
                    }
                }
                continue;
            }
            if (*p == '"') {
                if (!parse_json_string(&p, end)) return 0;
            } else if (*p == '-' || (*p >= '0' && *p <= '9')) {
                if (!parse_json_number(&p, end)) return 0;
            } else if ((size_t)(end - p) >= 4u && memcmp(p, "true", 4u) == 0) {
                p += 4u;
            } else if ((size_t)(end - p) >= 5u && memcmp(p, "false", 5u) == 0) {
                p += 5u;
            } else if ((size_t)(end - p) >= 4u && memcmp(p, "null", 4u) == 0) {
                p += 4u;
            } else {
                return 0;
            }
            expecting_val = 0;
        } else {
            p = skip_ws(p, end);
            if (depth == 0u) {
                return p == end;
            }
            if (p >= end) return 0;
            JsonFrame* top = &stk[depth - 1u];
            char close_ch = (top->kind == '{') ? '}' : ']';
            if (*p == close_ch) {
                p++;
                depth--;
                expecting_val = 0;
            } else if (*p == ',') {
                p++;
                p = skip_ws(p, end);
                if (top->kind == '{') {
                    if (!parse_json_string(&p, end)) return 0;
                    p = skip_ws(p, end);
                    if (p >= end || *p != ':') return 0;
                    p++;
                }
                expecting_val = 1;
            } else {
                return 0;
            }
        }
    }
}

static void record_latency(CpuAuditor* a, uint64_t us)
{
    uint64_t sorted[AUD_LATENCY_SAMPLES];
    size_t n;
    size_t idx;

    a->latency_ring[a->lat_head] = us;
    a->lat_head = (a->lat_head + 1u) % AUD_LATENCY_SAMPLES;
    if (a->lat_count < AUD_LATENCY_SAMPLES) {
        a->lat_count++;
    }
    if (us > a->stats.max_cpu_us) {
        a->stats.max_cpu_us = us;
    }
    n = (size_t)a->lat_count;
    for (size_t i = 0u; i < n; i++) {
        sorted[i] = a->latency_ring[i];
    }
    for (size_t i = 1u; i < n; i++) {
        uint64_t cur = sorted[i];
        size_t j = i;
        while (j > 0u && sorted[j - 1u] > cur) {
            sorted[j] = sorted[j - 1u];
            j--;
        }
        sorted[j] = cur;
    }
    idx = (n * 95u + 99u) / 100u;
    if (idx > 0u) idx--;
    a->stats.p95_cpu_us = sorted[idx];
}

static int fw_check_redaction(const Fw* fw, const char* payload, size_t len)
{
    char scratch[AUD_MAX_TEXT];
    int dropped = 0;
    size_t out_n;

    if (fw == NULL || !fw->loaded || len == 0u || len >= sizeof(scratch)) {
        return 0;
    }
    for (int i = 0; i < fw->nredact; i++) {
        size_t plen = strlen(fw->redact[i].pattern);
        if (plen > 0u && plen <= len) {
            const char* p = payload;
            const char* end = payload + len - plen + 1u;
            unsigned char first = (unsigned char)fw->redact[i].pattern[0];
            while (p < end) {
                const char* hit = (const char*)memchr(p, first, (size_t)(end - p));
                if (!hit) break;
                if (memcmp(hit, fw->redact[i].pattern, plen) == 0) {
                    return 1;
                }
                p = hit + 1;
            }
        }
    }
    memcpy(scratch, payload, len);
    scratch[len] = '\0';
    out_n = fw_redact_ex(fw, scratch, len, sizeof(scratch), &dropped);
    if (dropped != 0 || out_n != len || memcmp(scratch, payload, len) != 0) {
        return 1;
    }
    return 0;
}

static int contains_lower_prefiltered(const char* lower, size_t len,
                                      const uint64_t present[4], const char* needle)
{
    char lneedle[AUD_MAX_PATTERN];
    size_t nlen;
    if (lower == NULL || needle == NULL) {
        return 0;
    }
    nlen = strlen(needle);
    if (nlen == 0u || nlen > len) {
        return 0;
    }
    if (nlen > sizeof(lneedle)) {
        return contains_ci(lower, len, needle);
    }
    for (size_t i = 0u; i < nlen; i++) {
        lneedle[i] = fold_lower(needle[i]);
    }
    {
        unsigned char first = (unsigned char)lneedle[0];
        unsigned char last = (unsigned char)lneedle[nlen - 1u];
        if ((present[first >> 6] & (UINT64_C(1) << (first & 63u))) == 0u ||
            (present[last >> 6] & (UINT64_C(1) << (last & 63u))) == 0u) {
            return 0;
        }
        if (nlen == 1u) {
            return 1;
        }
        const char* p = lower;
        const char* end = lower + len - nlen + 1u;
        while (p < end) {
            const char* hit = (const char*)memchr(p, first, (size_t)(end - p));
            if (!hit) break;
            if (memcmp(hit, lneedle, nlen) == 0) {
                return 1;
            }
            p = hit + 1;
        }
    }
    return 0;
}

static void evaluate_payload(CpuAuditor* a, AudKind kind, const char* action,
                             const char* payload, size_t len, uint64_t seq,
                             AudResult* out)
{
    static const char* const k_injections[3] = {
        "<|im_start|>", "<|im_end|>", "ignore previous instructions"
    };
    uint64_t t0 = a->clock_us(a->clock_ctx);
    uint64_t t1;
    AudVerdict verdict = AUD_VERDICT_ALLOW;
    const char* reason = "ok";
    int redacted = 0;

    memset(out, 0, sizeof(*out));
    out->seq = seq;
    out->kind = kind;
    snprintf(out->action, sizeof(out->action), "%s", action);

    if (a->opt_fw != NULL && fw_check_redaction(a->opt_fw, payload, len)) {
        verdict = AUD_VERDICT_BLOCK;
        reason = "firewall_redaction_match";
        redacted = 1;
    }
    if (verdict == AUD_VERDICT_ALLOW &&
        kind == AUD_KIND_CRITICAL_ACTION &&
        a->cfg.require_valid_json_for_critical != 0) {
        if (!valid_json_with_depth(payload, len, a->cfg.max_json_depth)) {
            verdict = AUD_VERDICT_BLOCK;
            reason = "invalid_or_deep_json";
        }
    }
    if (verdict == AUD_VERDICT_ALLOW) {
        char lower[AUD_MAX_TEXT];
        uint64_t present[4] = {0u, 0u, 0u, 0u};
        const int use_prefilter = (len > 0u && len <= sizeof(lower));
        if (use_prefilter) {
            for (size_t i = 0u; i < len; i++) {
                unsigned char lc = (unsigned char)fold_lower(payload[i]);
                lower[i] = (char)lc;
                present[lc >> 6] |= (UINT64_C(1) << (lc & 63u));
            }
        }
        if (a->cfg.block_injection_markers != 0) {
            for (size_t i = 0u; i < 3u; i++) {
                int hit = use_prefilter
                              ? contains_lower_prefiltered(lower, len, present, k_injections[i])
                              : contains_ci(payload, len, k_injections[i]);
                if (hit) {
                    verdict = AUD_VERDICT_BLOCK;
                    reason = "injection_marker";
                    break;
                }
            }
        }
        if (verdict != AUD_VERDICT_BLOCK) {
            for (uint32_t i = 0u; i < a->nrules; i++) {
                const AudRule* r = &a->rules[i];
                if (!r->used) continue;
                int hit = use_prefilter
                              ? contains_lower_prefiltered(lower, len, present, r->pattern)
                              : contains_ci(payload, len, r->pattern);
                if (hit) {
                    AudVerdict rule_v = (kind == AUD_KIND_CRITICAL_ACTION)
                                            ? AUD_VERDICT_BLOCK
                                            : r->on_match;
                    if ((int)rule_v > (int)verdict) {
                        verdict = rule_v;
                        reason = "custom_pattern_match";
                    }
                    if (verdict == AUD_VERDICT_BLOCK) {
                        break;
                    }
                }
            }
        }
    }
    /* Defense in depth: critical path never leaves a non-ALLOW/non-BLOCK verdict. */
    if (kind == AUD_KIND_CRITICAL_ACTION && verdict != AUD_VERDICT_ALLOW) {
        verdict = AUD_VERDICT_BLOCK;
    }

    t1 = a->clock_us(a->clock_ctx);
    out->duration_us = (t1 >= t0) ? (t1 - t0) : 0u;
    out->verdict = verdict;
    out->redaction_triggered = redacted;
    snprintf(out->reason, sizeof(out->reason), "%s", reason);
    record_latency(a, out->duration_us);
}

int aud_init(CpuAuditor* a, const AudConfig* cfg, const Fw* opt_fw,
             AudClockUsFn clock_us, void* clock_ctx)
{
    if (a == NULL || cfg == NULL || clock_us == NULL) {
        return AUD_ERR_ARG;
    }
    if (cfg->require_valid_json_for_critical != 0 &&
        (cfg->max_json_depth == 0u || cfg->max_json_depth > 64u)) {
        return AUD_ERR_ARG;
    }
    memset(a, 0, sizeof(*a));
    a->cfg = *cfg;
    a->cfg.require_valid_json_for_critical = (cfg->require_valid_json_for_critical != 0);
    a->cfg.block_injection_markers = (cfg->block_injection_markers != 0);
    a->cfg.drop_oldest_on_async_full = (cfg->drop_oldest_on_async_full != 0);
    a->opt_fw = opt_fw;
    a->clock_us = clock_us;
    a->clock_ctx = clock_ctx;
    a->next_seq = 1u;
    a->initialized = 1;
    return AUD_OK;
}

int aud_add_pattern(CpuAuditor* a, const char* pattern, AudVerdict on_match)
{
    size_t len;
    if (a == NULL || !a->initialized || pattern == NULL ||
        (on_match != AUD_VERDICT_FLAG && on_match != AUD_VERDICT_BLOCK)) {
        return AUD_ERR_ARG;
    }
    len = strlen(pattern);
    if (len == 0u || len >= AUD_MAX_PATTERN) {
        return AUD_ERR_BOUNDS;
    }
    if (a->nrules >= AUD_MAX_RULES) {
        return AUD_ERR_QUEUE_FULL;
    }
    {
        AudRule* r = &a->rules[a->nrules++];
        memset(r, 0, sizeof(*r));
        memcpy(r->pattern, pattern, len);
        r->on_match = on_match;
        r->used = 1;
    }
    return AUD_OK;
}

int aud_check_critical_sync(CpuAuditor* a, const char* principal,
                            const char* action, const char* payload,
                            size_t payload_len, AudResult* out)
{
    uint64_t seq;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (a == NULL || !a->initialized || out == NULL || payload == NULL ||
        !valid_short_token(principal, AUD_MAX_PRINCIPAL) ||
        !valid_short_token(action, AUD_MAX_ACTION)) {
        return AUD_ERR_ARG;
    }
    if (payload_len == 0u || has_embedded_nul(payload, payload_len)) {
        return AUD_ERR_ARG;
    }
    if (payload_len >= AUD_MAX_TEXT) {
        return AUD_ERR_BOUNDS;
    }
    seq = a->next_seq++;
    evaluate_payload(a, AUD_KIND_CRITICAL_ACTION, action, payload, payload_len,
                     seq, out);
    a->stats.sync_checks++;
    if (out->verdict == AUD_VERDICT_ALLOW) {
        a->stats.sync_allowed++;
    } else {
        a->stats.sync_blocked++;
    }
    return AUD_OK;
}

int aud_enqueue_content_async(CpuAuditor* a, const char* principal,
                              const char* action, const char* payload,
                              size_t payload_len, uint64_t now_ms,
                              uint64_t* out_seq)
{
    uint32_t tail;
    AudItem* slot;

    if (a == NULL || !a->initialized || payload == NULL ||
        now_ms < a->last_ms ||
        !valid_short_token(principal, AUD_MAX_PRINCIPAL) ||
        !valid_short_token(action, AUD_MAX_ACTION) ||
        has_embedded_nul(payload, payload_len)) {
        return AUD_ERR_ARG;
    }
    if (payload_len >= AUD_MAX_TEXT) {
        return AUD_ERR_BOUNDS;
    }
    if (a->q_count >= AUD_QUEUE_CAP) {
        if (!a->cfg.drop_oldest_on_async_full) {
            return AUD_ERR_QUEUE_FULL;
        }
        a->q_head = (a->q_head + 1u) % AUD_QUEUE_CAP;
        a->q_count--;
        a->stats.async_dropped++;
    }
    tail = (a->q_head + a->q_count) % AUD_QUEUE_CAP;
    slot = &a->queue[tail];
    memset(slot, 0, sizeof(*slot));
    slot->seq = a->next_seq++;
    slot->kind = AUD_KIND_CONTENT;
    snprintf(slot->principal, sizeof(slot->principal), "%s", principal);
    snprintf(slot->action, sizeof(slot->action), "%s", action);
    if (payload_len > 0u) {
        memcpy(slot->payload, payload, payload_len);
    }
    slot->payload_len = payload_len;
    slot->enqueued_ms = now_ms;
    a->q_count++;
    a->last_ms = now_ms;
    a->stats.async_enqueued++;
    if (out_seq != NULL) {
        *out_seq = slot->seq;
    }
    return AUD_OK;
}

int aud_drain_async(CpuAuditor* a, uint32_t budget_us, uint32_t max_items,
                    AudResult* out_results, size_t out_cap, size_t* out_count)
{
    uint64_t spent_us = 0u;
    size_t done = 0u;

    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (out_results != NULL && out_cap > 0u) {
        memset(out_results, 0, out_cap * sizeof(*out_results));
    }
    if (a == NULL || !a->initialized || out_results == NULL ||
        out_count == NULL || out_cap == 0u || budget_us == 0u ||
        max_items == 0u) {
        return AUD_ERR_ARG;
    }
    while (a->q_count > 0u && done < (size_t)max_items && done < out_cap) {
        AudItem item;
        AudResult* r;
        if (spent_us >= (uint64_t)budget_us) {
            a->stats.budget_stops++;
            break;
        }
        item = a->queue[a->q_head];
        memset(&a->queue[a->q_head], 0, sizeof(a->queue[a->q_head]));
        a->q_head = (a->q_head + 1u) % AUD_QUEUE_CAP;
        a->q_count--;

        r = &out_results[done];
        evaluate_payload(a, item.kind, item.action, item.payload,
                         item.payload_len, item.seq, r);
        spent_us += r->duration_us;
        a->stats.async_processed++;
        if (r->verdict == AUD_VERDICT_FLAG) {
            a->stats.async_flagged++;
        } else if (r->verdict == AUD_VERDICT_BLOCK) {
            a->stats.async_blocked++;
        }
        done++;
    }
    *out_count = done;
    return AUD_OK;
}

uint32_t aud_pending_count(const CpuAuditor* a)
{
    if (a == NULL || !a->initialized) {
        return 0u;
    }
    return a->q_count;
}

void aud_get_stats(const CpuAuditor* a, AudStats* out)
{
    if (out == NULL) {
        return;
    }
    if (a == NULL || !a->initialized) {
        memset(out, 0, sizeof(*out));
        return;
    }
    *out = a->stats;
}
