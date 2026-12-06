// OpenAI-compatible HTTP API, protocol part: HTTP/1.1 request parsing, a small JSON reader and the JSON the API
// answers with. No console calls here, so the same code is tested on Windows and Linux (tests/api_proto_test.c).
// The server itself is api.c (PS4 sockets); the work on the model is api_run.inc (main.c).
#ifndef CHAT_API_PROTO_H
#define CHAT_API_PROTO_H

#include <stddef.h>
#include <stdint.h>

// ---- growing string -----------------------------------------------------------------------------------------------
typedef struct {
    char* p;
    size_t n, cap;
    int oom;
} Sb;

void sb_init(Sb* s);
void sb_free(Sb* s);
void sb_add(Sb* s, const char* p, size_t n);
void sb_str(Sb* s, const char* z);
void sb_json_str(Sb* s, const char* p, size_t n);   // a JSON string literal, quotes included
void sb_int(Sb* s, long long v);

// ---- HTTP request ---------------------------------------------------------------------------------------------------
typedef struct {
    char method[8];
    char path[256];
    char auth[256];             // the Authorization header's value ("" if none)
    size_t auth_len;            // its length in bytes (a NUL inside does not cut the value short)
    char user_agent[64];        // the User-Agent header's value, printable ASCII only, cut to fit ("" if none);
                                // for attribution in the audit, never trusted for anything
    int auth_overlong;          // the header did not fit whole: refused by api_auth_ok (a truncated key must
                                // never match the real one)
    long content_length;        // 0 if none
    const char* body;           // points into the buffer given to api_http_parse
    size_t body_len;
    size_t head_len;            // bytes of head (up to and including the blank line)
} HttpRequest;

// Returns 1 when buf holds a whole request, 0 when more bytes are needed, -1 on a malformed or too big request.
// Malformed also covers what the API does not implement and must not misread: Transfer-Encoding (chunked),
// Content-Length headers that disagree (a request whose length two readers could take differently), header
// continuations (obs-fold), and whitespace inside a header's name.
int api_http_parse(const char* buf, size_t len, HttpRequest* req);

// Constant-time byte comparison of two runs (both fully read either way): 1 if the contents and lengths are equal.
int api_ct_eq(const char* a, size_t an, const char* b, size_t bn);

#define API_KEY_MAX 248   // fits "Bearer " plus key and NUL in HttpRequest.auth
// Decode a bounded key file, trimming trailing CR/LF/spaces. Visible ASCII only,
// no embedded whitespace/NUL. Returns 1 on success; failure clears out[0].
int api_key_parse(const unsigned char* data, size_t n, char out[API_KEY_MAX + 1]);
// The API's authentication decision (P0-02): a nonempty configured key is required.
// Missing/empty keys and overlong headers are refused.
int api_auth_ok(const HttpRequest* req, const char* key);

// ---- JSON reader --------------------------------------------------------------------------------------------------
// The whole document is parsed into a pool of nodes; children are linked (first child, then next sibling). An
// object's children carry their key in key/klen.
enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };
typedef struct JNode {
    uint8_t type;
    int b;                      // J_BOOL value
    double num;                 // J_NUM value
    const char* s;              // J_STR: the raw text between the quotes (escapes not decoded)
    size_t slen;
    const char* key;            // member name in an object (raw, as above)
    size_t klen;
    int first, next, count;     // node indices; -1 = none
} JNode;

// Parses one JSON value from s (n bytes) into pool (max nodes). Returns the root index, or -1 on error.
int json_parse(const char* s, size_t n, JNode* pool, int max);
// The member named key of object node obj (-1 if absent or obj is not an object).
int json_get(const JNode* pool, int obj, const char* key);
// Appends the decoded text of a string node to out (escapes, \uXXXX and surrogate pairs turned into UTF-8).
void json_str_sb(const JNode* pool, int node, Sb* out);
// The text of one chat message: its role (copied into role, NUL-terminated) and its content into out. Content may be
// a string or an array of parts (their "text" parts are joined). Returns 0, or -1 if malformed or incomplete
// (out->oom marks allocation failure).
int api_message(const JNode* pool, int msg, char* role, size_t rcap, Sb* out);

// ---- JSON writers used by the API ------------------------------------------------------------------------------------
// The JSON of GET /v1/models: one model, the one loaded.
void api_json_models(Sb* out, const char* model, long long created);
// A complete chat.completion (non-streaming).
void api_json_completion(Sb* out, const char* id, const char* model, long long created, const char* text, size_t tlen,
                         const char* finish, int prompt_tokens, int completion_tokens);
// Extended completion supporting optional reasoning_content when rlen > 0.
void api_json_completion_ex(Sb* out, const char* id, const char* model, long long created,
                            const char* reasoning, size_t rlen, const char* text, size_t tlen,
                            const char* finish, int prompt_tokens, int completion_tokens);
// One chat.completion.chunk (streaming). role != NULL: the first chunk, with the role. text may be empty.
void api_json_chunk(Sb* out, const char* id, const char* model, long long created, const char* role, const char* text,
                    size_t tlen, const char* finish);
