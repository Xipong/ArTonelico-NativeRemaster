#pragma once

// SDL -> native-UI transport only. Actual widget hit tests, eligibility and
// selection belong to the EE/native pointer consumer, never to this header.
#include <array>
#include <cstdint>
#include <mutex>



namespace desktop_input {
enum class SurfaceKind { none, dialogue, menu };
enum class PointerAction { activate, cancel, increment, decrement, position };
struct DragRegion {
    std::uint32_t target{};
    std::array<int,4> bounds{}; // normalized actual presented rectangle
    bool operator==(const DragRegion &) const = default;
};
struct Surface {
    SurfaceKind kind{};
    std::uint64_t generation{}, frame{};
    bool can_advance{}, can_cancel{}, can_adjust{};
    std::uint64_t drag_owner{}; // source owner lifetime, NOT surface generation
    std::array<DragRegion,2> drag_regions{};
};
struct PointerCommand {
    PointerAction action{};
    std::uint64_t generation{}, frame{};
    int x{}, y{}; // normalized fitted viewport, 0..65535, NOT desktop pixels
    std::uint64_t presented_frame{}; // immutable clicked image; frame above stays event clock
    std::uint64_t gesture{};
    std::uint32_t target{};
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
        if(!environment.published || !environment.focused || environment.external ||
           environment.viewport_revision!=environment_.viewport_revision || environment.widescreen!=environment_.widescreen) { capture_={};size_=0; }
        environment_ = environment;
    }
    HostEnvironment environment() {
        std::lock_guard<std::mutex> lock(mutex_);
        return environment_;
    }
    void publish(const Surface &surface) {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool same_drag=surface.drag_owner && surface.drag_owner==surface_.drag_owner &&
            surface.drag_regions==surface_.drag_regions && surface.kind==SurfaceKind::menu;
        if(surface.generation!=surface_.generation || surface.kind!=surface_.kind) {
            unsigned retained=0;
            // A release can arrive between EE take and the next presentation.
            // Retarget only position commands across an identical source-owned
            // range. Preserve the event clock and never revive other clicks.
            if(same_drag)for(unsigned i=0;i<size_;++i)if(commands_[i].action==PointerAction::position) {
                commands_[i].generation=surface.generation;commands_[retained++]=commands_[i];
            }
            size_=retained;
        }
        if(capture_.gesture && (surface.kind!=SurfaceKind::menu || !surface.generation || surface.drag_owner!=capture_.owner ||
            surface.drag_regions!=surface_.drag_regions)) { capture_={};size_=0; }
        surface_ = surface;
        if (!surface_.generation) { surface_ = {}; size_ = 0; capture_={}; }
    }
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        surface_ = {};
        size_ = 0; capture_={};
    }
    void cancel_drag() { std::lock_guard lock(mutex_);if(capture_.gesture){capture_={};size_=0;} }
    PointerResult drag(std::uint64_t frame,int x,int y,bool release=false) {
        std::lock_guard lock(mutex_);
        if(!capture_.gesture)return {};
        PointerResult result{true,0,surface_.generation};
        if(!fresh(frame) || !allowed() || x<0 || y<0 || x>=65536 || y>=65536) {capture_={};size_=0;return result;}
        // Captured movement stays on its original target, never another row.
        queue_position(frame,x,y);
        if(release)capture_={};
        return result;
    }
    PointerResult click(std::uint64_t frame, int x, int y, bool right) {
        std::lock_guard<std::mutex> lock(mutex_);


        if(right){capture_={};size_=0;}
        if (!fresh(frame)) return {surface_.kind != SurfaceKind::none, 0, 0};
        PointerResult result{true, 0, surface_.generation};
        if (x < 0 || y < 0 || x >= 65536 || y >= 65536) return result;
        if(!right && surface_.kind==SurfaceKind::menu && surface_.drag_owner && allowed()) {
            for(const auto &r:surface_.drag_regions)if(r.target && x>=r.bounds[0] && x<r.bounds[2] && y>=r.bounds[1] && y<r.bounds[3]) {
                if(!++gesture_)++gesture_;
                capture_={gesture_,surface_.drag_owner,r.target};
                queue_position(frame,x,y);return result;
            }
        }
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
    bool take(std::uint64_t frame, std::uint64_t generation, PointerCommand &out, bool scroll_only = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!fresh(frame) || generation != surface_.generation) { size_ = 0; return false; }
        while (size_) {
            const auto command = commands_[0];
            // An earlier source hook may consume wheel only. Preserve a valid
            // click/cancel at the head for its established original handler.
            if (scroll_only && command.generation == generation && command.frame <= frame &&
                frame - command.frame <= 2 && command.action != PointerAction::increment &&
                command.action != PointerAction::decrement) return false;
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
    struct Capture { std::uint64_t gesture{},owner{};std::uint32_t target{}; } capture_;
    std::uint64_t gesture_{};
    bool allowed() const {return environment_.published && environment_.focused && !environment_.external;}
    void queue_position(std::uint64_t frame,int x,int y) {
        // Coalesce movement without losing the most recent release position.
        // Position owns the queue for the duration of one physical gesture.
        size_=1;commands_[0]={PointerAction::position,surface_.generation,frame,x,y,surface_.frame,capture_.gesture,capture_.target};
    }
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



