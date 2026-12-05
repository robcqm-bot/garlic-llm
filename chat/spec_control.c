#include "spec_control.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

int sc_valid(const SpecConfig* c) {
    return c && c->k_min >= 1 && c->k_min <= c->k_start && c->k_start <= c->k_max &&
        c->k_max <= SC_KMAX && c->window >= 2 && c->window <= SC_WINDOW &&
        c->dwell >= c->window && c->dwell <= 1000000 &&
        (c->warmup == 0 || (c->warmup >= 2 && c->warmup <= SC_WINDOW)) &&
        isfinite(c->low) && isfinite(c->high) && c->low >= 0 && c->low < c->high && c->high <= 1 &&
        isfinite(c->improve) && c->improve > 0 && c->improve < 1 &&
        isfinite(c->worsen) && c->worsen > 0 && c->worsen < 1 &&
        isfinite(c->draft_ratio) && c->draft_ratio > 0 && c->draft_ratio <= 100;
}

int sc_parse(SpecConfig* out, const char* text, size_t len) {
    static const char* keys[] = {"k_min", "k_start", "k_max", "window", "dwell", "warmup",
                                "low", "high", "improve", "worsen", "draft_ratio"};
    SpecConfig c = {0};
    double v[11] = {0};
    unsigned seen = 0;
    if (!out || !text || !len || len > 4096 || memchr(text, 0, len)) return -1;
    size_t at = 0;
    while (at < len) {
        size_t start = at;
        while (at < len && text[at] != '\n') at++;
        size_t n = at - start;
        if (at < len) at++;
        if (n && text[start + n - 1] == '\r') n--;
        if (n >= 128) return -1;
        char line[128];
        memcpy(line, text + start, n); line[n] = 0;
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#') continue;
        char* eq = strchr(p, '=');
        if (!eq) return -1;
        *eq = 0;
        char* tail = eq;
        while (tail > p && (tail[-1] == ' ' || tail[-1] == '\t')) *--tail = 0;
        int i;
        for (i = 0; i < 11 && strcmp(keys[i], p); i++) {}
        if (i == 11 || (seen & (1u << i))) return -1;
        char* q = eq + 1;
        while (*q == ' ' || *q == '\t') q++;
        // decimal syntax only: strtod also accepts hex, INF and locale-specific extras.
        char* end;
        if (i < 6) {
            if (*q < '0' || *q > '9') return -1;
            for (end = q; *end >= '0' && *end <= '9'; end++) {}
        } else {
            end = q;
            int digits = 0;
            while (*end >= '0' && *end <= '9') end++, digits++;
            if (*end == '.') {
                end++;
                while (*end >= '0' && *end <= '9') end++, digits++;
            }
            if (!digits) return -1;
        }
        char* numeric_end = end;
        while (*end == ' ' || *end == '\t') end++;
        if (*end) return -1;
        *numeric_end = 0;
        v[i] = strtod(q, NULL);
        if (!isfinite(v[i]) || v[i] > 1000000) return -1;
        seen |= 1u << i;
    }
    if (seen != 2047u) return -1;
    c.k_min = (int)v[0]; c.k_start = (int)v[1]; c.k_max = (int)v[2];
    c.window = (int)v[3]; c.dwell = (int)v[4]; c.warmup = (int)v[5];
    c.low = v[6]; c.high = v[7]; c.improve = v[8]; c.worsen = v[9]; c.draft_ratio = v[10];
    if (!sc_valid(&c)) return -1;
    *out = c;
    return 0;
}

int sc_init(SpecControl* s, const SpecConfig* c) {
    if (!s || !sc_valid(c)) return -1;
    memset(s, 0, sizeof(*s)); s->cfg = *c; s->k = c->k_start;
    return 0;
}
void sc_normal(SpecControl* s, double seconds) {
    if (s->warm_n >= s->cfg.warmup || !isfinite(seconds) || seconds <= 0 || seconds > 3600) return;
    s->warm_cost += seconds;
    if (!s->trace_disabled) s->warm_seq[s->warm_n] = seconds;
    if (++s->warm_n == s->cfg.warmup) s->normal = s->warm_cost / s->warm_n;
}
static void window_clear(SpecControl* s) { s->n = s->at = s->age = 0; }

static int decision(SpecControl* s, SpecDecision* d, SpecReason reason) {
    if (s->trace_disabled) return s->k;
    d->sequence = ++s->trace_total;
    d->reason = reason;
    d->k_after = s->k;
    s->trace[(d->sequence - 1) % SC_TRACE_MAX] = *d;
    return s->k;
}

