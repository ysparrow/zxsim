// Logging + small platform helpers. Log goes to stderr (and the debugger on Windows).
#pragma once
#include <string>

namespace zx {

// Prints "[ZXSim] ..." to stderr. Always on (errors); use debugEnabled() for chatty output.
void log(const char* fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

// ZXSIM_DEBUG=1: verbose logging (periodic status line etc.).
bool debugEnabled();

// With ZXSIM_DEBUG (or ZXSIM_LOG=<file>) in the GUI subsystem: make stderr reach a console / file.
void initLogging();

// Monotonic seconds (SDL_GetTicksNS based).
double nowSeconds();

std::string getEnv(const char* name);

}  // namespace zx
