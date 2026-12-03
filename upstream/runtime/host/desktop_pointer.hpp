#pragma once

// SDL -> native-UI transport only. Actual widget hit tests, eligibility and
// selection belong to the EE/native pointer consumer, never to this header.
#include "native_input_protocol.hpp"
#include "native_input_coordinates.hpp"
#include "../runtime/include/at1_source_playout.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <mutex>
#include <functional>



namespace desktop_input {
// Separate from click-surface generations: selection changes must not turn a
// held navigation key into synthetic release/press edges.
struct SettingsKeyboardScope {
    std::uint32_t header{};
    std::uint64_t epoch{};
    bool operator==(const SettingsKeyboardScope &) const = default;
};
class KeyboardNavigation {
public:
    void publish(std::uint64_t frame,std::uint64_t viewport,SettingsKeyboardScope settings={}) {
        std::lock_guard lock(mutex_);
        viewport_=viewport;frame_.store(frame,std::memory_order_relaxed);
        // Only a presented PC child admits this modal. A new picture or a
        // pending settings write can retire arrows without closing the modal.
        if(settings.header && (settings!=settings_ || viewport!=settings_viewport_)) {
            settings_=settings;settings_viewport_=viewport;finish_pending_=false;
        }
    }
    void revoke() { std::lock_guard lock(mutex_);frame_.store(invalid_frame,std::memory_order_relaxed); }
    void revoke_context() {
        std::lock_guard lock(mutex_);
        frame_.store(invalid_frame,std::memory_order_relaxed);settings_={};finish_pending_=false;
    }
    void close_settings(std::uint32_t header) {
        std::lock_guard lock(mutex_);
        if(settings_.header==header){settings_={};finish_pending_=false;}
    }
    bool request_settings_finish(const HostEnvironment &env) {
        std::lock_guard lock(mutex_);
        if(!settings_.header || !env.published || !env.focused || !env.viewport_revision ||
           env.viewport_revision!=settings_viewport_)return false;
        finish_pending_=true;
        return true;
    }
    bool take_settings_finish(SettingsKeyboardScope settings) {
        std::lock_guard lock(mutex_);
        if(!finish_pending_ || settings_!=settings)return false;
        finish_pending_=false;
        return true;
    }
    bool fresh(std::uint64_t frame) const {
        const auto granted=frame_.load(std::memory_order_relaxed);
        return granted!=invalid_frame && frame>=granted && frame-granted<=2;
    }
    bool active(std::uint64_t frame,const HostEnvironment &environment) {
        std::lock_guard lock(mutex_);
        return fresh(frame) && environment.published && environment.focused && environment.viewport_revision &&
            environment.viewport_revision==viewport_;
    }
private:
    static constexpr auto invalid_frame=std::numeric_limits<std::uint64_t>::max();
    std::mutex mutex_;
    std::atomic<std::uint64_t> frame_{invalid_frame};
    std::uint64_t viewport_{};
    SettingsKeyboardScope settings_{};
    std::uint64_t settings_viewport_{};
    bool finish_pending_{};
};
inline KeyboardNavigation &keyboard_navigation() { static KeyboardNavigation owner;return owner; }

// Native UI owner publishes its verified live context each EE frame. For menus
// take normalized click commands and perform source-grounded native hit testing
// there; no guessed cursor index, automatic D-pad sequence, or craft mutation.
class PointerBridge {
public:
    // Host owner supplies the shared action stream. Standalone consumers can
    // deliver synchronously through the same checked command endpoint.
    void set_event_sink(std::function<void(const PointerDispatch &)> sink) {
        std::lock_guard lock(mutex_);event_sink_=std::move(sink);
    }
    bool submit(const PointerDispatch &dispatch,std::uint64_t frame) {
        std::lock_guard lock(mutex_);
        auto command=dispatch.command;
        const bool stop_field=command.action==PointerAction::cancel && field_cancel_available();
        if(dispatch.epoch!=epoch_ || dispatch.space!=surface_.space || dispatch.viewport_revision!=environment_.viewport_revision ||
           dispatch.widescreen!=environment_.widescreen || (!stop_field && !fresh(frame)) || command.frame>frame || frame-command.frame>2 ||
           (command.action==PointerAction::cancel && !surface_.can_cancel))return false;
        if(command.action==PointerAction::position) {
            // A final release may cross a publication boundary, but never a
            // source owner, region, gesture, or host-environment boundary.
            if(surface_.kind!=SurfaceKind::menu || !dispatch.drag_owner ||
               dispatch.drag_owner!=surface_.drag_owner || dispatch.drag_regions!=surface_.drag_regions ||
               command.gesture!=gesture_)return false;
            command.generation=surface_.generation;
        } else if(command.generation!=surface_.generation)return false;
        if(command.action==PointerAction::cancel){size_=0;capture_={};}
        return queue_command(command);
    }
    void publish_environment(const HostEnvironment &environment) {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool changed=environment.viewport_revision!=environment_.viewport_revision || environment.widescreen!=environment_.widescreen ||
            environment.client_width!=environment_.client_width || environment.client_height!=environment_.client_height ||
            environment.drawable_width!=environment_.drawable_width || environment.drawable_height!=environment_.drawable_height;
        if(!environment.published || !environment.focused || !environment.viewport_revision || changed) {
            keyboard_navigation().revoke_context();
            capture_={};size_=0;surface_admitted_=false;++epoch_;
        }
        environment_ = environment;
    }
    HostEnvironment environment() {
        std::lock_guard<std::mutex> lock(mutex_);
        return environment_;
    }
    void publish(Surface surface,GeometryReceipt geometry={}) {
        std::lock_guard<std::mutex> lock(mutex_);
        surface.geometry_serial=geometry ? geometry->identity.serial : 0;
        surface.geometry_image=geometry ? geometry->image : 0;
        if(surface.space!=surface_.space || surface.scene_pointer!=surface_.scene_pointer) {capture_={};size_=0;++epoch_;}
        const bool same_drag=surface.drag_owner && surface.drag_owner==surface_.drag_owner &&
            surface.drag_regions==surface_.drag_regions && surface.kind==SurfaceKind::menu && surface.space==surface_.space;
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
        surface_playout_ticks_=playout_ticks_locked(surface.frame);
        surface_geometry_=std::move(geometry);
        // A surface is usable only in the host context in which it was
        // published. Regaining focus or restoring a viewport cannot revive the
        // previous presentation; the native owner must publish it again.
        surface_admitted_ = allowed() && space_available();
        if (!surface_.generation) { surface_ = {}; size_ = 0; capture_={}; ++epoch_; }
    }
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        surface_ = {};
        surface_geometry_.reset();
        size_ = 0; capture_={};surface_admitted_=false;++epoch_;
    }
    // The presenter names the visible picture immediately. The EE input
    // surface can trail that notification while it drains the same ACK.
    void shown_scene(std::uint32_t timeline, std::uint64_t source, bool mixed_motion, GeometryReceipt geometry={},
                     unsigned playout_ticks=0) {
        std::lock_guard lock(mutex_);
        if (!source || timeline!=scene_timeline_ || source<shown_scene_) return;
        shown_scene_=source;
        mixed_scene_=mixed_motion;
        world_right_frame_=0;
        shown_geometry_=std::move(geometry);
        if (!mixed_motion) {
            original_scene_=source;
            original_playout_ticks_=playout_ticks<=::at1::scene_motion::max_motion_playout_ticks ? playout_ticks : 0;
        }
    }
    // Strictly the successful original, never a prepared or synthetic pose.
    unsigned original_playout_ticks(std::uint64_t source) {
        std::lock_guard lock(mutex_);
        return playout_ticks_locked(source);
    }
    // Actual optional display, with no new source acknowledgement. It may
    // show an older retained original or a mixed world with unchanged UI.
    void shown_optional_scene(std::uint32_t timeline,std::uint64_t source,bool mixed_motion,
                              GeometryReceipt geometry={},std::uint64_t world_right_frame=0) {
        std::lock_guard lock(mutex_);
        if (!source || timeline!=scene_timeline_) return;
        shown_scene_=source;mixed_scene_=mixed_motion;shown_geometry_=std::move(geometry);
        world_right_frame_=mixed_motion && source<world_right_frame ? world_right_frame : 0;
    }
    void reset_scene_timeline(std::uint32_t timeline) {
        std::lock_guard lock(mutex_);
        scene_timeline_=timeline;
        shown_scene_=original_scene_=world_right_frame_=0;
        if (surface_.scene_pointer!=ScenePointer::none) {size_=0;surface_admitted_=false;++epoch_;}
        surface_playout_ticks_=original_playout_ticks_=0;
        mixed_scene_=false;
        shown_geometry_.reset();
    }
    void forget_scene() {
        std::lock_guard lock(mutex_);
        shown_geometry_.reset();original_scene_=world_right_frame_=0;surface_playout_ticks_=original_playout_ticks_=0;
        surface_admitted_=false;size_=0;capture_={};++epoch_;
    }
    bool image_current(const GeometryReceipt &image) {
        std::lock_guard lock(mutex_);
        return image && (image==shown_geometry_ || same_visible_ui(image,shown_geometry_)) && allowed() &&
            image->identity.viewport==environment_.viewport_revision;
    }
    bool image_fresh(std::uint64_t frame,std::uint64_t source) {
        std::lock_guard lock(mutex_);
        return surface_.frame==source && fresh(frame);
    }
    void cancel_drag() { std::lock_guard lock(mutex_);cancel_drag_locked(); }
    // Normalize under the same lock that selects the live surface. A source
    // menu uses the original fitted scene; native UI owns the whole window.
    // The supplied scene rectangle belongs to the host publication revision.
    PointerResult click_window(std::uint64_t frame,int x,int y,ClientViewport scene,std::uint64_t revision,bool right) {
        std::lock_guard lock(mutex_);
        // The entire focused client can stop a field route, including the bars.
        if (right && revision==environment_.viewport_revision && field_cancel_available() &&
            x>=0 && y>=0 && x<environment_.client_width && y<environment_.client_height)
            return click_locked(frame,0,0,true);
        int nx=0,ny=0;
        if(!window_point(x,y,scene,revision,nx,ny))return {true,0,0};
        return click_locked(frame,nx,ny,right);
    }
    PointerResult drag_window(std::uint64_t frame,int x,int y,ClientViewport scene,std::uint64_t revision,bool release=false) {
        std::lock_guard lock(mutex_);
        int nx=0,ny=0;
        if(!window_point(x,y,scene,revision,nx,ny)){cancel_drag_locked();return {true,0,0};}
        return drag_locked(frame,nx,ny,release);
    }
    PointerResult wheel_window(std::uint64_t frame,int x,int y,ClientViewport scene,std::uint64_t revision,int direction) {
        std::lock_guard lock(mutex_);
        int nx=0,ny=0;
        if(!window_point(x,y,scene,revision,nx,ny))return {true,0,0};
        return wheel_locked(frame,nx,ny,direction);
    }
    PointerResult drag(std::uint64_t frame,int x,int y,bool release=false) {
        std::lock_guard lock(mutex_);
        return drag_locked(frame,x,y,release);
    }
    PointerResult click(std::uint64_t frame,int x,int y,bool right) {
        std::lock_guard lock(mutex_);
        return click_locked(frame,x,y,right);
    }
    PointerResult wheel(std::uint64_t frame,int x,int y,int direction) {
        std::lock_guard lock(mutex_);
        return wheel_locked(frame,x,y,direction);
    }
private:
    PointerResult drag_locked(std::uint64_t frame,int x,int y,bool release) {
        if(!capture_.gesture)return {};
        PointerResult result{true,0,surface_.generation};
        if(!fresh(frame) || x<0 || y<0 || x>=65536 || y>=65536) {cancel_drag_locked();return result;}
        // Captured movement stays on its original target, never another row.
        queue_position(frame,x,y);
        if(release)capture_={};
        return result;
    }
    PointerResult click_locked(std::uint64_t frame,int x,int y,bool right) {
        if(right){capture_={};size_=0;++epoch_;}
        if (!(right && field_cancel_available()) && !fresh(frame)) return {surface_.kind != SurfaceKind::none, 0, 0};
        PointerResult result{true, 0, surface_.generation};
        if (x < 0 || y < 0 || x >= 65536 || y >= 65536) return result;
        if (!right && surface_geometry_ && !contains_geometry(x,y)) return result;
        if (!right && uses_scene_picture(PointerAction::activate)) {
            emit_scene_pick(PointerAction::activate,frame,x,y);
            return result;
        }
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
            emit({right ? PointerAction::cancel : PointerAction::activate,
                  surface_.generation, frame, x, y, surface_.frame});
        }
        return result;
    }
    PointerResult wheel_locked(std::uint64_t frame,int x,int y,int direction) {
        if(surface_.kind!=SurfaceKind::menu || !surface_.can_adjust)return {};
        PointerResult result{true,0,surface_.generation};
        if(!fresh(frame) || !direction || x<0 || y<0 || x>=65536 || y>=65536 || size_==commands_.size())return result;
        const auto action=direction>0 ? PointerAction::increment : PointerAction::decrement;
        if (uses_scene_picture(action)) emit_scene_pick(action,frame,x,y);
        else emit({action,surface_.generation,frame,x,y,surface_.frame});
        return result;
    }