void sc_trace_copy(const SpecControl* s, SpecTrace* out) {
    memset(out, 0, sizeof(*out));
    out->config = s->cfg;
    out->warm_n = s->warm_n;
    out->final_k = s->k;
    out->normal = s->normal;
    out->total = s->trace_total;
    out->n = s->trace_total < SC_TRACE_MAX ? (uint32_t)s->trace_total : SC_TRACE_MAX;
    memcpy(out->warm, s->warm_seq, (size_t)s->warm_n * sizeof(double));
    uint64_t first = s->trace_total - out->n;
    for (uint32_t i = 0; i < out->n; i++) out->decisions[i] = s->trace[(first + i) % SC_TRACE_MAX];
}

int sc_observe(SpecControl* s, const SpecObservation* o) {
    if (!s->k || o->truncated || o->requested != s->k || o->proposed < 0 || o->proposed > s->k ||
        o->accepted < 0 || o->accepted > o->proposed || !isfinite(o->draft) || !isfinite(o->verify) ||
        o->draft < 0 || o->verify <= 0 || o->draft > 3600 || o->verify > 3600) return s->k;
    s->samples[s->at] = (SpecSample){o->draft, o->verify, (uint32_t)o->accepted + 1,
                                   (uint32_t)o->proposed, (uint32_t)o->accepted};
    s->at = (s->at + 1) % s->cfg.window;
    if (s->n < s->cfg.window) s->n++;
    if (s->age < s->cfg.dwell) s->age++;
    if (s->cooldown > 0) s->cooldown--;
    if (s->n < s->cfg.window || s->age < s->cfg.dwell) return s->k;
    double draft = 0, verify = 0;
    uint32_t tokens = 0, proposed = 0, accepted = 0;
    for (int i = 0; i < s->n; i++) {
        draft += s->samples[i].draft; verify += s->samples[i].verify; tokens += s->samples[i].tokens;
        proposed += s->samples[i].proposed; accepted += s->samples[i].accepted;
    }
    double per_token = (draft + verify) / tokens;
    double a = proposed ? (double)accepted / proposed : 0;
    SpecDecision d = {0};
    d.k_before = s->k;
    d.candidate = s->candidate;
    d.window_samples = (uint32_t)s->n;
    d.age = (uint32_t)s->age;
    d.tokens = tokens; d.proposed = proposed; d.accepted = accepted;
    d.draft = draft; d.verify = verify; d.per_token = per_token;
    d.normal = s->normal; d.reference = s->reference;
    // a high acceptance rate cannot justify staying slower than the local normal reference.
    if (s->normal > 0 && per_token > s->normal * (1 + s->cfg.worsen)) {
        s->candidate = 0;
        s->reference = 0;
        if (s->k > s->cfg.k_min) { s->k--; s->down++; window_clear(s); }
        else { s->k = 0; s->fallback++; }
        return decision(s, &d, s->k ? SC_ECON_DOWN : SC_ECON_FALLBACK);
    }
    if (s->candidate) {
        s->candidate = 0;
        if (per_token > s->reference * (1 - s->cfg.improve)) {
            if (s->revert_streak < 3) s->revert_streak++;
            s->cooldown = s->cfg.dwell << s->revert_streak;
            s->k--; s->revert++; window_clear(s); return decision(s, &d, SC_REVERT);
        }
        s->revert_streak = 0;
        s->cooldown = 0;
        s->reference = per_token;
        window_clear(s); return decision(s, &d, SC_TRIAL_ACCEPT);
    }
    if (a < s->cfg.low || (s->reference > 0 && per_token > s->reference * (1 + s->cfg.worsen))) {
        if (s->k > s->cfg.k_min) { s->k--; s->down++; }
        s->revert_streak = 0;
        s->cooldown = 0;
        SpecReason reason = a < s->cfg.low ?
            (s->k < d.k_before ? SC_ACCEPT_DOWN : SC_ACCEPT_FLOOR) :
            (s->k < d.k_before ? SC_COST_DOWN : SC_COST_FLOOR);
        s->reference = 0; window_clear(s); return decision(s, &d, reason);
    }
    s->reference = per_token;
    if (s->cooldown == 0 && a > s->cfg.high && s->k < s->cfg.k_max && draft <= verify * s->cfg.draft_ratio) {
        s->k++; s->up++; s->candidate = 1;
    }
    window_clear(s);
    return decision(s, &d, s->k > d.k_before ? SC_TRIAL_UP : SC_HOLD);
}
