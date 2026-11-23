// P2-03 (PR-12): the deterministic tool-calling runtime, gated by chat/firewall.h (P0-03). No tool runs without
// an authenticated caller, an fw_check allow, an audit JSONL line emitted, explicit confirmation when the tool
// requires it, a per-tool quota, and fail-closed redaction of both the input and the output.
#ifndef CHAT_TOOL_RUNTIME_H
#define CHAT_TOOL_RUNTIME_H

#include <stddef.h>
#include <stdint.h>

#include "firewall.h"
#include "api_proto.h"

// ---- limits --------------------------------------------------------------------------------------------------------
#define TOOL_MAX_TOOLS 32u
#define TOOL_MAX_NAME 48u
#define TOOL_MAX_TARGET 96u
#define TOOL_MAX_ARGS 2048u
#define TOOL_MAX_OUTPUT 4096u

// ---- status --------------------------------------------------------------------------------------------------------
typedef enum {
    TOOL_OK = 0,
    TOOL_ERR_ARG = -1,
    TOOL_ERR_AUTH = -2,
    TOOL_ERR_NOT_FOUND = -3,
    TOOL_ERR_EXISTS = -4,
    TOOL_ERR_FULL = -5,
    TOOL_ERR_DENIED = -6,
    TOOL_ERR_CONFIRM_REQUIRED = -7,
    TOOL_ERR_QUOTA = -8,
    TOOL_ERR_REDACT_OVERFLOW = -9,
    TOOL_ERR_EXEC = -10,
    TOOL_ERR_BOUNDS = -11
} ToolStatus;

// ---- callbacks -----------------------------------------------------------------------------------------------------
typedef int (*ToolHandlerFn)(void* ctx, const char* principal, const char* target, const char* args_json,
                             char* out_buf, size_t out_cap, size_t* out_len);
typedef void (*ToolAuditFn)(void* ctx, const char* json_line, size_t len);

// ---- structs -------------------------------------------------------------------------------------------------------
typedef struct {
    char principal[FW_MAX_TEXT];
    int authenticated;
} ToolCaller;

typedef struct {
    const char* name;
    ToolHandlerFn handler;
    void* ctx;
    int requires_confirm;
    uint32_t max_calls;
} ToolSpec;

typedef struct {
    uint8_t in_use;
    char name[TOOL_MAX_NAME];
    ToolHandlerFn handler;
    void* ctx;
    int requires_confirm;
    uint32_t max_calls;
    uint32_t calls_used;
} ToolEntry;

typedef struct {
    Fw* fw;
    ToolAuditFn audit_fn;
    void* audit_ctx;
    int initialized;
    ToolEntry tools[TOOL_MAX_TOOLS];
    uint64_t total_allowed;
    uint64_t total_denied;
    uint64_t total_executed;
} ToolRuntime;

typedef struct {
    const char* tool_name;
    const char* target;
    const char* args_json;
    size_t args_len;
    int confirm_granted;
} ToolCallReq;

typedef struct {
    int status;
    FwDecision fw_decision;
    size_t out_len;
} ToolCallResult;

// ---- API -----------------------------------------------------------------------------------------------------------
const char* tool_status_str(int status);
int tool_rt_init(ToolRuntime* rt, Fw* fw, ToolAuditFn audit_fn, void* audit_ctx);
int tool_rt_register(ToolRuntime* rt, const ToolSpec* spec);
int tool_rt_invoke(ToolRuntime* rt, const ToolCaller* caller, const ToolCallReq* req, char* out_buf, size_t out_cap,
                   ToolCallResult* res);

#endif
