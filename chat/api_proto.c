// OpenAI-compatible HTTP API, protocol part (see api_proto.h).
#include "api_proto.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- growing string -----------------------------------------------------------------------------------------------

void sb_init(Sb* s) {
    s->p = NULL;
    s->n = s->cap = 0;
    s->oom = 0;
}

void sb_free(Sb* s) {
    free(s->p);
    sb_init(s);
}

void sb_add(Sb* s, const char* p, size_t n) {
    if (s->oom || n == 0) return;
    if (s->n + n + 1 > s->cap) {
        size_t cap = s->cap ? s->cap : 256;
        while (cap < s->n + n + 1) cap *= 2;
        char* q = realloc(s->p, cap);
        if (!q) {
            s->oom = 1;
            return;
        }
        s->p = q;
        s->cap = cap;
    }
    memcpy(s->p + s->n, p, n);
    s->n += n;
    s->p[s->n] = 0;
}

void sb_str(Sb* s, const char* z) { sb_add(s, z, strlen(z)); }

void sb_json_str(Sb* s, const char* p, size_t n) {
    sb_add(s, "\"", 1);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)p[i];
        switch (c) {
        case '"': sb_add(s, "\\\"", 2); break;
        case '\\': sb_add(s, "\\\\", 2); break;
        case '\n': sb_add(s, "\\n", 2); break;
        case '\r': sb_add(s, "\\r", 2); break;
        case '\t': sb_add(s, "\\t", 2); break;
        default:
            if (c < 0x20) {
                char esc[8];
                snprintf(esc, sizeof(esc), "\\u%04x", c);
                sb_add(s, esc, 6);
            } else {
                sb_add(s, (const char*)&p[i], 1);   // UTF-8 bytes pass through
            }
        }
    }
    sb_add(s, "\"", 1);
}

void sb_int(Sb* s, long long v) {
    char b[32];
    snprintf(b, sizeof(b), "%lld", v);
    sb_str(s, b);
}

// ---- HTTP request -------------------------------------------------------------------------------------------------

static int ci_eq(const char* a, size_t n, const char* b) {
    size_t m = strlen(b);
    if (n != m) return 0;
    for (size_t i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (x != y) return 0;
    }
    return 1;
}

int api_http_parse(const char* buf, size_t len, HttpRequest* req) {
    memset(req, 0, sizeof(*req));
    size_t head = 0, term = 4;
    for (size_t i = 0; i + 1 < len; i++) {
        if (i + 3 < len && !memcmp(buf + i, "\r\n\r\n", 4)) {
            head = i + 4;
            break;
        }
        if (!memcmp(buf + i, "\n\n", 2)) {
            head = i + 2;
            term = 2;
            break;
        }
    }
    if (!head) return len > 16384 ? -1 : 0;
    (void)term;
    // request line: METHOD SP target SP HTTP/1.x
    const char* p = buf;
    const char* end = buf + head;
    const char* eol = memchr(p, '\n', end - p);
    if (!eol) return -1;
    const char* sp1 = memchr(p, ' ', eol - p);
    if (!sp1 || sp1 - p >= (long)sizeof(req->method)) return -1;
    memcpy(req->method, p, sp1 - p);
    const char* sp2 = memchr(sp1 + 1, ' ', eol - sp1 - 1);
    if (!sp2) return -1;
    size_t plen = sp2 - (sp1 + 1);
    const char* q = memchr(sp1 + 1, '?', plen);
    if (q) plen = q - (sp1 + 1);
    if (plen == 0 || plen >= sizeof(req->path)) return -1;
    for (size_t k = 0; k < plen; k++) {
        char ch = sp1[1 + k];
        if (ch == '\\' || ch == '\0') return -1;
        if (k + 1 < plen && ch == '.' && sp1[2 + k] == '.') return -1;
        if (k + 1 < plen && ch == '/' && sp1[2 + k] == '/') return -1;
    }
    memcpy(req->path, sp1 + 1, plen);
    req->path[plen] = 0;
    // the API speaks HTTP/1.x and nothing else, and the version token is exactly 8 bytes ("HTTP/1.1junk" is
    // not a version): the request line ends right after the digit, CR stripped
    const char* vend = eol;
    if (vend > sp2 + 1 && vend[-1] == '\r') vend--;
    if (vend - sp2 - 1 != 8 || memcmp(sp2 + 1, "HTTP/1.", 7) != 0 || sp2[8] < '0' || sp2[8] > '9') return -1;
    // headers
    p = eol + 1;
    long first_cl = -1;
    int seen_auth = 0, seen_ua = 0;
    while (p < end) {
        eol = memchr(p, '\n', end - p);
        if (!eol) break;
        const char* line_end = eol;
        if (line_end > p && line_end[-1] == '\r') line_end--;
        if (line_end == p) break;
        if (memchr(p, '\r', (size_t)(line_end-p))) return -1;
        if (*p == ' ' || *p == '\t') return -1;   // (obs-fold: the API has no header continuations)
        const char* colon = memchr(p, ':', line_end - p);
        if (!colon || colon == p) return -1;
        if (colon) {
            // whitespace inside the name ("Transfer-Encoding : chunked") is not a valid field name (RFC 9112
            // 5.1): refuse it, so that what the API ignores cannot be read differently by anything in between
            for (const char* q = p; q < colon; q++)
                if (*q == ' ' || *q == '\t') return -1;
            const char* v = colon + 1;
            while (v < line_end && (*v == ' ' || *v == '\t')) v++;
            size_t vlen = line_end - v;
            if (ci_eq(p, colon - p, "content-length")) {
                // digits and nothing else, every byte of the value: strtol would accept "+5" and stop at an
                // embedded NUL, and either misreading lands on the framing
                long cl = 0;
                if (vlen == 0 || vlen > 7) return -1;
                for (size_t q = 0; q < vlen; q++) {
                    if (v[q] < '0' || v[q] > '9') return -1;
                    cl = cl * 10 + (v[q] - '0');
                }
                if (cl > 1 << 20) return -1;
                // two Content-Length headers that disagree are refused: which one applies would depend on the
                // reader, and the API has only one reading to give
                if (first_cl >= 0 && first_cl != cl) return -1;
                first_cl = cl;
                req->content_length = cl;
            } else if (ci_eq(p, colon - p, "transfer-encoding")) {
                return -1;   // (chunked is not implemented: refusing it beats misreading its framing)
            } else if (ci_eq(p, colon - p, "user-agent")) {
                // attribution only: a repeated header keeps the first and is not an error; bytes outside
                // printable ASCII become '?' so the value can go into a log line or a JSON string as it is
                if (!seen_ua++) {
                    size_t k = vlen < sizeof(req->user_agent) - 1 ? vlen : sizeof(req->user_agent) - 1;
                    for (size_t q = 0; q < k; q++)
                        req->user_agent[q] = (v[q] >= 0x20 && v[q] <= 0x7e) ? v[q] : '?';
                    req->user_agent[k] = 0;
                }
            } else if (ci_eq(p, colon - p, "authorization")) {
                // two Authorization headers are refused outright: which credential applies would depend on the
                // reader, and this API authenticates with exactly one
                if (seen_auth++) return -1;
                // kept as bytes with its length (a NUL inside must not cut the value short), and refused whole
                // if it does not fit (a truncated key must never pass for the real one)
                if (vlen >= sizeof(req->auth)) req->auth_overlong = 1;
                size_t k = vlen < sizeof(req->auth) ? vlen : sizeof(req->auth) - 1;
                memcpy(req->auth, v, k);
                req->auth[k] = 0;
                req->auth_len = k;
            }
        }
        p = eol + 1;
    }
    req->head_len = head;
    if (len < head + (size_t)req->content_length) return 0;
    req->body = buf + head;
    req->body_len = (size_t)req->content_length;
    return 1;
}