public:
    bool dialogue_current(std::uint64_t frame, std::uint64_t generation, bool cancel) {
        std::lock_guard<std::mutex> lock(mutex_);
        return fresh(frame) && surface_.generation == generation && surface_.kind == SurfaceKind::dialogue &&
               (cancel ? surface_.can_cancel : surface_.can_advance);
    }
    bool take(std::uint64_t frame, std::uint64_t generation, PointerCommand &out, bool scroll_only = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool current=fresh(frame);
        if ((!current && !field_cancel_available()) || generation != surface_.generation) { size_ = 0; return false; }
        while (size_) {
            const auto command = commands_[0];
            bool live=false;
            if (command.generation==generation && command.frame<=frame) {
                const auto age=frame-command.frame;
                // The last playout tick can settle a waiting mixed field pick
                // only with the exact right original and its live EE camera.
                const bool settled_field=age==::at1::scene_motion::max_motion_playout_ticks &&
                    current && surface_.scene_pointer==ScenePointer::field &&
                    command.action==PointerAction::activate && command.world_left_frame &&
                    command.presented_frame==surface_.frame && command.presented_frame==original_scene_;
                live=age<=2 || settled_field;
            }
            if (live && uses_scene_picture(command.action) &&
                (!current || command.presented_frame>surface_.frame)) return false;
            // An earlier source hook may consume wheel only. Preserve a valid
            // click/cancel at the head for its established original handler.
            if (scroll_only && live && command.action != PointerAction::increment &&
                command.action != PointerAction::decrement) return false;
            for (unsigned i = 1; i < size_; ++i) commands_[i - 1] = commands_[i];
            --size_;
            if (!live) continue;
            if (command.action == PointerAction::cancel && !surface_.can_cancel) continue;
            out = command;
            return true;
        }
        return false;
    }
