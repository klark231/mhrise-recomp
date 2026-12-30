#pragma once
// The NDK's log, on stderr.
#include <cstdarg>
#include <cstdio>

enum { ANDROID_LOG_DEBUG = 3, ANDROID_LOG_INFO = 4, ANDROID_LOG_WARN = 5, ANDROID_LOG_ERROR = 6 };

__attribute__((format(printf, 3, 4))) inline int __android_log_print(int, const char* tag, const char* format, ...) {
    va_list args;
    va_start(args, format);
    fprintf(stderr, "[%s] ", tag);
    const int n = vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);
    return n;
}
inline int __android_log_write(int priority, const char* tag, const char* text) {
    return __android_log_print(priority, tag, "%s", text);
}
