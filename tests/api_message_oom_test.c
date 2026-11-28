// Exercise real message decoding with allocation failures, including a partial multipart string.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int growths, fail_at;
static void* message_realloc(void* p, size_t n) {
    if (++growths == fail_at) return NULL;
    return realloc(p, n);
}
#define realloc message_realloc
#include "../chat/api_proto.c"
#undef realloc

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
int main(void) {
    const char* bodies[] = {
        "{\"messages\":[{\"role\":\"assistant\",\"content\":\"hola\"}]}",
        "{\"messages\":[{\"role\":\"assistant\",\"content\":[{\"text\":\"hola\"},{\"text\":\" mundo\"}]}]}",
    };
    for (int i=0; i<2; i++) {
        JNode pool[64]; ChatRequest cr; const char* err=NULL;
        CHECK(!api_chat_parse(bodies[i],strlen(bodies[i]),pool,64,&cr,&err));
        for (int stage=0; stage<=2; stage++) {
            Sb content; sb_init(&content); char role[16]="";
            growths=0; fail_at=stage;
            int result=api_message(pool,pool[cr.messages].first,role,sizeof(role),&content);
            fail_at=0;
            CHECK(result == (stage ? -1 : 0));
            CHECK(!!content.oom == !!stage);
            if (!stage) CHECK(!strcmp(content.p,i ? "hola mundo" : "hola") && !strcmp(role,"assistant"));
            sb_free(&content);
        }
    }
    // The first text part fits, the second needs another allocation.
    char body[800], text[301]; memset(text,'x',300); text[300]=0;
    snprintf(body,sizeof(body),"{\"messages\":[{\"role\":\"user\",\"content\":[{\"text\":\"hola\"},{\"text\":\"%s\"}]}]}",text);
    JNode pool[64]; ChatRequest cr; const char* err=NULL; char role[16]; Sb content;
    CHECK(!api_chat_parse(body,strlen(body),pool,64,&cr,&err));
    sb_init(&content); growths=0; fail_at=3;
    CHECK(api_message(pool,pool[cr.messages].first,role,sizeof(role),&content)==-1);
    CHECK(content.oom && content.n>0 && content.n<304);
    fail_at=0; sb_free(&content);
    printf("%d checks, %d failed\n",checks,failed);
    return !!failed;
}
