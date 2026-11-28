#include "ps_client.h"
#include "api.h"
#include <orbis/Net.h>
#include <orbis/SystemService.h>
#include <orbis/libkernel.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>

void say(const char* fmt, ...);

// Sends PS-button state to /data/garlic_ps.running daemon when active; otherwise triggers
// clean BigApp exit to PS4 Home via sceSystemServiceLoadExec("exit", NULL) on 0.6s hold.
void ps_client_poll(int held, double seconds) {
    static int fd=-1, previous=-1;
    static uint32_t session, sequence;
    static double next_send, next_probe, hold_start;
    static int active, blocked, exit_sent, hold_said;
    static double last_poll;
    if(last_poll && seconds-last_poll>=.3) blocked=1;
    last_poll=seconds;
    if(!held) blocked=0;
    if(blocked) held=0;
    if(seconds>=next_probe) {
        char marker[128]={0};
        int file=open("/data/garlic_ps.running",O_RDONLY);
        int count=file>=0 ? (int)read(file,marker,sizeof(marker)-1) : -1;
        if(file>=0) close(file);
        active=count>0 && strstr(marker,"ready=1")!=NULL;
        next_probe=seconds+1;
    }
    if(!active) {
        if(fd>=0) sceNetSocketClose(fd);
        fd=-1;previous=-1;
        if(held && !exit_sent) {
            if(hold_start==0.0) hold_start=seconds;
            // the 0.3s marker separates "button never registers" from "hold registered but dropped"
            else if(seconds-hold_start>=0.3 && !hold_said) {
                hold_said=1;
                say("ps_button: hold in progress 0.3s (win/pause/middle)");
            }
            if(hold_start && seconds-hold_start>=0.6) {
                exit_sent=1;
                say("ps_button: clean exit to PS4 Home via sceSystemServiceLoadExec");
                if(sceSystemServiceLoadExec("exit",NULL)) {
                    exit_sent=0;hold_start=0.0;hold_said=0;
                    say("ps_button: LoadExec refused, exit re-armed");
                }
            }
        } else if(!held && hold_start && seconds-hold_start<0.15) {
            // pulse-style mice drop the bit for a frame or two while physically held;
            // keep the window open so the next press resumes the same 0.6s measurement
        } else {
            if(hold_start && !held && seconds-hold_start>=0.3)
                say("ps_button: hold aborted after %d ms",(int)((seconds-hold_start)*1000.0));
            hold_start=0.0;hold_said=0;
        }
        return;
    }
    hold_start=0.0;
    if((fd<0 || held==previous) && seconds<next_send) return;
    next_send=seconds+.1;
    if(fd<0) {
        if(api_network_init()) return;
        fd=sceNetSocket("garlic_ps",ORBIS_NET_AF_INET,ORBIS_NET_SOCK_DGRAM,17);
        if(fd<0) return;
        int one=1;
        if(sceNetSetsockopt(fd,0xffff,0x1200,&one,sizeof(one))) {
            sceNetSocketClose(fd);fd=-1;return;
        }
        uint32_t next_session=(uint32_t)(sceKernelReadTsc()>>20);
        if((int32_t)(next_session-session)<=0) next_session=session+1;
        session=next_session ? next_session : 1;
        sequence=0;
    }
    if(sequence==UINT32_MAX) {
        sceNetSocketClose(fd);fd=-1;previous=-1;return;
    }
    unsigned char packet[16]={'G','P','S','1'};
    sequence++;
    for(unsigned i=0;i<4;i++) {
        packet[4+i]=(unsigned char)(session>>(i*8));
        packet[8+i]=(unsigned char)(sequence>>(i*8));
    }
    packet[12]=!!held;
    struct {
        uint8_t len,family;
        uint16_t port;
        unsigned char address[4],zero[8];
    } peer={16,ORBIS_NET_AF_INET,0,{127,0,0,1},{0}};
    peer.port=sceNetHtons(17893);
    if(sceNetSendto(fd,packet,sizeof(packet),0,(OrbisNetSockaddr*)&peer,sizeof(peer))!=sizeof(packet)) {
        sceNetSocketClose(fd);fd=-1;previous=-1;return;
    }
    previous=!!held;
}
