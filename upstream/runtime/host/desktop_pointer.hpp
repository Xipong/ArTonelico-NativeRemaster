#pragma once

// SDL -> native-UI transport only. Actual widget hit tests, eligibility and
// selection belong to the EE/native pointer consumer, never to this header.
#include "../runtime/include/native_input_protocol.hpp"
#include "native_input_coordinates.hpp"
#include "input/pointer_queue.hpp"
#include "input/scene_publication.hpp"
#include "ps2/latest_value.hpp"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <concepts>
#include <limits>
#include <mutex>
#include <functional>
#include <utility>

namespace desktop_input {
// Separate from click-surface generations: selection changes must not turn a
// held navigation key into synthetic release/press edges.
struct SettingsKeyboardScope {
    std::uint32_t header{};
    std::uint64_t epoch{};
    bool preview{}, recovery{};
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
        if(!settings_.header || !env.allowed() ||
           env.viewport_revision!=settings_viewport_)return false;
        finish_pending_=true;
        return true;
    }
    bool take_settings_finish(SettingsKeyboardScope settings) {
        std::lock_guard lock(mutex_);
        if(!finish_pending_ || settings_.header!=settings.header || settings_.epoch!=settings.epoch)return false;
        // An ordinary edit can settle before Escape. A rollback changes what
        // Escape would do, so consume the old press without acting on it.
        finish_pending_=false;
        return settings_==settings;
    }
    bool fresh(std::uint64_t frame) const {
        const auto granted=frame_.load(std::memory_order_relaxed);
        return granted!=invalid_frame && frame>=granted && frame-granted<=2;
    }
    bool active(std::uint64_t frame,const HostEnvironment &environment) {
        std::lock_guard lock(mutex_);
        return fresh(frame) && environment.allowed() &&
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
        auto lock=lock_input();event_sink_=std::move(sink);
    }
    bool submit(const PointerDispatch &dispatch,std::uint64_t frame) {
        auto lock=lock_input();
        const auto &command=dispatch.command;
        if (dispatch.epoch != queue_.command_epoch(command.action)) return false;
        const bool stop_field=command.action==PointerAction::cancel && field_cancel_available();
        if ((!stop_field && !fresh(frame)) || command.frame > frame || frame - command.frame > 2 ||
            (command.action == PointerAction::cancel && !surface_.can_cancel)) return false;
        if (command.action == PointerAction::cancel) queue_.clear();
        return queue_command(command);
    }
    void publish_environment(const HostEnvironment &environment) {
        auto lock=lock_input();
        if(!environment.allowed() || !environment.same_viewport(environment_)) {
            keyboard_navigation().revoke_context();
            queue_.retire();
            surface_admitted_ = false;
        }
        environment_ = environment;
        source_environments_.publish(environment);
    }
    HostEnvironment environment() {
        auto lock=lock_input();
        return environment_;
    }
    // The source adapter samples host focus and viewport at guest draw and
    // tick boundaries. An SDL event in progress cannot hold up these reads.
    HostEnvironment source_environment() {
        if(auto *value=source_environments_.observe())ee_environment_=*value;
        return ee_environment_;
    }
    void publish(Surface surface,GeometryReceipt geometry={}) {
        auto lock=lock_input();
        if (!surface.generation) {
            surface = {};
            geometry.reset();
        }
        const bool new_context = !surface.generation || surface.kind != surface_.kind ||
            surface.space != surface_.space || surface.scene_pointer != surface_.scene_pointer ||
            !same_action_map(surface_geometry_,geometry);
        // A retained menu can lose Back or wheel support while an activation
        // is in flight. Revoke only the affected commands in both queues.
        queue_.retire(new_context || surface.generation != surface_.generation,
                        new_context || surface.drag_owner != surface_.drag_owner ||
                            (surface.drag_owner && surface.drag_regions != surface_.drag_regions),
                        surface_.can_cancel && !surface.can_cancel,
                        surface_.can_adjust != surface.can_adjust);
        if (surface_.can_hover && !surface.can_hover) queue_.retire_hover();
        surface_ = surface;
        surface_history_ticks_=history_ticks_locked(surface.frame);
        surface_geometry_=std::move(geometry);
        // A late source ACK cannot restore input after display loss. Require
        // a visible image before accepting a new publication in that case.
        // Startup and independent menus may have no scene history at all.
        surface_admitted_ = environment_.allowed() && environment_.supports(surface_.space) && !scene_.awaiting_picture();
    }
    // An unchanged native settings page may reach the display before the
    // next ACK is drained. Extend only the already admitted range. Never
    // publish a surface or revive input after a focus or viewport change.
    bool extend_settings_source(std::uint64_t generation,std::uint64_t first,std::uint64_t next,
                                std::uint64_t viewport,bool wide) {
        auto lock=lock_input();
        if (!surface_.equivalent_through || next>UINT32_MAX ||
            std::uint64_t(surface_.equivalent_through)+1!=next ||
            surface_.generation!=generation || surface_.frame!=first ||
            surface_.kind!=SurfaceKind::menu || surface_.space!=PointerSpace::source_scene ||
            surface_.scene_pointer!=ScenePointer::none || surface_geometry_ ||
            environment_.viewport_revision!=viewport || environment_.widescreen!=wide ||
            !fresh(next))return false;
        surface_.equivalent_through=static_cast<std::uint32_t>(next);
        return true;
    }
    // Native input supersedes both queues. Keep the acknowledged picture
    // available for the next physical event, even without another Present.
    void discard_commands(std::uint64_t generation) {
        auto lock=lock_input();
        if (generation && generation==surface_.generation) queue_.retire();
    }
    void clear() {
        auto lock=lock_input();
        surface_ = {};
        surface_geometry_.reset();
        queue_.retire();
        surface_admitted_ = false;
    }
    // Every successful output publishes its actual visual camera. EE source
    // admission can trail this receipt; no endpoint-pair agreement is needed.
    void shown_scene(std::uint32_t timeline,std::uint64_t source,VisualCamera camera={},
                     GeometryReceipt geometry={},unsigned history_ticks=1) {
        scene_.publish(timeline,{source,camera,std::move(geometry),std::min(history_ticks,1u)});
    }
    bool field_scene_current(std::uint64_t source) {
        auto lock=lock_input();
        return environment_.allowed() && field_scene_current_locked(source);
    }
    std::uint64_t displayed_source() {
        auto lock=lock_input();
        return scene_.shown().source;
    }
    unsigned source_history_ticks(std::uint64_t source) {
        auto lock=lock_input();
        return history_ticks_locked(source);
    }
    void reset_scene_timeline(std::uint32_t timeline) {
        auto lock=lock_input();
        scene_.reset(timeline);
        if (surface_.scene_pointer != ScenePointer::none) {
            queue_.retire();
            surface_admitted_ = false;
        }
        surface_history_ticks_=0;
    }
    void forget_scene() { scene_.forget(); }
    bool image_current(const GeometryReceipt &image) {
        auto lock=lock_input();
        return image && same_action_map(image,scene_.shown().geometry) && environment_.allowed() &&
            image->identity.viewport==environment_.viewport_revision;
    }
    bool image_fresh(std::uint64_t frame,std::uint64_t source) {
        auto lock=lock_input();
        return surface_.frame==source && fresh(frame);
    }
    std::uint64_t hover_epoch() { auto lock=lock_input(); return queue_.command_epoch(PointerAction::hover); }
    void cancel_hover() { auto lock=lock_input(); queue_.retire_hover(); }
    void cancel_drag() { auto lock=lock_input();cancel_drag_locked(); }
    // Normalize under the same lock that selects the live surface. A source
    // menu uses the original fitted scene; native UI owns the whole window.
    // The supplied scene rectangle belongs to the host publication revision.
    PointerResult click_window(std::uint64_t frame,int x,int y,ClientViewport scene,std::uint64_t revision,bool right) {
        auto lock=lock_input();
        // The entire focused client can stop a field route, including the bars.
        if (right && revision==environment_.viewport_revision && field_cancel_available() &&
            x>=0 && y>=0 && x<environment_.client_width && y<environment_.client_height)
            return click_locked(frame,0,0,true);
        int nx=0,ny=0;
        if(!window_point(x,y,scene,revision,nx,ny)) { queue_.retire_hover(); return {true,0,0}; }
        return click_locked(frame,nx,ny,right);
    }
    void hover_window(std::uint64_t frame,int x,int y,ClientViewport scene,std::uint64_t revision) {
        auto lock=lock_input();
        // An unpressed motion also ends a capture whose UP was lost.
        cancel_drag_locked();
        queue_.retire_hover();
        if (!surface_.can_hover || !fresh(frame)) return;
        int nx=0,ny=0;
        if (!window_point(x,y,scene,revision,nx,ny) || (surface_geometry_ && !surface_geometry_->contains(nx,ny))) return;
        if (uses_scene_picture(PointerAction::hover)) emit_scene_pick(PointerAction::hover,frame,nx,ny);
        else emit({PointerAction::hover,surface_.generation,frame,nx,ny,surface_.frame,queue_.command_epoch(PointerAction::hover)});
    }
    PointerResult drag_window(std::uint64_t frame,int x,int y,ClientViewport scene,std::uint64_t revision,bool release=false) {
        auto lock=lock_input();
        int nx=0,ny=0;
        if(!window_point(x,y,scene,revision,nx,ny)){cancel_drag_locked();return {true,0,0};}
        return drag_locked(frame,nx,ny,release);
    }
    // Resolve fractional motion under the same lock as its destination.
    // Replacing a menu between these steps must not carry a partial turn over.
    template<std::invocable<std::uint64_t> Resolve>
    PointerResult wheel_window(std::uint64_t frame,int x,int y,ClientViewport scene,std::uint64_t revision,Resolve resolve) {
        auto lock=lock_input();
        int nx=0,ny=0;
        if(!window_point(x,y,scene,revision,nx,ny)) { queue_.retire_hover(); return {true,0,0}; }
        const int steps=resolve(surface_.kind==SurfaceKind::none ? 0 : queue_.command_epoch(PointerAction::increment));
        return steps ? wheel_locked(frame,nx,ny,steps) : PointerResult{true,0,0};
    }
    PointerResult wheel_window(std::uint64_t frame,int x,int y,ClientViewport scene,std::uint64_t revision,int steps) {
        return wheel_window(frame,x,y,scene,revision,[steps](std::uint64_t){return steps;});
    }
    PointerResult drag(std::uint64_t frame,int x,int y,bool release=false) {
        auto lock=lock_input();
        return drag_locked(frame,x,y,release);
    }
    PointerResult click(std::uint64_t frame,int x,int y,bool right) {
        auto lock=lock_input();
        return click_locked(frame,x,y,right);
    }
    PointerResult wheel(std::uint64_t frame,int x,int y,int direction) {
        auto lock=lock_input();
        return wheel_locked(frame,x,y,direction);
    }
private:
    PointerResult drag_locked(std::uint64_t frame,int x,int y,bool release) {
        if (!queue_.target()) return {};
        PointerResult result{true,0,surface_.generation};
        if(!fresh(frame) || x<0 || y<0 || x>=65536 || y>=65536) {cancel_drag_locked();return result;}
        // Captured movement stays on its original target, never another row.
        queue_position(frame,x,y);
        if (release) queue_.release();
        return result;
    }
    PointerResult click_locked(std::uint64_t frame,int x,int y,bool right) {
        if (right) queue_.retire();
        else queue_.retire_hover();
        if (!(right && field_cancel_available()) && !fresh(frame)) return {surface_.kind != SurfaceKind::none, 0, 0};
        PointerResult result{true, 0, surface_.generation};
        if (x < 0 || y < 0 || x >= 65536 || y >= 65536) return result;
        if (!right && surface_geometry_ && !surface_geometry_->contains(x,y)) return result;
        const auto action=right ? PointerAction::cancel : PointerAction::activate;
        if ((!right || surface_.can_cancel) && uses_scene_picture(action)) {
            emit_scene_pick(action,frame,x,y);
            return result;
        }
        if(!right && surface_.kind==SurfaceKind::menu && surface_.drag_owner && environment_.allowed()) {
            for(const auto &r:surface_.drag_regions)if(r.target && x>=r.bounds[0] && x<r.bounds[2] && y>=r.bounds[1] && y<r.bounds[3]) {
                queue_.capture(r.target);
                queue_position(frame,x,y);return result;
            }
        }
        if (surface_.kind == SurfaceKind::dialogue) {
            if (right ? surface_.can_cancel : surface_.can_advance)
                result.buttons = static_cast<std::uint16_t>(1u << (right ? 14 : 13));
        } else if ((!right || surface_.can_cancel) && queue_.room()) {
            emit({right ? PointerAction::cancel : PointerAction::activate,
                  surface_.generation, frame, x, y, surface_.frame});
        }
        return result;
    }
    PointerResult wheel_locked(std::uint64_t frame,int x,int y,int direction) {
        queue_.retire_hover();
        if(surface_.kind!=SurfaceKind::menu || !surface_.can_adjust)return {};
        PointerResult result{true,0,surface_.generation};
        if(!fresh(frame) || !direction || x<0 || y<0 || x>=65536 || y>=65536 || !queue_.room())return result;
        const auto action=direction>0 ? PointerAction::increment : PointerAction::decrement;
        // The battle selector changes the ACKed target or ring. Multiple
        // detents cannot act on the next choice before it has been shown.
        if (uses_scene_picture(action)) {
            emit_scene_pick(action,frame,x,y);
        } else {
            const auto room = int(queue_.room());
            const int steps = std::clamp(direction, -room, room);
            for (int n=0; n<std::abs(steps); ++n)
                emit({action,surface_.generation,frame,x,y,surface_.frame});
        }
        return result;
    }
public:
    bool dialogue_current(std::uint64_t frame, std::uint64_t generation, bool cancel) {
        auto lock=lock_input();
        return fresh(frame) && surface_.generation == generation && surface_.kind == SurfaceKind::dialogue &&
               (cancel ? surface_.can_cancel : surface_.can_advance);
    }
    bool take(std::uint64_t frame, std::uint64_t generation, PointerCommand &out, bool scroll_only = false) {
        return take_if(frame,generation,out,[scroll_only](PointerAction action) {
            return !scroll_only || is_wheel(action);
        });
    }
    template<std::predicate<PointerAction> Accept>
    bool take_if(std::uint64_t frame,std::uint64_t generation,PointerCommand &out,Accept accept) {
        auto lock=lock_input();
        // A late reader cannot retire a newer menu's input. Publication,
        // viewport and focus changes already revoke their own commands.
        if (!queue_.front() || generation != surface_.generation || frame < surface_.frame) return false;
        const bool current=fresh(frame);
        if (!current && !field_cancel_available()) { queue_.clear(); return false; }
        while (const auto *next = queue_.front()) {
            const auto &command = *next;
            if (command.frame > frame) return false;
            const bool live = (command.action == PointerAction::position || command.generation == generation) &&
                frame - command.frame <= 2 &&
                (command.action != PointerAction::position || command.gesture == queue_.gesture());
            if (live && uses_scene_picture(command.action) &&
                (!current || command.presented_frame>surface_.frame)) return false;
            // Separate wheel, confirm and cancel reads must leave each other's
            // live event at the head until its original handler runs.
            if (live && !accept(command.action)) return false;
            queue_.pop();
            if (!live || (command.action == PointerAction::cancel && !surface_.can_cancel)) continue;
            out = command;
            if (out.action == PointerAction::position) out.generation = generation;
            return true;
        }
        return false;
    }
private:
    void cancel_drag_locked() { if (queue_.target()) queue_.retire(); }
    bool window_point(int x,int y,ClientViewport scene,std::uint64_t revision,int &nx,int &ny) const {
        if(!revision || revision!=environment_.viewport_revision || !environment_.supports(surface_.space))return false;
        const auto viewport=surface_.space==PointerSpace::native_canvas
            ? ClientViewport{0,0,environment_.client_width,environment_.client_height}:scene;
        return normalize_pointer(viewport,x,y,nx,ny);
    }
    void queue_position(std::uint64_t frame,int x,int y) {
        // Coalesce movement without losing the most recent release position.
        // Position owns the queue for the duration of one physical gesture.
        emit({PointerAction::position,surface_.generation,frame,x,y,surface_.frame,queue_.gesture(),queue_.target()});
    }
    bool uses_scene_picture(PointerAction action) const {
        if (surface_.scene_pointer==ScenePointer::none) return false;
        return action==PointerAction::activate || action==PointerAction::hover ||
            (action==PointerAction::cancel && surface_.scene_pointer==ScenePointer::battle_targets) ||
            (surface_.scene_pointer!=ScenePointer::field && is_wheel(action));
    }
    void emit_scene_pick(PointerAction action,std::uint64_t frame,int x,int y) {
        const auto shown=scene_.shown().source ? scene_.shown().source : surface_.frame;
        PointerCommand command{action,surface_.generation,frame,x,y,shown};
        if(action==PointerAction::hover) command.gesture=queue_.command_epoch(PointerAction::hover);
        if(surface_.scene_pointer==ScenePointer::field) {
            if(!scene_.shown().camera)return;
            command.visual_camera=scene_.shown().camera;
        }
        emit(command);
    }
    bool queue_command(const PointerCommand &command) {
        // A field click replaces the current destination or an awaiting pick.
        return queue_.push(command,surface_.scene_pointer==ScenePointer::field &&
                                   command.action==PointerAction::activate);
    }
    void emit(const PointerCommand &command) {
        if (event_sink_) event_sink_({command, queue_.command_epoch(command.action)});
        else queue_command(command);
    }
    bool field_scene_current_locked(std::uint64_t source) const {
        return source && source==scene_.shown().source && static_cast<bool>(scene_.shown().camera);
    }
    unsigned history_ticks_locked(std::uint64_t source) const {
        return source && source==scene_.shown().source ? scene_.shown().history_ticks : 0;
    }
    bool admitted() const {
        return surface_admitted_ && environment_.allowed() && environment_.supports(surface_.space) && surface_.kind!=SurfaceKind::none && surface_.generation;
    }
    bool field_cancel_available() const {
        // Stopping a current walk has no spatial hit to prove.
        return surface_.scene_pointer==ScenePointer::field && surface_.can_cancel && admitted();
    }
    bool fresh(std::uint64_t frame) const {
        if (!admitted() || frame<surface_.frame) return false;
        const auto &shown=scene_.shown();
        if (surface_.equivalent_through)
            return surface_.frame<=shown.source && shown.source<=surface_.equivalent_through;
        if (surface_geometry_)
            return same_action_map(surface_geometry_,shown.geometry) &&
                surface_geometry_->identity.viewport==environment_.viewport_revision &&
                surface_geometry_->identity.source==surface_.frame;
        if (surface_.scene_pointer==ScenePointer::field && field_scene_current_locked(surface_.frame)) return true;
        // A battle click carries the exact displayed frame. A new picture can
        // arrive before its ACK is drained; take_if waits for that receipt.
        if ((surface_.scene_pointer==ScenePointer::battle_commands || surface_.scene_pointer==ScenePointer::battle_targets) &&
            shown.source>=surface_.frame && frame>=shown.source) return true;
        return frame-surface_.frame<=2+surface_history_ticks_ ||
            (surface_.scene_pointer!=ScenePointer::none && shown.source>surface_.frame && frame>=shown.source &&
             frame-shown.source<=2+shown.history_ticks);
    }
    ScenePublication scene_;
    ps2::LatestValue<HostEnvironment> source_environments_;
    HostEnvironment ee_environment_{}; // single EE reader

    std::unique_lock<std::mutex> lock_input() {
        std::unique_lock lock(mutex_);
        if(scene_.refresh()) {
            queue_.retire();
            surface_admitted_=false;
            surface_history_ticks_=0;
        }
        return lock;
    }
    std::mutex mutex_;
    std::function<void(const PointerDispatch &)> event_sink_;
    Surface surface_{};
    HostEnvironment environment_{};
    unsigned surface_history_ticks_{};
    GeometryReceipt surface_geometry_;
    bool surface_admitted_{};
    PointerQueue<16> queue_;
};
inline PointerBridge &pointer_bridge() { static PointerBridge bridge; return bridge; }
} // namespace desktop_input

