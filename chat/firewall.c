// The semantic firewall (see firewall.h).
#include "firewall.h"

#include <stdio.h>
#include <string.h>

// one '*' matches any bytes where it stands; two (or a '*' in a literal-only field) are refused
static int star_count(const char* p) {
    int n = 0;
    for (; *p; p++)
        if (*p == '*') n++;
    return n;
}

static int match(const char* pattern, const char* value) {
    const char* star = strchr(pattern, '*');
    if (!star) return !strcmp(pattern, value);
    size_t head = (size_t)(star - pattern);
    size_t tail = strlen(pattern) - head - 1;
    size_t n = strlen(value);
    if (n < head + tail) return 0;
    return !strncmp(pattern, value, head) && !strcmp(star + 1, value + n - tail);
}

// the closed set of capabilities; tool:<name> carries a name after the colon
static int capability_ok(const char* cap) {
    static const char* const fixed[] = {"api", "egress-lan", "egress-wan", "python-net", "sidecar"};
    for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++)
        if (!strcmp(cap, fixed[i])) return 1;
    return !strncmp(cap, "tool:", 5) && cap[5];
}

static long parse_long(const char* s, const char* end) {
    if (s == end) return -1;
    long v = 0;
    for (; s < end; s++) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (*s - '0');
        if (v > 1000000) return -1;   // (a day has less than a million seconds; a bigger quota is a typo)
    }
    return v;
}

// the next blank-separated token of the line, as [start, end); NULL when the line is over
static const char* token(const char** p, const char* end, size_t* len) {
    while (*p < end && (*(*p) == ' ' || *(*p) == '\t')) (*p)++;
    if (*p >= end) return NULL;
    const char* start = *p;
    while (*p < end && *(*p) != ' ' && *(*p) != '\t') (*p)++;
    *len = (size_t)(*p - start);
    return start;
}

// copies a token into a fixed field, refusing the policy when it is empty or does not fit
static int field(char* dst, size_t cap, const char* start, size_t len, const char* what, char* error, int line) {
    if (len == 0 || len >= cap) {
        snprintf(error, FW_ERROR, "line %d: %s is empty or too long (over %d bytes)", line, what, (int)cap - 1);
        return -1;
    }
    memcpy(dst, start, len);
    dst[len] = 0;
    return 0;
}

// one allow/deny rule's user, capability and target (the fields the two share); 0 = fine
static int rule_fields(FwRule* r, const char** p, const char* lend, char* error, int line) {
    const char* f;
    size_t fl;
    if (!(f = token(p, lend, &fl))) {
        snprintf(error, FW_ERROR, "line %d: the rule has no user", line);
        return -1;
    }
    if (field(r->user, FW_MAX_TEXT, f, fl, "the user", error, line)) return -1;
    if (!(f = token(p, lend, &fl))) {
        snprintf(error, FW_ERROR, "line %d: the rule has no capability", line);
        return -1;
    }
    if (field(r->capability, FW_MAX_TEXT, f, fl, "the capability", error, line)) return -1;
    if (!capability_ok(r->capability)) {
        snprintf(error, FW_ERROR, "line %d: unknown capability '%s'", line, r->capability);
        return -1;
    }
    if (!(f = token(p, lend, &fl))) {
        snprintf(error, FW_ERROR, "line %d: the rule has no target", line);
        return -1;
    }
    if (field(r->target, FW_MAX_TEXT, f, fl, "the target", error, line)) return -1;
    if (star_count(r->user) > 1 || star_count(r->capability) > 1 || star_count(r->target) > 1) {
        snprintf(error, FW_ERROR, "line %d: a rule field carries more than one *", line);
        return -1;
    }
    return 0;
}

