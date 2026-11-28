// P2-03 (PR-12): the deterministic tool-calling runtime (chat/tool_runtime.h). Every invoke goes through the
// same fixed fail-closed order: validate, look up, fw_check + one audit JSONL line, confirmation, quota, and
// redaction of both the input and the output. No tool ever runs without an allow, and nothing unredacted ever
// crosses the boundary.
#include <stdio.h>
#include <string.h>

#include "tool_runtime.h"

// ---- status --------------------------------------------------------------------------------------------------------
const char* tool_status_str(int status) {
    switch (status) {
        case TOOL_OK: return "ok";
        case TOOL_ERR_ARG: return "bad argument";
        case TOOL_ERR_AUTH: return "unauthenticated caller";
        case TOOL_ERR_NOT_FOUND: return "unknown tool";
        case TOOL_ERR_EXISTS: return "tool already registered";
        case TOOL_ERR_FULL: return "tool registry full";
        case TOOL_ERR_DENIED: return "denied by firewall";
        case TOOL_ERR_CONFIRM_REQUIRED: return "confirmation required";
        case TOOL_ERR_QUOTA: return "tool quota spent";
        case TOOL_ERR_REDACT_OVERFLOW: return "redaction did not fit";
        case TOOL_ERR_EXEC: return "handler failed";
        case TOOL_ERR_BOUNDS: return "output does not fit";
        default: return "unknown status";
    }
}

// ---- closed validators ---------------------------------------------------------------------------------------------
// The capability the runtime derives is "tool:<name>", so the name must leave room for the prefix inside the
// policy's field width, and stay in the registry's own alphabet: lowercase ASCII, digits, '_' and '-'.
static int valid_tool_name(const char* s) {
    if (s == NULL || s[0] == '\0') return 0;
    size_t len = strlen(s);
    if (len >= (size_t)TOOL_MAX_NAME) return 0;
    if ((size_t)5u + len >= (size_t)FW_MAX_TEXT) return 0;   // "tool:" + name must fit a policy field
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
    }
    return 1;
}

// A principal or target is matched literally by the policy: no '*', no whitespace, no DEL.
static int valid_token_str(const char* s, size_t max_buf) {
    if (s == NULL || s[0] == '\0') return 0;
    size_t len = strlen(s);
    if (len >= max_buf) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == (unsigned char)'*' || c <= 0x20u || c == 0x7fu) return 0;
    }
    return 1;
}

// ---- API -----------------------------------------------------------------------------------------------------------
int tool_rt_init(ToolRuntime* rt, Fw* fw, ToolAuditFn audit_fn, void* audit_ctx) {
    if (rt == NULL || fw == NULL) return TOOL_ERR_ARG;
    memset(rt, 0, sizeof *rt);
    rt->fw = fw;
    rt->audit_fn = audit_fn;
    rt->audit_ctx = audit_ctx;
    rt->initialized = 1;
    return TOOL_OK;
}

int tool_rt_register(ToolRuntime* rt, const ToolSpec* spec) {
    if (rt == NULL || rt->initialized == 0 || spec == NULL || spec->handler == NULL ||
        !valid_tool_name(spec->name))
        return TOOL_ERR_ARG;
    for (size_t i = 0; i < (size_t)TOOL_MAX_TOOLS; i++) {
        if (rt->tools[i].in_use != 0 && strcmp(rt->tools[i].name, spec->name) == 0)
            return TOOL_ERR_EXISTS;
    }
    ToolEntry* e = NULL;
    for (size_t i = 0; i < (size_t)TOOL_MAX_TOOLS; i++) {
        if (rt->tools[i].in_use == 0) {
            e = &rt->tools[i];
            break;
        }
    }
    if (e == NULL) return TOOL_ERR_FULL;
    memset(e, 0, sizeof *e);
    e->in_use = 1;
    // name already passed valid_tool_name: it fits with room for the terminator
    memcpy(e->name, spec->name, strlen(spec->name));
    e->handler = spec->handler;
    e->ctx = spec->ctx;
    e->requires_confirm = (spec->requires_confirm != 0);
    e->max_calls = spec->max_calls;
    e->calls_used = 0;
    return TOOL_OK;
}

