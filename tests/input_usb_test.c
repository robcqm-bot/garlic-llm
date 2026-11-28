// Execute the real console adapter with host file/module/device doubles.
#define open mock_marker_open
#define close mock_marker_close
#include "../chat/input_usb.c"
#include <stdio.h>
int ui_lang=LANG_ES;
static int module_mode;
static int marker_errno=ENOENT,opens,closes,reads,checks,fails;
#define CHECK(x) do {checks++;if(!(x)){fails++;printf("FAIL line %d\n",__LINE__);}}while(0)
int mock_marker_open(const char* path,int flags,...) {(void)path;(void)flags;if(!marker_errno)return 99;errno=marker_errno;return -1;}
int mock_marker_close(int fd){(void)fd;return 0;}
int sceKernelDlsym(int a,const char*b,void**c){if(module_mode==1&&a==41&&!strcmp(b,"sceKeyboardInit")){*c=(void*)1;return 0;}return -1;}
int sceKernelLoadStartModule(const char*a,int b,void*c,int d,void*e,void*f){(void)a;(void)b;(void)c;(void)d;(void)e;(void)f;return -1;}
int sceKernelGetModuleList(OrbisKernelModule*a,size_t b,size_t*c){if(b!=256)return -1;*c=module_mode==2?257:module_mode==1?2:0;if(module_mode==1){a[0]=40;a[1]=41;}return module_mode==3?-1:0;}
int sceSysmoduleLoadModule(int a){(void)a;return -1;}
void say(const char*fmt,...){(void)fmt;}
static int device_open(int32_t a,int32_t b,int32_t c,void*d){(void)a;(void)b;(void)c;(void)d;return ++opens;}
static int device_close(int32_t h){(void)h;closes++;return 0;}
static uint32_t mock_mods;
static int mock_nkeys,mock_key_rc,mock_mouse_rc;
static uint16_t mock_keys[INPUT_KEYS];
static uint32_t mock_mouse_buttons;
static int key_read(int32_t h,OrbisKeyboardData*d){
 (void)h;reads++;if(mock_key_rc<0)return mock_key_rc;
 d->nkeys=mock_nkeys;d->mods=mock_mods;
 for(int i=0;i<mock_nkeys&&i<INPUT_KEYS;i++)d->keycodes[i]=mock_keys[i];
 return 0;
}
static int mouse_read(int32_t h,NativeMouse*d,int32_t n){
 (void)h;reads++;if(mock_mouse_rc<0)return mock_mouse_rc;
 if(n>0&&mock_mouse_buttons){memset(&d[0],0,sizeof(d[0]));d[0].connected=1;d[0].buttons=mock_mouse_buttons;return 1;}
 return 0;
}
int main(void){
 module_mode=1;CHECK(loaded_module("sceKeyboardInit")==41);CHECK(loaded_module("sceMouseInit")==-1);
 module_mode=2;CHECK(loaded_module("sceKeyboardInit")==-1);
 module_mode=3;CHECK(loaded_module("sceKeyboardInit")==-1);module_mode=0;

 memset(&usb,0,sizeof(usb));usb.keyboard=usb.mouse=-1;usb.user=77;input_map_init(&usb.map,1920,1080);
 usb.key_open=usb.mouse_open=device_open;usb.key_close=usb.mouse_close=device_close;usb.key_read=key_read;usb.mouse_read=mouse_read;
 InputFrame frame;input_usb_poll(&frame,0,1920,1080);CHECK(opens==2&&reads==2&&!input_usb_ps_held());
 usb.map.held[4]=1;usb.map.held[59]=1;usb.map.mouse_buttons=1;usb.map.mouse_present=1;
 marker_errno=0;input_usb_poll(&frame,1,1920,1080);
 CHECK(closes==2&&reads==2&&opens==2);CHECK(usb.keyboard==-1&&usb.mouse==-1);CHECK(!input_usb_buttons(0));
 CHECK(!usb.map.held[4]&&!usb.map.mouse_buttons&&!frame.mouse_present&&!frame.n&&!input_usb_ps_held());
 marker_errno=EACCES;input_usb_poll(&frame,2,1920,1080);CHECK(opens==2&&reads==2);
 marker_errno=EIO;input_usb_poll(&frame,3,1920,1080);CHECK(opens==2&&reads==2);
 marker_errno=ENOENT;input_usb_poll(&frame,4,1920,1080);CHECK(opens==4&&reads==4);

 // Middle wheel click via mouse_read mock triggers PS hold & edge
 mock_mouse_buttons=4u;input_usb_poll(&frame,5,1920,1080);
 CHECK(frame.middle_pressed&&input_usb_ps_held()&&!input_usb_windows_held());
 mock_mouse_buttons=0u;mock_mouse_rc=-1;input_usb_poll(&frame,6,1920,1080);
 CHECK(usb.mouse==-1&&!input_usb_ps_held());
 mock_mouse_rc=0;

 // Win/Super and Pause/Break via key_read mock, then bridge takeover clears all
 mock_mods=8u;input_usb_poll(&frame,7,1920,1080);
 CHECK(input_usb_windows_held()&&input_usb_ps_held());
 mock_mods=0u;mock_nkeys=1;mock_keys[0]=72;input_usb_poll(&frame,8,1920,1080);
 CHECK(!input_usb_windows_held()&&input_usb_ps_held());
 marker_errno=0;input_usb_poll(&frame,9,1920,1080);
 CHECK(!input_usb_ps_held()&&!input_usb_windows_held());
 marker_errno=ENOENT;mock_nkeys=0;mock_mods=0;
 input_usb_poll(&frame,10,1920,1080);
 input_usb_close();CHECK(closes>=6);
 printf("%d checks, %d failed\n",checks,fails);return fails!=0;
}
