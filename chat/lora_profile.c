#include "lora_profile.h"
static int space(unsigned char c) { return c==' ' || c=='\t' || c=='\r' || c=='\n'; }
int lora_profile_parse(const char* text,size_t n,uint32_t default_mib,uint32_t* bytes) {
    *bytes=0;
    uint32_t mib=default_mib;
    if(text) {
        if(!n || n>32) return -1;
        size_t i=0; while(i<n && space((unsigned char)text[i])) i++;
        size_t start=i; mib=0;
        while(i<n && text[i]>='0' && text[i]<='9') {
            if(mib>64) return -1;
            mib=mib*10+(unsigned)(text[i++]-'0');
        }
        if(i==start || i-start>2) return -1;
        while(i<n && space((unsigned char)text[i])) i++;
        if(i!=n) return -1;
    } else if(n) return -1;
    if(mib!=0 && mib!=16 && mib!=32 && mib!=64) return -1;
    *bytes=mib<<20;
    return 0;
}