// ---- authentication ------------------------------------------------------------------------------------------------

int api_ct_eq(const char* a, size_t an, const char* b, size_t bn) {
    // both runs are read either way, so how long the comparison takes says nothing about where (or whether) the
    // keys differ; only their lengths show (a header's length is public anyway)
    size_t n = an < bn ? an : bn;
    volatile unsigned char diff = 0;
    for (size_t i = 0; i < n; i++) diff |= (unsigned char)a[i] ^ (unsigned char)b[i];
    diff |= an != bn;
    return !diff;
}

int api_key_parse(const unsigned char* data, size_t n, char out[API_KEY_MAX + 1]) {
    out[0] = 0;
    if (!data || n > 1024) return 0;
    while (n && (data[n-1] == '\r' || data[n-1] == '\n' || data[n-1] == ' ')) n--;
    if (!n || n > API_KEY_MAX) return 0;
    for (size_t i = 0; i < n; i++)
        if (data[i] < 0x21 || data[i] > 0x7e) return 0;
    memcpy(out, data, n);
    out[n] = 0;
    return 1;
}

int api_auth_ok(const HttpRequest* req, const char* key) {
    if (req->auth_overlong) return 0;   // (the header did not fit whole: what remains must never pass for a key)
    if (!key || !*key) return 0;   // no unauthenticated fallback
    if (req->auth_len < 7 || !ci_eq(req->auth, 7, "bearer ")) return 0;
    return api_ct_eq(req->auth + 7, req->auth_len - 7, key, strlen(key));
}

// ---- JSON reader --------------------------------------------------------------------------------------------------

typedef struct {
    const char* s;
    size_t n, i;
    JNode* pool;
    int max, used, depth;
} JP;

static void jp_ws(JP* P) {
    while (P->i < P->n && (P->s[P->i] == ' ' || P->s[P->i] == '\t' || P->s[P->i] == '\n' || P->s[P->i] == '\r')) P->i++;
}

static int jp_new(JP* P) {
    if (P->used >= P->max) return -1;
    JNode* d = &P->pool[P->used];
    memset(d, 0, sizeof(*d));
    d->first = d->next = -1;
    return P->used++;
}

// raw string at P->i (on the opening quote): sets node s/slen, moves past the closing quote
static int jp_string(JP* P, int node, const char** s, size_t* len) {
    if (P->i >= P->n || P->s[P->i] != '"') return -1;
    P->i++;
    size_t start = P->i;
    while (P->i < P->n) {
        char c = P->s[P->i];
        if (c == '\\') {
            P->i += 2;
            continue;
        }
        if (c == '"') {
            *s = P->s + start;
            *len = P->i - start;
            P->i++;
            (void)node;
            return 0;
        }
        P->i++;
    }
    return -1;
}

static int jp_value(JP* P, int* out);

