// Host-only facade: real loopback TCP and threads, no console headers/libraries.
#ifndef API_TEST_ORBIS_H
#define API_TEST_ORBIS_H
#include <stddef.h>
#include <stdint.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <process.h>
typedef CRITICAL_SECTION OrbisPthreadMutex;
typedef HANDLE OrbisPthread;
#else
#include <pthread.h>
typedef pthread_mutex_t OrbisPthreadMutex;
typedef pthread_t OrbisPthread;
#endif
typedef struct { size_t stack; } OrbisPthreadAttr;
typedef int OrbisNetId;
typedef uint32_t OrbisNetSocklen_t;
typedef struct { uint8_t len, family; char data[14]; } OrbisNetSockaddr;
#define ORBIS_NET_AF_INET 2
#define ORBIS_NET_SOCK_STREAM 1
#define ORBIS_NET_SOCK_DGRAM 2
#define ORBIS_SYSMODULE_INTERNAL_NET 0
int sceSysmoduleLoadModuleInternal(int module);
int sceNetInit(void);
int scePthreadMutexInit(OrbisPthreadMutex*,void*,const char*);
int scePthreadMutexLock(OrbisPthreadMutex*);
int scePthreadMutexUnlock(OrbisPthreadMutex*);
int scePthreadAttrInit(OrbisPthreadAttr*);
int scePthreadAttrSetstacksize(OrbisPthreadAttr*,size_t);
int scePthreadAttrDestroy(OrbisPthreadAttr*);
int scePthreadCreate(OrbisPthread*,OrbisPthreadAttr*,void*(*)(void*),void*,const char*);
uint64_t sceKernelGetProcessTime(void);
void sceKernelUsleep(unsigned us);
int sceNetSocket(const char*,int,int,int);
int sceNetSetsockopt(int,int,int,const void*,OrbisNetSocklen_t);
int sceNetGetsockopt(int,int,int,void*,OrbisNetSocklen_t*);
int sceNetBind(int,const OrbisNetSockaddr*,OrbisNetSocklen_t);
int sceNetListen(int,int);
int sceNetAccept(int,OrbisNetSockaddr*,OrbisNetSocklen_t*);
int sceNetRecv(int,void*,size_t,int);
int sceNetSend(int,const void*,size_t,int);
int sceNetSocketClose(int);
int sceNetConnect(int,const OrbisNetSockaddr*,OrbisNetSocklen_t);
int sceNetGetsockname(int,OrbisNetSockaddr*,OrbisNetSocklen_t*);
uint16_t sceNetHtons(uint16_t);
uint8_t* read_all(const char*,size_t*);
void say(const char*,...);
#endif
