#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <mutex>
#include <vector>
#include <type_traits>
#include <utility>
#include <stdexcept>
#include "render/ordered_pages.hpp"

namespace ps2::renderer::queue {

enum Type : std::uint32_t { kReset, kSoftReset, kVblank, kPresent, kState, kNativeUi, kAuthoredScene, kWorldScene, kWorldRetire, kNativeDialogue, kNativeCapture, kImageRetire, kRestoreDisplay, kScreenPrimitive, kProfileBoundary, kWorldEpoch, kReportPicture, kTypeCount };

enum class Role { Emulation, Render };

struct Header {
    Type type;
    std::uint32_t arg0, arg1;
};

// One ordered release can include a run of consecutive object IDs.
struct ImageRetirements {
    std::array<std::uint64_t,12> objects;
    unsigned count{};
    bool append(std::uint64_t id) noexcept {
        if (count==objects.size()) return false;
        objects[count++]=id;
        return true;
    }
};

#include "ps2/scene_journal.inl"

Ring &render();
Role &role();
bool active();
inline bool producing() { return active() && role()==Role::Emulation; }

}

