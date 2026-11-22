// Test-only stub for <orbis/GnmDriver.h>: NOT the production SDK (and not tests/mock_orbis, the other tests'
// SDK mock -- this include path belongs to tests/engine_gpu_pending_test.c alone, via -Itests/mock_engine_orbis).
// Self-contained: declares only the three sceGnm entry points chat/engine.c calls. The harness defines the
// symbols itself and uses the submission boundary to control the test (refused after submit_go armed gpu_pending
// = the ambiguous class; accepted with the end-of-pipe label written = the observed-completion class). Nothing
// here touches a GPU.
#ifndef MOCK_ENGINE_ORBIS_GNMDRIVER_H
#define MOCK_ENGINE_ORBIS_GNMDRIVER_H

#include <stdint.h>

void sceGnmDrawInitDefaultHardwareState350(uint32_t* state, uint32_t ndw);
int sceGnmSubmitCommandBuffers(unsigned int n, void** dcbs, unsigned int* sizes, void* acbs, unsigned int* acb_sizes);
void sceGnmSubmitDone(void);

#endif
