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
        memset(s->held,0,sizeof(s->held));s->modifiers=0;s->repeat=0;return -1;
    }
    s->modifiers=mods;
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
    f->middle_pressed|=!!((buttons & 4) && !(s->mouse_buttons&4));
    s->mouse_buttons=buttons;
    s->x=f->x=clamp_axis((int64_t)s->x+dx,width);s->y=f->y=clamp_axis((int64_t)s->y+dy,height);
    int64_t w=(int64_t)f->wheel+wheel; f->wheel=w>32?32:w< -32?-32:(int)w;
}

int input_ps_button_held(const InputMap* s) {
    return s != NULL && ((s->modifiers & 136u) || (s->mouse_buttons & 4u) || s->held[72]);
}

uint32_t input_pad_buttons(const InputMap* s, int editing) {
    static const uint32_t function_keys[12]={
        INPUT_PAD_CROSS, INPUT_PAD_SQUARE, INPUT_PAD_TRIANGLE, INPUT_PAD_OPTIONS,
        INPUT_PAD_L1, INPUT_PAD_R1, INPUT_PAD_L2, INPUT_PAD_R2,
        INPUT_PAD_L3, INPUT_PAD_R3, INPUT_PAD_HELP, INPUT_PAD_CIRCLE
    };
    uint32_t b=0;
    for(unsigned i=0;i<12;i++)if(s->held[58+i])b|=function_keys[i];
    if(s->held[40]||s->held[88])b|=editing?INPUT_PAD_R2:INPUT_PAD_CROSS;
    if(s->held[41])b|=INPUT_PAD_CIRCLE;
    if(editing&&s->held[42])b|=INPUT_PAD_SQUARE;
    if(s->held[79])b|=INPUT_PAD_RIGHT;
    if(s->held[80])b|=INPUT_PAD_LEFT;
    if(s->held[81])b|=INPUT_PAD_DOWN;
    if(s->held[82])b|=INPUT_PAD_UP;
    return b;
}

// Mexican Latin American HID positions; compose the two dead keys locally.
int input_key_text_mx(unsigned k, uint32_t mods, uint32_t locks, uint32_t* accent, char out[5]) {
    out[0]=0;
    if(mods & (1u|4u|8u|16u|128u)) return 0;
    int shift=!!(mods&34u);
    uint32_t c=0;
    if(mods&64u) {
        switch(k) {
            case 20:c='@';break; case 30:c='|';break;
            case 45:c=92;break; case 48:c='~';break;
            case 51:c='~';break; case 53:c=0xac;break;
            default:return 0;
        }
    } else if(k>=4 && k<=29) c=(shift ^ !!(locks&2) ? 'A':'a')+k-4;
    else if(k>=30 && k<=39) c=(unsigned char)(shift?"!\"#$%&/()=":"1234567890")[k-30];
    else {
        switch(k) {
            case 44:c=' ';break; case 45:c=shift?'?':39;break;
            case 46:c=shift?0xa1:0xbf;break;
            case 47:
                c=shift?0xa8:0xb4;
                if(*accent==c) {*accent=0;return input_utf8(c,out);}
                *accent=c;return 0;
            case 48:c=shift?'*':'+';break;
            case 49:case 50:c=shift?']':'}';break;
            case 51:c=(shift ^ !!(locks&2))?0xd1:0xf1;break;
            case 52:c=shift?'[':'{';break; case 53:c=shift?0xb0:'|';break;
            case 54:c=shift?';':',';break; case 55:c=shift?':':'.';break;
            case 56:c=shift?'_':'-';break; case 100:c=shift?'>':'<';break;
            default:return input_key_text(k,mods,locks,out);
        }
    }
    if(*accent) {
        static const char vowels[]="aeiouAEIOU";
        static const uint32_t acute[]={0xe1,0xe9,0xed,0xf3,0xfa,0xc1,0xc9,0xcd,0xd3,0xda};
        static const uint32_t dia[]={0xe4,0xeb,0xef,0xf6,0xfc,0xc4,0xcb,0xcf,0xd6,0xdc};
        const char* v=c<128?strchr(vowels,(int)c):NULL;
        uint32_t a=*accent;*accent=0;
        if(v && c) c=(a==0xb4?acute:dia)[v-vowels];
        else if(c==' ') c=a;
        else {
            int n=input_utf8(a,out);
            char tail[5];int m=input_utf8(c,tail);
            if(n+m<=4) {memcpy(out+n,tail,(size_t)m+1);return n+m;}
        }
    }
    return input_utf8(c,out);
}
