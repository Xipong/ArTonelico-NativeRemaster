#pragma once
#include <cstdlib>
#include <string_view>

// Opt-in developer diagnostics. No formatting, I/O or synchronization on
// the ordinary frame path; each process reads this setting only once.
namespace at1::pointer_trace {
inline bool enabled() noexcept {
    static const bool value=[] {
        const auto *flag=std::getenv("AT1_POINTER_TRACE");
        return flag && std::string_view(flag)=="1";
    }();
    return value;
}
}
