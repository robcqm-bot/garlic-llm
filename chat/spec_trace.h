// request-end formatter; the policy itself remains allocation-free.
#ifndef CHAT_SPEC_TRACE_H
#define CHAT_SPEC_TRACE_H
#include "api_proto.h"
#include "spec_control.h"
// Request ID <=31 bytes. Invalid lengths return -1 without modifying output; otherwise check Sb.oom too.
int spec_trace_json(Sb* out, const char* request_id, const SpecTrace* trace);
#endif
