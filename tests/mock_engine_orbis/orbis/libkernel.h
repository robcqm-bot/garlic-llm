// Test-only stub for <orbis/libkernel.h>: NOT the production SDK (and not tests/mock_orbis, the other tests'
// SDK mock -- this include path belongs to tests/engine_gpu_pending_test.c alone, via -Itests/mock_engine_orbis).
// Self-contained: declares only the sceKernel entry points chat/engine.c calls; the harness defines the symbols
// (direct memory allocation always fails, the TSC is a fake counter, debug output goes to stdout).
#ifndef MOCK_ENGINE_ORBIS_LIBKERNEL_H
#define MOCK_ENGINE_ORBIS_LIBKERNEL_H

#include <stddef.h>
#include <sys/types.h>

unsigned long long sceKernelGetDirectMemorySize(void);
int sceKernelAllocateDirectMemory(int cpu, unsigned long long size, unsigned long long alignment, unsigned long long max_size, int type, off_t* off);
int sceKernelMapDirectMemory(void** addr, unsigned long long size, int prot, int flags, off_t off, unsigned long long alignment);
int sceKernelReleaseDirectMemory(off_t off, unsigned long long size);
int sceKernelMunmap(void* addr, unsigned long long size);
int sceKernelDebugOutText(unsigned int channel, const char* text);
unsigned long long sceKernelGetTscFrequency(void);
unsigned long long sceKernelReadTsc(void);
int sceKernelUsleep(unsigned int usec);
int sceKernelMapFlexibleMemory(void** addr, unsigned long long len, unsigned int prot, unsigned int flags);
int sceKernelAvailableFlexibleMemorySize(size_t* avail);

#endif
