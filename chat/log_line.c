#include "log_line.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int log_line_format(LogLine* line, double seconds, const char* fmt, va_list args) {
    line->text = line->small;
    line->length = 0;
    int h = snprintf(line->small, 32, "[garlic %8.3f] ", seconds);
    if (h < 0 || h >= 32) return -1;
    size_t capacity = sizeof(line->small) - (size_t)h - 2;
    va_list retry;
    va_copy(retry, args);
    int n = vsnprintf(line->small + h, capacity, fmt, args);
    if (n < 0) { va_end(retry); return -1; }
    if ((size_t)n >= capacity && n <= 65536) {
        char* expanded = malloc((size_t)h + (size_t)n + 2);
        if (expanded) {
            memcpy(expanded, line->small, (size_t)h);
            int written = vsnprintf(expanded + h, (size_t)n + 1, fmt, retry);
            if (written < 0 || written > n) { free(expanded); va_end(retry); return -1; }
            line->text = expanded;
            capacity = (size_t)n + 1;
            n = written;
        }
    }
    va_end(retry);
    if ((size_t)n >= capacity) {
        // OOM/oversize still gives a valid string, with an explicit truncation marker, never an embedded NUL.
        static const char marker[] = "...[truncated]";
        n = (int)capacity - 1;
        memcpy(line->text + h + n - (sizeof(marker) - 1), marker, sizeof(marker) - 1);
    }
    while (n && (line->text[h + n - 1] == '\n' || line->text[h + n - 1] == '\r')) n--;
    line->text[h + n] = '\n';
    line->text[h + n + 1] = 0;
    line->length = (size_t)h + (size_t)n + 1;
    return 0;
}
void log_line_release(LogLine* line) {
    if (line->text && line->text != line->small) free(line->text);
    line->text = NULL;
    line->length = 0;
}