// Extended chunk supporting optional reasoning_content delta when rlen > 0.
void api_json_chunk_ex(Sb* out, const char* id, const char* model, long long created, const char* role,
                       const char* reasoning, size_t rlen, const char* text, size_t tlen, const char* finish);
// Final SSE usage chunk emitted when stream_options.include_usage is true.
void api_json_usage_chunk(Sb* out, const char* id, const char* model, long long created,
                          int prompt_tokens, int completion_tokens);
// The error object: {"error": {"message", "type", "code"}}.
void api_json_error(Sb* out, const char* message, const char* type, const char* code);

// ---- chat request -------------------------------------------------------------------------------------------------
#define API_MAX_NODES 1024
enum {
    API_TOOL_CHOICE_AUTO = 0,
    API_TOOL_CHOICE_NONE = 1,
    API_TOOL_CHOICE_REQUIRED = 2,
    API_TOOL_CHOICE_NAMED = 3
};

typedef struct {
    int root;                   // root node (in the pool the caller gives)
    int messages;               // the messages array node (-1 if missing)
    int n_messages;
    double temperature;         // default 0.7
    int max_tokens;             // default 512
    int stream;                 // 0 or 1
    int include_usage;          // 1 when stream_options.include_usage == true
    int tools;                  // JSON node index of tools array (-1 if absent)
    int n_tools;
    int tool_choice;            // API_TOOL_CHOICE_*
    char tool_choice_name[64];  // populated when tool_choice == API_TOOL_CHOICE_NAMED
    unsigned seed;              // default 0 = the engine's own seed
    int has_seed;
    // "loop": {"start", "end", "passes"} (P3-13, GARLIC_EXPERIMENTAL_LOOP). The parser only reads it: whether it is
    // valid for the model (loop_layers.h) and whether the build has the feature is api_run.inc's decision.
    int loop_state;             // 0 absent (or null), 1 three non-negative integers, 2 present but malformed
    unsigned loop_start, loop_end, loop_passes;   // (loop_state 1)
    // optional "alpha" inside "loop" (F0b): a finite number, 1.0 when absent (its range, 0 < alpha <= 1, is api_run.inc's
    // check); a non-numeric alpha makes loop_state 2
    double loop_alpha;          // (loop_state 1)
    // optional boolean "euler" inside "loop" (F0c, damped Euler): 0 when absent/null/false; a non-boolean makes loop_state 2.
    // With euler and no "alpha", loop_alpha is 1 / passes
    int loop_euler;             // (loop_state 1)
} ChatRequest;

// Reads a chat.completions body. Returns 0 if valid (fills req; messages are pool nodes, each an object with role
// and content), or -1 with the reason in err (a fixed string, for the 400 answer).
int api_chat_parse(const char* body, size_t len, JNode* pool, int max, ChatRequest* req, const char** err);

// ---- Qwen3.5 tool-call extraction & 2-slot prompt prefix cache ----------------------------------------------------
typedef struct {
    char name[64];
    char args[512];
    size_t args_len;
} ApiToolCall;

// Validates a JSON Schema node's type field (supports string, array of types, and anyOf).
int api_tool_type_supported(const JNode* pool, int schema_node);

// Appends the Qwen3.5 <tools> system prompt block for cr->tools (unless tool_choice == none).
// Returns 0 on success (including when no tools apply) or -1 on out->oom.
int api_tools_prompt_sb(const JNode* pool, const ChatRequest* cr, Sb* out);

// Extracts Qwen3.5 XML (<tool_call><function=NAME><parameter=K>V</parameter></function></tool_call>) or JSON
// (<tool_call>{"name":"...","arguments":{...}}</tool_call>) calls from model output.
// Returns number of calls extracted; *clean_len receives the prefix length before the first <tool_call> tag.
int api_extract_tool_calls(const char* text, size_t len, ApiToolCall* out, int max_calls, size_t* clean_len);

// Complete chat.completion with OpenAI tool_calls array and finish_reason "tool_calls".
void api_json_completion_tools(Sb* out, const char* id, const char* model, long long created,
                               const char* reasoning, size_t rlen, const char* text, size_t tlen,
                               const ApiToolCall* calls, int n_calls,
                               int prompt_tokens, int completion_tokens);

#define API_PROMPT_CACHE_SLOTS 2
#define API_PROMPT_CACHE_MAX_TOKS 2048

typedef struct {
    uint32_t tokens[API_PROMPT_CACHE_MAX_TOKS];
    int len;
    uint64_t last_use;
} ApiPromptSlot;

typedef struct {
    ApiPromptSlot slots[API_PROMPT_CACHE_SLOTS];
    uint64_t clock;
} ApiPromptCache;

void api_prompt_cache_init(ApiPromptCache* c);
int api_prompt_cache_match(ApiPromptCache* c, const uint32_t* toks, int n, int* out_slot);
void api_prompt_cache_store(ApiPromptCache* c, const uint32_t* toks, int n);

#endif
