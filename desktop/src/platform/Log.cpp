#include "platform/Log.h"

#include <SDL3/SDL.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#endif

namespace zx {

static FILE* g_logFile = nullptr;

std::string getEnv(const char* name) {
    const char* v = SDL_getenv(name);
    return v ? std::string(v) : std::string();
}

bool debugEnabled() {
    static const bool on = !getEnv("ZXSIM_DEBUG").empty();
    return on;
}

void initLogging() {
    std::string logPath = getEnv("ZXSIM_LOG");
    if (!logPath.empty()) {
        g_logFile = std::fopen(logPath.c_str(), "w");
        return;
    }
#ifdef _WIN32
    if (debugEnabled()) {
        // GUI subsystem: stderr may be unattached. Keep a redirect (file/pipe) if the parent gave one.
        HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
        if (h == nullptr || h == INVALID_HANDLE_VALUE) {
            if (!AttachConsole(ATTACH_PARENT_PROCESS)) AllocConsole();
            FILE* f = nullptr;
            freopen_s(&f, "CONOUT$", "w", stderr);
        }
    }
#endif
}

double nowSeconds() { return double(SDL_GetTicksNS()) * 1e-9; }

void log(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    FILE* out = g_logFile ? g_logFile : stderr;
    std::fprintf(out, "[ZXSim] %s\n", buf);
    std::fflush(out);
#ifdef _WIN32
    OutputDebugStringA("[ZXSim] ");
    OutputDebugStringA(buf);
    OutputDebugStringA("\n");
#endif
}

}  // namespace zx
