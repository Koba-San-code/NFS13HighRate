#include "diag.h"
#include <windows.h>
#include <cstdarg>
#include <cstdio>

namespace diag {

extern "C" __declspec(dllexport) Telemetry NFS13HighRate_Telemetry = {
    {'N', '1', '3', 'H', 'R', 'T', 'E', 'L'}, 1, 0, 0, 0, 0, 0, 0, 0.f, 0.f, 0.f, 0, 0, 0, 0, 0, 0, 0, 0, 0, {}};

static HANDLE g_file = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION g_cs;
static bool g_csInit = false;
static LARGE_INTEGER g_t0, g_qpf;

void Open(const wchar_t* path, bool enabled) {
    InitializeCriticalSection(&g_cs);
    g_csInit = true;
    QueryPerformanceFrequency(&g_qpf);
    QueryPerformanceCounter(&g_t0);
    if (!enabled) return;
    g_file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

void Log(const char* fmt, ...) {
    if (g_file == INVALID_HANDLE_VALUE || !g_csInit) return;
    char buf[1024];
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double t = double(now.QuadPart - g_t0.QuadPart) / double(g_qpf.QuadPart);
    int n = _snprintf_s(buf, sizeof(buf), _TRUNCATE, "[%9.3f] ", t);
    va_list ap;
    va_start(ap, fmt);
    int m = _vsnprintf_s(buf + n, sizeof(buf) - n - 2, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (m < 0) m = int(strlen(buf + n));
    n += m;
    buf[n++] = '\r';
    buf[n++] = '\n';
    EnterCriticalSection(&g_cs);
    DWORD wr;
    WriteFile(g_file, buf, DWORD(n), &wr, nullptr);
    LeaveCriticalSection(&g_cs);
}

void Flush() {
    if (g_file != INVALID_HANDLE_VALUE) FlushFileBuffers(g_file);
}

} // namespace diag