int fw_load(Fw* fw, const char* text, size_t text_len) {
    memset(fw->rule, 0, sizeof(fw->rule));
    memset(fw->redact, 0, sizeof(fw->redact));
    fw->nrules = fw->nredact = 0;
    memset(fw->used, 0, sizeof(fw->used));
    fw->loaded = 0;
    fw->error[0] = 0;
    int line = 0;
    const char* const text_end = text + text_len;
    // the policy is a text format and every field ends up a C string: one embedded NUL would truncate a name
    // into a different, valid-looking user or target. A policy with NUL bytes anywhere is malformed and rejects
    // the whole file (B13: a broken file must not open anything)
    if (memchr(text, '\0', text_len)) {
        snprintf(fw->error, FW_ERROR, "%s", "the policy contains NUL bytes; it is refused whole");
        return -1;
    }
    for (const char* p = text; p && p < text_end; ) {
        const char* eol = memchr(p, '\n', (size_t)(text_end - p));
        const char* end = eol ? eol : text_end;
        const char* lend = end;
        if (lend > p && lend[-1] == '\r') lend--;
        line++;
        const char* t;
        size_t len;
        if ((t = token(&p, lend, &len)) && t[0] != '#') {   // (blank lines and # comments pass)
            const char* f;
            size_t fl;
            int allow_rule = !strncmp(t, "allow", len) && len == 5;
            int deny_rule = !strncmp(t, "deny", len) && len == 4;
            int redact_line = !strncmp(t, "redact", len) && len == 6;
            if (!allow_rule && !deny_rule && !redact_line) {
                snprintf(fw->error, FW_ERROR, "line %d: the policy speaks allow, deny and redact (not this)", line);
                return -1;
            }
            if (redact_line) {
                if (!(f = token(&p, lend, &fl))) {
                    snprintf(fw->error, FW_ERROR, "line %d: redact without a pattern", line);
                    return -1;
                }
                if (fw->nredact == FW_MAX_REDACT) {
                    snprintf(fw->error, FW_ERROR, "line %d: over %d redact patterns", line, FW_MAX_REDACT);
                    return -1;
                }
                if (field(fw->redact[fw->nredact].pattern, FW_MAX_TEXT, f, fl, "the pattern", fw->error, line))
                    return -1;
                if (strchr(fw->redact[fw->nredact].pattern, '*')) {
                    snprintf(fw->error, FW_ERROR, "line %d: a redact pattern is literal (no * in it)", line);
                    return -1;
                }
                if (token(&p, lend, &fl)) {
                    snprintf(fw->error, FW_ERROR, "line %d: redact takes one pattern", line);
                    return -1;
                }
                fw->nredact++;
            } else {
                if (fw->nrules == FW_MAX_RULES) {
                    snprintf(fw->error, FW_ERROR, "line %d: over %d rules", line, FW_MAX_RULES);
                    return -1;
                }
                FwRule* r = &fw->rule[fw->nrules];
                memset(r, 0, sizeof(*r));
                r->allow = allow_rule;
                r->line = line;
                if (rule_fields(r, &p, lend, fw->error, line)) return -1;
                if (allow_rule) {
                    if ((f = token(&p, lend, &fl))) {   // the quota is optional
                        long q = parse_long(f, f + fl);
                        if (q <= 0) {
                            snprintf(fw->error, FW_ERROR, "line %d: the quota is not a number over 0", line);
                            return -1;
                        }
                        r->quota = q;
                    }
                } else if (token(&p, lend, &fl)) {
                    snprintf(fw->error, FW_ERROR, "line %d: deny takes no quota", line);
                    return -1;
                }
                fw->nrules++;
            }
            // the line's end is lend (the \r of a CRLF file is not part of it): anything but blanks left over
            // would be silently ignored, and silently ignored policy is how holes are made
            while (p < lend && (*p == ' ' || *p == '\t')) p++;
            if (p < lend) {
                snprintf(fw->error, FW_ERROR, "line %d: trailing characters after the last field", line);
                return -1;
            }
        }
        p = eol ? eol + 1 : NULL;
    }
    fw->loaded = 1;
    return 0;
}

// ---- the decision --------------------------------------------------------------------------------------------------

FwDecision fw_check(Fw* fw, const char* user, const char* capability, const char* target) {
    FwDecision d = {0, -1, {0}};
    if (!fw->loaded) {
        snprintf(d.reason, sizeof(d.reason), "no policy loaded");
        return d;
    }
    for (int i = 0; i < fw->nrules; i++) {
        const FwRule* r = &fw->rule[i];
        if (!match(r->user, user) || !match(r->capability, capability) || !match(r->target, target)) continue;
        d.rule = r->line;
        if (!r->allow) {
            snprintf(d.reason, sizeof(d.reason), "line %d", r->line);
            return d;
        }
        if (r->quota > 0) {
            if (fw->used[i] >= (uint64_t)r->quota) {
                snprintf(d.reason, sizeof(d.reason), "line %d's quota is spent", r->line);
                return d;
            }
            fw->used[i]++;
        }
        d.allow = 1;
        snprintf(d.reason, sizeof(d.reason), "line %d", r->line);
        return d;
    }
    snprintf(d.reason, sizeof(d.reason), "no rule allowed it");
    return d;
}

