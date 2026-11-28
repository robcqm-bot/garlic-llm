// The semantic firewall (P0-03): the one deterministic gate every present and future outbound capability must go
// through, built ahead of any egress so that nothing can grow around it (P2-03's tools, P2-04's sidecar). The
// policy is a plain file the user edits; the decision is pure string matching; the model is never in the path
// (fw_check takes strings and nothing else). Default posture: deny. No console calls and no allocation here, so
// the same code is tested on Windows and Linux (tests/firewall_test.c).
//
// The policy text (as the design in docs/design/P0-03-firewall-semantico.md fixes it):
//   # comment
//   allow <user|*> <capability> <target> [quota-per-day]     (quota: an integer over 0; writing 0 refuses the
//   deny  <user|*> <capability> <target>                      policy — a field left out is what means unlimited)
//   redact <literal>
// One rule per line (CRLF or LF), first match wins, and one * anywhere in a field matches any bytes where it
// stands (a "*" as the user means anyone; "tool:*" means any tool; two stars in a field are an error). Fields
// are matched literally otherwise. Capabilities are a closed set: api, egress-lan, egress-wan, python-net,
// sidecar, or tool:<name>. Any invalid line refuses the whole policy (fail-closed); without a policy,
// everything is denied.
#ifndef CHAT_FIREWALL_H
#define CHAT_FIREWALL_H

#include <stddef.h>
#include <stdint.h>

#include "api_proto.h"   // Sb

#define FW_MAX_RULES 64
#define FW_MAX_REDACT 16
#define FW_MAX_TEXT 96          // user, capability, target and pattern bytes kept (the rest refuses the policy)
#define FW_ERROR 128            // bytes of fw->error
#define FW_REASON 80            // bytes of FwDecision.reason

typedef struct {
    int allow;                  // 1 the call may go out, 0 it may not
    int rule;                   // the policy line that decided, 1-based; -1: no rule matched (default deny)
    char reason[FW_REASON];     // why (a fixed string: "no policy loaded", "line 4", "line 4's quota is spent")
} FwDecision;

typedef struct {
    int allow;                  // an allow rule (0: a deny rule)
    int line;                   // its 1-based line in the policy text
    long quota;                 // allow rules only: times per day (0: unlimited); deny rules carry 0
    char user[FW_MAX_TEXT];
    char capability[FW_MAX_TEXT];
    char target[FW_MAX_TEXT];
} FwRule;

typedef struct {
    char pattern[FW_MAX_TEXT];  // literal bytes, no wildcard (a '*' refuses the policy)
} FwRedact;

typedef struct {
    int loaded;                 // fw_load passed; until then fw_check denies everything
    FwRule rule[FW_MAX_RULES];
    int nrules;
    FwRedact redact[FW_MAX_REDACT];
    int nredact;
    uint64_t used[FW_MAX_RULES];   // times each allow rule has been spent this session (resets on restart)
    double (*clock_fn)(void);      // seconds, for the audit lines' ts (the telemetry idiom; NULL: ts is 0)
    double t0;
    char error[FW_ERROR];          // why fw_load refused the policy
} Fw;

// Parses the policy (text_len bytes: the buffer does not need a terminator). Returns 0, or -1 with fw->error
// set (the whole policy is refused, never just a line).
int fw_load(Fw* fw, const char* text, size_t text_len);
// The decision for one call. Deterministic on its inputs (the quota counters aside: the same call after the
// same spends gets the same decision). The caller's order is fixed: check, redact what would go out, log, count.
FwDecision fw_check(Fw* fw, const char* user, const char* capability, const char* target);
// Replaces every occurrence of the policy's redact patterns with "[redacted]", in place. text holds cap bytes
// and n of them are the content; the buffer keeps the terminator, so cap must be at least n + 1. An occurrence
// whose replacement would not fit is left as it is (redaction never overflows to make room for itself) -- which
// means the sensitive bytes stayed in the buffer, so the ex variant counts them in *dropped and the caller
// decides whether that is acceptable for the destination. Returns the new length and NUL-terminates.
size_t fw_redact(const Fw* fw, char* text, size_t n, size_t cap);
size_t fw_redact_ex(const Fw* fw, char* text, size_t n, size_t cap, int* dropped);
// One complete audit line (JSONL, the telemetry format, newline included):
// {"ts":s,"allow":0/1,"rule":N,"user":..,"capability":..,"target":..,"reason":..}\n
// The caller appends it to /data/garlic_audit.txt for every decision, allow or deny.
void fw_set_clock(Fw* fw, double (*fn)(void));
void fw_decision_json(Sb* out, const Fw* fw, const FwDecision* d, const char* user, const char* capability,
                      const char* target);

// Filters extracted model tool calls through the semantic firewall (fail-closed default-deny on
// capability "tool:<name>" with target "*"), redacts secrets inside calls[i].args via fw_redact_ex,
// and compacts allowed calls in-place. Returns the number of allowed calls remaining (and sets *out_denied).
int fw_filter_tool_calls(Fw* fw, const char* principal, ApiToolCall* calls, int n_calls, int* out_denied);

#endif
