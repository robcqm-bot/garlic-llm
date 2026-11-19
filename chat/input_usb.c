#include "input_usb.h"
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h> // OpenOrbis Keyboard.h uses bool without including it
#include <stddef.h>
#include <string.h>
#include <unistd.h>
#include <orbis/Keyboard.h>
#include <orbis/libkernel.h>

// Mouse.h in OpenOrbis has untyped placeholders. Keep the independently checked ABI here.
// shadPS4 src/core/libraries/mouse/mouse.h: data40, OpenParam8, merged flag1.
typedef struct {
    uint64_t timestamp;
    uint8_t connected, padding[3];
    uint32_t buttons;
    int32_t x, y, wheel, tilt;
    uint8_t reserve[8];
} NativeMouse;
typedef struct { uint8_t flag, reserved[7]; } NativeMouseParam;
typedef char mouse_size_check[sizeof(NativeMouse)==40?1:-1];
typedef char mouse_buttons_check[offsetof(NativeMouse,buttons)==12?1:-1];
typedef char keyboard_size_check[sizeof(OrbisKeyboardData)==96?1:-1];
typedef char keyboard_keys_check[offsetof(OrbisKeyboardData,keycodes)==32?1:-1];
typedef int32_t (*Init)(void);
typedef int32_t (*Open)(int32_t,int32_t,int32_t,void*);
typedef int32_t (*Close)(int32_t);
typedef int32_t (*KeyRead)(int32_t,OrbisKeyboardData*);
typedef int32_t (*KeyChar)(int32_t,bool,int32_t,int32_t,int32_t,OrbisKeyboardKey2Char*);
typedef int32_t (*MouseRead)(int32_t,NativeMouse*,int32_t);
static struct {
    int user, keyboard, mouse;
    Open key_open, mouse_open;
    Close key_close, mouse_close;
    KeyRead key_read;
    KeyChar key_char;
    MouseRead mouse_read;
    double key_retry, mouse_retry, bridge_retry;
    int bridge_active, bridge_said;
    InputMap map;
} usb;
void say(const char* fmt,...);

// The opt-in USB-KBM bridge owns the HID boot interfaces while /data/usb_kbm.running
// exists; claiming them from here too would fight over the same devices (its docs
// forbid a double claim). Checked at most once a second, next to the open retries.
static int bridge_active(double seconds) {
    if(seconds >= usb.bridge_retry) {
        usb.bridge_retry = seconds + 1;
        int fd = open("/data/usb_kbm.running", O_RDONLY);
        int active = fd >= 0;
        if(active) close(fd);
        if(active != usb.bridge_active) {
            usb.bridge_active = active;
            usb.bridge_said = 0;
        }
    }
    if(usb.bridge_active && !usb.bridge_said) {
        usb.bridge_said = 1;
        say("native input: usb_kbm bridge owns the devices, native opens deferred");
    }
    return usb.bridge_active;
}

