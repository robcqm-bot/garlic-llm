// read-only host harness for comparing the shipped tokenizer with an independent implementation.
#include "tokenizer.h"
#include <stdio.h>
#include <stdlib.h>

static unsigned char* read_file(const char* path,size_t cap,size_t* length) {
    FILE* f=fopen(path,"rb");
    if(!f)return NULL;
    if(fseek(f,0,SEEK_END)){fclose(f);return NULL;}
    long n=ftell(f);
    if(n<0 || (size_t)n>cap || fseek(f,0,SEEK_SET)){fclose(f);return NULL;}
    unsigned char* p=calloc((size_t)n+1,1);
    if(!p || fread(p,1,(size_t)n,f)!=(size_t)n){free(p);fclose(f);return NULL;}
    fclose(f);*length=(size_t)n;return p;
}
int main(int argc,char** argv) {
    if(argc!=3)return 2;
    size_t nb=0,nt=0;
    unsigned char* blob=read_file(argv[1],32u<<20,&nb);
    unsigned char* text=read_file(argv[2],15000,&nt);
    Tokenizer tok={0};
    if(!blob || !text || tok_load(&tok,blob,nb)){free(blob);free(text);return 3;}
    uint32_t ids[16384];int n=tok_encode(&tok,(const char*)text,ids,16384);
    for(int i=0;i<n;i++)printf("%s%u",i?",":"",ids[i]);
    puts("");tok_free(&tok);free(blob);free(text);return n==16384?4:0;
}
