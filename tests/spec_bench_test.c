// Build: zig cc -std=c99 -I chat tests/spec_bench_test.c chat/spec_bench.c -o build/spec_bench_test
#include "spec_bench.h"
#include <stdio.h>
#include <string.h>
static int checks, fails;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("failed line %d\n", __LINE__); } } while (0)
int main(void) {
    const char* good[] = {"normal", "fixed\n", " \tadaptive\r\n", "adaptive_untraced", "lora_spec_fixed\r\n", "fixed_legacy\n", "fixed_probe\n", "normal_legacy\n", "fixed_157\n", "fixed_serial\n", "normal_tuned\n", "fixed_tuned\n", "normal_prev\n", "fixed_prev\n"};
    for (size_t i=0;i<sizeof(good)/sizeof(*good);i++) {
        SpecBenchMode mode=SPEC_BENCH_CONFIGURED;
        CHECK(!spec_bench_parse_mode(good[i],strlen(good[i]),&mode));
        CHECK(mode==(SpecBenchMode)i);
    }
    SpecBenchMode lora_mode=SPEC_BENCH_CONFIGURED;
    CHECK(!spec_bench_parse_mode("lora_spec_fixed",15,&lora_mode) && lora_mode==SPEC_BENCH_LORA_SPEC_FIXED);
    const char* bad[] = {"", " \r\n", "Normal", "fixed normal", "adaptive junk", "fixed\v", "configured"};
    for (int i=0;i<7;i++) {
        SpecBenchMode mode=SPEC_BENCH_CONFIGURED;
        CHECK(spec_bench_parse_mode(bad[i],strlen(bad[i]),&mode));
        CHECK(mode==SPEC_BENCH_CONFIGURED);
    }
    SpecBenchMode mode=SPEC_BENCH_FIXED;
    CHECK(spec_bench_parse_mode("normal\0junk",11,&mode));
    CHECK(mode==SPEC_BENCH_FIXED);
    CHECK(spec_bench_parse_mode(NULL,1,&mode));
    CHECK(spec_bench_parse_mode("fixed",5,NULL));
    char oversized[33]; memset(oversized,' ',sizeof(oversized));
    CHECK(spec_bench_parse_mode(oversized,sizeof(oversized),&mode));
    printf("%d checks, %d failed\n",checks,fails);
    return fails!=0;
}
