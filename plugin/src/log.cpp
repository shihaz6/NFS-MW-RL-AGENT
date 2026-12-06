#include "log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>

namespace nfsrl {
namespace {

// Initialised on first use; never deleted (it must outlive every thread).
CRITICAL_SECTION* lock() {
    static CRITICAL_SECTION* cs = [] {
        auto* c = new CRITICAL_SECTION;
        InitializeCriticalSection(c);
        return c;
    }();
    return cs;
}

HANDLE g_file = INVALID_HANDLE_VALUE;

void write_locked(const char* fmt, va_list ap) {
    if (g_file == INVALID_HANDLE_VALUE) return;
    char buf[1024];
    SYSTEMTIME st;
    GetLocalTime(&st);
    int n = std::snprintf(buf, sizeof buf, "%04u-%02u-%02u %02u:%02u:%02u.%03u [%lu] ", st.wYear,
                          st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                          GetCurrentThreadId());
    if (n < 0) return;
    int m = std::vsnprintf(buf + n, sizeof buf - (size_t)n - 2, fmt, ap);
    if (m < 0) m = 0;
    size_t len = (size_t)n + (size_t)m;
    if (len > sizeof buf - 3) len = sizeof buf - 3;
    buf[len++] = '\r';
    buf[len++] = '\n';
    DWORD written = 0;
    WriteFile(g_file, buf, (DWORD)len, &written, nullptr);
}

}  // namespace

void log_open(const std::wstring& path) {
    EnterCriticalSection(lock());
    if (g_file != INVALID_HANDLE_VALUE) CloseHandle(g_file);
    g_file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    LeaveCriticalSection(lock());
}

void log_close() {
    EnterCriticalSection(lock());
    if (g_file != INVALID_HANDLE_VALUE) CloseHandle(g_file);
    g_file = INVALID_HANDLE_VALUE;
    LeaveCriticalSection(lock());
}

void log_line(const char* fmt, ...) {
    EnterCriticalSection(lock());
    va_list ap;
    va_start(ap, fmt);
    write_locked(fmt, ap);
    va_end(ap);
    LeaveCriticalSection(lock());
}

void log_line_nowait(const char* fmt, ...) {
    if (!TryEnterCriticalSection(lock())) return;
    va_list ap;
    va_start(ap, fmt);
    write_locked(fmt, ap);
    va_end(ap);
    LeaveCriticalSection(lock());
}

}  // namespace nfsrl
