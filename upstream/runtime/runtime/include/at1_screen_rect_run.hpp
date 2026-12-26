#pragma once
#include "at1_screen_source.hpp"

namespace ps2::screen_source {
// Optional ordered source sink. A part is offered at its original source
// position, not after collecting the entire guest-memory run. finish seals
// the last offered prefix even if the remaining source records fail.
struct RectangleParts {
    bool (*part)(Cpu &,const Draw &,unsigned remaining);
    void (*finish)() noexcept;
};
inline std::atomic<const RectangleParts *> rectangle_parts{};
}