static int jp_value(JP* P, int* out) {
    jp_ws(P);
    if (P->i >= P->n || ++P->depth > 64) return -1;
    int r = -1;
    char c = P->s[P->i];
    int idx = jp_new(P);
    if (idx < 0) goto done;
    JNode* d = &P->pool[idx];
    if (c == '{' || c == '[') {
        int obj = c == '{';
        d->type = obj ? J_OBJ : J_ARR;
        P->i++;
        jp_ws(P);
        int last = -1;
        if (P->i < P->n && P->s[P->i] == (obj ? '}' : ']')) {
            P->i++;
            r = 0;
            goto done_ok;
        }
        for (;;) {
            const char* key = NULL;
            size_t klen = 0;
            if (obj) {
                jp_ws(P);
                if (jp_string(P, idx, &key, &klen)) goto done;
                jp_ws(P);
                if (P->i >= P->n || P->s[P->i] != ':') goto done;
                P->i++;
            }
            int child;
            if (jp_value(P, &child)) goto done;
            P->pool[child].key = key;
            P->pool[child].klen = klen;
            if (last < 0) P->pool[idx].first = child;
            else P->pool[last].next = child;
            last = child;
            P->pool[idx].count++;
            jp_ws(P);
            if (P->i >= P->n) goto done;
            if (P->s[P->i] == ',') {
                P->i++;
                continue;
            }
            if (P->s[P->i] == (obj ? '}' : ']')) {
                P->i++;
                break;
            }
            goto done;
        }
    done_ok:
        r = 0;
    } else if (c == '"') {
        d->type = J_STR;
        if (jp_string(P, idx, &d->s, &d->slen)) goto done;
        r = 0;
    } else if (c == 't' || c == 'f' || c == 'n') {
        const char* lit = c == 't' ? "true" : c == 'f' ? "false" : "null";
        size_t m = strlen(lit);
        if (P->n - P->i < m || memcmp(P->s + P->i, lit, m)) goto done;
        P->i += m;
        d->type = c == 'n' ? J_NULL : J_BOOL;
        d->b = c == 't';
        r = 0;
    } else if (c == '-' || (c >= '0' && c <= '9')) {
        size_t start = P->i;
        if (P->s[P->i] == '-') P->i++;
        if (P->i >= P->n) goto done;
        if (P->s[P->i] == '0') P->i++;
        else {
            if (P->s[P->i] < '1' || P->s[P->i] > '9') goto done;
            do { P->i++; } while (P->i < P->n && P->s[P->i] >= '0' && P->s[P->i] <= '9');
        }
        if (P->i < P->n && P->s[P->i] == '.') {
            size_t digits = ++P->i;
            while (P->i < P->n && P->s[P->i] >= '0' && P->s[P->i] <= '9') P->i++;
            if (P->i == digits) goto done;
        }
        if (P->i < P->n && (P->s[P->i] == 'e' || P->s[P->i] == 'E')) {
            P->i++;
            if (P->i < P->n && (P->s[P->i] == '+' || P->s[P->i] == '-')) P->i++;
            size_t digits = P->i;
            while (P->i < P->n && P->s[P->i] >= '0' && P->s[P->i] <= '9') P->i++;
            if (P->i == digits) goto done;
        }
        size_t m = P->i - start;
        if (m == 0 || m > 40) goto done;
        char num[48]; memcpy(num, P->s + start, m); num[m] = 0;
        char* ep;
        d->num = strtod(num, &ep);
        if (ep != num+m || !isfinite(d->num)) goto done;
        d->type = J_NUM;
        r = 0;
    }
done:
    if (r == 0) *out = idx;
    P->depth--;
    return r;
}

int json_parse(const char* s, size_t n, JNode* pool, int max) {
    JP P = {s, n, 0, pool, max, 0, 0};
    int root;
    if (jp_value(&P, &root)) return -1;
    jp_ws(&P);
    if (P.i != n) return -1;
    return root;
}

int json_get(const JNode* pool, int obj, const char* key) {
    if (obj < 0 || pool[obj].type != J_OBJ) return -1;
    size_t m = strlen(key);
    for (int c = pool[obj].first; c >= 0; c = pool[c].next)
        if (pool[c].klen == m && !memcmp(pool[c].key, key, m)) return c;
    return -1;
}

static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void utf8_put(Sb* out, uint32_t cp) {
    char b[4];
    if (cp < 0x80) {
        b[0] = (char)cp;
        sb_add(out, b, 1);
    } else if (cp < 0x800) {
        b[0] = (char)(0xC0 | (cp >> 6));
        b[1] = (char)(0x80 | (cp & 0x3F));
        sb_add(out, b, 2);
    } else if (cp < 0x10000) {
        b[0] = (char)(0xE0 | (cp >> 12));
        b[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[2] = (char)(0x80 | (cp & 0x3F));
        sb_add(out, b, 3);
    } else {
        b[0] = (char)(0xF0 | (cp >> 18));
        b[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        b[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[3] = (char)(0x80 | (cp & 0x3F));
        sb_add(out, b, 4);
    }
}

// the 4 hex digits at p (p[0..3]); -1 if not hex
static long hex4(const char* p, const char* end) {
    if (end - p < 4) return -1;
    long v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hexv(p[i]);
        if (h < 0) return -1;
        v = v * 16 + h;
    }
    return v;
}

void json_str_sb(const JNode* pool, int node, Sb* out) {
    if (node < 0 || pool[node].type != J_STR) return;
    const char* p = pool[node].s;
    const char* end = p + pool[node].slen;
    while (p < end) {
        if (*p != '\\') {
            sb_add(out, p++, 1);
            continue;
        }
        p++;
        if (p >= end) break;
        char c = *p++;
        switch (c) {
        case 'n': sb_add(out, "\n", 1); break;
        case 't': sb_add(out, "\t", 1); break;
        case 'r': sb_add(out, "\r", 1); break;
        case 'b': sb_add(out, "\b", 1); break;
        case 'f': sb_add(out, "\f", 1); break;
        case 'u': {
            long cp = hex4(p, end);
            if (cp < 0) return;
            p += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                long lo = hex4(p + 2, end);
                if (lo >= 0xDC00 && lo < 0xE000) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    p += 6;
                }
            }
            utf8_put(out, (uint32_t)cp);
            break;
        }
        default: sb_add(out, &c, 1); break;   // \" \\ \/
        }
    }
}

