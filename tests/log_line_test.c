// gcc -std=c99 -Wall -Wextra -I chat tests/log_line_test.c chat/log_line.c -o build/log_line_test
#include "log_line.h"
#include <stdio.h>
#include <string.h>
static int checks, fails;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
static int format(LogLine* l, const char* fmt, ...) {
    va_list ap; va_start(ap,fmt); int rc=log_line_format(l,12.5,fmt,ap); va_end(ap); return rc;
}
int main(void) {
    LogLine a,b;
    CHECK(!format(&a,"value %d",7));
    CHECK(!strcmp(a.text,"[garlic   12.500] value 7\n"));
    CHECK(a.text==a.small && a.length==strlen(a.text));
    CHECK(!format(&b,"other"));
    CHECK(strstr(a.text,"value 7") && !strstr(a.text,"other"));
    log_line_release(&a); log_line_release(&b);
    CHECK(a.text==NULL && a.length==0);
    static char payload[10001]; memset(payload,'x',sizeof(payload)-1);
    CHECK(!format(&a,"{\"payload\":\"%s\"}\n",payload));
    CHECK(a.text!=a.small && a.length==strlen(a.text));
    CHECK(strstr(a.text,payload)!=NULL);
    CHECK(a.text[a.length-2]=='}' && a.text[a.length-1]=='\n');
    CHECK(!memchr(a.text,0,a.length));
    CHECK(!format(&b,"short"));
    CHECK(strstr(a.text,payload)!=NULL); // another instance never overwrites this telemetry record
    log_line_release(&a); log_line_release(&b);
    CHECK(!format(&a,"trim\r\n\n")); CHECK(!strcmp(a.text,"[garlic   12.500] trim\n"));
    log_line_release(&a);
    CHECK(!format(&a,"%70000s","x"));
    CHECK(a.text==a.small && a.length<sizeof(a.small));
    CHECK(strstr(a.text,"...[truncated]\n")!=NULL && a.length==strlen(a.text));
    log_line_release(&a);
    printf("%d checks, %d failed\n",checks,fails); return fails!=0;
}
