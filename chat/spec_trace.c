#include "spec_trace.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static void number(Sb* out, double v) {
    char text[64];
    if (!isfinite(v)) { sb_str(out, "null"); return; }
    int n = snprintf(text, sizeof(text), "%.17g", v);
    sb_add(out, text, (size_t)n);
}
static void integer(Sb* out, const char* key, long long v) {
    sb_str(out, key); sb_int(out, v);
}
static void real(Sb* out, const char* key, double v) {
    sb_str(out, key); number(out, v);
}
int spec_trace_json(Sb* out, const char* request_id, const SpecTrace* t) {
    static const char* reasons[] = {"hold", "economic_down", "economic_fallback", "trial_revert",
        "trial_accept", "acceptance_down", "cost_down", "trial_up", "acceptance_floor", "cost_floor"};
    if (!out || !request_id || !t || t->n > SC_TRACE_MAX || t->warm_n < 0 || t->warm_n > SC_WINDOW) return -1;
    size_t id_length = 0;
    while (id_length < 32 && request_id[id_length]) id_length++;
    if (id_length == 32) return -1;
    sb_str(out, "{\"type\":\"spec_policy\",\"schema_version\":1,\"request_id\":");
    sb_json_str(out, request_id, id_length);
    integer(out, ",\"final_k\":", t->final_k);
    integer(out, ",\"decisions_total\":", (long long)t->total);
    integer(out, ",\"decisions_dropped\":", t->total > t->n ? (long long)(t->total - t->n) : 0);
    real(out, ",\"normal_seconds\":", t->normal);
    sb_str(out, ",\"config\":{");
    const SpecConfig* c = &t->config;
    integer(out, "\"k_min\":", c->k_min); integer(out, ",\"k_start\":", c->k_start);
    integer(out, ",\"k_max\":", c->k_max); integer(out, ",\"window\":", c->window);
    integer(out, ",\"dwell\":", c->dwell); integer(out, ",\"warmup\":", c->warmup);
    real(out, ",\"low\":", c->low); real(out, ",\"high\":", c->high);
    real(out, ",\"improve\":", c->improve); real(out, ",\"worsen\":", c->worsen);
    real(out, ",\"draft_ratio\":", c->draft_ratio);
    sb_str(out, "},\"warmup_seconds\":[");
    for (int i=0; i<t->warm_n; i++) { if(i) sb_str(out, ","); number(out, t->warm[i]); }
    sb_str(out, "],\"decisions\":[");
    for (uint32_t i=0; i<t->n; i++) {
        const SpecDecision* d = &t->decisions[i];
        if(i) sb_str(out, ",");
        sb_str(out, "{"); integer(out, "\"sequence\":", (long long)d->sequence);
        sb_str(out, ",\"reason\":");
        const char* reason = (unsigned)d->reason < sizeof(reasons)/sizeof(*reasons) ? reasons[d->reason] : "unknown";
        sb_json_str(out, reason, strlen(reason));
        integer(out, ",\"k_before\":", d->k_before); integer(out, ",\"k_after\":", d->k_after);
        integer(out, ",\"candidate\":", d->candidate); integer(out, ",\"window_samples\":", d->window_samples);
        integer(out, ",\"age\":", d->age); integer(out, ",\"tokens\":", d->tokens);
        integer(out, ",\"proposed\":", d->proposed); integer(out, ",\"accepted\":", d->accepted);
        real(out, ",\"draft_seconds\":", d->draft); real(out, ",\"verify_seconds\":", d->verify);
        real(out, ",\"per_token_seconds\":", d->per_token); real(out, ",\"normal_seconds\":", d->normal);
        real(out, ",\"previous_cost_seconds\":", d->reference);
        sb_str(out, "}");
    }
    sb_str(out, "]}");
    return 0;
}
