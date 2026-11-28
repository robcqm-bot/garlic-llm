#include <stdio.h>
#include <string.h>
#include "lora_profile.h"
static int checks,failed;
#define CHECK(c) do { checks++; if(!(c)) { failed++;printf("FAIL %d\n",__LINE__); } } while(0)
int main(void) {
    uint32_t bytes;
    CHECK(!lora_profile_parse(NULL,0,16,&bytes) && bytes==16u<<20);
    CHECK(!lora_profile_parse(NULL,0,64,&bytes) && bytes==64u<<20);
    const char* good[]={"0","16","32","64"," 16\r\n"};
    const unsigned want[]={0,16,32,64,16};
    for(unsigned i=0;i<5;i++) CHECK(!lora_profile_parse(good[i],strlen(good[i]),16,&bytes) && bytes==want[i]<<20);
    const char* bad[]={""," ","1","15","17","65","-16","+16","1.6","16x","016","99999999999999999999999999999999999"};
    for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++) {
        bytes=123;CHECK(lora_profile_parse(bad[i],strlen(bad[i]),16,&bytes)==-1 && bytes==0);
    }
    CHECK(lora_profile_parse("16\0x",4,16,&bytes)==-1 && bytes==0);
    CHECK(lora_profile_parse(NULL,1,16,&bytes)==-1 && bytes==0);
    CHECK(lora_profile_parse(NULL,0,17,&bytes)==-1 && bytes==0);
    printf("%d checks, %d failed\n",checks,failed);return !!failed;
}
