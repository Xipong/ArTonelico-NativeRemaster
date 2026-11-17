#pragma once
#include <cstdint>

namespace at1::source_ui {
// Source-adapter lifecycle metadata only. This is not an input lease or proof.
// The caller retains all source, generation, overflow, draw and presentation gates.
class SourceModalSession {
    std::uint32_t object_{}, entry_{};
    bool ready_{}, child_pending_{};
public:
    void reset() noexcept {object_=entry_=0;ready_=child_pending_=false;}
    // Called only after the adapter has validated entry and advanced its generation.
    void begin(std::uint32_t object,std::uint32_t entry) noexcept {object_=object;entry_=entry;}
    void mark_ready(bool ready) noexcept {ready_=ready;}
    void suspend_child() noexcept {child_pending_=true;}
    void resume_child() noexcept {child_pending_=false;}
    void end() noexcept {ready_=false;child_pending_=true;object_=entry_=0;}
    std::uint32_t object() const noexcept {return object_;}
    std::uint32_t entry() const noexcept {return entry_;}
    bool ready() const noexcept {return ready_;}
    bool child_pending() const noexcept {return child_pending_;}
};
}