private:
    struct Capture { std::uint64_t gesture{},owner{};std::uint32_t target{}; } capture_;
    std::uint64_t gesture_{},epoch_{};
    bool allowed() const {return environment_.published && environment_.focused && environment_.viewport_revision;}
    bool space_available() const {
        return surface_.space==PointerSpace::source_scene ||
            (surface_.space==PointerSpace::native_canvas &&
             environment_.client_width>0 && environment_.client_height>0 &&
             environment_.drawable_width>0 && environment_.drawable_height>0);
    }
    void cancel_drag_locked() {if(capture_.gesture){capture_={};size_=0;++epoch_;}}
    bool window_point(int x,int y,ClientViewport scene,std::uint64_t revision,int &nx,int &ny) const {
        if(!revision || revision!=environment_.viewport_revision || !space_available())return false;
        const auto viewport=surface_.space==PointerSpace::native_canvas
            ? ClientViewport{0,0,environment_.client_width,environment_.client_height}:scene;
        return normalize_pointer(viewport,x,y,nx,ny);
    }
    void queue_position(std::uint64_t frame,int x,int y) {
        // Coalesce movement without losing the most recent release position.
        // Position owns the queue for the duration of one physical gesture.
        emit({PointerAction::position,surface_.generation,frame,x,y,surface_.frame,capture_.gesture,capture_.target});
    }
    bool uses_scene_picture(PointerAction action) const {
        if (surface_.scene_pointer==ScenePointer::none) return false;
        return action==PointerAction::activate ||
            (surface_.scene_pointer==ScenePointer::battle_commands &&
             (action==PointerAction::increment || action==PointerAction::decrement));
    }
    void emit_scene_pick(PointerAction action,std::uint64_t frame,int x,int y) {
        const auto shown=shown_scene_ ? shown_scene_ : surface_.frame;
        PointerCommand command{action,surface_.generation,frame,x,y,shown};
        if (mixed_scene_) {
            // The field can compare two endpoint floor picks. Battle hit
            // geometry is available for original pictures only.
            if (surface_.scene_pointer!=ScenePointer::field || !world_right_frame_) return;
            command.world_left_frame=shown;
            command.presented_frame=world_right_frame_;
        }
        emit(command);
    }
    bool queue_command(const PointerCommand &command) {
        // A field click replaces the current destination or an awaiting pick.
        if(command.action==PointerAction::position ||
           (surface_.scene_pointer==ScenePointer::field && command.action==PointerAction::activate)) {
            size_=1;commands_[0]=command;return true;
        }
        if(size_==commands_.size())return false;
        commands_[size_++]=command;return true;
    }
    void emit(const PointerCommand &command) {
        if(event_sink_)event_sink_({command,epoch_,environment_.viewport_revision,surface_.drag_owner,
            environment_.widescreen,surface_.drag_regions,surface_.space});else queue_command(command);
    }
    unsigned playout_ticks_locked(std::uint64_t source) const {
        return source && source==original_scene_ ? original_playout_ticks_ : 0;
    }
    bool admitted() const {
        return surface_admitted_ && allowed() && space_available() && surface_.kind!=SurfaceKind::none && surface_.generation;
    }
    bool field_cancel_available() const {
        // Stopping a current walk has no spatial hit to prove.
        return surface_.scene_pointer==ScenePointer::field && surface_.can_cancel && admitted();
    }
    bool fresh(std::uint64_t frame) const {
        if (!admitted() || frame<surface_.frame) return false;
        if (surface_geometry_)
            return surface_.geometry_serial==surface_geometry_->identity.serial && surface_.geometry_image==surface_geometry_->image &&
                (surface_geometry_==shown_geometry_ || same_visible_ui(surface_geometry_,shown_geometry_)) &&
                surface_geometry_->identity.viewport==environment_.viewport_revision &&
                surface_geometry_->identity.source==surface_.frame;
        return frame-surface_.frame<=2+surface_playout_ticks_ ||
            (surface_.scene_pointer!=ScenePointer::none && original_scene_>surface_.frame && frame>=original_scene_ &&
             frame-original_scene_<=2+original_playout_ticks_);
    }
    bool contains_geometry(int x,int y) const {
        const auto &g=*surface_geometry_;
        if (!g.count || g.count>g.bounds.size()) return false;
        for(unsigned i=0;i<g.count;++i) if(g.bounds[i].contains(x,y)) return true;
        return false;
    }
    std::mutex mutex_;
    std::function<void(const PointerDispatch &)> event_sink_;
    Surface surface_{};
    HostEnvironment environment_{};
    std::uint32_t scene_timeline_{};
    std::uint64_t shown_scene_{},original_scene_{},world_right_frame_{};
    unsigned surface_playout_ticks_{},original_playout_ticks_{};
    bool mixed_scene_{};
    GeometryReceipt shown_geometry_;
    GeometryReceipt surface_geometry_;
    bool surface_admitted_{};
    std::array<PointerCommand, 16> commands_{};
    unsigned size_{};
};
inline PointerBridge &pointer_bridge() { static PointerBridge bridge; return bridge; }
} // namespace desktop_input