int tool_rt_invoke(ToolRuntime* rt, const ToolCaller* caller, const ToolCallReq* req, char* out_buf, size_t out_cap,
                   ToolCallResult* res) {
    if (res != NULL) memset(res, 0, sizeof *res);
    if (out_buf != NULL && out_cap > 0u) out_buf[0] = '\0';

    // a) shape of the call itself
    if (rt == NULL || rt->initialized == 0 || req == NULL || out_buf == NULL || out_cap < 1u ||
        out_cap > (size_t)TOOL_MAX_OUTPUT) {
        if (res != NULL) res->status = TOOL_ERR_ARG;
        return TOOL_ERR_ARG;
    }
    // b) who calls
    if (caller == NULL || caller->authenticated == 0 || !valid_token_str(caller->principal, (size_t)FW_MAX_TEXT)) {
        if (res != NULL) res->status = TOOL_ERR_AUTH;
        return TOOL_ERR_AUTH;
    }
    // c) what is called and with what
    if (!valid_tool_name(req->tool_name) || !valid_token_str(req->target, (size_t)TOOL_MAX_TARGET) ||
        req->args_len >= (size_t)TOOL_MAX_ARGS || (req->args_len != 0u && req->args_json == NULL)) {
        if (res != NULL) res->status = TOOL_ERR_ARG;
        return TOOL_ERR_ARG;
    }
    // d) the registered tool
    ToolEntry* entry = NULL;
    for (size_t i = 0; i < (size_t)TOOL_MAX_TOOLS; i++) {
        if (rt->tools[i].in_use != 0 && strcmp(rt->tools[i].name, req->tool_name) == 0) {
            entry = &rt->tools[i];
            break;
        }
    }
    if (entry == NULL) {
        if (res != NULL) res->status = TOOL_ERR_NOT_FOUND;
        return TOOL_ERR_NOT_FOUND;
    }
    // e) the capability string the policy knows this tool by
    char cap_str[FW_MAX_TEXT];
    int cap_n = snprintf(cap_str, sizeof cap_str, "tool:%s", entry->name);
    if (cap_n < 0 || (size_t)cap_n >= sizeof cap_str) {
        if (res != NULL) res->status = TOOL_ERR_BOUNDS;
        return TOOL_ERR_BOUNDS;
    }
    // f) the one gate, and its audit line: always, allow or deny
    FwDecision d = fw_check(rt->fw, caller->principal, cap_str, req->target);
    if (res != NULL) res->fw_decision = d;
    Sb sb;
    sb_init(&sb);
    fw_decision_json(&sb, rt->fw, &d, caller->principal, cap_str, req->target);
    if (rt->audit_fn != NULL && !sb.oom && sb.p != NULL) rt->audit_fn(rt->audit_ctx, sb.p, sb.n);
    sb_free(&sb);
    // g) the default posture is deny: nothing beyond this line runs without an explicit allow
    if (d.allow == 0) {
        rt->total_denied++;
        if (res != NULL) res->status = TOOL_ERR_DENIED;
        return TOOL_ERR_DENIED;
    }
    rt->total_allowed++;
    // i) dangerous tools say so at registration; the caller must have granted confirmation
    if (entry->requires_confirm != 0 && req->confirm_granted == 0) {
        if (res != NULL) res->status = TOOL_ERR_CONFIRM_REQUIRED;
        return TOOL_ERR_CONFIRM_REQUIRED;
    }
    // j) per-tool quota
    if (entry->max_calls > 0u && entry->calls_used >= entry->max_calls) {
        if (res != NULL) res->status = TOOL_ERR_QUOTA;
        return TOOL_ERR_QUOTA;
    }
    // k) the args the handler sees are a NUL-terminated copy, redacted in place; an occurrence that would not
    // fit means sensitive bytes survived, and no truncated secret is ever handed to a handler
    char safe_args[TOOL_MAX_ARGS];
    memset(safe_args, 0, sizeof safe_args);
    if (req->args_len > 0u) memcpy(safe_args, req->args_json, req->args_len);
    int arg_dropped = 0;
    fw_redact_ex(rt->fw, safe_args, req->args_len, sizeof safe_args, &arg_dropped);
    if (arg_dropped != 0) {
        if (res != NULL) res->status = TOOL_ERR_REDACT_OVERFLOW;
        return TOOL_ERR_REDACT_OVERFLOW;
    }
    // l) the call itself
    size_t raw_len = 0u;
    int hrc = entry->handler(entry->ctx, caller->principal, req->target, safe_args, out_buf, out_cap, &raw_len);
    if (hrc != 0) {
        out_buf[0] = '\0';
        if (res != NULL) res->status = TOOL_ERR_EXEC;
        return TOOL_ERR_EXEC;
    }
    if (raw_len >= out_cap) {
        out_buf[0] = '\0';
        if (res != NULL) res->status = TOOL_ERR_BOUNDS;
        return TOOL_ERR_BOUNDS;
    }
    out_buf[raw_len] = '\0';
    // m) the output is redacted before it leaves; anything unredactable is destroyed, never returned
    int out_dropped = 0;
    size_t final_len = fw_redact_ex(rt->fw, out_buf, raw_len, out_cap, &out_dropped);
    if (out_dropped != 0) {
        memset(out_buf, 0, out_cap);
        if (res != NULL) res->status = TOOL_ERR_REDACT_OVERFLOW;
        return TOOL_ERR_REDACT_OVERFLOW;
    }
    // n) accounted only once the whole path succeeded
    entry->calls_used++;
    rt->total_executed++;
    if (res != NULL) {
        res->status = TOOL_OK;
        res->out_len = final_len;
    }
    return TOOL_OK;
}
