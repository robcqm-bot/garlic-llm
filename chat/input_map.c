#include "input_map.h"
#include <math.h>
#include <string.h>
void input_map_init(InputMap* s, int width, int height) {
    memset(s,0,sizeof(*s)); s->x=width>0?width/2:0; s->y=height>0?height/2:0;
}
void input_frame_begin(const InputMap* s, InputFrame* f) {
    memset(f,0,sizeof(*f)); f->x=s->x; f->y=s->y; f->mouse_present=s->mouse_present;
}
int input_key_action(unsigned k) {
    switch(k) {
        case 40: case 88: return INPUT_ENTER;
        case 41: return INPUT_ESCAPE;
        case 42: return INPUT_BACKSPACE;
        case 76: return INPUT_DELETE;
        case 79: return INPUT_RIGHT; case 80: return INPUT_LEFT;
        case 81: return INPUT_DOWN; case 82: return INPUT_UP;
        default: return 0;
    }
}
int input_utf8(uint32_t c, char out[5]) {
    if(c<32 || c==127 || c>0x10ffff || (c>=0xd800 && c<=0xdfff)) {out[0]=0;return 0;}
    int n;
    if(c<0x80) {out[0]=(char)c;n=1;}
    else if(c<0x800) {out[0]=(char)(0xc0|(c>>6));out[1]=(char)(0x80|(c&63));n=2;}
    else if(c<0x10000) {out[0]=(char)(0xe0|(c>>12));out[1]=(char)(0x80|((c>>6)&63));out[2]=(char)(0x80|(c&63));n=3;}
    else {out[0]=(char)(0xf0|(c>>18));out[1]=(char)(0x80|((c>>12)&63));out[2]=(char)(0x80|((c>>6)&63));out[3]=(char)(0x80|(c&63));n=4;}
    out[n]=0;return n;
}
int input_key_text(unsigned k, uint32_t mods, uint32_t locks, char out[5]) {
    out[0]=0;
    if(mods & (1u|4u|8u|16u|64u|128u)) return 0;
    int shift=(mods & (2u|32u))!=0;
    if(k>=4 && k<=29) return input_utf8((uint32_t)((shift ^ !!(locks&2))?'A':'a')+k-4,out);
    if(k>=30 && k<=39) return input_utf8((unsigned char)(shift?"!@#$%^&*()":"1234567890")[k-30],out);
    if(k==44) return input_utf8(' ',out);
    if(k>=45 && k<=56) {
        static const char plain[]="-=[]\\#;'`,./", upper[]="_+{}|~:\"~<>?";
        return input_utf8((unsigned char)(shift?upper:plain)[k-45],out);
    }
    if((locks&1) && k>=89 && k<=98) return input_utf8((unsigned char)"1234567890"[k-89],out);
    if(k==84) return input_utf8('/',out); if(k==85) return input_utf8('*',out);
    if(k==86) return input_utf8('-',out); if(k==87) return input_utf8('+',out);
    if(k==99 && (locks&1)) return input_utf8('.',out);
    return 0;
}
static void emit(InputFrame* f, unsigned key, uint32_t mods, uint32_t locks) {
    if(f->n<INPUT_EVENTS) f->keys[f->n++]=(InputKey){(uint16_t)key,mods,locks};
}
int input_map_keys(InputMap* s, InputFrame* f, const uint16_t* keys, unsigned n,
                   uint32_t mods, uint32_t locks, double seconds) {
    if(n>INPUT_KEYS || (!keys && n) || !isfinite(seconds)) {
        memset(s->held,0,sizeof(s->held));s->repeat=0;return -1;
    }
    uint8_t next[256]={0}; int fresh=0;
    for(unsigned i=0;i<n;i++) {
        unsigned k=keys[i];
        if(k<=3 || k>=224) continue; // rollover/modifier usages are never text
        if(next[k]) continue;
        next[k]=1;
        if(!s->held[k]) {
            emit(f,k,mods,locks);fresh=1;
            if(k!=40 && k!=41 && k!=88) {s->repeat=(uint16_t)k;s->repeat_at=seconds+0.4;}
        }
    }
    if(s->repeat && !next[s->repeat]) s->repeat=0;
    if(!fresh && s->repeat && seconds>=s->repeat_at) {
        emit(f,s->repeat,mods,locks);s->repeat_at=seconds+0.06;
    }
    memcpy(s->held,next,sizeof(next));return 0;
}
static int clamp_axis(int64_t v,int limit) { return v<0?0:limit<1?0:v>=limit?limit-1:(int)v; }
void input_map_mouse(InputMap* s, InputFrame* f, int connected, uint32_t buttons,
                     int dx, int dy, int wheel, int width, int height) {
    if(!connected) {s->mouse_buttons=0;s->mouse_present=0;f->mouse_present=0;return;}
    s->mouse_present=f->mouse_present=1;
    f->left_pressed|=!!((buttons & 1) && !(s->mouse_buttons&1));
    f->right_pressed|=!!((buttons & 2) && !(s->mouse_buttons&2));
    s->mouse_buttons=buttons;
    s->x=f->x=clamp_axis((int64_t)s->x+dx,width);s->y=f->y=clamp_axis((int64_t)s->y+dy,height);
    int64_t w=(int64_t)f->wheel+wheel; f->wheel=w>32?32:w< -32?-32:(int)w;
}
