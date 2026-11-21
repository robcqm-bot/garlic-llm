// The actual stage-pair integration must reject names before stat/read, without a console filesystem.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "lora.h"
static LoraRegistry lora_reg;
static int stats, reads, failed, checks;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAIL line %d: %s\n",__LINE__,#c); } } while (0)
static int test_stat(const char* path,struct stat* st) { (void)path; (void)st; stats++; return -1; }
static uint8_t* read_all(const char* path,size_t* n) { (void)path; (void)n; reads++; return NULL; }
static void lora_model_info(LoraModelInfo* m) { memset(m,0,sizeof(*m)); }
#define stat(path,st) test_stat(path,st)
#include "lora_files.inc"
#undef stat
int main(void) {
    const char* bad[]={NULL,"","../x","../../app0/x","/absolute","a/b","a\\b",".hidden","a..b","name space"};
    for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++) {
        stats=reads=0; lora_reg.error[0]=0;
        CHECK(lora_stage_pair(bad[i])==NULL);
        CHECK(stats==0 && reads==0);
        CHECK(strstr(lora_reg.error,"invalid")!=NULL);
    }
    stats=reads=0;
    CHECK(lora_stage_pair("valid-adapter_v1.2")==NULL);
    CHECK(stats==1 && reads==0);
    CHECK(strstr(lora_reg.error,"missing")!=NULL);
    printf("%d checks, %d failed\n",checks,failed);
    return !!failed;
}
