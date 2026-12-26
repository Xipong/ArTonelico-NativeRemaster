#pragma once

// SDL -> native-UI transport only. Actual widget hit tests, eligibility and
// selection belong to the EE/native pointer consumer, never to this header.
#include "../runtime/include/native_input_protocol.hpp"
#include "native_input_coordinates.hpp"
#include <array>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <concepts>
#include <limits>
#include <mutex>
#include <functional>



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
        if(!settings_.header || !env.published || !env.focused || !env.viewport_revision ||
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
        auto lock=lock_input();event_sink_=std::move(sink);
    }
    bool submit(const PointerDispatch &dispatch,std::uint64_t frame) {
        auto lock=lock_input();
        const auto &command=dispatch.command;
        if (dispatch.epoch != command_epoch(command.action)) return false;
        const bool stop_field=command.action==PointerAction::cancel && field_cancel_available();
        if ((!stop_field && !fresh(frame)) || command.frame > frame || frame - command.frame > 2 ||
            (command.action == PointerAction::cancel && !surface_.can_cancel)) return false;
        if (command.action == PointerAction::cancel) size_ = 0;
        return queue_command(command);
    }
    void publish_environment(const HostEnvironment &environment) {
        auto lock=lock_input();
        const bool changed=environment.viewport_revision!=environment_.viewport_revision || environment.widescreen!=environment_.widescreen ||
            environment.client_width!=environment_.client_width || environment.client_height!=environment_.client_height ||
            environment.drawable_width!=environment_.drawable_width || environment.drawable_height!=environment_.drawable_height;
        if(!environment.published || !environment.focused || !environment.viewport_revision || changed) {
            keyboard_navigation().revoke_context();
            retire_commands();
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
        retire_commands(new_context || surface.generation != surface_.generation,
                        new_context || surface.drag_owner != surface_.drag_owner ||
                            (surface.drag_owner && surface.drag_regions != surface_.drag_regions),
                        surface_.can_cancel && !surface.can_cancel,
                        surface_.can_adjust != surface.can_adjust);
        if (surface_.can_hover && !surface.can_hover) retire_hover_locked();
        surface_ = surface;
        surface_history_ticks_=history_ticks_locked(surface.frame);
        surface_geometry_=std::move(geometry);
        // A late source ACK cannot restore input after display loss. Require
        // a visible image before accepting a new publication in that case.
        // Startup and independent menus may have no scene history at all.
        surface_admitted_ = allowed() && space_available() && (!observed_forget_ || shown_scene_);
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
        if (generation && generation==surface_.generation) retire_commands();
    }
    void clear() {
        auto lock=lock_input();
        surface_ = {};
        surface_geometry_.reset();
        retire_commands();
        surface_admitted_ = false;
    }
    // Every successful output publishes its actual visual camera. EE source
    // admission can trail this receipt; no endpoint-pair agreement is needed.
    void shown_scene(std::uint32_t timeline,std::uint64_t source,VisualCamera camera={},
                     GeometryReceipt geometry={},unsigned history_ticks=1) {
        const auto context=graphics_scene_context();
        if(!source || timeline!=context.timeline || source<graphics_source_)return;
        graphics_source_=source;
        scenes_.publish({context,graphics_forget_,source,camera,std::move(geometry),std::min(history_ticks,1u)});
    }
    bool field_scene_current(std::uint64_t source) {
        auto lock=lock_input();
        return allowed() && field_scene_current_locked(source);
    }
    std::uint64_t displayed_source() {
        auto lock=lock_input();
        return shown_scene_;
    }
    unsigned source_history_ticks(std::uint64_t source) {
        auto lock=lock_input();
        return history_ticks_locked(source);
    }
    void reset_scene_timeline(std::uint32_t timeline) {
        auto lock=lock_input();
        const auto context=scene_context_.load(std::memory_order_relaxed);
        scene_context_.store({timeline,context.revision+1},std::memory_order_release);
        observed_forget_=0;
        shown_scene_=0;shown_camera_={};
        if (surface_.scene_pointer != ScenePointer::none) {
            retire_commands();
            surface_admitted_ = false;
        }
        surface_history_ticks_=shown_history_ticks_=0;
        shown_geometry_.reset();
    }
    void forget_scene() {
        const auto context=graphics_scene_context();
        graphics_source_=0;
        scenes_.publish({context,++graphics_forget_,0,{},{},0});
    }
    bool image_current(const GeometryReceipt &image) {
        auto lock=lock_input();
        return image && same_action_map(image,shown_geometry_) && allowed() &&
            image->identity.viewport==environment_.viewport_revision;
    }
    bool image_fresh(std::uint64_t frame,std::uint64_t source) {
        auto lock=lock_input();
        return surface_.frame==source && fresh(frame);
    }
    std::uint64_t hover_epoch() { auto lock=lock_input(); return hover_epoch_; }
    void cancel_hover() { auto lock=lock_input(); retire_hover_locked(); }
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
        if(!window_point(x,y,scene,revision,nx,ny)) { retire_hover_locked(); return {true,0,0}; }
        return click_locked(frame,nx,ny,right);
    }
    void hover_window(std::uint64_t frame,int x,int y,ClientViewport scene,std::uint64_t revision) {
        auto lock=lock_input();
        // An unpressed motion also ends a capture whose UP was lost.
        cancel_drag_locked();
        retire_hover_locked();
        if (!surface_.can_hover || !fresh(frame)) return;
        int nx=0,ny=0;
        if (!window_point(x,y,scene,revision,nx,ny) || (surface_geometry_ && !contains_geometry(nx,ny))) return;
        if (uses_scene_picture(PointerAction::hover)) emit_scene_pick(PointerAction::hover,frame,nx,ny);
        else emit({PointerAction::hover,surface_.generation,frame,nx,ny,surface_.frame,hover_epoch_});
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
        if(!window_point(x,y,scene,revision,nx,ny)) { retire_hover_locked(); return {true,0,0}; }
        const int steps=resolve(surface_.kind==SurfaceKind::none ? 0 : wheel_epoch_);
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
        if (!captured_target_) return {};
        PointerResult result{true,0,surface_.generation};
        if(!fresh(frame) || x<0 || y<0 || x>=65536 || y>=65536) {cancel_drag_locked();return result;}
        // Captured movement stays on its original target, never another row.
        queue_position(frame,x,y);
        if (release) captured_target_ = 0;
        return result;
    }
    PointerResult click_locked(std::uint64_t frame,int x,int y,bool right) {
        if (right) retire_commands();
        else retire_hover_locked();
        if (!(right && field_cancel_available()) && !fresh(frame)) return {surface_.kind != SurfaceKind::none, 0, 0};
        PointerResult result{true, 0, surface_.generation};
        if (x < 0 || y < 0 || x >= 65536 || y >= 65536) return result;
        if (!right && surface_geometry_ && !contains_geometry(x,y)) return result;
        const auto action=right ? PointerAction::cancel : PointerAction::activate;
        if ((!right || surface_.can_cancel) && uses_scene_picture(action)) {
            emit_scene_pick(action,frame,x,y);
            return result;
        }
        if(!right && surface_.kind==SurfaceKind::menu && surface_.drag_owner && allowed()) {
            for(const auto &r:surface_.drag_regions)if(r.target && x>=r.bounds[0] && x<r.bounds[2] && y>=r.bounds[1] && y<r.bounds[3]) {
                if(!++gesture_)++gesture_;
                captured_target_ = r.target;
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
        retire_hover_locked();
        if(surface_.kind!=SurfaceKind::menu || !surface_.can_adjust)return {};
        PointerResult result{true,0,surface_.generation};
        if(!fresh(frame) || !direction || x<0 || y<0 || x>=65536 || y>=65536 || size_==commands_.size())return result;
        const auto action=direction>0 ? PointerAction::increment : PointerAction::decrement;
        // The battle selector changes the ACKed target or ring. Multiple
        // detents cannot act on the next choice before it has been shown.
        if (uses_scene_picture(action)) {
            emit_scene_pick(action,frame,x,y);
        } else {
            const auto room = int(commands_.size() - size_);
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
        if (!size_ || generation != surface_.generation || frame < surface_.frame) return false;
        const bool current=fresh(frame);
        if (!current && !field_cancel_available()) { size_ = 0; return false; }
        while (size_) {
            const auto &command = queued(0);
            if (command.frame > frame) return false;
            const bool live = (command.action == PointerAction::position || command.generation == generation) &&
                frame - command.frame <= 2 &&
                (command.action != PointerAction::position || command.gesture == gesture_);
            if (live && uses_scene_picture(command.action) &&
                (!current || command.presented_frame>surface_.frame)) return false;
            // Separate wheel, confirm and cancel reads must leave each other's
            // live event at the head until its original handler runs.
            if (live && !accept(command.action)) return false;
            head_ = (head_ + 1) % unsigned(commands_.size());
            --size_;
            if (!live || (command.action == PointerAction::cancel && !surface_.can_cancel)) continue;
            out = command;
            if (out.action == PointerAction::position) out.generation = generation;
            return true;
        }
        return false;
    }
private:
    std::uint32_t captured_target_{};
    std::uint64_t gesture_{},activate_epoch_{},cancel_epoch_{},wheel_epoch_{},hover_epoch_{};
    bool allowed() const {return environment_.published && environment_.focused && environment_.viewport_revision;}
    bool space_available() const {
        return surface_.space==PointerSpace::source_scene ||
            (surface_.space==PointerSpace::native_canvas &&
             environment_.client_width>0 && environment_.client_height>0 &&
             environment_.drawable_width>0 && environment_.drawable_height>0);
    }
    static bool is_wheel(PointerAction action) {
        return action==PointerAction::increment || action==PointerAction::decrement;
    }
    // Clicks belong to one surface publication. A slider gesture can span
    // redraws until its source owner, hit region or coordinate space changes.
    std::uint64_t command_epoch(PointerAction action) const {
        if (action == PointerAction::hover) return hover_epoch_;
        if (action == PointerAction::cancel) return cancel_epoch_;
        if (is_wheel(action)) return wheel_epoch_;
        return action == PointerAction::position ? gesture_ : activate_epoch_;
    }
    // Hover is replaceable motion. A newer point, a click or another input
    // device retires it even if the ordered host dispatcher still holds it.
    void retire_hover_locked() {
        ++hover_epoch_;
        if (size_ && queued(size_-1).action == PointerAction::hover) --size_;
    }
    void retire_commands(bool clicks = true, bool drag = true, bool cancel = false, bool wheel = false) {
        if (!clicks && !drag && !cancel && !wheel) return;
        if (clicks) { ++activate_epoch_; retire_hover_locked(); }
        if (clicks || cancel) ++cancel_epoch_;
        if (clicks || wheel) ++wheel_epoch_;
        if (drag) {
            captured_target_ = 0;
            ++gesture_;
        }
        if (clicks && drag) {
            size_ = 0;
        } else {
            unsigned keep = 0;
            for (unsigned i = 0; i < size_; ++i) {
                const auto action = queued(i).action;
                if (action == PointerAction::position ? drag : clicks) continue;
                if ((cancel && action == PointerAction::cancel) || (wheel && is_wheel(action))) continue;
                if (keep != i) queued(keep) = queued(i);
                ++keep;
            }
            size_ = keep;
        }
    }
    void cancel_drag_locked() { if (captured_target_) retire_commands(); }
    bool window_point(int x,int y,ClientViewport scene,std::uint64_t revision,int &nx,int &ny) const {
        if(!revision || revision!=environment_.viewport_revision || !space_available())return false;
        const auto viewport=surface_.space==PointerSpace::native_canvas
            ? ClientViewport{0,0,environment_.client_width,environment_.client_height}:scene;
        return normalize_pointer(viewport,x,y,nx,ny);
    }
    void queue_position(std::uint64_t frame,int x,int y) {
        // Coalesce movement without losing the most recent release position.
        // Position owns the queue for the duration of one physical gesture.
        emit({PointerAction::position,surface_.generation,frame,x,y,surface_.frame,gesture_,captured_target_});
    }
    bool uses_scene_picture(PointerAction action) const {
        if (surface_.scene_pointer==ScenePointer::none) return false;
        return action==PointerAction::activate || action==PointerAction::hover ||
            (action==PointerAction::cancel && surface_.scene_pointer==ScenePointer::battle_targets) ||
            (surface_.scene_pointer!=ScenePointer::field && is_wheel(action));
    }
    void emit_scene_pick(PointerAction action,std::uint64_t frame,int x,int y) {
        const auto shown=shown_scene_ ? shown_scene_ : surface_.frame;
        PointerCommand command{action,surface_.generation,frame,x,y,shown};
        if(action==PointerAction::hover) command.gesture=hover_epoch_;
        if(surface_.scene_pointer==ScenePointer::field) {
            if(!shown_camera_)return;
            command.visual_camera=shown_camera_;
        }
        emit(command);
    }
    bool queue_command(const PointerCommand &command) {
        // Discrete commands take priority over pending hover even when host
        // dispatch is deferred. There can only be one hover, at the tail.
        if (size_ && queued(size_-1).action == PointerAction::hover) --size_;
        // A field click replaces the current destination or an awaiting pick.
        if(command.action==PointerAction::position ||
           (surface_.scene_pointer==ScenePointer::field && command.action==PointerAction::activate)) {
            size_=0;
        }
        if(size_==commands_.size())return false;
        queued(size_++)=command;
        return true;
    }
    void emit(const PointerCommand &command) {
        if (event_sink_) event_sink_({command, command_epoch(command.action)});
        else queue_command(command);
    }
    bool field_scene_current_locked(std::uint64_t source) const {
        return source && source==shown_scene_ && static_cast<bool>(shown_camera_);
    }
    unsigned history_ticks_locked(std::uint64_t source) const {
        return source && source==shown_scene_ ? shown_history_ticks_ : 0;
    }
    bool admitted() const {
        return surface_admitted_ && allowed() && space_available() && surface_.kind!=SurfaceKind::none && surface_.generation;
    }
    // A redraw can replace the color or source frame without changing any
    // action. Surfaces without a renderer receipt use their own generation.
    static bool same_action_map(const GeometryReceipt &a,const GeometryReceipt &b) {
        return a==b || same_visible_ui(a,b);
    }
    bool field_cancel_available() const {
        // Stopping a current walk has no spatial hit to prove.
        return surface_.scene_pointer==ScenePointer::field && surface_.can_cancel && admitted();
    }
    bool fresh(std::uint64_t frame) const {
        if (!admitted() || frame<surface_.frame) return false;
        if (surface_.equivalent_through)
            return surface_.frame<=shown_scene_ && shown_scene_<=surface_.equivalent_through;
        if (surface_geometry_)
            return same_action_map(surface_geometry_,shown_geometry_) &&
                surface_geometry_->identity.viewport==environment_.viewport_revision &&
                surface_geometry_->identity.source==surface_.frame;
        if (surface_.scene_pointer==ScenePointer::field && field_scene_current_locked(surface_.frame)) return true;
        // A battle click carries the exact displayed frame. A new picture can
        // arrive before its ACK is drained; take_if waits for that receipt.
        if ((surface_.scene_pointer==ScenePointer::battle_commands || surface_.scene_pointer==ScenePointer::battle_targets) &&
            shown_scene_>=surface_.frame && frame>=shown_scene_) return true;
        return frame-surface_.frame<=2+surface_history_ticks_ ||
            (surface_.scene_pointer!=ScenePointer::none && shown_scene_>surface_.frame && frame>=shown_scene_ &&
             frame-shown_scene_<=2+shown_history_ticks_);
    }
    bool contains_geometry(int x,int y) const {
        const auto &g=*surface_geometry_;
        if (!g.count || g.count>g.bounds.size()) return false;
        for(unsigned i=0;i<g.count;++i) if(g.bounds[i].contains(x,y)) return true;
        return false;
    }
    struct SceneContext {
        std::uint32_t timeline{},revision{};
        bool operator==(const SceneContext &) const = default;
    };
    struct ShownScene {
        SceneContext context;
        std::uint64_t forget{},source{};
        VisualCamera camera;
        GeometryReceipt geometry;
        unsigned history_ticks{};
    };
    static_assert(std::atomic<SceneContext>::is_always_lock_free);
    std::atomic<SceneContext> scene_context_{SceneContext{}};
    SceneContext graphics_context_{};
    std::uint64_t graphics_forget_{},graphics_source_{},observed_forget_{};
    // One writer and one reader each own a slot. Exchanging with the middle
    // slot publishes a complete value. A suspended owner retains only its slot.
    template<class T> class Latest {
        std::array<T,3> slots_{};
        static constexpr unsigned updated=4;
        unsigned writing_{},reading_{1};
        std::atomic<unsigned> middle_{2};
    public:
        void publish(T value) {
            slots_[writing_]=std::move(value);
            writing_=middle_.exchange(writing_|updated,std::memory_order_acq_rel)&~updated;
            slots_[writing_]={};
        }
        T *observe() {
            if(!(middle_.load(std::memory_order_acquire)&updated))return nullptr;
            reading_=middle_.exchange(reading_,std::memory_order_acq_rel)&~updated;
            return &slots_[reading_];
        }
    };
    Latest<ShownScene> scenes_;
    Latest<HostEnvironment> source_environments_;
    HostEnvironment ee_environment_{}; // single EE reader

    SceneContext graphics_scene_context() {
        const auto context=scene_context_.load(std::memory_order_acquire);
        if(context!=graphics_context_) {
            graphics_context_=context;
            graphics_source_=graphics_forget_=0;
        }
        return context;
    }
    std::unique_lock<std::mutex> lock_input() {
        std::unique_lock lock(mutex_);
        auto *scene=scenes_.observe();
        if(scene && scene->context==scene_context_.load(std::memory_order_relaxed)) {
            if(scene->forget!=observed_forget_) {
                observed_forget_=scene->forget;
                retire_commands();
                surface_admitted_=false;
                surface_history_ticks_=0;
            }
            shown_scene_=scene->source;
            shown_camera_=scene->camera;
            shown_geometry_=std::move(scene->geometry);
            shown_history_ticks_=scene->history_ticks;
        }
        return lock;
    }
    std::mutex mutex_;
    std::function<void(const PointerDispatch &)> event_sink_;
    Surface surface_{};
    HostEnvironment environment_{};
    std::uint64_t shown_scene_{};
    unsigned surface_history_ticks_{},shown_history_ticks_{};
    VisualCamera shown_camera_{};
    GeometryReceipt shown_geometry_;
    GeometryReceipt surface_geometry_;
    bool surface_admitted_{};
    std::array<PointerCommand, 16> commands_{};
    unsigned head_{},size_{};
    PointerCommand &queued(unsigned offset) { return commands_[(head_+offset)%commands_.size()]; }
};
inline PointerBridge &pointer_bridge() { static PointerBridge bridge; return bridge; }
} // namespace desktop_input