int api_message(const JNode* pool, int msg, char* role, size_t rcap, Sb* out) {
    if (msg < 0 || pool[msg].type != J_OBJ) return -1;
    int r = json_get(pool, msg, "role");
    if (r < 0 || pool[r].type != J_STR) return -1;
    Sb rs;
    sb_init(&rs);
    json_str_sb(pool, r, &rs);
    if (rs.oom) {
        out->oom = 1;   // propagate role allocation failure just like content failure
        sb_free(&rs);
        return -1;
    }
    size_t k = rs.n < rcap - 1 ? rs.n : rcap - 1;
    if (rs.n) memcpy(role, rs.p, k);
    role[k] = 0;
    sb_free(&rs);
    int c = json_get(pool, msg, "content");
    if (c < 0 || pool[c].type == J_NULL) return 0;
    if (pool[c].type == J_STR) {
        json_str_sb(pool, c, out);
        return out->oom ? -1 : 0;   // (a partial content is not this message's content)
    }
    if (pool[c].type != J_ARR) return -1;
    for (int part = pool[c].first; part >= 0; part = pool[part].next) {
        if (pool[part].type != J_OBJ) return -1;
        int t = json_get(pool, part, "text");
        if (t >= 0 && pool[t].type == J_STR) json_str_sb(pool, t, out);
    }
    return out->oom ? -1 : 0;   // (the parts of a text that did not fit whole are not the text)
}

// ---- JSON writers -------------------------------------------------------------------------------------------------

void api_json_models(Sb* out, const char* model, long long created) {
    sb_str(out, "{\"object\":\"list\",\"data\":[{\"id\":");
    sb_json_str(out, model, strlen(model));
    sb_str(out, ",\"object\":\"model\",\"created\":");
    sb_int(out, created);
    sb_str(out, ",\"owned_by\":\"garlic-llm\"}]}");
}

void api_json_completion_ex(Sb* out, const char* id, const char* model, long long created,
                            const char* reasoning, size_t rlen, const char* text, size_t tlen,
                            const char* finish, int prompt_tokens, int completion_tokens) {
    sb_str(out, "{\"id\":");
    sb_json_str(out, id, strlen(id));
    sb_str(out, ",\"object\":\"chat.completion\",\"created\":");
    sb_int(out, created);
    sb_str(out, ",\"model\":");
    sb_json_str(out, model, strlen(model));
    sb_str(out, ",\"choices\":[{\"index\":0,\"message\":{\"role\":\"assistant\",\"content\":");
    sb_json_str(out, text, tlen);
    if (reasoning && rlen > 0) {
        sb_str(out, ",\"reasoning_content\":");
        sb_json_str(out, reasoning, rlen);
    }
    sb_str(out, "},\"finish_reason\":");
    sb_json_str(out, finish, strlen(finish));
    sb_str(out, "}],\"usage\":{\"prompt_tokens\":");
    sb_int(out, prompt_tokens);
    sb_str(out, ",\"completion_tokens\":");
    sb_int(out, completion_tokens);
    sb_str(out, ",\"total_tokens\":");
    sb_int(out, prompt_tokens + completion_tokens);
    sb_str(out, "}}");
}

void api_json_completion(Sb* out, const char* id, const char* model, long long created, const char* text, size_t tlen,
                         const char* finish, int prompt_tokens, int completion_tokens) {
    api_json_completion_ex(out, id, model, created, NULL, 0, text, tlen, finish, prompt_tokens, completion_tokens);
}

void api_json_chunk_ex(Sb* out, const char* id, const char* model, long long created, const char* role,
                       const char* reasoning, size_t rlen, const char* text, size_t tlen, const char* finish) {
    sb_str(out, "{\"id\":");
    sb_json_str(out, id, strlen(id));
    sb_str(out, ",\"object\":\"chat.completion.chunk\",\"created\":");
    sb_int(out, created);
    sb_str(out, ",\"model\":");
    sb_json_str(out, model, strlen(model));
    sb_str(out, ",\"choices\":[{\"index\":0,\"delta\":{");
    int any = 0;
    if (role) {
        sb_str(out, "\"role\":");
        sb_json_str(out, role, strlen(role));
        any = 1;
    }
    if (reasoning && rlen > 0) {
        if (any) sb_str(out, ",");
        sb_str(out, "\"reasoning_content\":");
        sb_json_str(out, reasoning, rlen);
        any = 1;
    }
    if (tlen) {
        if (any) sb_str(out, ",");
        sb_str(out, "\"content\":");
        sb_json_str(out, text, tlen);
    }
    sb_str(out, "},\"finish_reason\":");
    if (finish) sb_json_str(out, finish, strlen(finish));
    else sb_str(out, "null");
    sb_str(out, "}]}");
}

void api_json_chunk(Sb* out, const char* id, const char* model, long long created, const char* role, const char* text,
                    size_t tlen, const char* finish) {
    api_json_chunk_ex(out, id, model, created, role, NULL, 0, text, tlen, finish);
}

void api_json_usage_chunk(Sb* out, const char* id, const char* model, long long created,
                          int prompt_tokens, int completion_tokens) {
    sb_str(out, "{\"id\":");
    sb_json_str(out, id, strlen(id));
    sb_str(out, ",\"object\":\"chat.completion.chunk\",\"created\":");
    sb_int(out, created);
    sb_str(out, ",\"model\":");
    sb_json_str(out, model, strlen(model));
    sb_str(out, ",\"choices\":[],\"usage\":{\"prompt_tokens\":");
    sb_int(out, prompt_tokens);
    sb_str(out, ",\"completion_tokens\":");
    sb_int(out, completion_tokens);
    sb_str(out, ",\"total_tokens\":");
    sb_int(out, prompt_tokens + completion_tokens);
    sb_str(out, "}}");
}

