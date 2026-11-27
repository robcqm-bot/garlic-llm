#include "spec_bench.h"
#include <string.h>
static int space(unsigned char c) { return c==' ' || c=='\t' || c=='\r' || c=='\n'; }
int spec_bench_parse_mode(const char* text, size_t len, SpecBenchMode* mode) {
    static const char* names[] = {"normal", "fixed", "adaptive", "adaptive_untraced", "lora_spec_fixed", "fixed_legacy", "fixed_probe", "normal_legacy", "fixed_157", "fixed_serial", "normal_tuned", "fixed_tuned", "normal_prev", "fixed_prev"};
    if(!text || !mode || !len || len>32 || memchr(text,0,len)) return -1;
    while(len && space((unsigned char)*text)) text++,len--;
    while(len && space((unsigned char)text[len-1])) len--;
    for(size_t i=0;i<sizeof(names)/sizeof(*names);i++) if(strlen(names[i])==len && !memcmp(text,names[i],len)) {
        *mode=(SpecBenchMode)i; return 0;
    }
    return -1;
}
