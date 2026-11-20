// Render the real UI help with local assets; output is a PPM for visual review.
#include "../chat/ui.h"
#include <stdio.h>
#include <stdlib.h>
uint32_t* back;
void say(const char* format,...) {(void)format;}
uint8_t* read_all(const char* path,size_t* size) {
 FILE* f=fopen(path,"rb");if(!f)return NULL;
 if(fseek(f,0,SEEK_END)){fclose(f);return NULL;}long n=ftell(f);rewind(f);
 if(n<0){fclose(f);return NULL;}uint8_t* p=malloc((size_t)n);
 if(!p||fread(p,1,(size_t)n,f)!=(size_t)n){free(p);fclose(f);return NULL;}
 fclose(f);*size=(size_t)n;return p;
}
int main(int argc,char** argv) {
 if(argc!=5)return 2;
 back=calloc(SCREEN_W*SCREEN_H,sizeof(*back));if(!back||ui_init(argv[1]))return 1;
 ui_lang=atoi(argv[3]);draw_keyboard_controls(atoi(argv[4]));
 FILE* f=fopen(argv[2],"wb");if(!f)return 1;fprintf(f,"P6\n%d %d\n255\n",SCREEN_W,SCREEN_H);
 for(int i=0;i<SCREEN_W*SCREEN_H;i++){unsigned char pixel[3]={(unsigned char)(back[i]>>16),(unsigned char)(back[i]>>8),(unsigned char)back[i]};fwrite(pixel,1,3,f);}
 fclose(f);return 0;
}