void api_json_completion_tools(Sb* out, const char* id, const char* model, long long created,
                               const char* reasoning, size_t rlen, const char* text, size_t tlen,
                               const ApiToolCall* calls, int n_calls,
                               int prompt_tokens, int completion_tokens) {
    sb_str(out, "{\"id\":");
    sb_json_str(out, id, strlen(id));
    sb_str(out, ",\"object\":\"chat.completion\",\"created\":");
    sb_int(out, created);
    sb_str(out, ",\"model\":");
    sb_json_str(out, model, strlen(model));
    sb_str(out, ",\"choices\":[{\"index\":0,\"message\":{\"role\":\"assistant\",\"content\":");
    if (text && tlen > 0) sb_json_str(out, text, tlen);
    else sb_str(out, "null");
    if (reasoning && rlen > 0) {
        sb_str(out, ",\"reasoning_content\":");
        sb_json_str(out, reasoning, rlen);
    }
    sb_str(out, ",\"tool_calls\":[");
    for (int i = 0; i < n_calls; i++) {
        if (i > 0) sb_str(out, ",");
        char cid[32];
        snprintf(cid, sizeof(cid), "call_%d", i);
        sb_str(out, "{\"id\":");
        sb_json_str(out, cid, strlen(cid));
        sb_str(out, ",\"type\":\"function\",\"function\":{\"name\":");
        sb_json_str(out, calls[i].name, strlen(calls[i].name));
        sb_str(out, ",\"arguments\":");
        sb_json_str(out, calls[i].args, calls[i].args_len);
        sb_str(out, "}}");
    }
    sb_str(out, "]},\"finish_reason\":\"tool_calls\"}],\"usage\":{\"prompt_tokens\":");
    sb_int(out, prompt_tokens);
    sb_str(out, ",\"completion_tokens\":");
    sb_int(out, completion_tokens);
    sb_str(out, ",\"total_tokens\":");
    sb_int(out, prompt_tokens + completion_tokens);
    sb_str(out, "}}");
}

void api_json_error(Sb* out, const char* message, const char* type, const char* code) {
    sb_str(out, "{\"error\":{\"message\":");
    sb_json_str(out, message, strlen(message));
    sb_str(out, ",\"type\":");
    sb_json_str(out, type, strlen(type));
    sb_str(out, ",\"code\":");
    if (code) sb_json_str(out, code, strlen(code));
    else sb_str(out, "null");
    sb_str(out, "}}");
}

// ---- chat request -------------------------------------------------------------------------------------------------

static int schema_type_str_ok(const char* s, size_t n) {
    static const char* const types[] = {"string", "number", "integer", "boolean", "object", "array", "null"};
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        if (strlen(types[i]) == n && !memcmp(s, types[i], n)) return 1;
    }
    return 0;
}

int api_tool_type_supported(const JNode* pool, int schema_node) {
    if (!pool || schema_node < 0 || pool[schema_node].type != J_OBJ) return 0;
    int tp = json_get(pool, schema_node, "type");
    if (tp >= 0) {
        if (pool[tp].type == J_STR) return schema_type_str_ok(pool[tp].s, pool[tp].slen);
        if (pool[tp].type == J_ARR && pool[tp].count > 0) {
            for (int c = pool[tp].first; c >= 0; c = pool[c].next) {
                if (pool[c].type != J_STR || !schema_type_str_ok(pool[c].s, pool[c].slen)) return 0;
            }
            return 1;
        }
        return 0;
    }
    int ao = json_get(pool, schema_node, "anyOf");
    if (ao >= 0) {
        if (pool[ao].type != J_ARR || pool[ao].count == 0) return 0;
        for (int c = pool[ao].first; c >= 0; c = pool[c].next) {
            if (!api_tool_type_supported(pool, c)) return 0;
        }
        return 1;
    }
    return 1;
}

