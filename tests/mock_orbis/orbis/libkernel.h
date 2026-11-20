#pragma once
int sceKernelDlsym(int,const char*,void**);
int sceKernelLoadStartModule(const char*,int,void*,int,void*,void*);

#include <stdint.h>
#include <stddef.h>
typedef uint32_t OrbisKernelModule;
int sceKernelGetModuleList(OrbisKernelModule*,size_t,size_t*);