static int symbol(int module,const char* name,void* destination) {
    void* address=NULL;
    if(module<0 || sceKernelDlsym(module,name,&address) || !address) return -1;
    memcpy(destination,&address,sizeof(address));return 0;
}
void input_usb_init(int user_id) {
    memset(&usb,0,sizeof(usb));usb.user=user_id;usb.keyboard=usb.mouse=-1;
    input_map_init(&usb.map,1920,1080);
    int module=(int)sceKernelLoadStartModule("/system/common/lib/libSceKeyboard.sprx",0,NULL,0,NULL,NULL);
    Init init=NULL;
    if(!symbol(module,"sceKeyboardInit",&init) && !symbol(module,"sceKeyboardOpen",&usb.key_open) &&
       !symbol(module,"sceKeyboardClose",&usb.key_close) && !symbol(module,"sceKeyboardReadState",&usb.key_read) &&
       init()>=0) {
        symbol(module,"sceKeyboardGetKey2Char",&usb.key_char);
    } else {usb.key_open=NULL;usb.key_read=NULL;}
    module=(int)sceKernelLoadStartModule("/system/common/lib/libSceMouse.sprx",0,NULL,0,NULL,NULL);
    init=NULL;
    if(symbol(module,"sceMouseInit",&init) || symbol(module,"sceMouseOpen",&usb.mouse_open) ||
       symbol(module,"sceMouseClose",&usb.mouse_close) || symbol(module,"sceMouseRead",&usb.mouse_read) || init()<0) {
        usb.mouse_open=NULL;usb.mouse_read=NULL;
    }
    say("native input: keyboard %s, mouse %s (optional APIs; no USB interface claims)",
        usb.key_open?"available":"unavailable",usb.mouse_open?"available":"unavailable");
}
void input_usb_close(void) {
    if(usb.keyboard>=0 && usb.key_close) usb.key_close(usb.keyboard);
    if(usb.mouse>=0 && usb.mouse_close) usb.mouse_close(usb.mouse);
    usb.keyboard=usb.mouse=-1;
    memset(usb.map.held,0,sizeof(usb.map.held));usb.map.repeat=0;
    usb.map.mouse_buttons=0;usb.map.mouse_present=0;
}
void input_usb_poll(InputFrame* f,double seconds,int width,int height) {
    input_frame_begin(&usb.map,f);
    if(usb.keyboard<0 && usb.key_open && seconds>=usb.key_retry && !bridge_active(seconds)) {
        usb.key_retry=seconds+1;
        usb.keyboard=usb.key_open(usb.user,0,0,NULL);
        if(usb.keyboard>=0) say("native keyboard: opened %d",usb.keyboard);
    }
    if(usb.keyboard>=0 && usb.key_read) {
        OrbisKeyboardData data;
        memset(&data,0,sizeof(data));
        if(usb.key_read(usb.keyboard,&data)<0 || data.nkeys<0 || data.nkeys>INPUT_KEYS) {
            usb.key_close(usb.keyboard);usb.keyboard=-1;usb.key_retry=seconds+1;
            memset(usb.map.held,0,sizeof(usb.map.held));usb.map.repeat=0;
        } else input_map_keys(&usb.map,f,data.keycodes,(unsigned)data.nkeys,data.mods,data.locks,seconds);
    }
    if(usb.mouse<0 && usb.mouse_open && seconds>=usb.mouse_retry && !bridge_active(seconds)) {
        NativeMouseParam param={1,{0}};
        usb.mouse_retry=seconds+1;
        usb.mouse=usb.mouse_open(usb.user,0,0,&param);
        if(usb.mouse>=0) say("native mouse: opened %d",usb.mouse);
    }
    if(usb.mouse>=0 && usb.mouse_read) {
        NativeMouse samples[8];
        int n=usb.mouse_read(usb.mouse,samples,8);
        if(n<0 || n>8) {
            usb.mouse_close(usb.mouse);usb.mouse=-1;usb.mouse_retry=seconds+1;
            input_map_mouse(&usb.map,f,0,0,0,0,0,width,height);
        } else for(int i=0;i<n;i++) input_map_mouse(&usb.map,f,samples[i].connected,samples[i].buttons,
                                       samples[i].x,samples[i].y,samples[i].wheel,width,height);
    }
}
int input_usb_text(const InputKey* k,char out[5]) {
    out[0]=0;
    if(input_key_action(k->key) || (k->mods & (1u|8u|16u|128u))) return 0;
    if(usb.keyboard>=0 && usb.key_char) {
        OrbisKeyboardKey2Char c;
        memset(&c,0,sizeof(c));
        if(!usb.key_char(usb.keyboard,false,(int32_t)k->locks,(int32_t)k->mods,k->key,&c) && c.ok)
            return input_utf8((uint32_t)c.keycode,out);
    }
    return input_key_text(k->key,k->mods,k->locks,out);
}