int api_chat_parse(const char* body, size_t len, JNode* pool, int max, ChatRequest* req, const char** err) {
    memset(req, 0, sizeof(*req));
    req->temperature = 0.7;
    req->max_tokens = 512;
    req->messages = -1;
    req->tools = -1;
    req->root = json_parse(body, len, pool, max);
    if (req->root < 0 || pool[req->root].type != J_OBJ) {
        *err = "The body must be a JSON object.";
        return -1;
    }
    int m = json_get(pool, req->root, "messages");
    if (m < 0 || pool[m].type != J_ARR || pool[m].count < 1) {
        *err = "'messages' must be a non-empty array.";
        return -1;
    }
    for (int c = pool[m].first; c >= 0; c = pool[c].next) {
        if (pool[c].type != J_OBJ) {
            *err = "Each message must be an object with 'role' and 'content'.";
            return -1;
        }
        req->n_messages++;
    }
    req->messages = m;
    int t = json_get(pool, req->root, "temperature");
    if (t >= 0 && pool[t].type != J_NULL) {
        if (pool[t].type != J_NUM || pool[t].num < 0 || pool[t].num > 2) {
            *err = "'temperature' must be a number from 0 to 2.";
            return -1;
        }
        req->temperature = pool[t].num;
    }
    int mt = json_get(pool, req->root, "max_completion_tokens");
    if (mt < 0) mt = json_get(pool, req->root, "max_tokens");
    if (mt >= 0 && pool[mt].type != J_NULL) {
        if (pool[mt].type != J_NUM || pool[mt].num < 1 || pool[mt].num > 16384) {
            *err = "'max_tokens' must be a number from 1 to 16384.";
            return -1;
        }
        req->max_tokens = (int)pool[mt].num;
    }
    int s = json_get(pool, req->root, "stream");
    if (s >= 0 && pool[s].type != J_NULL) {
        if (pool[s].type != J_BOOL) {
            *err = "'stream' must be true or false.";
            return -1;
        }
        req->stream = pool[s].b;
    }
    int so = json_get(pool, req->root, "stream_options");
    if (so >= 0 && pool[so].type != J_NULL) {
        if (pool[so].type != J_OBJ) {
            *err = "'stream_options' must be an object.";
            return -1;
        }
        int iu = json_get(pool, so, "include_usage");
        if (iu >= 0 && pool[iu].type != J_NULL) {
            if (pool[iu].type != J_BOOL) {
                *err = "'stream_options.include_usage' must be true or false.";
                return -1;
            }
            req->include_usage = pool[iu].b;
        }
    }
    int tl = json_get(pool, req->root, "tools");
    if (tl >= 0 && pool[tl].type != J_NULL) {
        if (pool[tl].type != J_ARR) {
            *err = "'tools' must be an array.";
            return -1;
        }
        for (int c = pool[tl].first; c >= 0; c = pool[c].next) {
            if (pool[c].type != J_OBJ) {
                *err = "Each tool entry must be an object.";
                return -1;
            }
            int fn = json_get(pool, c, "function");
            if (fn >= 0) {
                if (pool[fn].type != J_OBJ) {
                    *err = "'tools[].function' must be an object.";
                    return -1;
                }
                int parms = json_get(pool, fn, "parameters");
                if (parms >= 0 && !api_tool_type_supported(pool, parms)) {
                    *err = "Unsupported tool parameter schema type.";
                    return -1;
                }
            }
            req->n_tools++;
        }
        req->tools = tl;
    }
    int tc = json_get(pool, req->root, "tool_choice");
    if (tc >= 0 && pool[tc].type != J_NULL) {
        if (pool[tc].type == J_STR) {
            Sb sbuf;
            sb_init(&sbuf);
            json_str_sb(pool, tc, &sbuf);
            if (sbuf.oom) { sb_free(&sbuf); *err = "Out of memory."; return -1; }
            const char* v = sbuf.p ? sbuf.p : "";
            if (!strcmp(v, "auto")) req->tool_choice = API_TOOL_CHOICE_AUTO;
            else if (!strcmp(v, "none")) req->tool_choice = API_TOOL_CHOICE_NONE;
            else if (!strcmp(v, "required")) req->tool_choice = API_TOOL_CHOICE_REQUIRED;
            else {
                sb_free(&sbuf);
                *err = "'tool_choice' string must be auto, none, or required.";
                return -1;
            }
            sb_free(&sbuf);
        } else if (pool[tc].type == J_OBJ) {
            int fn = json_get(pool, tc, "function");
            int nm = fn >= 0 ? json_get(pool, fn, "name") : -1;
            if (nm < 0 || pool[nm].type != J_STR) {
                *err = "'tool_choice' object must carry function.name.";
                return -1;
            }
            Sb sbuf;
            sb_init(&sbuf);
            json_str_sb(pool, nm, &sbuf);
            if (sbuf.oom || !sbuf.p || !sbuf.n) {
                sb_free(&sbuf);
                *err = "Invalid 'tool_choice.function.name'.";
                return -1;
            }
            size_t k = sbuf.n < sizeof(req->tool_choice_name) - 1 ? sbuf.n : sizeof(req->tool_choice_name) - 1;
            memcpy(req->tool_choice_name, sbuf.p, k);
            req->tool_choice_name[k] = 0;
            req->tool_choice = API_TOOL_CHOICE_NAMED;
            sb_free(&sbuf);
        } else {
            *err = "'tool_choice' must be a string or function object.";
            return -1;
        }
    }
    int n = json_get(pool, req->root, "n");
    if (n >= 0 && pool[n].type == J_NUM && pool[n].num != 1) {
        *err = "Only n = 1 is supported.";
        return -1;
    }
    int sd = json_get(pool, req->root, "seed");
    if (sd >= 0 && pool[sd].type != J_NULL) {
        double value = pool[sd].type == J_NUM ? pool[sd].num : -1.0;
        if (pool[sd].type != J_NUM || !isfinite(value) || value < 0 || value > UINT_MAX ||
            value != (double)(unsigned)value) {
            *err = "'seed' must be an unsigned integer in range.";
            return -1;
        }
        req->seed = (unsigned)value;
        req->has_seed = 1;
    }
    int lp = json_get(pool, req->root, "loop");
    if (lp >= 0 && pool[lp].type != J_NULL) {   // (never an error here: the job answers invalid_loop / loop_unavailable)
        req->loop_state = 2;
        unsigned v[3];
        static const char* const names[3] = {"start", "end", "passes"};
        int ok = pool[lp].type == J_OBJ;
        for (int i = 0; ok && i < 3; i++) {
            int f = json_get(pool, lp, names[i]);
            double d = f >= 0 && pool[f].type == J_NUM ? pool[f].num : -1.0;
            ok = d >= 0 && d <= 1000000 && d == (double)(unsigned)d;
            if (ok) v[i] = (unsigned)d;
        }
        double alpha = 1.0;
        int have_alpha = 0, euler = 0;
        int af = ok ? json_get(pool, lp, "alpha") : -1;
        if (af >= 0 && pool[af].type != J_NULL) {
            if (pool[af].type == J_NUM && isfinite(pool[af].num)) alpha = pool[af].num, have_alpha = 1;
            else ok = 0;
        }
        int ef = ok ? json_get(pool, lp, "euler") : -1;   // F0c: damped Euler, every pass (the first too) mixes with alpha
        if (ef >= 0 && pool[ef].type != J_NULL) {
            if (pool[ef].type == J_BOOL) euler = pool[ef].b ? 1 : 0;
            else ok = 0;
        }
        if (ok) {
            req->loop_state = 1;
            req->loop_start = v[0], req->loop_end = v[1], req->loop_passes = v[2];
            req->loop_euler = euler;
            if (euler && !have_alpha && v[2] >= 1) alpha = 1.0 / (double)v[2];
            req->loop_alpha = alpha;
        }
    }
    return 0;
}

static const char* find_sub(const char* hay, size_t hlen, const char* needle) {
    size_t nlen = strlen(needle);
    if (!nlen || hlen < nlen) return NULL;
    for (size_t i = 0; i <= hlen - nlen; i++) {
        if (!memcmp(hay + i, needle, nlen)) return hay + i;
    }
    return NULL;
}

