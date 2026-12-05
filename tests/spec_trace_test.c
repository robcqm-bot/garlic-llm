// Build: zig cc -std=c99 -I chat tests/spec_trace_test.c chat/spec_control.c chat/spec_trace.c chat/api_proto.c -o build/spec_trace_test
#include "spec_trace.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int checks, fails;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("failed %d: %s\n",__LINE__,#x); } } while(0)
static int block(SpecControl* s, int accepted, double draft, double verify) {
    SpecObservation o={s->k,s->k,accepted,0,draft,verify};
    sc_observe(s,&o); return sc_observe(s,&o);
}
int main(void) {
    SpecConfig config={1,2,3,2,2,2,0.3,0.8,0.05,0.1,1};
    SpecControl control;
    SpecTrace trace;
    CHECK(!sc_init(&control,&config));
    sc_normal(&control, NAN); sc_normal(&control,0); sc_normal(&control,1); sc_normal(&control,3);
    sc_normal(&control,100); // completed reference ignores later calls
    sc_trace_copy(&control,&trace);
    CHECK(trace.n==0 && trace.warm_n==2 && trace.normal==2);
    CHECK(trace.warm[0]==1 && trace.warm[1]==3);
    CHECK(block(&control,2,2,7)==1); // 18/6=3 > normal2*1.1
    CHECK(block(&control,1,2,7)==0); // 18/4=4.5 -> request-local fallback
    sc_trace_copy(&control,&trace);
    CHECK(trace.total==2 && trace.n==2 && trace.final_k==0);
    CHECK(trace.decisions[0].reason==SC_ECON_DOWN && trace.decisions[1].reason==SC_ECON_FALLBACK);
    CHECK(trace.decisions[0].k_before==2 && trace.decisions[0].k_after==1);
    CHECK(trace.decisions[0].draft==4 && trace.decisions[0].verify==14);
    CHECK(trace.decisions[0].tokens==6 && trace.decisions[0].proposed==4 && trace.decisions[0].accepted==4);
    CHECK(trace.decisions[0].per_token==3 && trace.decisions[0].normal==2);
    CHECK(trace.decisions[0].window_samples==2 && trace.decisions[0].age==2);
    CHECK(trace.decisions[1].sequence==2 && trace.decisions[1].k_after==0);
    SpecObservation invalid={0,0,0,1,1,1};
    sc_observe(&control,&invalid);
    CHECK(control.trace_total==2);
    CHECK(!sc_init(&control,&config));
    CHECK(block(&control,2,1,3)==3);
    CHECK(block(&control,3,2,6)==2);
    sc_trace_copy(&control,&trace);
    CHECK(trace.decisions[0].reason==SC_TRIAL_UP && trace.decisions[0].candidate==0);
    CHECK(trace.decisions[1].reason==SC_REVERT && trace.decisions[1].candidate==1);
    CHECK(fabs(trace.decisions[1].reference-4.0/3)<1e-12);
    // a revert starts a cooldown of dwell<<1 observations (P1-02 v2): the controller holds k until it ends, then tries up again
    CHECK(block(&control,2,1,3)==2);
    CHECK(block(&control,2,1,3)==3);
    CHECK(block(&control,3,1,3)==3);
    sc_trace_copy(&control,&trace);
    CHECK(trace.decisions[4].reason==SC_TRIAL_ACCEPT);
    // a bounded ring retains chronology and explicitly reports overwritten decisions
    config.k_min=config.k_start=config.k_max=2;
    CHECK(!sc_init(&control,&config));
    for(int i=0;i<SC_TRACE_MAX+7;i++) block(&control,1,1,3);
    sc_trace_copy(&control,&trace);
    CHECK(trace.n==SC_TRACE_MAX && trace.total==SC_TRACE_MAX+7);
    CHECK(trace.decisions[0].sequence==8 && trace.decisions[SC_TRACE_MAX-1].sequence==SC_TRACE_MAX+7);
    CHECK(trace.decisions[0].reason==SC_HOLD);
    Sb json; sb_init(&json);
    CHECK(!spec_trace_json(&json,"id\"\\\n",&trace) && !json.oom);
    CHECK(strstr(json.p,"\"decisions_dropped\":7")!=NULL);
    CHECK(strstr(json.p,"\"request_id\":\"id\\\"\\\\\\n\"")!=NULL);
    CHECK(json.n<60000); // leaves room for the logger's prefix/newline within its 64KiB cap
    JNode* pool=calloc(8192,sizeof(*pool));
    CHECK(pool && json_parse(json.p,json.n,pool,8192)>=0);
    free(pool); sb_free(&json);
    // Long round-trippable doubles at maximum occupancy still fit the bounded logger.
    trace.warm_n=SC_WINDOW;
    for(int i=0;i<SC_WINDOW;i++) trace.warm[i]=123.12345678901234;
    for(int i=0;i<SC_TRACE_MAX;i++) {
        trace.decisions[i].reason=SC_ECON_FALLBACK;
        trace.decisions[i].draft=trace.decisions[i].verify=trace.decisions[i].reference=
            trace.decisions[i].normal=trace.decisions[i].per_token=123.12345678901234;
    }
    sb_init(&json); CHECK(!spec_trace_json(&json,"chatcmpl-4294967295",&trace));
    CHECK(!json.oom && json.n<60000);
    sb_free(&json);
    trace.normal=NAN; trace.warm_n=1; trace.warm[0]=INFINITY;
    sb_init(&json); CHECK(!spec_trace_json(&json,"empty",&trace));
    CHECK(strstr(json.p,"\"normal_seconds\":null")!=NULL);
    CHECK(strstr(json.p,"\"warmup_seconds\":[null]")!=NULL);
    size_t before=json.n; trace.n=SC_TRACE_MAX+1;
    CHECK(spec_trace_json(&json,"bad",&trace)<0 && json.n==before);
    trace.n=0; trace.warm_n=-1;
    CHECK(spec_trace_json(&json,"bad",&trace)<0 && json.n==before);
    trace.warm_n=0;
    CHECK(spec_trace_json(&json,"12345678901234567890123456789012",&trace)<0 && json.n==before);
    sb_free(&json);
    // low acceptance at the floor is distinguished from a change of depth
    CHECK(!sc_init(&control,&config)); block(&control,0,1,3);
    sc_trace_copy(&control,&trace); CHECK(trace.decisions[0].reason==SC_ACCEPT_FLOOR);
    // rising cost without a normal reference is a separate reason
    CHECK(!sc_init(&control,&config)); block(&control,1,1,3); block(&control,1,1,9);
    sc_trace_copy(&control,&trace); CHECK(trace.decisions[1].reason==SC_COST_FLOOR);
    config.k_min=1;
    CHECK(!sc_init(&control,&config)); block(&control,0,1,3);
    sc_trace_copy(&control,&trace); CHECK(trace.decisions[0].reason==SC_ACCEPT_DOWN);
    CHECK(!sc_init(&control,&config)); block(&control,1,1,3); block(&control,1,1,9);
    sc_trace_copy(&control,&trace); CHECK(trace.decisions[1].reason==SC_COST_DOWN);
    printf("%d checks, %d failed\n",checks,fails);
    return fails!=0;
}
