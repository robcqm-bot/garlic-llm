// zig cc -std=c99 -Wall -Wextra -I chat tests/input_map_test.c chat/input_map.c -o build/input_map_test
#include "input_map.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
static int checks,fails;
#define CHECK(x) do {checks++;if(!(x)){fails++;printf("FAIL line %d: %s\n",__LINE__,#x);}} while(0)
int main(void) {
    char out[5];
    CHECK(input_key_text(4,0,0,out)==1 && !strcmp(out,"a"));
    CHECK(input_key_text(29,2,0,out)==1 && !strcmp(out,"Z"));
    CHECK(input_key_text(4,0,2,out)==1 && !strcmp(out,"A"));
    CHECK(input_key_text(4,32,2,out)==1 && !strcmp(out,"a"));
    CHECK(input_key_text(30,0,0,out)==1 && !strcmp(out,"1"));
    CHECK(input_key_text(39,2,0,out)==1 && !strcmp(out,")"));
    CHECK(input_key_text(51,2,0,out)==1 && !strcmp(out,":"));
    CHECK(input_key_text(56,0,0,out)==1 && !strcmp(out,"/"));
    CHECK(input_key_text(4,1,0,out)==0 && !out[0]);
    CHECK(input_key_text(4,64,0,out)==0 && !out[0]);
    CHECK(input_key_text(4,128,0,out)==0 && !out[0]);
    CHECK(input_key_text(89,0,1,out)==1 && !strcmp(out,"1"));
    CHECK(input_key_text(89,0,0,out)==0);
    CHECK(input_key_action(40)==INPUT_ENTER && input_key_action(88)==INPUT_ENTER);
    CHECK(input_key_action(41)==INPUT_ESCAPE && input_key_action(42)==INPUT_BACKSPACE);
    CHECK(input_key_action(79)==INPUT_RIGHT && input_key_action(82)==INPUT_UP);
    CHECK(input_utf8(0xf1,out)==2 && !strcmp(out,"\xc3\xb1"));
    CHECK(input_utf8(0x1f600,out)==4 && !strcmp(out,"\xf0\x9f\x98\x80"));
    CHECK(!input_utf8(0xd800,out) && !input_utf8(0x110000,out) && !input_utf8(0,out));
    InputMap s;InputFrame f;
    input_map_init(&s,1920,1080);input_frame_begin(&s,&f);
    CHECK(f.x==960 && f.y==540 && !f.mouse_present);
    uint16_t keys[]={4,4,5,225};
    CHECK(!input_map_keys(&s,&f,keys,4,2,0,1) && f.n==2);
    CHECK(f.keys[0].key==4 && f.keys[1].key==5 && f.keys[0].mods==2);
    input_frame_begin(&s,&f);input_map_keys(&s,&f,keys,4,0,0,1.39);
    CHECK(f.n==0);
    input_map_keys(&s,&f,keys,4,0,0,1.4);CHECK(f.n==1 && f.keys[0].key==5);
    input_frame_begin(&s,&f);input_map_keys(&s,&f,NULL,0,0,0,1.5);CHECK(f.n==0 && !s.repeat);
    keys[0]=40;input_map_keys(&s,&f,keys,1,0,0,2);CHECK(f.n==1);
    input_frame_begin(&s,&f);input_map_keys(&s,&f,keys,1,0,0,3);CHECK(f.n==0);
    CHECK(input_map_keys(&s,&f,keys,33,0,0,4)<0 && !s.held[40]);
    CHECK(input_map_keys(&s,&f,keys,1,0,0,NAN)<0);
    input_frame_begin(&s,&f);input_map_mouse(&s,&f,1,1,5,-6,1,1920,1080);
    CHECK(f.x==965 && f.y==534 && f.left_pressed && !f.right_pressed && f.wheel==1);
    input_frame_begin(&s,&f);input_map_mouse(&s,&f,1,1,0,0,0,1920,1080);CHECK(!f.left_pressed);
    input_map_mouse(&s,&f,1,2,INT_MAX,INT_MIN,INT_MAX,1920,1080);
    CHECK(f.x==1919 && f.y==0 && f.right_pressed && f.wheel==32);
    input_map_mouse(&s,&f,1,0,INT_MIN,INT_MAX,INT_MIN,1920,1080);
    CHECK(f.x==0 && f.y==1079 && f.wheel== -32);
    input_map_mouse(&s,&f,0,0,0,0,0,1920,1080);CHECK(!s.mouse_present && !s.mouse_buttons);
    input_frame_begin(&s,&f);input_map_mouse(&s,&f,1,1,0,0,0,0,0);
    CHECK(f.x==0 && f.y==0 && f.left_pressed);
    for(unsigned key=0;key<256;key++) {input_key_text(key,0,0,out);CHECK(strlen(out)<=4);}
    input_map_init(&s,1920,1080);input_frame_begin(&s,&f);
    keys[0]=59;input_map_keys(&s,&f,keys,1,0,0,10);
    CHECK(input_pad_buttons(&s,0)==INPUT_PAD_SQUARE);
    input_frame_begin(&s,&f);input_map_keys(&s,&f,keys,1,0,0,10.1);
    CHECK(f.n==0 && input_pad_buttons(&s,0)==INPUT_PAD_SQUARE); // held dictation survives frames without edges
    input_map_keys(&s,&f,NULL,0,0,0,10.2);CHECK(input_pad_buttons(&s,0)==0);
    keys[0]=40;input_map_keys(&s,&f,keys,1,0,0,11);
    CHECK(input_pad_buttons(&s,0)==INPUT_PAD_CROSS);CHECK(input_pad_buttons(&s,1)==INPUT_PAD_R2);
    keys[0]=42;input_map_keys(&s,&f,keys,1,0,0,12);
    CHECK(input_pad_buttons(&s,0)==0);CHECK(input_pad_buttons(&s,1)==INPUT_PAD_SQUARE);
    keys[0]=61;keys[1]=68;input_map_keys(&s,&f,keys,2,0,0,13);
    CHECK(input_pad_buttons(&s,0)==(INPUT_PAD_OPTIONS|INPUT_PAD_HELP));
    CHECK(input_map_keys(&s,&f,keys,33,0,0,14)<0 && input_pad_buttons(&s,0)==0);

    uint32_t accent=0;
    CHECK(input_key_text_mx(51,0,0,&accent,out)==2 && !strcmp(out,"\xc3\xb1"));
    CHECK(input_key_text_mx(51,2,0,&accent,out)==2 && !strcmp(out,"\xc3\x91"));
    CHECK(input_key_text_mx(20,64,0,&accent,out)==1 && !strcmp(out,"@"));
    CHECK(input_key_text_mx(47,0,0,&accent,out)==0);
    CHECK(input_key_text_mx(4,0,0,&accent,out)==2 && !strcmp(out,"\xc3\xa1"));
    CHECK(input_key_text_mx(47,2,0,&accent,out)==0);
    CHECK(input_key_text_mx(24,0,0,&accent,out)==2 && !strcmp(out,"\xc3\xbc"));

    // Middle mouse wheel click + Win/Super + Pause/Break PS-button trigger coverage
    CHECK(!input_ps_button_held(NULL));
    input_map_init(&s,1920,1080); input_frame_begin(&s,&f);
    input_map_mouse(&s,&f,1,4u,0,0,-3,1920,1080);
    CHECK(f.middle_pressed && !f.left_pressed && !f.right_pressed && f.wheel==-3 && input_ps_button_held(&s));
    input_frame_begin(&s,&f); input_map_mouse(&s,&f,1,4u,1,1,2,1920,1080);
    CHECK(!f.middle_pressed && f.wheel==2 && input_ps_button_held(&s)); // held middle does not re-edge
    input_frame_begin(&s,&f); input_map_mouse(&s,&f,1,0u,0,0,0,1920,1080);
    CHECK(!f.middle_pressed && !input_ps_button_held(&s));
    input_frame_begin(&s,&f); input_map_mouse(&s,&f,1,4u,0,0,0,1920,1080);
    CHECK(f.middle_pressed && input_ps_button_held(&s));
    input_frame_begin(&s,&f); input_map_mouse(&s,&f,0,0u,0,0,0,1920,1080);
    CHECK(!f.middle_pressed && !s.mouse_buttons && !input_ps_button_held(&s));

    input_frame_begin(&s,&f); input_map_keys(&s,&f,NULL,0,8u,0,20.0);
    CHECK(input_ps_button_held(&s)); // Left Win
    input_frame_begin(&s,&f); input_map_keys(&s,&f,NULL,0,128u,0,20.1);
    CHECK(input_ps_button_held(&s)); // Right Win
    keys[0]=72;
    input_frame_begin(&s,&f); input_map_keys(&s,&f,keys,1,0u,0,20.2);
    CHECK(input_ps_button_held(&s)); // Pause/Break HID 72
    CHECK(input_map_keys(&s,&f,keys,33,8u,0,20.3)<0 && !input_ps_button_held(&s)); // invalid clears

    printf("%d checks, %d failed\n",checks,fails);return fails!=0;
}
