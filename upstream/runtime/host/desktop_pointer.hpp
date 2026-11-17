#pragma once

// SDL -> native-UI transport only. Actual widget hit tests, eligibility and
// selection belong to the EE/native pointer consumer, never to this header.
#include <array>
#include <cstdint>
#include <mutex>



namespace desktop_input {
enum class SurfaceKind { none, dialogue, menu };
enum class PointerAction { activate, cancel, increment, decrement };
struct Surface {
    SurfaceKind kind{};
    std::uint64_t generation{}, frame{};
    bool can_advance{}, can_cancel{}, can_adjust{};
};
struct PointerCommand {
    PointerAction action{};
    std::uint64_t generation{}, frame{};
    int x{}, y{}; // normalized fitted viewport, 0..65535, NOT desktop pixels
    std::uint64_t presented_frame{}; // immutable clicked image; frame above stays event clock
};
struct PointerResult { bool owned{}; std::uint16_t buttons{}; std::uint64_t generation{}; };
struct HostEnvironment {
    bool published{}, focused{}, external{}, widescreen{};
    std::uint64_t viewport_revision{};
};

// Separate from click-surface generations: selection changes must not turn a
// held navigation key into synthetic release/press edges. Only the verified EE
// System owner may admit/renew this lease after its first successful render ACK.
class KeyboardNavigation {
public:
    void publish(std::uint64_t frame,std::uint64_t viewport) {
        std::lock_guard lock(mutex_);frame_=frame;viewport_=viewport;admitted_=true;
    }
    void revoke() { std::lock_guard lock(mutex_);admitted_=false; }
    bool active(std::uint64_t frame,const HostEnvironment &environment) {
        std::lock_guard lock(mutex_);
        return admitted_ && environment.published && environment.focused && !environment.external &&
            environment.viewport_revision==viewport_ && frame>=frame_ && frame-frame_<=2;
    }
private:
    std::mutex mutex_;
    std::uint64_t frame_{},viewport_{};
    bool admitted_{};
};
inline KeyboardNavigation &keyboard_navigation() { static KeyboardNavigation owner;return owner; }

// Native UI owner publishes its verified live context each EE frame. For menus
// take normalized click commands and perform source-grounded native hit testing
// there; no guessed cursor index, automatic D-pad sequence, or craft mutation.
class PointerBridge {
public:
    void publish_environment(const HostEnvironment &environment) {
        std::lock_guard<std::mutex> lock(mutex_);
        if(!environment.published || !environment.focused || environment.external ||
           environment.viewport_revision!=environment_.viewport_revision)
            keyboard_navigation().revoke();
        environment_ = environment;
    }
    HostEnvironment environment() {
        std::lock_guard<std::mutex> lock(mutex_);
        return environment_;
    }
    void publish(const Surface &surface) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (surface.generation != surface_.generation || surface.kind != surface_.kind) size_ = 0;
        surface_ = surface;
        if (!surface_.generation) { surface_ = {}; size_ = 0; }
    }
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        surface_ = {};
        size_ = 0;
    }
    PointerResult click(std::uint64_t frame, int x, int y, bool right) {
        std::lock_guard<std::mutex> lock(mutex_);


        if (!fresh(frame)) return {surface_.kind != SurfaceKind::none, 0, 0};
        PointerResult result{true, 0, surface_.generation};
        if (x < 0 || y < 0 || x >= 65536 || y >= 65536) return result;
        if (surface_.kind == SurfaceKind::dialogue) {
            if (right ? surface_.can_cancel : surface_.can_advance)
                result.buttons = static_cast<std::uint16_t>(1u << (right ? 14 : 13));
        } else if ((!right || surface_.can_cancel) && size_ < commands_.size()) {
            commands_[size_++] = {right ? PointerAction::cancel : PointerAction::activate,
                                 surface_.generation, frame, x, y, surface_.frame};
        }
        return result;
    }
    PointerResult wheel(std::uint64_t frame, int x, int y, int direction) {
        std::lock_guard<std::mutex> lock(mutex_);
        // Only an explicitly admitted settings owner consumes wheel bindings.
        if(surface_.kind!=SurfaceKind::menu || !surface_.can_adjust)return {};
        PointerResult result{true,0,surface_.generation};
        if(!fresh(frame) || !direction || x<0 || y<0 || x>=65536 || y>=65536)return result;
        if(size_<commands_.size())commands_[size_++]={direction>0?PointerAction::increment:PointerAction::decrement,
            surface_.generation,frame,x,y,surface_.frame};
        return result;
    }
    bool dialogue_current(std::uint64_t frame, std::uint64_t generation, bool cancel) {
        std::lock_guard<std::mutex> lock(mutex_);
        return fresh(frame) && surface_.generation == generation && surface_.kind == SurfaceKind::dialogue &&
               (cancel ? surface_.can_cancel : surface_.can_advance);
    }
    bool take(std::uint64_t frame, std::uint64_t generation, PointerCommand &out) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!fresh(frame) || generation != surface_.generation) { size_ = 0; return false; }
        while (size_) {
            const auto command = commands_[0];
            for (unsigned i = 1; i < size_; ++i) commands_[i - 1] = commands_[i];
            --size_;
            if (command.generation != generation || command.frame > frame || frame - command.frame > 2) continue;
            if (command.action == PointerAction::cancel && !surface_.can_cancel) continue;
            out = command;
            return true;
        }
        return false;
    }
private:
    bool fresh(std::uint64_t frame) const {
        return surface_.kind != SurfaceKind::none && surface_.generation && frame >= surface_.frame && frame - surface_.frame <= 2;
    }
    std::mutex mutex_;
    Surface surface_{};
    HostEnvironment environment_{};
    std::array<PointerCommand, 16> commands_{};
    unsigned size_{};
};
inline PointerBridge &pointer_bridge() { static PointerBridge bridge; return bridge; }
} // namespace desktop_input


