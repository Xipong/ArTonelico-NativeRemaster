#pragma once

#include <cstddef>
#include <cstdio>

namespace ps2::terminal_log {
// Installed by the host before render workers start. A terminal GPU error uses
// _Exit, not normal shutdown: fflush(stderr) alone only feeds the host's pipe.
inline void (*preserve)(const char *, std::size_t) = nullptr;

template<class... Args>
void report(const char *format, Args... args) noexcept {
    char line[2304]; // includes the renderer's bounded 2048-byte driver message
    const int n=std::snprintf(line,sizeof line,format,args...);
    if (n<=0) return;
    const auto len=static_cast<std::size_t>(n)<sizeof line ? static_cast<std::size_t>(n) : sizeof line-1;
    std::fwrite(line,1,len,stderr);
    std::fflush(stderr);
    if (preserve) preserve(line,len);
}
}