// ---- redaction and the audit line -----------------------------------------------------------------------------------

size_t fw_redact_ex(const Fw* fw, char* text, size_t n, size_t cap, int* dropped) {
    static const char mark[] = "[redacted]";
    if (dropped) *dropped = 0;
    for (int i = 0; i < fw->nredact; i++) {
        const char* pat = fw->redact[i].pattern;
        size_t plen = strlen(pat);
        size_t w = 0;
        while (w + plen <= n) {
            if (!memcmp(text + w, pat, plen)) {
                size_t grown = sizeof(mark) - 1 - plen;   // what this occurrence adds (it can be none or less)
                if (n + grown + 1 > cap) {                // the buffer must keep the text plus one terminator
                    w++;                                   // (this occurrence stays as it is: redaction never
                    if (dropped) (*dropped)++;             //  overflows to make room for itself -- but the
                    continue;                              //  caller hears about it, loud)
                }
                size_t rest = n - w - plen;
                if (rest) memmove(text + w + sizeof(mark) - 1, text + w + plen, rest);
                memcpy(text + w, mark, sizeof(mark) - 1);
                n = w + sizeof(mark) - 1 + rest;
                w += sizeof(mark) - 1;
            } else {
                w++;
            }
        }
    }
    text[n] = 0;
    return n;
}

size_t fw_redact(const Fw* fw, char* text, size_t n, size_t cap) {
    return fw_redact_ex(fw, text, n, cap, NULL);
}

void fw_set_clock(Fw* fw, double (*fn)(void)) {
    fw->clock_fn = fn;
    fw->t0 = fn ? fn() : 0;
}

void fw_decision_json(Sb* out, const Fw* fw, const FwDecision* d, const char* user, const char* capability,
                      const char* target) {
    char b[32];
    snprintf(b, sizeof(b), "%.3f", fw->clock_fn ? fw->clock_fn() - fw->t0 : 0.0);
    sb_str(out, "{\"ts\":");
    sb_str(out, b);
    sb_str(out, ",\"allow\":");
    sb_str(out, d->allow ? "1" : "0");
    sb_str(out, ",\"rule\":");
    snprintf(b, sizeof(b), "%d", d->rule);
    sb_str(out, b);
    sb_str(out, ",\"user\":");
    sb_json_str(out, user, strlen(user));
    sb_str(out, ",\"capability\":");
    sb_json_str(out, capability, strlen(capability));
    sb_str(out, ",\"target\":");
    sb_json_str(out, target, strlen(target));
    sb_str(out, ",\"reason\":");
    sb_json_str(out, d->reason, strlen(d->reason));
    sb_str(out, "}\n");   // (a complete JSONL line: the caller only appends it)
}

int fw_filter_tool_calls(Fw* fw, const char* principal, ApiToolCall* calls, int n_calls, int* out_denied) {
    int allowed = 0, denied = 0;
    if (!fw || !principal || !calls || n_calls <= 0) {
        if (out_denied) *out_denied = 0;
        return 0;
    }
    for (int i = 0; i < n_calls; i++) {
        char cap[FW_MAX_TEXT];
        int cn = snprintf(cap, sizeof(cap), "tool:%s", calls[i].name);
        if (cn <= 0 || (size_t)cn >= sizeof(cap)) {
            denied++;
            continue;
        }
        FwDecision d = fw_check(fw, principal, cap, "*");
        if (!d.allow) {
            denied++;
            continue;
        }
        int dropped = 0;
        size_t new_len = fw_redact_ex(fw, calls[i].args, calls[i].args_len, sizeof(calls[i].args), &dropped);
        if (dropped > 0) {
            // Fail closed if a secret could not be safely redacted within buffer bounds.
            denied++;
            continue;
        }
        calls[i].args_len = new_len;
        if (allowed != i) calls[allowed] = calls[i];
        allowed++;
    }
    if (out_denied) *out_denied = denied;
    return allowed;
}
