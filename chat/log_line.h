// per-call log storage: short messages stay on the stack, telemetry retains complete JSON.
#ifndef CHAT_LOG_LINE_H
#define CHAT_LOG_LINE_H
#include <stdarg.h>
#include <stddef.h>
typedef struct {
    char small[420];
    char* text;
    size_t length;
} LogLine;
// Call release even on failure; never copy a live LogLine by value (text may point into small).
int log_line_format(LogLine* line, double seconds, const char* fmt, va_list args);
void log_line_release(LogLine* line);
#endif