static size_t trim_span(const char* s, size_t n, const char** out_p) {
    while (n && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) { s++; n--; }
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) n--;
    *out_p = s;
    return n;
}

static int json_emit_node(const JNode* pool, int node, Sb* out, int depth) {
    if (!out || node < 0 || depth > 16) return -1;
    const JNode* n = &pool[node];
    switch (n->type) {
    case J_NULL: sb_str(out, "null"); break;
    case J_BOOL: sb_str(out, n->b ? "true" : "false"); break;
    case J_NUM:
        if (n->s && n->slen > 0) sb_add(out, n->s, n->slen);
        else {
            char nb[48];
            int k = snprintf(nb, sizeof(nb), "%.15g", n->num);
            if (k > 0) sb_add(out, nb, (size_t)k);
        }
        break;
    case J_STR: {
        Sb tmp;
        sb_init(&tmp);
        json_str_sb(pool, node, &tmp);
        if (tmp.oom) { sb_free(&tmp); out->oom = 1; return -1; }
        sb_json_str(out, tmp.p ? tmp.p : "", tmp.n);
        sb_free(&tmp);
        break;
    }
    case J_ARR:
        sb_str(out, "[");
        for (int c = n->first, idx = 0; c >= 0; c = pool[c].next, idx++) {
            if (idx > 0) sb_str(out, ",");
            if (json_emit_node(pool, c, out, depth + 1)) return -1;
        }
        sb_str(out, "]");
        break;
    case J_OBJ:
        sb_str(out, "{");
        for (int c = n->first, idx = 0; c >= 0; c = pool[c].next, idx++) {
            if (idx > 0) sb_str(out, ",");
            if (pool[c].key) sb_json_str(out, pool[c].key, pool[c].klen);
            else sb_str(out, "\"\"");
            sb_str(out, ":");
            if (json_emit_node(pool, c, out, depth + 1)) return -1;
        }
        sb_str(out, "}");
        break;
    default:
        return -1;
    }
    return out->oom ? -1 : 0;
}

int api_tools_prompt_sb(const JNode* pool, const ChatRequest* cr, Sb* out) {
    if (!pool || !cr || !out || cr->tools < 0 || cr->n_tools <= 0 || cr->tool_choice == API_TOOL_CHOICE_NONE)
        return 0;
    sb_str(out,
           "# Tools\n\n"
           "You may call one or more functions to assist with the user query.\n\n"
           "You are provided with function signatures within <tools></tools> XML tags:\n"
           "<tools>");
    for (int c = pool[cr->tools].first; c >= 0; c = pool[c].next) {
        sb_str(out, "\n");
        if (json_emit_node(pool, c, out, 0)) return -1;
    }
    sb_str(out,
           "\n</tools>\n\n"
           "For each function call, return a json object with function name and arguments within "
           "<tool_call></tool_call> XML tags:\n"
           "<tool_call>\n"
           "{\"name\": <function-name>, \"arguments\": <args-json-object>}\n"
           "</tool_call>");
    if (cr->tool_choice == API_TOOL_CHOICE_REQUIRED) {
        sb_str(out, "\nYou MUST call at least one tool from <tools>.");
    } else if (cr->tool_choice == API_TOOL_CHOICE_NAMED && cr->tool_choice_name[0]) {
        sb_str(out, "\nYou MUST call the function ");
        sb_json_str(out, cr->tool_choice_name, strlen(cr->tool_choice_name));
        sb_str(out, ".");
    }
    return out->oom ? -1 : 0;
}

int api_extract_tool_calls(const char* text, size_t len, ApiToolCall* out, int max_calls, size_t* clean_len) {
    if (clean_len) *clean_len = len;
    if (!text || !len || !out || max_calls <= 0) return 0;

    int count = 0;
    const char* cur = text;
    size_t rem = len;
    int first_tag = 1;

    while (rem > 0 && count < max_calls) {
        const char* open = find_sub(cur, rem, "<tool_call>");
        if (!open) break;
        if (first_tag && clean_len) {
            *clean_len = (size_t)(open - text);
            first_tag = 0;
        }
        const char* body = open + 11;
        size_t after_len = (size_t)((text + len) - body);
        const char* close = find_sub(body, after_len, "</tool_call>");
        if (!close) break;

        size_t blen = (size_t)(close - body);
        const char* tb = NULL;
        blen = trim_span(body, blen, &tb);

        ApiToolCall tc;
        memset(&tc, 0, sizeof(tc));
        int parsed = 0;

        if (blen > 0 && tb[0] == '{') {
            JNode pool[64];
            int root = json_parse(tb, blen, pool, 64);
            if (root >= 0 && pool[root].type == J_OBJ) {
                int nm = json_get(pool, root, "name");
                int arg = json_get(pool, root, "arguments");
                if (nm >= 0 && pool[nm].type == J_STR) {
                    Sb ns;
                    sb_init(&ns);
                    json_str_sb(pool, nm, &ns);
                    if (!ns.oom && ns.p && ns.n > 0) {
                        size_t k = ns.n < sizeof(tc.name) - 1 ? ns.n : sizeof(tc.name) - 1;
                        memcpy(tc.name, ns.p, k);
                        tc.name[k] = 0;
                        if (arg >= 0) {
                            const char* raw_s = find_sub(tb, blen, "\"arguments\"");
                            const char* colon = raw_s ? find_sub(raw_s + 11, (size_t)((tb + blen) - (raw_s + 11)), ":") : NULL;
                            if (colon && pool[arg].type == J_OBJ) {
                                const char* vs = NULL;
                                size_t vl = trim_span(colon + 1, (size_t)((tb + blen) - (colon + 1)), &vs);
                                const char* brace = find_sub(vs, vl, "{");
                                if (brace) {
                                    int depth = 0, in_str = 0, esc = 0;
                                    size_t obj_len = 0;
                                    for (size_t i = 0; i < (size_t)((tb + blen) - brace); i++) {
                                        char ch = brace[i];
                                        if (esc) { esc = 0; continue; }
                                        if (ch == '\\' && in_str) { esc = 1; continue; }
                                        if (ch == '"') { in_str = !in_str; continue; }
                                        if (!in_str) {
                                            if (ch == '{') depth++;
                                            else if (ch == '}' && --depth == 0) { obj_len = i + 1; break; }
                                        }
                                    }
                                    if (obj_len > 0 && obj_len < sizeof(tc.args)) {
                                        memcpy(tc.args, brace, obj_len);
                                        tc.args[obj_len] = 0;
                                        tc.args_len = obj_len;
                                    }
                                }
                            } else if (pool[arg].type == J_STR) {
                                Sb as;
                                sb_init(&as);
                                json_str_sb(pool, arg, &as);
                                if (!as.oom && as.p && as.n < sizeof(tc.args)) {
                                    memcpy(tc.args, as.p, as.n);
                                    tc.args[as.n] = 0;
                                    tc.args_len = as.n;
                                }
                                sb_free(&as);
                            }
                        }
                        if (!tc.args_len) {
                            memcpy(tc.args, "{}", 3);
                            tc.args_len = 2;
                        }
                        parsed = 1;
                    }
                    sb_free(&ns);
                }
            }
        } else {
            const char* fn = find_sub(tb, blen, "<function=");
            if (fn) {
                const char* fn_name = fn + 10;
                const char* fn_gt = find_sub(fn_name, (size_t)((tb + blen) - fn_name), ">");
                if (fn_gt && fn_gt > fn_name) {
                    size_t nl = (size_t)(fn_gt - fn_name);
                    if (nl >= sizeof(tc.name)) nl = sizeof(tc.name) - 1;
                    memcpy(tc.name, fn_name, nl);
                    tc.name[nl] = 0;

                    Sb js;
                    sb_init(&js);
                    sb_str(&js, "{");
                    const char* pcur = fn_gt + 1;
                    size_t prem = (size_t)((tb + blen) - pcur);
                    int pcount = 0;
                    while (prem > 0) {
                        const char* popen = find_sub(pcur, prem, "<parameter=");
                        if (!popen) break;
                        const char* pname = popen + 11;
                        const char* pgt = find_sub(pname, (size_t)((tb + blen) - pname), ">");
                        if (!pgt) break;
                        const char* pval = pgt + 1;
                        const char* pclose = find_sub(pval, (size_t)((tb + blen) - pval), "</parameter>");
                        if (!pclose) break;

                        const char* vp = NULL;
                        size_t vl = trim_span(pval, (size_t)(pclose - pval), &vp);
                        if (pcount > 0) sb_str(&js, ",");
                        sb_json_str(&js, pname, (size_t)(pgt - pname));
                        sb_str(&js, ":");
                        sb_json_str(&js, vp, vl);
                        pcount++;
                        pcur = pclose + 12;
                        prem = (size_t)((tb + blen) - pcur);
                    }
                    sb_str(&js, "}");
                    if (!js.oom && js.p && js.n < sizeof(tc.args)) {
                        memcpy(tc.args, js.p, js.n);
                        tc.args[js.n] = 0;
                        tc.args_len = js.n;
                        parsed = 1;
                    }
                    sb_free(&js);
                }
            }
        }

        if (parsed) out[count++] = tc;
        cur = close + 12;
        rem = (size_t)((text + len) - cur);
    }
    return count;
}

void api_prompt_cache_init(ApiPromptCache* c) {
    if (!c) return;
    memset(c, 0, sizeof(*c));
}

int api_prompt_cache_match(ApiPromptCache* c, const uint32_t* toks, int n, int* out_slot) {
    if (out_slot) *out_slot = -1;
    if (!c || !toks || n <= 0) return 0;
    int best_lcp = 0;
    int best_slot = -1;
    for (int s = 0; s < API_PROMPT_CACHE_SLOTS; s++) {
        int m = c->slots[s].len < n ? c->slots[s].len : n;
        int lcp = 0;
        while (lcp < m && c->slots[s].tokens[lcp] == toks[lcp]) lcp++;
        if (lcp > best_lcp) {
            best_lcp = lcp;
            best_slot = s;
        }
    }
    if (best_slot >= 0) {
        c->slots[best_slot].last_use = ++c->clock;
        if (out_slot) *out_slot = best_slot;
    }
    return best_lcp;
}

void api_prompt_cache_store(ApiPromptCache* c, const uint32_t* toks, int n) {
    if (!c || !toks || n <= 0) return;
    int cap = n > API_PROMPT_CACHE_MAX_TOKS ? API_PROMPT_CACHE_MAX_TOKS : n;

    // Update existing slot with longest matching prefix, or replace LRU slot.
    int target = -1;
    int best_lcp = -1;
    for (int s = 0; s < API_PROMPT_CACHE_SLOTS; s++) {
        if (c->slots[s].len == 0) {
            target = s;
            break;
        }
        int m = c->slots[s].len < cap ? c->slots[s].len : cap;
        int lcp = 0;
        while (lcp < m && c->slots[s].tokens[lcp] == toks[lcp]) lcp++;
        if (lcp > best_lcp && lcp > 0) {
            best_lcp = lcp;
            target = s;
        }
    }
    if (target < 0) {
        target = 0;
        for (int s = 1; s < API_PROMPT_CACHE_SLOTS; s++) {
            if (c->slots[s].last_use < c->slots[target].last_use) target = s;
        }
    }
    memcpy(c->slots[target].tokens, toks, (size_t)cap * sizeof(uint32_t));
    c->slots[target].len = cap;
    c->slots[target].last_use = ++c->clock;
}
