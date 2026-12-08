#include "at1_effect_depth.hpp"
#include "at1_dialogue_scene.hpp"
#include "at1_geometry.hpp"
#include "at1_scene_source.hpp"
#include "at1_field_camera.hpp"
#include "at1_visual_state.hpp"
#include "at1_native_capture_source.hpp"
#include "at1_backdrop_source.hpp"
#include "at1_fmv_hooks.hpp"
#include "at1_screen_source.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_display_resources.hpp"
#include "renderer.hpp"
#include "at1_surface_resources.hpp"
#include "at1_surface_source.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/at1_draw_trace.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "ps2/native_pointer.hpp"
#include "at1_widescreen.hpp"
#include "at1_room_visibility.hpp"
#include "at1_system_menu.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_window_ui.hpp"
#include "at1_encounter_hud_qa.hpp"

#include "queue.hpp"
#include "ui_payload_budget.hpp"
#include "authored_scene.hpp"
#include "../hw.hpp"
#include "../kernel.hpp"
#include "../dmac.hpp"
#include "gpu/gpu.hpp"
#include "gpu/native_image_resources.hpp"
#include "at1_fmv_subtitle_source.hpp"
#include "../../../host/presentation.hpp"

#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/native_video.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cassert>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <string>
#include <sstream>
#include <functional>
#include <mutex>
#include <map>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <variant>
#include <vector>
#include <unordered_map>


namespace ps2::renderer {

std::uint64_t g_render_frame = 0;
static thread_local std::uint64_t last_draw_seal;

MaterialState g_state;
std::uint32_t g_setup_generation = 0;

void serve_state(const void *payload);

namespace {

// The emulation thread owns display control. A queued picture copies its
// concrete scanout ID, independently of later display turns on either thread.
std::optional<::at1::display_resources::Turn> g_native_display_control;
std::optional<::at1::display_resources::Turn> g_native_display_render;
::at1::surface_resources::Lease g_native_surface;
struct WorldMaterialBinding {
    scene_source::ImageSource image;
    scene_source::PaletteSource palette;
    std::array<scene_source::ImageSource,6> mips{};
    std::uint64_t surface{};
    std::shared_ptr<const void> surface_lease;
};
bool g_second_material_context{};
std::array<WorldMaterialBinding,2> g_world_material_bindings{}; // render owner
std::uint64_t g_primitives = 0;

bool gpu_on() { return gpu::mode() != gpu::Mode::off; }

using CameraView=std::shared_ptr<const scene_source::VisualWorldState>;

// A detached camera is already fully owned by the command (an immutable
// lease or an inline value). It has no author channel that a later source
// key can change. Do not construct or reserve a redundant curve on EE.
// A live registration, in contrast, must pin its exact authored history.
CameraView source_camera_view(const scene_source::Camera &camera,field_camera::Publication **matched=nullptr) {
    auto *publication=field_camera::visual_publication(camera);
    if(matched)*matched=publication;
    if(publication)return field_camera::visual_snapshot(*publication,camera.time);
    return queue::active() ? nullptr : field_camera::detached_visual_snapshot(camera);
}
CameraView render_camera_view(const scene_source::Camera &camera,CameraView captured) {
    if(captured)return captured;
    // The consumer never reads the EE camera registry. The exact detached
    // value is sufficient, including all matrices, epoch and timestamp.
    struct Detached {
        scene_source::Camera camera;
        CameraView view;
    };
    static thread_local Detached last;
    if(!last.view || last.camera!=camera)
        last={camera,std::make_shared<const scene_source::VisualWorldState>(
            scene_source::VisualWorldState{camera.time,{},{},
                std::make_shared<const visual_state::CameraCurve>(camera,camera,true)})};
    return last.view;
}

// The ordinary ordered bus owns these leases until the render thread consumes
// their marker. Geometry itself remains shared with the persistent scene; a
// source/visual frame only contributes the instance state and material binding.
struct FieldPlacementRun {
    using Instance=std::shared_ptr<const scene_source::WorldDraw>;
    using Schedule=at1_geometry::WorldPlacementRoster;
    std::shared_ptr<const scene_source::Camera> camera;
    Instance first;
    std::shared_ptr<const Schedule> schedule;
    std::size_t count=1;
    std::optional<std::uint64_t> frame;
    unsigned owner{};
    mutable CameraView visual; // detached value resolves once at ordered consumption
};
struct ActorPlacementRun {
    FieldPlacementRun placements;
    scene_source::WorldActorPose pose;
    scene_source::VisualTime time;
    mutable std::shared_ptr<const scene_source::VisualWorldState> visual; // render owner
};
struct RoomPlacementRun {
    std::shared_ptr<const scene_source::Camera> camera;
    std::shared_ptr<const at1_geometry::WorldRoomRoster> roster;
    unsigned first{},count{};
    scene_source::WorldRoomView view;
    mutable CameraView visual;
};
// A field registration owns all room geometry. Switching a room only indexes
// this immutable directory. Camera samples and multibinding segment tables
// keep their own revisions in the original command order.
struct RoomSelection {
    std::shared_ptr<const at1_geometry::WorldRoomDirectory> directory;
    std::shared_ptr<const scene_source::Camera> camera;
    std::shared_ptr<const scene_source::VisualWorldState> visual;
    unsigned room{};
    std::shared_ptr<const at1_geometry::WorldRoomRoster> textures;
};
using RoomSection=std::pair<unsigned,unsigned>;
struct SourceRoomSelection {
    std::uint64_t scene{};
    std::weak_ptr<const at1_geometry::WorldRoomDirectory> directory;
    std::weak_ptr<const scene_source::Camera> camera;
    std::weak_ptr<const scene_source::VisualWorldState> visual;
    std::map<RoomSection,std::weak_ptr<const at1_geometry::WorldRoomRoster>> textures;
} g_source_room;
struct RenderRoomSelection {
    RoomSelection selected;
    std::map<RoomSection,std::shared_ptr<const at1_geometry::WorldRoomRoster>> textures;
    void bind(const RoomSelection &next) {
        if(selected.directory!=next.directory)textures.clear();
        selected={next.directory,next.camera,render_camera_view(*next.camera,next.visual),0,{}};
        if(next.textures)textures[{next.room,next.textures->segment}]=next.textures;
    }
} g_render_room;
scene_source::VisualTime visual_time() noexcept {
    return {scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),kEeClock)};
}
// Only the source-ordered render consumer updates the fallback object and
// actor curves. Authored animation channels remain separately versioned.
struct VisualOwners {
    struct Key {
        std::uint64_t lifetime{},instance{};
        bool operator==(const Key &) const=default;
    };
    struct Hash {std::size_t operator()(Key value) const noexcept {
        return std::hash<std::uint64_t>{}(value.instance^(value.lifetime*0x9e3779b97f4a7c15ull));
    }};
    struct Object {
        std::uint64_t resource{};
        visual_state::ObjectOwner owner;
        std::shared_ptr<const scene_source::VisualWorldState> state;
    };
    struct Actor {
        visual_state::ActorOwner owner;
        std::uint64_t frame{};
        scene_source::WorldActorPose pose{};
        std::shared_ptr<const scene_source::VisualWorldState> state;
    };
    std::uint64_t epoch{},world{};
    std::unordered_map<Key,Object,Hash> objects;
    std::unordered_map<Key,Actor,Hash> actors;
    void current(scene_source::VisualTime time,std::uint64_t scene) {
        if(epoch==time.epoch && world==scene)return;
        epoch=time.epoch;world=scene;
        objects.clear();actors.clear();
    }
    static unsigned missing_fields(const scene_source::WorldDraw &source) {
        return source.visual && source.visual->object ?
            (visual_state::ObjectCurve::all&~source.visual->object->fields) : visual_state::ObjectCurve::all;
    }
    static void capture_camera(scene_source::WorldDraw &source) {
        if(source.actor_local_revision || missing_fields(source))
            source.placement_visual=source_camera_view(source.source.camera);
    }
    void publish(scene_source::WorldDraw &source,scene_source::VisualTime time,std::uint64_t scene) {
        current(time,scene);
        if(source.actor_local_revision) {
            // Serialized and batched HSE parts share the same parent owner.
            // In particular, do not synthesize per-part UV/tint interpolation.
            source.placement_visual=actor(source,render_camera_view(source.source.camera,source.placement_visual),
                {source.source.anchor,source.source.billboard,source.actor_rgba},source.frame,time,scene);
            return;
        }
        const auto fields=missing_fields(source);
        if(!fields)return;
        auto captured=render_camera_view(source.source.camera,std::move(source.placement_visual));
        auto &entry=objects[{source.lifetime,source.instance}];
        entry.resource=source.resource;
        const auto curve=entry.owner.publish(source,time,false,source.frame+1,fields);
        const auto &view=captured->camera;
        if(!entry.state || entry.state->object!=curve || entry.state->camera!=view)
            entry.state=std::make_shared<const scene_source::VisualWorldState>(scene_source::VisualWorldState{
                time,curve,{},view,captured->camera_updates});
        if(source.visual)source.placement_visual=entry.state;
        else source.visual=entry.state;
    }
    std::shared_ptr<const scene_source::VisualWorldState> actor(const scene_source::WorldDraw &first,
            const std::shared_ptr<const scene_source::VisualWorldState> &view_state,
            const scene_source::WorldActorPose &pose,std::uint64_t frame,scene_source::VisualTime time,std::uint64_t scene) {
        current(time,scene);
        auto &entry=actors[{first.lifetime,std::uint32_t(first.resource)}];
        if(!entry.state || entry.frame!=frame || entry.pose!=pose || entry.state->camera!=view_state->camera) {
            entry.state=std::make_shared<const scene_source::VisualWorldState>(scene_source::VisualWorldState{
                time,{},entry.owner.publish(pose,time),view_state->camera,view_state->camera_updates});
            entry.frame=frame;entry.pose=pose;
        }
        return entry.state;
    }
    void retire(std::uint32_t begin,unsigned bytes) {
        std::erase_if(objects,[=](const auto &entry) {
            const auto address=std::uint32_t(entry.second.resource);
            return address>=begin && std::uint64_t(address)-begin<bytes;
        });
        // Actor registration changes create a new identity. Its shared
        // current state is tiny, but old registrations must not accumulate.
        if(!bytes)return;
        std::erase_if(actors,[=](const auto &entry) {
            const auto address=std::uint32_t(entry.first.instance);
            return address>=begin && std::uint64_t(address)-begin<bytes;
        });
    }
} g_visual_owners;
struct WorldBatchSubmission {
    at1_geometry::WorldModelBatch draws;
    scene_source::VisualTime time;
    std::shared_ptr<const scene_source::VisualWorldState> visual,material_visual;
};
// Each limit describes backing resources retained by outstanding commands.
// A HiP model shares its immutable mesh, clip and camera across draws, and
// owns only its binding intervals. Field runs reserve their actual owners.
constexpr unsigned world_version_limit=512;
// An immutable publication may itself exceed a domain's normal limit. Keep
// the domains independent: counts for a large asset cannot wrap into a
// neighbouring field or truncate the actual number of retained versions.
struct WorldCost {
    std::array<std::uint64_t,4> units{};
    explicit operator bool() const noexcept { return units!=decltype(units){}; }
    WorldCost &operator+=(WorldCost other) noexcept {
        for(unsigned i=0;i<units.size();++i)units[i]+=other.units[i];
        return *this;
    }
    friend WorldCost operator+(WorldCost a,WorldCost b) noexcept {return a+=b;}
    friend WorldCost operator*(WorldCost a,std::size_t count) noexcept {
        for(auto &units:a.units)units*=count;
        return a;
    }
};
class WorldResourceCredit {
    using Count=std::uint64_t;
    static constexpr Count waiter=Count{1}<<63;
    inline static std::array<std::atomic<Count>,4> active_{};
    WorldCost charge_{};

    static bool fits(Count state,Count fresh,Count held,Count limit) noexcept {
        const auto used=state&~waiter;
        // The producer is already pinning every reused ticket until it
        // publishes the compound owner. An oversized owner can enter once
        // all unrelated users of this domain have retired.
        return used==held || (used<=limit && fresh<=limit-used);
    }
    void release() noexcept {
        for(unsigned i=0;i<active_.size();++i)
            if(charge_.units[i] && (active_[i].fetch_sub(charge_.units[i],std::memory_order_release)&waiter))
                active_[i].notify_one();
    }
public:
    static constexpr WorldCost geometry{{1,0,0,0}},camera{{0,1,0,0}},animation{{0,0,1,0}},span{{0,0,0,1}};
    static constexpr Count parameter_limit=world_version_limit*at1_geometry::WorldModelMeshes::capacity;
    static constexpr WorldCost limits{{world_version_limit,world_version_limit,world_version_limit,parameter_limit}};
    WorldResourceCredit()=default;
    WorldResourceCredit(WorldResourceCredit &&other) noexcept : charge_(std::exchange(other.charge_,{})) {}
    WorldResourceCredit &operator=(WorldResourceCredit &&other) noexcept {
        if(this!=&other) {
            release();
            charge_=std::exchange(other.charge_,{});
        }
        return *this;
    }
    ~WorldResourceCredit(){release();}
    bool try_acquire(WorldCost fresh,WorldCost held={}) noexcept {
        assert(!charge_);
        for(unsigned i=0;i<active_.size();++i)
            if(fresh.units[i] && !fits(active_[i].load(std::memory_order_acquire),fresh.units[i],held.units[i],limits.units[i]))
                return false;
        // Only EE adds to these counts; concurrent retirements only make room.
        for(unsigned i=0;i<active_.size();++i)
            if(fresh.units[i])active_[i].fetch_add(fresh.units[i],std::memory_order_relaxed);
        charge_=fresh;
        return true;
    }
    void acquire(WorldCost fresh,WorldCost held={}) {
        if(try_acquire(fresh,held))return;
        queue::render().flush();
        for(unsigned i=0;i<active_.size();++i) {
            if(!fresh.units[i])continue;
            auto &active=active_[i];
            const auto fits_domain=[&](Count state){return fits(state,fresh.units[i],held.units[i],limits.units[i]);};
            if(fits_domain(active.load(std::memory_order_acquire)))continue;
            const hitch_history::Scope pressure("world-resource-limit","ee",frame_count(),fresh.units[i],limits.units[i]);
            const tail_trace::Scope stall("ee-world-lease-wait",frame_count(),fresh.units[i]);
            auto seen=active.fetch_or(waiter,std::memory_order_acq_rel)|waiter;
            while(!fits_domain(seen)) {
                active.wait(seen,std::memory_order_acquire);
                seen=active.load(std::memory_order_acquire);
            }
            active.fetch_and(~waiter,std::memory_order_relaxed);
        }
        // The availability of each domain can only improve during admission.
        const bool acquired=try_acquire(fresh,held);
        if(!acquired)throw std::logic_error("World resource admission lost its producer");
    }
    WorldResourceCredit split(WorldCost cost) noexcept {
        WorldResourceCredit result;
        for(unsigned i=0;i<active_.size();++i) {
            assert(cost.units[i]<=charge_.units[i]);
            charge_.units[i]-=cost.units[i];
        }
        result.charge_=cost;
        return result;
    }
};
template<class T>
struct WorldVersion final : private WorldResourceCredit {
    explicit WorldVersion(std::shared_ptr<const T> value,WorldResourceCredit credit)
        :WorldResourceCredit(std::move(credit)),resource(std::move(value)) {}
    std::shared_ptr<const T> resource; // destroy the asset before returning its credit
};
// Only the producer edits these weak indexes. Amortize the cost of sweeping
// over the number of surviving entries. With a stopped consumer and growing
// live set a fixed insertion interval would repeatedly rescan every lease.
template<class Map,class Expired>
void prune_weak_index(Map &index,std::size_t &until_sweep,std::size_t minimum,Expired expired) {
    if(--until_sweep)return;
    std::erase_if(index,expired);
    until_sweep=std::max(minimum,index.size());
}
template<class T>
struct WorldVersionIndex {
    // Weak index: the last outstanding ordered draw returns the credit.
    std::unordered_map<const T *,std::weak_ptr<const WorldVersion<T>>> versions;
    std::size_t until_sweep=world_version_limit;
    static WorldVersionIndex &source() {
        static WorldVersionIndex index;
        return index;
    }
    static std::shared_ptr<const WorldVersion<T>> retained(const T *resource) {
        if(!resource)return {};
        const auto &index=source().versions;
        if(const auto it=index.find(resource);it!=index.end())return it->second.lock();
        return {};
    }
};
template<class T>
class WorldVersionDraft {
    std::shared_ptr<const T> resource_;
    std::shared_ptr<const WorldVersion<T>> ticket_;
    WorldCost charge_;
public:
    WorldVersionDraft(std::shared_ptr<const T> resource,WorldCost charge)
        : resource_(std::move(resource)),ticket_(WorldVersionIndex<T>::retained(resource_.get())),charge_(charge) {}
    WorldCost missing() const noexcept {return resource_ && !ticket_ ? charge_ : WorldCost{};}
    WorldCost held() const noexcept {return ticket_ ? charge_ : WorldCost{};}
    std::shared_ptr<const WorldVersion<T>> publish(WorldResourceCredit &reserved) {
        if(ticket_ || !resource_)return std::move(ticket_);
        auto &index=WorldVersionIndex<T>::source();
        const auto *key=resource_.get();
        auto version=std::make_shared<WorldVersion<T>>(std::move(resource_),reserved.split(charge_));
        // Parameter-backed types can have well over world_version_limit
        // live leases. Do not scan the whole index for each newly seen one.
        prune_weak_index(index.versions,index.until_sweep,world_version_limit,
                         [](const auto &entry){return entry.second.expired();});
        index.versions.insert_or_assign(key,version);
        return version;
    }
};
template<class T>
std::shared_ptr<const WorldVersion<T>> publish_world_version(std::shared_ptr<const T> resource,WorldCost charge,
                                                            bool allow_wait=true) {
    WorldVersionDraft<T> version(std::move(resource),charge);
    // An open FIFO operand may still be edited by EE. Extending it must
    // not flush that marker or wait for retirement.
    WorldResourceCredit credit;
    if(const auto cost=version.missing()) {
        if(allow_wait)credit.acquire(cost);
        else if(!credit.try_acquire(cost))return {};
    }
    return version.publish(credit);
}
// Tickets belong to the ordered submission. The GPU can retain the actual
// draw and its immutable resources beyond retirement of this transport entry.
struct WorldDrawSubmission {
    template<class T> using Ticket=std::shared_ptr<const WorldVersion<T>>;
    Ticket<scene_source::WorldGeometry> mesh;
    Ticket<scene_source::WorldAnimation> animation;
    Ticket<scene_source::WorldModelState> program;
    Ticket<scene_source::WorldMaterial> material;
    Ticket<scene_source::VisualWorldState> visual,placement;
    mutable scene_source::WorldDraw draws;
    scene_source::VisualTime time;

    WorldDrawSubmission(scene_source::WorldDraw draw,scene_source::VisualTime stamp)
        : draws(std::move(draw)),time(stamp) {}
    void reserve() {
        WorldVersionDraft mesh_input(draws.geometry,WorldResourceCredit::geometry);
        WorldVersionDraft animation_input(draws.animation,WorldResourceCredit::animation);
        WorldVersionDraft program_input(draws.program,WorldResourceCredit::span);
        WorldVersionDraft material_input(draws.material,WorldResourceCredit::span);
        WorldVersionDraft visual_input(draws.visual,WorldResourceCredit::camera);
        const bool same_view=draws.visual==draws.placement_visual;
        WorldVersionDraft placement_input(same_view ? nullptr : draws.placement_visual,WorldResourceCredit::camera);
        WorldResourceCredit reserved;
        if(const auto charge=mesh_input.missing()+animation_input.missing()+program_input.missing()+
            material_input.missing()+visual_input.missing()+placement_input.missing())reserved.acquire(charge);
        mesh=mesh_input.publish(reserved);
        animation=animation_input.publish(reserved);
        program=program_input.publish(reserved);
        material=material_input.publish(reserved);
        visual=visual_input.publish(reserved);
        placement=same_view ? visual : placement_input.publish(reserved);
    }
};
using WorldPayload=std::variant<WorldDrawSubmission,
    FieldPlacementRun,ActorPlacementRun,RoomPlacementRun,screen_source::Draw,
    screen_source::TriangleRun,scene_source::WorldMaterial>;
// Different posed instances can refer to the same immutable meshes and
// animation. Charge each backing handle once until its last queued user,
// not a geometry version for every placement of the very same mesh.
struct WorldPlacementPart {
    WorldResourceCredit placement;
    WorldDrawSubmission::Ticket<scene_source::WorldGeometry> mesh;
    WorldDrawSubmission::Ticket<scene_source::WorldAnimation> animation;
    WorldDrawSubmission::Ticket<scene_source::WorldModelState> program;
    WorldDrawSubmission::Ticket<scene_source::WorldMaterial> material;
    FieldPlacementRun::Instance part;
};
std::shared_ptr<const WorldPlacementPart> publish_world_part(
        const FieldPlacementRun::Instance &part,bool allow_wait) {
    static std::unordered_map<const scene_source::WorldDraw *,std::weak_ptr<const WorldPlacementPart>> versions;
    if(const auto it=versions.find(part.get());it!=versions.end())
        if(auto version=it->second.lock())return version;
    WorldVersionDraft mesh(part->geometry,WorldResourceCredit::geometry);
    WorldVersionDraft animation(part->animation,WorldResourceCredit::animation);
    WorldVersionDraft program(part->program,WorldResourceCredit::span);
    WorldVersionDraft material(part->material,WorldResourceCredit::span);
    const auto charge=WorldResourceCredit::span+mesh.missing()+animation.missing()+program.missing()+material.missing();
    // Never flush an open marker while extending it, and do not allocate
    // partial tickets if this entire placement cannot fit.
    WorldResourceCredit reserved;
    if(allow_wait)reserved.acquire(charge);
    else if(!reserved.try_acquire(charge))return {};
    WorldPlacementPart next;
    next.placement=reserved.split(WorldResourceCredit::span);
    next.mesh=mesh.publish(reserved);
    next.animation=animation.publish(reserved);
    next.program=program.publish(reserved);
    next.material=material.publish(reserved);
    next.part=part;
    auto ready=std::make_shared<const WorldPlacementPart>(std::move(next));
    // Erase retired identity slots periodically, not on every instance when
    // many distinct live placements now share the same mesh credit.
    static std::size_t until_sweep=world_version_limit;
    prune_weak_index(versions,until_sweep,world_version_limit,[](const auto &entry){return entry.second.expired();});
    versions.insert_or_assign(part.get(),ready);
    return ready;
}
// Ordered World draws carry the full authored camera in their FIFO operand.
// A fresh matrix registration has no preceding key. Until a
// successor is authored, every sample of its curve is that exact camera.
// Borrow the live EE registration. Upon an edit, preserve() pins the original
// history before publication. Eviction without an edit closes the timeline.
class WorldCameraReceipt final : public field_camera::PendingMatrixCamera {
    using State=scene_source::VisualWorldState;
    std::weak_ptr<const State> first_;
    std::weak_ptr<const visual_state::CameraChannel> updates_;
    // EE only. The consumer locks first_; the two shared owners overlap
    // when the registration transfers its obligation to this receipt.
    std::shared_ptr<const WorldVersion<State>> retained_;
    // Render thread only. A scene tape can keep the sampled state after
    // the FIFO consumes this receipt without holding any transport credit.
    std::weak_ptr<const State> resolved_;
public:
    explicit WorldCameraReceipt(const std::shared_ptr<const State> &state)
        :first_(state),updates_(state->camera_updates) {}
    void preserve() override {
        if(!retained_)retained_=publish_world_version(first_.lock(),WorldResourceCredit::camera);
    }
    std::shared_ptr<const State> resolve(const scene_source::Camera &authored) override {
        if(auto original=first_.lock())return original;
        if(auto ready=resolved_.lock())return ready;
        auto state=std::make_shared<State>();
        state->time=authored.time;
        if(auto channel=updates_.lock()) {
            // An independently retained source seal still owns this exact
            // channel. No successor was published after its first matrix.
            state->camera=channel->lease();
            state->camera_updates=std::move(channel);
        } else {
            state->camera=std::make_shared<const visual_state::CameraCurve>(scene_source::Camera{},authored,true);
        }
        resolved_=state;
        return state;
    }
};
struct QueuedWorldCamera {
    using State=scene_source::VisualWorldState;
    using Full=std::shared_ptr<const WorldVersion<State>>;
    using Borrowed=std::shared_ptr<field_camera::PendingMatrixCamera>;
    struct Detached {};
    std::variant<Full,Borrowed,Detached> view;
    std::shared_ptr<const State> resolve(const scene_source::Camera &authored) const {
        if(auto full=std::get_if<Full>(&view))return *full ? (*full)->resource : nullptr;
        if(auto borrowed=std::get_if<Borrowed>(&view))return (*borrowed)->resolve(authored);
        return render_camera_view(authored,{});
    }
};
// Find the exact owner before admitting its camera alongside other resources.
struct WorldCameraPlan {
    QueuedWorldCamera ready;
    std::optional<WorldVersionDraft<QueuedWorldCamera::State>> full;

    WorldCameraPlan(const scene_source::Camera &camera,CameraView state,field_camera::Publication *entry) {
        if(!state) {
            if(scene_source::valid(camera))ready.view=QueuedWorldCamera::Detached{};
            return;
        }
        if(entry && entry->first_matrix && entry->draw_state==state &&
           !std::memcmp(&entry->camera,&camera,sizeof camera)) {
            if(auto pending=entry->pending_matrix.lock())ready.view=std::move(pending);
            else {
                auto receipt=std::make_shared<WorldCameraReceipt>(state);
                entry->pending_matrix=receipt;
                ready.view=std::move(receipt);
            }
        } else full.emplace(std::move(state),WorldResourceCredit::camera);
    }
    WorldCost missing() const noexcept {return full ? full->missing() : WorldCost{};}
    QueuedWorldCamera publish(WorldResourceCredit &reserved) {
        if(full)ready.view=full->publish(reserved);
        return std::move(ready);
    }
};
using WorldRosterBacking=std::vector<std::shared_ptr<const void>>;
struct RetainedWorldBacking {
    // The last renderer release can overlap new publication on EE. Keep the
    // index identity alive for the lifetime of the weak-index target itself.
    std::shared_ptr<const void> identity;
    WorldRosterBacking assets;
};
template<class Roster>
struct QueuedWorldRoster {
    static constexpr bool retained=std::is_same_v<Roster,at1_geometry::WorldBatchLease>;
    WorldResourceCredit rows;
    std::conditional_t<retained,std::shared_ptr<const RetainedWorldBacking>,WorldRosterBacking> backing;
    std::shared_ptr<const Roster> resource;
};
template<class Roster>
class WorldRosterPlan {
    using Geometry=scene_source::WorldGeometry;
    using Animation=scene_source::WorldAnimation;
    using Lease=QueuedWorldRoster<Roster>;
    inline static std::unordered_map<const Roster *,std::weak_ptr<const Lease>> versions;
    inline static std::size_t until_sweep=world_version_limit;
    inline static std::unordered_map<const void *,std::weak_ptr<const RetainedWorldBacking>> retained_inputs;
    inline static std::size_t until_input_sweep=world_version_limit;
    std::shared_ptr<const Roster> source_;
    std::shared_ptr<const Lease> ready_;
    std::shared_ptr<const RetainedWorldBacking> backing_;
    std::shared_ptr<const WorldVersion<at1_geometry::WorldModelMeshes>> shared_mesh_block_;
    std::vector<WorldVersionDraft<Geometry>> geometry_;
    std::vector<WorldVersionDraft<Animation>> animation_;
    WorldCost charge_{},held_{},rows_{};

    template<class T>
    void draft_distinct(std::vector<WorldVersionDraft<T>> &out,
                        std::shared_ptr<const T> scene_source::WorldDraw::*member,
                        WorldCost cost) {
        const auto key=[&](auto i){return ((*(*source_)[i]).*member).get();};
        // Most field batches have few rows. Larger immutable author rosters
        // use the same distinct-resource contract, including their last row.
        std::array<std::size_t,at1_geometry::WorldModelMeshes::capacity> local;
        std::vector<std::size_t> large;
        if(source_->size()>local.size())large.resize(source_->size());
        auto *indices=large.empty() ? local.data() : large.data();
        std::size_t count=0;
        for(std::size_t i=0;i<source_->size();++i)if(key(i))indices[count++]=i;
        auto *end=indices+count;
        std::ranges::sort(indices,end,{},key);
        for(auto it=indices;it!=end;) {
            const auto first=*it++;
            auto &draft=out.emplace_back((*(*source_)[first]).*member,cost);
            charge_+=draft.missing();
            held_+=draft.held();
            while(it!=end && key(*it)==key(first))++it;
        }
    }
    void publish_backing(WorldResourceCredit &reserved,WorldRosterBacking &out) {
        out.reserve(geometry_.size()+animation_.size()+bool(shared_mesh_block_));
        if(shared_mesh_block_)out.push_back(std::move(shared_mesh_block_));
        for(auto &geometry:geometry_)out.push_back(geometry.publish(reserved));
        for(auto &animation:animation_)out.push_back(animation.publish(reserved));
    }
public:
    explicit WorldRosterPlan(const std::shared_ptr<const Roster> &source):source_(source) {
        if(auto it=versions.find(source.get());it!=versions.end())
            if((ready_=it->second.lock()))return;
        if constexpr(Lease::retained) {
            rows_=WorldResourceCredit::span*source->draws().capacity();
            charge_=rows_;
            // One in-flight ticket for the unchanged set of input assets.
            // New ordered parameter rows still reserve their full capacity.
            if(const auto it=retained_inputs.find(source->backing_identity().get());it!=retained_inputs.end())
                if((backing_=it->second.lock()))return;
            // Borrow a real queued owner, not a geometry key, a recently
            // consumed command or a renderer-residency flag. If the last
            // owner returned the block credit, the per-mesh cap still applies.
            shared_mesh_block_=WorldVersionIndex<at1_geometry::WorldModelMeshes>::retained(source->mesh_block().get());
            if(!shared_mesh_block_) {
                geometry_.reserve(source->geometry_rows().size());
                for(auto i:source->geometry_rows())
                    charge_+=geometry_.emplace_back(source->draws()[i]->geometry,WorldResourceCredit::geometry).missing();
            }
            animation_.reserve(source->animation_rows().size());
            for(auto i:source->animation_rows())
                charge_+=animation_.emplace_back(source->draws()[i]->animation,WorldResourceCredit::animation).missing();
        } else {
            rows_=WorldResourceCredit::span*source->capacity();
            charge_=rows_;
            draft_distinct(geometry_,&scene_source::WorldDraw::geometry,WorldResourceCredit::geometry);
            draft_distinct(animation_,&scene_source::WorldDraw::animation,WorldResourceCredit::animation);
        }
    }
    WorldCost missing() const noexcept {return charge_;}
    WorldCost held() const noexcept {return held_;}
    std::shared_ptr<const Lease> publish(WorldResourceCredit &reserved) {
        if(ready_)return std::move(ready_);
        auto batch=std::make_shared<Lease>();
        batch->rows=reserved.split(rows_);
        batch->resource=std::move(source_);
        if constexpr(Lease::retained) {
            if(!backing_) {
                auto inputs=std::make_shared<RetainedWorldBacking>();
                inputs->identity=batch->resource->backing_identity();
                publish_backing(reserved,inputs->assets);
                backing_=std::move(inputs);
                prune_weak_index(retained_inputs,until_input_sweep,world_version_limit,
                                 [](const auto &entry){return entry.second.expired();});
                retained_inputs.insert_or_assign(backing_->identity.get(),backing_);
            }
            batch->backing=std::move(backing_);
        } else publish_backing(reserved,batch->backing);
        prune_weak_index(versions,until_sweep,world_version_limit,[](const auto &entry){return entry.second.expired();});
        versions.insert_or_assign(batch->resource.get(),batch);
        return batch;
    }
};
using RetainedWorldBatch=QueuedWorldRoster<at1_geometry::WorldBatchLease>;
using RetainedBatchPlan=WorldRosterPlan<at1_geometry::WorldBatchLease>;
using QueuedFieldSchedule=QueuedWorldRoster<FieldPlacementRun::Schedule>;
using FieldSchedulePlan=WorldRosterPlan<FieldPlacementRun::Schedule>;

struct WorldPlacementInputs {
    // Declared before the payload: destroy the draw and its resource
    // references before returning their transport credits.
    std::shared_ptr<const void> placement_input;
    std::shared_ptr<const WorldVersion<scene_source::RoomVisibility>> room_geometry;
    QueuedWorldCamera placement_view;
    std::shared_ptr<const QueuedFieldSchedule> cached_schedule;
    std::vector<std::shared_ptr<const WorldPlacementPart>> appended_parts;
};
struct WorldWork : WorldPlacementInputs, WorldPayload {
    using WorldPayload::WorldPayload;

    // Immutable inputs are charged once for their entire queued lifetime,
    // not once per placement/pose publication. The camera has a separate
    // version lifetime from the roster, including open placement runs.
    static WorldCameraPlan camera_plan(const scene_source::Camera &camera) {
        field_camera::Publication *owner=nullptr;
        auto visual=source_camera_view(camera,&owner);
        return WorldCameraPlan(camera,std::move(visual),owner);
    }
    void reserve_field(const FieldPlacementRun &run) {
        if(run.schedule) {
            FieldSchedulePlan schedule(run.schedule);
            auto plan=camera_plan(*run.camera);
            WorldResourceCredit reserved;
            if(const auto missing=schedule.missing()+plan.missing())reserved.acquire(missing,schedule.held());
            placement_input=schedule.publish(reserved);
            placement_view=plan.publish(reserved);
            return;
        }
        auto plan=camera_plan(*run.camera);
        placement_input=publish_world_part(run.first,true);
        WorldResourceCredit reserved;
        if(const auto missing=plan.missing())reserved.acquire(missing);
        placement_view=plan.publish(reserved);
    }
    void reserve_room(const RoomPlacementRun &run) {
        const auto bindings=run.roster->bindings.capacity();
        // Texture rebinding publishes a new immutable table but does not
        // change its RoomVisibility owner or create any animation history.
        WorldVersionDraft geometry(run.roster->room,WorldResourceCredit::geometry);
        WorldVersionDraft textures(run.roster,WorldResourceCredit::span*bindings);
        auto plan=camera_plan(*run.camera);
        WorldResourceCredit reserved;
        if(const auto missing=geometry.missing()+textures.missing()+plan.missing())reserved.acquire(missing);
        room_geometry=geometry.publish(reserved);
        placement_input=textures.publish(reserved);
        placement_view=plan.publish(reserved);
    }
    // A cached schedule retains its complete immutable allocation. Even
    // when an edited suffix later replaces that schedule, keep its lease
    // for the copied prefix until the marker retires.
    bool try_cached_schedule(const std::shared_ptr<const FieldPlacementRun::Schedule> &schedule) {
        FieldSchedulePlan plan(schedule);
        WorldResourceCredit reserved;
        if(const auto missing=plan.missing();missing && !reserved.try_acquire(missing,plan.held()))return false;
        cached_schedule=plan.publish(reserved);
        return true;
    }
    bool try_append_part(const FieldPlacementRun::Instance &part) {
        auto credit=publish_world_part(part,false);
        if(!credit)return false;
        // The vector owns only the prefix actually authored after the
        // cached schedule. No independent reservation per repeated part.
        appended_parts.push_back(std::move(credit));
        return true;
    }
    void reserve_model_inputs() {
        // The FIFO sequence and source stamp have been captured; only then
        // may credit admission publish an open prefix or wait for retirement.
        if(auto *draw=std::get_if<WorldDrawSubmission>(this))
            draw->reserve();
        else if(const auto *run=std::get_if<FieldPlacementRun>(this))
            reserve_field(*run);
        else if(const auto *actor=std::get_if<ActorPlacementRun>(this))
            reserve_field(actor->placements);
        else if(const auto *room=std::get_if<RoomPlacementRun>(this))
            reserve_room(*room);
    }
};
// Emulation-only cursor. The ordered marker owns the run until retirement.
// A matching unpublished queue receipt makes it safe to extend in place.
struct PendingFieldPlacements {
    queue::Ring *ring{};
    WorldWork *work{};
    FieldPlacementRun *run{};
    authored_scene::transport::Stamp stamp{};
    std::uint64_t receipt{};
    std::shared_ptr<FieldPlacementRun::Schedule> writable;
};
PendingFieldPlacements g_field_placements;

// Multi-placement schedules can survive the ordered marker that used them.
// An unchanged run increments its visited count without publishing each
// instance lease again. The queued prefix never includes unvisited entries.
struct FieldSchedules {
    using Schedule=FieldPlacementRun::Schedule;
    std::array<std::shared_ptr<const Schedule>,16> recent;
    std::uint64_t epoch{};
    unsigned next{};

    auto find(const FieldPlacementRun::Instance &first) {
        return std::ranges::find_if(recent,[&](const auto &entry) {
            return entry && entry->front()==first;
        });
    }
    void admit(std::uint64_t scene) noexcept {
        if(epoch==scene)return;
        recent={};next=0;epoch=scene;
    }
    void remember(std::shared_ptr<const Schedule> schedule) noexcept {
        // Captured and offscreen surfaces belong to their ordered draw.
        // Keeping them in the roster would extend their GPU lifetime.
        if (std::ranges::any_of(*schedule,[](const auto &instance) {
            return instance->material && instance->material->surface_lease;
        })) return;
        const auto previous=find(schedule->front());
        if(previous!=recent.end()) *previous=std::move(schedule);
        else {
            recent[next]=std::move(schedule);
            next=(next+1)%recent.size();
        }
    }
    void retire(std::uint32_t begin,unsigned bytes) noexcept {
        for(auto &entry:recent) if(entry && std::ranges::any_of(*entry,[&](const auto &placement) {
            const auto offset=std::uint32_t(placement->resource);
            return offset>=begin && std::uint64_t(offset)-begin<bytes;
        })) entry.reset();
    }
};
FieldSchedules g_field_schedules;

struct ImageUploadWork {
    mutable gpu::hw::native_image::Publication publication; // ordered render consumer
    at1_tim2_transfer::SourceIdentity source;
    std::uint32_t width,height,format;
    // The FIFO owns the very allocation admitted by the image registry.
    // Store CT32 natively aligned so borrowed guest memory needs only this copy.
    mutable std::vector<std::uint8_t> pixels;
    mutable std::vector<std::uint32_t> words;
    explicit ImageUploadWork(const at1_tim2_transfer::Upload &value)
        :source(value.source),width(value.width),height(value.height),format(value.format) {
        if (format==0 && std::endian::native==std::endian::little) {
            words.resize(value.pixels.size()/4);
            std::memcpy(words.data(),value.pixels.data(),value.pixels.size());
        } else pixels.assign(value.pixels.begin(),value.pixels.end());
    }
    ImageUploadWork(const at1_tim2_transfer::Upload &value,std::vector<std::uint32_t> &&rgba)
        :source(value.source),width(value.width),height(value.height),format(value.format),words(std::move(rgba)) {}
    at1_tim2_transfer::Upload view() const {
        if(!words.empty())return {source,width,height,format,
            {reinterpret_cast<const std::uint8_t *>(words.data()),words.size()*sizeof(std::uint32_t)}};
        return {source,width,height,format,pixels};
    }
};
using SurfaceUploadWork=at1_backdrop_source::SurfaceImage;
using WorldPreparation=std::variant<std::shared_ptr<scene_source::WorldUvValue>,
                                    ImageUploadWork,::at1::display_resources::Turn,SurfaceUploadWork,
                                    ::at1::surface_resources::Turn,::at1::display_resources::BandImage>;
// Every required world operation is owned by its ordered FIFO marker.
// Resumable work retains its own cursor across display deadlines.
template<class Work> struct QueuedWorld {
    authored_scene::transport::Stamp stamp;
    Work group;
    std::size_t next{};
};
void apply_world_material(const scene_source::WorldMaterial &);
void draw_world(const scene_source::WorldDraw &,bool raster=true,const scene_source::Camera *camera=nullptr,
                std::optional<std::uint64_t> frame={},std::shared_ptr<const scene_source::VisualWorldState> visual={});
template<class Draw>
void draw_field_placement(Draw &&,const scene_source::Camera &,
                          std::uint64_t frame,bool raster=true,const scene_source::WorldActorPose *actor=nullptr,
                          const scene_source::WorldRoomView *room=nullptr,
                          std::shared_ptr<const scene_source::VisualWorldState> visual={});
void draw_screen(const screen_source::Draw &, bool raster=true);
void draw_screen_vertices(const screen_source::Draw &,std::span<const screen_source::Vertex>);
void apply_native_display(const ::at1::display_resources::Turn &);
void apply_native_surface(const ::at1::surface_resources::Turn &);
void retire_image_bindings(std::span<const std::uint64_t>);

authored_scene::transport::Stamp world_stamp(unsigned kind) {
    return kind ? authored_scene::transport::Stamp{1,1} :
        authored_scene::source_stamp(scene_source::world_epoch.load(std::memory_order_acquire));
}

void finish_field_placements();

template<class Work> struct DeferredWorldWork {
    Work *item{};
    std::uint64_t receipt{};
};

template<class Work>
bool submit_world_work(unsigned kind,Work &&owned,DeferredWorldWork<Work> *deferred=nullptr);

bool submit_world_geometry(Cpu &,unsigned,const scene_source::WorldDraw &source) {
    if (!gpu_on() || !scene_source::valid(source)) return false;
    auto publication=source;
    VisualOwners::capture_camera(publication);
    const auto time=visual_time();
    if (!queue::active()) {
        if (tail_trace::range().first) draw_trace::begin_source(last_draw_seal+1);
        const draw_trace::Current trace(draw_trace::source_frame);
        g_visual_owners.publish(publication,time,world_stamp(0).scene);
        draw_world(publication);
        return true;
    }
    if(queue::role()!=queue::Role::Emulation)return false;
    return submit_world_work(0,WorldWork{WorldDrawSubmission{std::move(publication),time}});
}

void draw_model_member(const WorldBatchSubmission &work,unsigned i,std::uint64_t scene,bool raster) {
    auto draw=work.draws[i];
    draw.placement_visual=draw.material_only ? work.material_visual : work.visual;
    g_visual_owners.publish(draw,work.time,scene);
    draw_world(draw,raster);
}

void draw_member(const FieldPlacementRun &run,std::size_t index,bool raster,
                 const scene_source::WorldActorPose *actor=nullptr) {
    const auto &instance=run.schedule ? (*run.schedule)[index] : run.first;
    if(raster && !run.visual)run.visual=render_camera_view(*run.camera,{});
    draw_field_placement(*instance,*run.camera,run.frame.value_or(run.camera->sample),raster,actor,nullptr,run.visual);
}

void prepare_actor(const ActorPlacementRun &run,std::uint64_t scene) {
    if(!run.placements.visual)run.placements.visual=render_camera_view(*run.placements.camera,{});
    run.visual=g_visual_owners.actor(*run.placements.schedule->front(),run.placements.visual,
        run.pose,*run.placements.frame,run.time,scene);
}
void draw_member(const ActorPlacementRun &run,std::size_t index,bool raster) {
    const auto &placements=run.placements;
    draw_field_placement(*(*placements.schedule)[index],*placements.camera,*placements.frame,raster,
                         &run.pose,nullptr,run.visual);
}

void draw_member(const RoomPlacementRun &run,std::size_t index,bool raster) {
    auto view=run.view;
    view.member=run.first+index;
    if(raster && !run.visual)run.visual=render_camera_view(*run.camera,{});
    draw_field_placement((*run.roster)[view.member],*run.camera,run.camera->sample,raster,nullptr,&view,run.visual);
}

std::size_t member_count(const FieldPlacementRun &run) {return run.count;}
std::size_t member_count(const ActorPlacementRun &run) {return run.placements.count;}
std::size_t member_count(const RoomPlacementRun &run) {return run.count;}

template<class Run>
bool submit_placement_run(Run run) {
    if (!queue::active()) {
        if (tail_trace::range().first) draw_trace::begin_source(last_draw_seal+1);
        const draw_trace::Current trace(draw_trace::source_frame);
        if constexpr(std::is_same_v<Run,ActorPlacementRun>) {
            run.placements.visual=source_camera_view(*run.placements.camera);
            prepare_actor(run,world_stamp(0).scene);
        } else run.visual=source_camera_view(*run.camera);
        for(std::size_t i=0;i<member_count(run);++i)draw_member(run,i,true);
        return true;
    }
    return submit_world_work(0,WorldWork{std::move(run)});
}

bool submit_world_placement_batch(Cpu &,unsigned,
                                  const std::shared_ptr<const at1_geometry::WorldPlacementRoster> &roster,
                                  const std::shared_ptr<const scene_source::Camera> &camera,std::uint64_t frame) {
    if (!gpu_on() || !roster || roster->empty() || !camera) return false;
    return submit_placement_run(FieldPlacementRun{camera,{},roster,roster->size(),frame,0,{}});
}

bool submit_world_actor(Cpu &,unsigned,const std::shared_ptr<const at1_geometry::WorldPlacementRoster> &roster,
                        const std::shared_ptr<const scene_source::Camera> &camera,std::uint64_t frame,
                        const scene_source::WorldActorPose &pose) {
    if (!gpu_on() || !roster || roster->empty() || !camera || !scene_source::valid(pose)) return false;
    return submit_placement_run(ActorPlacementRun{
        {camera,{},roster,roster->size(),frame,0,{}},pose,visual_time(),{}});
}

void finish_field_placements() {
    auto pending=std::exchange(g_field_placements,{});
    if (!pending.ring) return;
    if (pending.writable) g_field_schedules.remember(std::move(pending.writable));
    pending.ring->finish_deferred(pending.receipt);
}

bool extend_field_placements(PendingFieldPlacements &pending,const FieldPlacementRun::Instance &instance) {
    auto &run=*pending.run;
    if (run.count==1) {
        const auto prior=g_field_schedules.find(run.first);
        if(prior!=g_field_schedules.recent.end() && (*prior)->size()>1 &&
           (**prior)[1]==instance && pending.work->try_cached_schedule(*prior))
            run.schedule=*prior;
    }
    if (!pending.writable && run.schedule && run.count<run.schedule->size() &&
        (*run.schedule)[run.count]==instance) {
        ++run.count;
        return true;
    }
    // Never call a blocking resource admission while holding a pointer to
    // an unpublished operand: it may flush that very marker. If this new
    // version really cannot fit, finish the valid prefix and start the next
    // marker before performing ordinary (possibly blocking) admission.
    if(!pending.work->try_append_part(instance))return false;
    if (!pending.writable) {
        auto edited=std::make_shared<FieldPlacementRun::Schedule>();
        if (run.schedule) edited->assign(run.schedule->begin(),run.schedule->begin()+run.count);
        else edited->push_back(run.first);
        edited->push_back(instance);
        run.schedule=edited;
        pending.writable=std::move(edited);
    } else {
        pending.writable->push_back(instance);
    }
    ++run.count;
    return true;
}

bool submit_ordered_placement(const std::shared_ptr<const scene_source::WorldDraw> &instance,
                              const std::shared_ptr<const scene_source::Camera> &camera,bool coalesce,
                              std::optional<std::uint64_t> frame={},unsigned owner=0) {
    // The author validates the instance at replacement and leases the matching
    // camera publication independently.
    if (!gpu_on() || !instance || !camera) return false;
    if (!queue::active()) {
        if (tail_trace::range().first) draw_trace::begin_source(last_draw_seal+1);
        const draw_trace::Current trace(draw_trace::source_frame);
        draw_field_placement(*instance,*camera,frame.value_or(camera->sample),true,nullptr,nullptr,field_camera::visual_snapshot(*camera));
        return true;
    }
    if (!coalesce)
        return submit_world_work(0,WorldWork{FieldPlacementRun{camera,instance,{},1,frame,owner,{}}});
    if (queue::role()!=queue::Role::Emulation) return false;
    auto &ring=queue::render();
    const auto stamp=world_stamp(0);
    auto &pending=g_field_placements;
    if (pending.ring==&ring && pending.stamp==stamp && ring.can_extend(pending.receipt) &&
        pending.run->camera==camera && pending.run->owner==owner && pending.run->frame==frame &&
        pending.run->count<256) {
        if(extend_field_placements(pending,instance))return true;
    }
    finish_field_placements();
    g_field_schedules.admit(stamp.scene);
    DeferredWorldWork<WorldWork> deferred;
    FieldPlacementRun run{camera,instance,{},1,frame,owner,{}};
    if (!submit_world_work(0,WorldWork{std::move(run)},&deferred)) return false;
    g_field_placements={&ring,deferred.item,std::get_if<FieldPlacementRun>(deferred.item),stamp,deferred.receipt,{}};
    return true;
}

bool submit_world_placement(Cpu &,unsigned,const std::shared_ptr<const scene_source::WorldDraw> &instance,
                            const std::shared_ptr<const scene_source::Camera> &camera,bool coalesce) {
    return submit_ordered_placement(instance,camera,coalesce);
}

bool submit_world_ordered_part(Cpu &,unsigned actor,const std::shared_ptr<const scene_source::WorldDraw> &instance,
                               const std::shared_ptr<const scene_source::Camera> &camera,std::uint64_t frame) {
    return submit_ordered_placement(instance,camera,true,frame,actor);
}

bool valid_screen_vertex(const screen_source::Vertex &v) {
    return std::isfinite(v.s) && std::isfinite(v.t) && std::isfinite(v.q);
}
bool valid_screen(const screen_source::Draw &draw) {
    using T=scene_source::WorldTopology;
    if(draw.context>=2 || draw.count>draw.vertices.size())return false;
    if(draw.material_only && !draw.count) {
        if(draw.canvas || draw.paint || draw.linear_cell || draw.raster_band)return false;
    } else {
        switch(draw.topology) {
        case T::points: if(draw.count<1)return false;break;
        case T::lines: if(draw.count!=2 && draw.count!=4)return false;break;
        case T::line_strip: if(draw.count<2)return false;break;
        case T::triangles: if(draw.count!=3)return false;break;
        case T::strip: case T::fan: if(draw.count<3)return false;break;
        case T::rectangle: if(draw.count!=2)return false;break;
        default:return false;
        }
    }
    if(draw.raster_band) {
        const auto width=::at1::backdrop::texture_width(draw.texture.tex0);
        using Grid=::at1::display_resources::RasterGrid;
        const auto grid=draw.raster_band.grid;
        if(!width || (grid!=Grid::guest && grid!=Grid::physical) ||
           ((grid==Grid::physical || draw.raster_band.padding) && width!=::at1::backdrop::band_view_width) ||
           !draw.raster_band.valid() || !draw.textured || draw.texture || draw.texture.palette ||
           !draw.fixed_uv || draw.topology!=T::rectangle || draw.material_only || draw.canvas || draw.paint ||
           draw.sample_u[0] || draw.sample_u[1] || draw.linear_cell)return false;
    } else if(draw.textured && !at1::hud_source::valid(draw.texture))return false;
    const auto [first_u,past_u]=draw.sample_u;
    if((first_u || past_u) && (!draw.textured || !draw.texture.image || !draw.fixed_uv || draw.canvas || draw.paint ||
                  draw.topology!=T::rectangle || first_u>=past_u ||
                  std::min(draw.vertices[0].v,draw.vertices[1].v)<8))return false;
    if(draw.linear_cell) {
        const auto [left,top,right,bottom]=*draw.linear_cell;
        if(!draw.textured || !draw.texture.image || !draw.fixed_uv || draw.canvas || draw.paint || first_u || past_u ||
           draw.topology!=T::rectangle || left>right || top>bottom || right>1023 || bottom>1023 ||
           draw.vertices[0].u<8 || draw.vertices[0].v<8 || draw.vertices[1].u<8 || draw.vertices[1].v<8)return false;
    }
    if(draw.paint) {
        const auto &paint=*draw.paint;
        const auto &texture=paint.texture;
        if(!draw.textured || draw.canvas ||
           !at1::hud_source::valid(texture) || texture.palette || texture.surface ||
           !(texture.image.object&at1_tim2_transfer::kNativeSourceBit) || ((texture.tex0>>20)&63u))return false;
        if (paint.projective_uv) {
            const auto &uv=*paint.projective_uv;
            if (draw.fixed_uv || draw.topology!=T::strip || paint.bounds ||
                !(uv.scale_s>0.f && uv.scale_t>0.f) ||
                !std::isfinite(uv.scale_s) || !std::isfinite(uv.scale_t) ||
                !std::isfinite(uv.offset_s) || !std::isfinite(uv.offset_t)) return false;
        } else {
            const auto &uv=paint.uv;
            if (!draw.fixed_uv || draw.topology!=T::rectangle ||
                uv[0]>=uv[2] || uv[2]>0x3fff || uv[1]>=uv[3] || uv[3]>0x3fff)return false;
        }
        if(paint.bounds) {
            const auto &xy=*paint.bounds;
            if(xy[0]>=xy[2] || xy[2]>0xffff || xy[1]>=xy[3] || xy[3]>0xffff)return false;
        }
    }
    return std::ranges::all_of(std::span(draw.vertices).first(draw.count),valid_screen_vertex) &&
        (!draw.canvas || at1::native_ui::valid(*draw.canvas));
}

bool has_material_bindings(const scene_source::WorldMaterial &source) {
    using C=scene_source::WorldMaterialContext;
    return source.image_source || source.palette_source || source.surface_source || source.surface_lease ||
        std::ranges::any_of(source.mip_sources,[](const auto &image){return bool(image);}) ||
        std::ranges::any_of(source.values.contexts,[](const auto &c){
            return c.fields&(C::texture|C::first_mips|C::second_mips);
        });
}

struct QueuedPicture {
    scene_source::Frame source;
    DisplayPicture scanout;
    ::at1::camera::AspectRatio next_scene_aspect;
    visual_state::CameraFrame cameras;
    at1::hud_source::FrameRoster hud;
    session_timing::SourceReceipt timing;
    bool received{};
};
struct SealedPicture final : queue::Ring::Picture {
    SealedPicture(QueuedPicture &&picture, std::uint32_t flags)
        : Picture(picture.source.token, flags), value(std::move(picture)) {}
    QueuedPicture value;
};
using NativeUiWork=std::variant<at1::native_ui::Canvas,at1::window_ui::Canvas>;

// Keep the existing maximum payload budget, but charge what a queued
// publication actually retains. The source-owned glyph/image allocations
// can be shared across hundreds of draws, unlike their placement vectors.
constexpr std::uint64_t ui_payload_limit=std::uint64_t(at1::native_ui::max_canvas_width)*
    at1::native_ui::max_canvas_height*4*4*128*sizeof(std::uint32_t);
queue::UiPayloadBudget g_ui_budget{ui_payload_limit};

template<class T>
std::uint64_t allocation_bytes(const std::vector<T> &values) noexcept {
    return std::uint64_t(values.capacity())*sizeof(T);
}

struct UiAsset {
    queue::UiPayloadBudget::Credit credit;
    std::shared_ptr<const void> resource; // destroy before returning credit
    const std::uint64_t bytes;
    UiAsset(std::shared_ptr<const void> value,std::uint64_t size)
        :resource(std::move(value)),bytes(size) {}
};

// The weak index does not keep an otherwise retired UI allocation alive.
template<class Item,class T,class Make>
std::shared_ptr<Item> find_ui_asset(const std::shared_ptr<const T> &resource,Make make,
                                   std::uint64_t serial=0) {
    struct Entry {
        std::weak_ptr<Item> asset;
        std::uint64_t serial; // EE only
    };
    static std::unordered_map<const T *,Entry> assets;
    static std::size_t until_sweep=128;
    if(const auto found=assets.find(resource.get());found!=assets.end()) {
        auto &entry=found->second;
        // The current admission already owns this lease. Do not lock the
        // weak pointer on every repeated glyph of an identical tile.
        if(serial && entry.serial==serial)return {};
        if(auto item=entry.asset.lock()) {
            entry.serial=serial;
            return item;
        }
    }
    auto item=make();
    prune_weak_index(assets,until_sweep,128,[](const auto &entry){return entry.second.asset.expired();});
    assets.insert_or_assign(resource.get(),Entry{item,serial});
    return item;
}

template<class T>
std::shared_ptr<UiAsset> ui_asset(const std::shared_ptr<const T> &resource,
                                  std::uint64_t serial,std::uint64_t backing=0) {
    return find_ui_asset<UiAsset>(resource,[&] {
        return std::make_shared<UiAsset>(resource,sizeof(T)+backing+sizeof(UiAsset));
    },serial);
}

// One immutable outline owns its distinct tiles. Its placements and fades
// share this lease rather than rediscovering every glyph on the EE thread.
struct UiOutlineAsset : UiAsset {
    std::vector<std::shared_ptr<UiAsset>> tiles;
    std::uint64_t total{}; // set by EE together with the credits
    UiOutlineAsset(const std::shared_ptr<const at1::native_ui::InkGeometry> &ink,
                   std::vector<std::shared_ptr<UiAsset>> glyph_tiles)
        :UiAsset(ink,sizeof(UiOutlineAsset)+sizeof(*ink)+allocation_bytes(ink->glyphs)+allocation_bytes(glyph_tiles)),
         tiles(std::move(glyph_tiles)) {}
    // The geometry also references the tiles. Drop it before the tile
    // leases return credit and may wake a waiting producer.
    ~UiOutlineAsset(){resource.reset();}
};

// A publication acquires all its newly retained bytes in a single batch.
// Reused leases are held before waiting; the budget knows these cannot be
// released by the renderer while the source is building this publication.
class UiMemory {
    queue::UiPayloadBudget::Credit direct_;
    std::vector<std::shared_ptr<UiAsset>> assets_;
    std::shared_ptr<UiOutlineAsset> outline_;

    static std::uint64_t batch() {
        static std::uint64_t next{}; // EE owner
        if(!++next)throw std::overflow_error("UI publication serial exhausted");
        return next;
    }
    static void retain(std::vector<std::shared_ptr<UiAsset>> &assets,std::shared_ptr<UiAsset> asset) {
        if(asset)assets.push_back(std::move(asset));
    }
    std::uint64_t collect(const at1::native_ui::Canvas &canvas) {
        const auto direct=allocation_bytes(canvas.rgba)+allocation_bytes(canvas.glyphs)+
            allocation_bytes(canvas.ink_layers)+allocation_bytes(canvas.chrome);
        if(canvas.ink) {
            // An admitted outline has no other payload resource owner.
            outline_=find_ui_asset<UiOutlineAsset>(canvas.ink,[&] {
                const auto serial=batch();
                std::vector<std::shared_ptr<UiAsset>> tiles;
                for(const auto &glyph:canvas.ink->glyphs)retain(tiles,ui_asset(glyph.tile,serial));
                return std::make_shared<UiOutlineAsset>(canvas.ink,std::move(tiles));
            });
        } else {
            const auto serial=batch();
            for(const auto &glyph:canvas.glyphs)
                if(glyph.glyph.high)retain(assets_,ui_asset(glyph.glyph.high,serial));
            for(const auto &layer:canvas.ink_layers)
                if(layer.ink)retain(assets_,ui_asset(layer.ink,serial,allocation_bytes(layer.ink->samples)));
        }
        return direct;
    }
    std::uint64_t collect(const at1::window_ui::Canvas &canvas) {
        const auto serial=batch();
        for(const auto &glyph:canvas.glyphs)
            if(glyph.glyph.high)retain(assets_,ui_asset(glyph.glyph.high,serial));
        for(const auto &image:canvas.images)
            if(auto words=image.pixels.owner())retain(assets_,ui_asset(words,serial,allocation_bytes(*words)));
        return allocation_bytes(canvas.fills)+allocation_bytes(canvas.glyphs)+allocation_bytes(canvas.images);
    }
    void reserve(std::uint64_t fresh,std::uint64_t reused) {
        g_ui_budget.reserve(fresh,reused,[&](auto wait) {
            const hitch_history::Scope pressure("ui-payload-byte-limit","ee",frame_count(),fresh,reused);
            const tail_trace::Scope stall("ee-ui-resource-wait",frame_count(),fresh);
            queue::render().flush();
            wait();
        });
    }
    void admit(std::uint64_t direct,const std::vector<std::shared_ptr<UiAsset>> &assets,UiOutlineAsset *outline=nullptr) {
        std::uint64_t fresh=direct+(outline ? outline->bytes : 0),reused=0;
        for(const auto &asset:assets) {
            if(asset->credit.bytes())reused+=asset->bytes;
            else fresh+=asset->bytes;
        }
        reserve(fresh,reused);
        // No potentially throwing operation between reserving the aggregate
        // and assigning its individual release owners.
        direct_.adopt(g_ui_budget,direct);
        if(outline) {
            outline->total=fresh+reused-direct;
            outline->credit.adopt(g_ui_budget,outline->bytes);
        }
        for(const auto &asset:assets)
            if(!asset->credit.bytes())asset->credit.adopt(g_ui_budget,asset->bytes);
    }
public:
    explicit UiMemory(const NativeUiWork &work) {
        const auto direct=std::visit([&](const auto &canvas){return collect(canvas);},work);
        if(!outline_)admit(direct+allocation_bytes(assets_),assets_);
        else if(!outline_->credit.bytes())admit(direct,outline_->tiles,outline_.get());
        else {
            // An existing outline pins all reviewed tile credits even if its
            // previous draw retires concurrently. Reuse excludes these bytes
            // from the exclusive large-allocation wait without walking them.
            reserve(direct,outline_->total);
            direct_.adopt(g_ui_budget,direct);
        }
    }
};
struct QueuedUi {
    authored_scene::transport::Stamp stamp;
    UiMemory memory; // work and its vectors are destroyed before their credits
    NativeUiWork work;
};
struct QueuedNumbers {
    authored_scene::transport::Stamp stamp;
    at1::battle_numbers::Draw draw;
};
static_assert(std::is_trivially_copyable_v<QueuedNumbers> && sizeof(QueuedNumbers)<=sizeof(QueuedPicture));
struct QueuedPrimitive {
    authored_scene::transport::Stamp stamp;
    screen_source::Primitive primitive;
};
struct QueuedSampledPrimitive : QueuedPrimitive {
    screen_source::SamplingOverrides sampling;
};
static_assert(std::is_trivially_copyable_v<QueuedSampledPrimitive> && sizeof(QueuedSampledPrimitive)<=sizeof(QueuedPicture));
// A HUD sprite has one owner ticket and two pairs of coordinates. No
// allocation accompanies an owner ticket. Only fold endpoints satisfying
// same_sprite(), which compares every field other than original/actual.
struct QueuedHudPrimitive : QueuedPrimitive {
    at1::hud_source::Vertex first;
    std::uint64_t second_original,second_actual;
    decltype(screen_source::Draw::linear_cell) linear_cell;

    at1::hud_source::Pair endpoints() const {
        auto second=first;
        second.original=second_original;
        second.actual=second_actual;
        return {first,second};
    }
};
static_assert(std::is_trivially_copyable_v<QueuedHudPrimitive> &&
              sizeof(QueuedHudPrimitive)<=sizeof(QueuedSampledPrimitive) &&
              alignof(QueuedHudPrimitive)<=alignof(QueuedSampledPrimitive));
struct QueuedMaterial {
    authored_scene::transport::Stamp stamp;
    scene_source::WorldMaterial material;
};
struct QueuedRoomSelection {
    std::shared_ptr<const WorldVersion<at1_geometry::WorldRoomRoster>> textures;
    QueuedWorldCamera camera;
    RoomSelection value;
};
// Geometry bindings change only when the registry or camera changes. An ordered
// range carries the values selected by the source at this particular draw.
struct RoomRange {
    authored_scene::transport::Stamp stamp;
    unsigned room,segment,first,count;
    scene_source::Basis billboard;
    std::uint32_t rgba;
    float fog;
    bool authored_alpha;
    std::optional<at1_geometry::WorldRoomRoster::Binding> binding;
    // The first user owns the binding change and shares its epoch.
    std::unique_ptr<QueuedRoomSelection> selection;
    std::size_t next{};
};
struct QueuedModelBatch {
    authored_scene::transport::Stamp stamp;
    WorldResourceCredit parameters;
    std::shared_ptr<const WorldVersion<at1_geometry::WorldModelMeshes>> meshes;
    std::shared_ptr<const WorldVersion<scene_source::WorldAnimation>> animation;
    QueuedWorldCamera camera;
    WorldBatchSubmission work; // destroyed before its transport reservations
    std::size_t next{};
};
constexpr unsigned model_batch_marker=0xfffffffdu;
static_assert(sizeof(QueuedModelBatch)<=sizeof(QueuedSampledPrimitive));
struct QueuedRetainedBatch {
    authored_scene::transport::Stamp stamp;
    std::shared_ptr<const RetainedWorldBatch> batch;
    QueuedWorldCamera visual;
    scene_source::Camera camera;
    std::uint64_t frame;
    std::size_t next{};
};
constexpr unsigned retained_batch_marker=0xfffffffeu;
static_assert(sizeof(QueuedRetainedBatch)<=sizeof(QueuedSampledPrimitive));
constexpr unsigned room_range_marker=0xffffffffu;
// A scalar prefix can share the first ordered draw that observes it. Plain
// draws keep their smaller operand. Only an unpublished adjacent setter
// can become this prefix, so it cannot cross another draw or source seal.
template<class Draw>
struct WithMaterial {
    Draw draw;
    scene_source::WorldMaterialValues values;
    bool applied{};
};
// Each primitive, material or number operand lives as long as its ordered command.
struct NativeCaptureRequest;
using FifoPayload=std::variant<std::monostate,QueuedNumbers,QueuedPrimitive,QueuedSampledPrimitive,QueuedHudPrimitive,QueuedMaterial,RoomRange,QueuedUi,QueuedRetainedBatch,QueuedModelBatch,
    WithMaterial<RoomRange>,WithMaterial<QueuedRetainedBatch>,
    std::unique_ptr<QueuedWorld<WorldWork>>,std::unique_ptr<QueuedWorld<WorldPreparation>>,
    std::shared_ptr<NativeCaptureRequest>,authored_scene::Marker>;
static_assert(sizeof(FifoPayload)<=sizeof(std::optional<QueuedPicture>));

template<class T>
std::uint64_t reserve_fifo_payload(queue::Message message,T &&value) {
    static_assert(std::is_nothrow_constructible_v<std::decay_t<T>,T>);
    auto &ring=queue::render();
    auto &slot=ring.prepare_operand<FifoPayload>();
    const auto receipt=ring.defer_post(message);
    if (!receipt) throw std::logic_error("native render queue has not started");
    slot.emplace<std::decay_t<T>>(std::forward<T>(value));
    return receipt;
}

template<class T>
void post_fifo_payload(queue::Message message,T &&value) {
    const auto receipt=reserve_fifo_payload(message,std::forward<T>(value));
    queue::render().finish_deferred(receipt);
}

template<class Work>
bool submit_world_work(unsigned kind,Work &&owned,DeferredWorldWork<Work> *deferred) {
    if(queue::role()!=queue::Role::Emulation)return false;
    if(!deferred && g_field_placements.ring)finish_field_placements();
    const auto stamp=world_stamp(kind);
    if(!stamp)throw std::runtime_error("invalid world publication stamp");
    if constexpr(std::is_same_v<Work,WorldWork>)
        owned.reserve_model_inputs();
    auto work=std::make_unique<QueuedWorld<Work>>(QueuedWorld<Work>{stamp,std::move(owned)});
    auto *item=&work->group;
    const auto receipt=reserve_fifo_payload({queue::kWorldScene,0,kind},std::move(work));
    if(deferred) {
        deferred->item=item;
        deferred->receipt=receipt;
    } else queue::render().finish_deferred(receipt);
    return true;
}

// A scalar setter owns no resource. Until its FIFO slot is published the
// author may complete that very operand with the next material or primitive.
std::uint64_t pending_material_receipt;
QueuedMaterial *pending_material(authored_scene::transport::Stamp stamp) {
    auto &ring=queue::render();
    if(!ring.can_extend(pending_material_receipt))return nullptr;
    auto &slot=ring.deferred_operand<FifoPayload>(pending_material_receipt);
    auto *pending=std::get_if<QueuedMaterial>(&slot);
    return pending && pending->stamp==stamp ? pending : nullptr;
}
template<class T>
void post_world_operand(unsigned marker,T draw) {
    const queue::Message message{queue::kWorldScene,0,marker};
    if(const auto *prefix=pending_material(draw.stamp)) {
        auto &ring=queue::render();
        // Complete the fixed operand before destroying its source variant.
        WithMaterial<T> joined{std::move(draw),prefix->material.values};
        if(!ring.replace_deferred(pending_material_receipt,message))
            throw std::logic_error("unpublished scalar material lost its ordered marker");
        ring.deferred_operand<FifoPayload>(pending_material_receipt).emplace<WithMaterial<T>>(std::move(joined));
        ring.finish_deferred(pending_material_receipt);
        pending_material_receipt=0;
    } else {
        post_fifo_payload(message,std::move(draw));
    }
}

bool submit_world_batch(Cpu &,unsigned,at1_geometry::WorldModelBatch &&draws) {
    if(!gpu_on() || !draws.size() ||
       (draws.has_geometry() && (!scene_source::valid(draws.camera) || !scene_source::finite(draws.model))))return false;
    field_camera::Publication *camera_owner=nullptr;
    auto visual=draws.has_geometry() ? source_camera_view(draws.camera,&camera_owner) : nullptr;
    // A material-only record has the default, zero-time camera. Its detached
    // cut has no update channel and is identical for every such record.
    std::shared_ptr<const scene_source::VisualWorldState> material_visual;
    if(draws.has_material_only()) {
        static const auto material_camera=std::make_shared<const scene_source::VisualWorldState>(
            scene_source::VisualWorldState{{},{},{},std::make_shared<const visual_state::CameraCurve>(
                scene_source::Camera{},scene_source::Camera{},true)});
        material_visual=material_camera;
    }
    if(!draws.has_geometry())draws.animation.reset();
    WorldBatchSubmission work{std::move(draws),visual_time(),std::move(visual),std::move(material_visual)};
    if(!queue::active()) {
        if(tail_trace::range().first)draw_trace::begin_source(last_draw_seal+1);
        const draw_trace::Current trace(draw_trace::source_frame);
        const auto scene=world_stamp(0).scene;
        for(unsigned i=0;i<work.draws.size();++i)draw_model_member(work,i,scene,true);
        return true;
    }
    if(queue::role()!=queue::Role::Emulation)return false;
    finish_field_placements();
    const auto stamp=world_stamp(0); // Keep the source epoch across a real credit wait.
    WorldVersionDraft meshes(work.draws.mesh_block(),WorldResourceCredit::geometry);
    WorldVersionDraft animation(work.draws.animation,WorldResourceCredit::animation);
    WorldCameraPlan camera_plan(work.draws.camera,std::move(work.visual),camera_owner);
    const auto parameters=WorldResourceCredit::span*work.draws.spans().capacity();
    WorldResourceCredit reserved;
    if(const auto missing=meshes.missing()+animation.missing()+camera_plan.missing()+parameters)
        reserved.acquire(missing);
    QueuedModelBatch draw{stamp,reserved.split(parameters),meshes.publish(reserved),
        animation.publish(reserved),camera_plan.publish(reserved),std::move(work)};
    post_fifo_payload({queue::kWorldScene,0,model_batch_marker},std::move(draw));
    return true;
}

bool submit_world_retained(Cpu &,unsigned,const std::shared_ptr<const at1_geometry::WorldBatchLease> &lease,
                           const scene_source::Camera &camera,std::uint64_t frame) {
    if(!gpu_on() || !lease || !frame || !scene_source::valid(camera))return false;
    field_camera::Publication *camera_owner=nullptr;
    auto visual=source_camera_view(camera,&camera_owner);
    if(!queue::active()) {
        if(tail_trace::range().first)draw_trace::begin_source(last_draw_seal+1);
        const draw_trace::Current trace(draw_trace::source_frame);
        for(const auto &draw:lease->draws())draw_world(*draw,true,&camera,frame,visual);
        return true;
    }
    if(queue::role()!=queue::Role::Emulation)return false;
    finish_field_placements();
    const auto stamp=world_stamp(0); // Keep the source epoch across a real credit wait.
    RetainedBatchPlan retained(lease);
    WorldCameraPlan camera_plan(camera,std::move(visual),camera_owner);
    WorldResourceCredit reserved;
    if(const auto missing=retained.missing()+camera_plan.missing())reserved.acquire(missing);
    QueuedRetainedBatch draw{stamp,retained.publish(reserved),camera_plan.publish(reserved),camera,frame};
    post_world_operand(retained_batch_marker,std::move(draw));
    return true;
}

bool submit_world_room(Cpu &,const std::shared_ptr<const at1_geometry::WorldRoomDirectory> &directory,
                       unsigned room,const std::shared_ptr<const at1_geometry::WorldRoomRoster> &roster,
                       const std::shared_ptr<const scene_source::Camera> &camera,unsigned first,
                       unsigned count,const scene_source::WorldRoomView &view) {
    if(!gpu_on() || !roster || !camera || first>roster->size() || !count ||
       count>roster->size()-first || !scene_source::finite(view.billboard))return false;
    if(!queue::active() || !directory || room>=directory->size() || !roster->segments ||
       (*directory)[room]!=roster->segments || view.visibility!=roster->room)
        return submit_placement_run(RoomPlacementRun{camera,roster,first,count,view,{}});
    if(queue::role()!=queue::Role::Emulation)return false;
    field_camera::Publication *camera_owner=nullptr;
    const auto visual=source_camera_view(*camera,&camera_owner);
    finish_field_placements();
    const auto stamp=world_stamp(0);
    const bool new_directory=g_source_room.scene!=stamp.scene || g_source_room.directory.lock()!=directory;
    if(new_directory)g_source_room.textures.clear();
    const RoomSection section{room,roster->segment};
    RoomRange range{stamp,room,roster->segment,first,count,view.billboard,view.rgba,view.fog,view.authored_alpha,{},{}};
    std::shared_ptr<const at1_geometry::WorldRoomRoster> textures;
    if(count==1 || roster->bindings.size()==1) {
        const auto index=roster->room->placement(first).binding;
        range.binding=roster->bindings[index].value();
    } else {
        // Install each immutable multi-texture table once per room version.
        if(g_source_room.textures[section].lock()!=roster)textures=roster;
    }
    const bool rebind=new_directory || g_source_room.camera.lock()!=camera || g_source_room.visual.lock()!=visual || textures;
    if(rebind) {
        WorldCameraPlan plan(*camera,visual,camera_owner);
        WorldResourceCredit reserved;
        // An installed table belongs to the renderer. Only a queued change
        // pins an additional table. If an authored table alone exceeds the
        // normal capacity, admit it exclusively against the parameter budget.
        const auto parameters=WorldResourceCredit::span*(textures ? textures->bindings.capacity() : 0);
        WorldVersionDraft table(textures,parameters);
        if(const auto missing=plan.missing()+table.missing())reserved.acquire(missing);
        // Like HiP, a room range already owns the exact authored camera.
        // Reserve history only for an existing curve or an actual successor.
        range.selection=std::make_unique<QueuedRoomSelection>(QueuedRoomSelection{
            table.publish(reserved),plan.publish(reserved),{directory,camera,{},room,{}}});
    }
    post_world_operand(room_range_marker,std::move(range));
    if(rebind) {
        g_source_room.scene=stamp.scene;
        g_source_room.directory=directory;
        g_source_room.camera=camera;
        g_source_room.visual=visual;
        if(textures)g_source_room.textures[section]=roster;
    }
    return true;
}

template<class T>
void submit_screen_operand(T &&value,bool replace_prefix) {
    auto &ring=queue::render();
    if(replace_prefix) {
        ring.deferred_operand<FifoPayload>(pending_material_receipt).emplace<std::decay_t<T>>(
            std::forward<T>(value));
        ring.finish_deferred(pending_material_receipt);
        pending_material_receipt=0;
    } else {
        post_fifo_payload({queue::kScreenPrimitive,0,0},std::forward<T>(value));
    }
}

// The first resource-bearing operand after a scalar prefix takes ownership
// at the same ordered position; its marker cannot cross another operation.
template<class T>
bool submit_screen_resource(T owned) {
    if(queue::role()!=queue::Role::Emulation)return false;
    const auto stamp=world_stamp(0);
    auto &ring=queue::render();
    WorldWork work{std::move(owned)};
    if(auto *prefix=pending_material(stamp)) {
        auto queued=std::make_unique<QueuedWorld<WorldWork>>(QueuedWorld<WorldWork>{stamp,std::move(work)});
        auto &target=std::get<T>(queued->group);
        auto &values=[&]() -> scene_source::WorldMaterialValues & {
            if constexpr(std::is_same_v<T,screen_source::TriangleRun>)return target.draw.material;
            else if constexpr(std::is_same_v<T,screen_source::Draw>)return target.material;
            else return target.values;
        }();
        // Relabel the unpublished marker itself, then replace its scalar
        // operand with the complete resource owner before releasing the batch.
        if(!ring.replace_deferred(pending_material_receipt,{queue::kWorldScene,0,0}))
            throw std::logic_error("unpublished screen material lost its marker");
        prefix->material.values.overlay(values);
        values=prefix->material.values;
        ring.deferred_operand<FifoPayload>(pending_material_receipt)
            .emplace<std::unique_ptr<QueuedWorld<WorldWork>>>(std::move(queued));
        ring.finish_deferred(pending_material_receipt);
        pending_material_receipt=0;
        return true;
    }
    return submit_world_work(0,std::move(work));
}

bool submit_screen(Cpu &,const screen_source::Draw &source) {
    if(!gpu_on() || !valid_screen(source))return false;
    if(!queue::active()) {draw_screen(source);return true;}
    if (queue::role()!=queue::Role::Emulation) return false;
    const auto &hud=source.hud;
    const bool inline_hud=!hud || (!source.paint && at1::hud_source::same_sprite(hud->first,hud->second));
    if (!source.surface_lease && !source.texture.surface && inline_hud && !source.canvas && !source.raster_band) {
        finish_field_placements();
        const auto stamp=world_stamp(0);
        auto *prefix=pending_material(stamp);
        QueuedPrimitive primitive{stamp,source};
        if(prefix) {
            auto &values=prefix->material.values;
            values.overlay(primitive.primitive.material);
            primitive.primitive.material=values;
        }
        if(hud)
            submit_screen_operand(QueuedHudPrimitive{std::move(primitive),hud->first,hud->second.original,
                                  hud->second.actual,source.linear_cell},prefix!=nullptr);
        else if(source.linear_cell || source.paint)
            submit_screen_operand(QueuedSampledPrimitive{std::move(primitive),source},prefix!=nullptr);
        else
            submit_screen_operand(std::move(primitive),prefix!=nullptr);
        return true;
    }
    return submit_screen_resource(source);
}

bool submit_screen_material(Cpu &,const scene_source::WorldMaterial &source) {
    if(!gpu_on())return false;
    if(!queue::active()) {apply_world_material(source);return true;}
    if (queue::role()!=queue::Role::Emulation) return false;
    // A binding holding an offscreen allocation keeps its ordered resource
    // lease. Image and palette identifiers alone are immutable values.
    if(source.surface_lease)
        return submit_screen_resource(source);
    finish_field_placements();
    const auto stamp=world_stamp(0);
    const bool binds=has_material_bindings(source);
    if(auto *prefix=pending_material(stamp)) {
        auto &values=prefix->material.values;
        values.overlay(source.values);
        if(binds) {
            auto bound=source;
            bound.values=values;
            submit_screen_operand(QueuedMaterial{stamp,std::move(bound)},true);
        }
        return true;
    }
    const auto receipt=reserve_fifo_payload({queue::kScreenPrimitive,0,0},QueuedMaterial{stamp,source});
    if(binds)queue::render().finish_deferred(receipt);
    else pending_material_receipt=receipt;
    return true;
}

bool submit_preparation(WorldPreparation owned) {
    const auto kind=static_cast<unsigned>(owned.index()+1);
    return submit_world_work(kind,std::move(owned));
}

bool prepare_world_uv(Cpu &,unsigned,const std::shared_ptr<scene_source::WorldUvValue> &value) {
    if (!gpu_on() || !value) return false;
    if (!queue::active()) { gpu::prepare_world_uv(value); return true; }
    return submit_preparation(value);
}

bool submit_source_image(Cpu &,unsigned,const at1_tim2_transfer::Upload &source) {
    if(!gpu_on() || !source.valid())return false;
    if(!queue::active()) {gpu::publish_image(source);return true;}
    return submit_preparation(ImageUploadWork{source});
}

bool submit_movie_pixels(Cpu &,unsigned,const at1_tim2_transfer::Upload &source,std::vector<std::uint32_t> &&rgba) {
    if(!gpu_on() || !source.valid())return false;
    if(!queue::active()) {gpu::publish_image(source,&rgba);return true;}
    return submit_preparation(ImageUploadWork{source,std::move(rgba)});
}

void retire_source_images(Cpu &,std::uint64_t object) {
    if(!gpu_on())return;
    if (!queue::active()) {retire_image_bindings({&object,1});return;}
    if (queue::role()!=queue::Role::Emulation)
        throw std::logic_error("native image retirement crossed its source owner");
    // Descriptor releases carry no pixels or job leases. Consecutive
    // releases occupy the payload of one ordinary FIFO message.
    static std::uint64_t receipt{};
    auto &ring=queue::render();
    if (!ring.append_image_retirement(receipt,object)) {
        ring.finish_deferred(receipt);
        finish_field_placements();
        receipt=ring.defer_post({queue::kImageRetire,0,0,object});
    }
}

// Deferred captures are complete *in FIFO order*, not necessarily on the
// GPU. The common single-raster path only binds that immutable image. The
// mixed-version fallback reads and decodes the guest bytes on this owner.
::at1::display_resources::RasterBand resolve_backdrop_band(
        ::at1::display_resources::RasterBand band,unsigned width) {
    if(!band.pending)return band;
    const auto pending=std::exchange(band.pending,{});
    const auto &image=pending->shared();
    if(image.raster) {
        band.raster=image.raster;
        band.tiles=image.storage;
        return band;
    }
    using namespace ::at1::backdrop;
    const auto rgb=pending->mixed();
    const auto offset=std::size_t(band.top)*::at1::backdrop::width*pixel_bytes;
    const auto bytes=linear_image(rgb.data()+offset,band_height,width,band.padding);
    gpu::publish_image({{descriptor,0,0},width,band_height,1,bytes});
    return {};
}

void render_backdrop_band(const ::at1::display_resources::BandImage &image) {
    if(auto band=resolve_backdrop_band(image.band,image.width))
        gpu::publish_band_image({std::move(band),image.width});
}

void render_backdrop_surface(const SurfaceUploadWork &surface) {
    auto raster=surface.raster;
    auto pixels=surface.pixels;
    if(surface.pending) {
        raster=surface.pending->shared().raster;
        if(!raster) {
            using namespace ::at1::backdrop;
            const auto rgb=surface.pending->mixed();
            auto words=std::make_shared<std::vector<std::uint32_t>>(width*height);
            decode_surface(rgb.data(),words->data());
            pixels=std::move(words);
        }
    }
    gpu::upload_surface_pixels(surface.target.value,surface.width,surface.height,
                               std::move(pixels),surface.surround,std::move(raster),surface.grid);
}

bool submit_band_image(const ::at1::display_resources::BandImage &image) {
    if(!gpu_on() || !image.valid())return false;
    if(!queue::active()) {render_backdrop_band(image);return true;}
    return submit_preparation(image);
}

bool submit_surface_image(Cpu &,const at1_backdrop_source::SurfaceImage &source) {
    if(!gpu_on() || !source.valid())return false;
    if(!queue::active()) {
        render_backdrop_surface(source);
        return true;
    }
    return submit_preparation(SurfaceUploadWork{source});
}

using authored_scene::transport::Delivery;
using SourceDeadline=std::chrono::steady_clock::time_point;

// Check the deadline inside retained rosters as well as between bus messages.
// Keeping the ticket at the FIFO head preserves material inheritance and leases.
template<class Draw>
Delivery draw_members(std::size_t count,std::size_t &next,SourceDeadline deadline,Draw draw) {
    do { draw(next++); } while(next<count && std::chrono::steady_clock::now()<deadline);
    return next==count ? Delivery::delivered : Delivery::partial;
}

Delivery consume_screen_run(const screen_source::TriangleRun &,std::size_t &next,SourceDeadline,bool raster);

bool valid_screen_run(const screen_source::TriangleRun &run) {
    auto &draw=run.draw;
    if(draw.topology!=scene_source::WorldTopology::triangles || draw.material_only || draw.hud || draw.canvas ||
       draw.paint || draw.linear_cell || draw.raster_band || !valid_screen(draw))return false;
    if(run.topology==screen_source::TriangleRun::Topology::depth)return run.depth_mesh && !run.suppressed.any() &&
        run.vertices.empty() && run.grid.empty() && run.indices.empty() &&
        run.first_face<screen_source::DepthMesh::faces && run.face_count &&
        run.face_count<=screen_source::DepthMesh::faces-run.first_face;
    if(run.depth_mesh || run.first_face || run.face_count)return false;
    if(run.topology==screen_source::TriangleRun::Topology::indexed) {
        if(!run.grid.empty())return false;
        if(run.indices.empty() || run.indices.size()>screen_source::TriangleRun::max_triangles ||
           run.vertices.size()>256 || run.suppressed.any() ||
           !std::ranges::all_of(run.vertices,valid_screen_vertex))return false;
        return std::ranges::all_of(run.indices,[&](const auto &face) {
            return std::ranges::all_of(face,[&](auto i){return i<run.vertices.size();});
        });
    }
    const bool grid=!run.grid.empty();
    if(grid && (run.topology!=screen_source::TriangleRun::Topology::strip ||
                !run.vertices.empty() || run.suppressed.any()))return false;
    const auto n=grid ? run.grid.size() : run.vertices.size();
    if(!run.indices.empty() || n<2 || n>screen_source::TriangleRun::max_triangles+2)return false;
    for(std::size_t i=0;i<n;++i) {
        if(grid) {
            const auto &p=run.grid[i];
            if(std::isfinite(p.s) && std::isfinite(p.t) && std::isfinite(p.q))continue;
        } else if(valid_screen_vertex(run.vertices[i]))continue;
        // ADC can leave an authored strip vertex unused. Inspect only the
        // three triangles which could have referenced this vertex.
        if(run.topology!=screen_source::TriangleRun::Topology::strip ||
           (i+2<n && !run.suppresses(i)) || (i && i+1<n && !run.suppresses(i-1)) ||
           (i>=2 && !run.suppresses(i-2)))return false;
    }
    return true;
}

bool submit_screen_run(Cpu &,screen_source::TriangleRun run) {
    if(!gpu_on())return false;
    if(!queue::active())return render_screen(run);
    if(!valid_screen_run(run))return false;
    // Each validated topology has a finite source footprint. A caller may
    // have reused an over-reserved vector, including an empty inactive one.
    // Keep only the allocation its topology can use in the 512-slot stream.
    const auto compact=[](auto &rows,std::size_t limit) {
        if(rows.capacity()>limit)std::decay_t<decltype(rows)>(rows).swap(rows);
    };
    constexpr auto limit=screen_source::TriangleRun::max_triangles;
    const bool indexed=run.topology==screen_source::TriangleRun::Topology::indexed;
    compact(run.vertices,run.vertices.empty() ? 0 : indexed ? 256 : limit+2);
    compact(run.grid,run.grid.empty() ? 0 : limit+2);
    compact(run.indices,indexed ? limit : 0);
    return submit_screen_resource(std::move(run));
}

template<class T>
T &world_operand(FifoPayload &slot,authored_scene::transport::Stamp stamp) {
    if(auto *plain=std::get_if<T>(&slot))return *plain;
    auto &joined=std::get<WithMaterial<T>>(slot);
    if(!joined.applied && joined.draw.stamp.scene==stamp.scene) {
        scene_source::WorldMaterial material;
        material.values=joined.values;
        apply_world_material(material);
        joined.applied=true;
    }
    return joined.draw;
}

Delivery consume_model_batch(const queue::Header &header,SourceDeadline deadline) {
    if(header.bytes || header.arg0)throw std::logic_error("invalid model batch marker");
    auto &slot=queue::render().front_operand<FifoPayload>();
    auto &batch=std::get<QueuedModelBatch>(slot);
    const auto stamp=world_stamp(0);
    if(batch.stamp.scene!=stamp.scene) {
        slot.emplace<std::monostate>();
        return Delivery::stale;
    }
    if(batch.work.draws.has_geometry() && !batch.work.visual)batch.work.visual=batch.camera.resolve(batch.work.draws.camera);
    const auto count=batch.work.draws.size();
    if(auto *trace=draw_trace::current;trace && !batch.next && count>1) {
        ++trace->world_batches;trace->world_batch_draws+=count;
    }
    const bool raster=batch.stamp.layout==stamp.layout;
    const auto status=draw_members(count,batch.next,deadline,[&](auto i) {
        draw_model_member(batch.work,unsigned(i),stamp.scene,raster);
    });
    if(status==Delivery::delivered)slot.emplace<std::monostate>();
    return status;
}

Delivery consume_retained_batch(const queue::Header &header,SourceDeadline deadline) {
    if(header.bytes || header.arg0)throw std::logic_error("invalid retained batch marker");
    auto &slot=queue::render().front_operand<FifoPayload>();
    const auto stamp=world_stamp(0);
    auto &batch=world_operand<QueuedRetainedBatch>(slot,stamp);
    if(batch.stamp.scene!=stamp.scene) {
        slot.emplace<std::monostate>();
        return Delivery::stale;
    }
    const auto &draws=batch.batch->resource->draws();
    // Retained GPU history can own the camera beyond this marker. Only the
    // immutable snapshot may cross that boundary, not its transport credit.
    const auto visual=batch.visual.resolve(batch.camera);
    if(auto *trace=draw_trace::current;trace && !batch.next) {
        ++trace->world_batches;trace->world_batch_draws+=draws.size();
    }
    const bool raster=batch.stamp.layout==stamp.layout;
    const auto status=draw_members(draws.size(),batch.next,deadline,[&](auto i) {
        draw_world(*draws[i],raster,&batch.camera,batch.frame,visual);
    });
    if(status==Delivery::delivered)slot.emplace<std::monostate>();
    return status;
}

Delivery consume_room_range(const queue::Header &header,SourceDeadline deadline) {
    if(header.bytes || header.arg0)throw std::logic_error("invalid room range marker");
    auto &slot=queue::render().front_operand<FifoPayload>();
    const auto stamp=world_stamp(0);
    auto &range=world_operand<RoomRange>(slot,stamp);
    if(stamp.scene!=range.stamp.scene) {
        slot.emplace<std::monostate>();
        return Delivery::stale;
    }
    if(range.selection) {
        auto &selection=*range.selection;
        selection.value.visual=selection.camera.resolve(*selection.value.camera);
        if(selection.textures)selection.value.textures=selection.textures->resource;
        g_render_room.bind(selection.value);
        // Binding transfers the actual camera and texture table, never their
        // FIFO credits. Partial delivery resumes without reinstalling.
        range.selection.reset();
    }
    const auto &binding=g_render_room.selected;
    const auto &segment=binding.directory->at(range.room)->at(range.segment);
    const auto *textures=range.binding ? nullptr : g_render_room.textures.at({range.room,range.segment}).get();
    scene_source::WorldRoomView view{range.billboard,range.rgba,range.authored_alpha,range.fog,segment};
    if(auto *trace=draw_trace::current;trace && !range.next) {
        ++trace->placement_rosters;trace->placement_roster_draws+=range.count;
    }
    const auto status=draw_members(range.count,range.next,deadline,[&](auto i) {
        view.member=range.first+unsigned(i);
        const auto &member=segment->placement(view.member);
        const auto &texture=textures ? textures->bindings.at(member.binding).value() : *range.binding;
        draw_field_placement(at1_geometry::WorldRoomRoster::placement(member,texture),*binding.camera,
            binding.camera->sample,stamp.layout==range.stamp.layout,nullptr,&view,binding.visual);
    });
    if(status==Delivery::delivered)slot.emplace<std::monostate>();
    return status;
}

template<class Work,class Visit>
Delivery resume_world_operand(authored_scene::transport::Stamp current,Visit &&visit) {
    auto &slot=queue::render().front_operand<FifoPayload>();
    auto *owned=std::get_if<std::unique_ptr<QueuedWorld<Work>>>(&slot);
    if(!owned || !*owned)return Delivery::unknown_ticket;
    auto &work=**owned;
    if(!current || work.stamp.scene!=current.scene) {
        slot.emplace<std::monostate>();
        return Delivery::stale;
    }
    try {
        const auto result=visit(std::as_const(work),work.next);
        if(result!=Delivery::partial && result!=Delivery::waiting)
            slot.emplace<std::monostate>();
        return result;
    } catch(...) {
        slot.emplace<std::monostate>();
        throw;
    }
}

Delivery consume_world_geometry(const queue::Header &header,[[maybe_unused]] const std::uint8_t *payload,SourceDeadline deadline) {
    using namespace authored_scene::transport;
    if(header.arg1==room_range_marker)return consume_room_range(header,deadline);
    if(header.arg1==model_batch_marker)return consume_model_batch(header,deadline);
    if(header.arg1==retained_batch_marker)return consume_retained_batch(header,deadline);
    if (header.bytes || header.arg1>std::variant_size_v<WorldPreparation>)
        throw std::logic_error("invalid owned world scene marker");
    const auto stamp=world_stamp(header.arg1);
    const auto current=header.arg0 ? Stamp{} : stamp;
    const auto status=header.arg1==0
        ? resume_world_operand<WorldWork>(current,[&](const auto &work,std::size_t &next) {
            const bool raster=work.stamp.layout==stamp.layout;
            auto *trace=draw_trace::current;
            if(const auto *world=std::get_if<WorldDrawSubmission>(&work.group)) {
                g_visual_owners.publish(world->draws,world->time,work.stamp.scene);
                draw_world(world->draws,raster);
            } else {
                const auto placements=[&](const auto &run,bool field) {
                    const auto count=member_count(run);
                    if(trace && !next) {
                        if(field){++trace->field_placement_runs;trace->field_placement_run_draws+=count;}
                        else {++trace->placement_rosters;trace->placement_roster_draws+=count;}
                    }
                    return draw_members(count,next,deadline,[&](auto i) {draw_member(run,i,raster);});
                };
                const auto resolve=[&](const auto &run) {
                    if(!run.visual)run.visual=work.group.placement_view.resolve(*run.camera);
                };
                if(const auto *run=std::get_if<FieldPlacementRun>(&work.group)) {
                    if(raster)resolve(*run);
                    return placements(*run,!run->frame);
                }
                if(const auto *actor=std::get_if<ActorPlacementRun>(&work.group)) {
                    if(!next) {
                        resolve(actor->placements);
                        prepare_actor(*actor,work.stamp.scene);
                    }
                    return placements(*actor,false);
                }
                if(const auto *room=std::get_if<RoomPlacementRun>(&work.group)) {
                    if(raster)resolve(*room);
                    return placements(*room,false);
                }
                if(const auto *screen=std::get_if<screen_source::Draw>(&work.group))draw_screen(*screen,raster);
                else if(const auto *run=std::get_if<screen_source::TriangleRun>(&work.group))
                    return consume_screen_run(*run,next,deadline,raster);
                else apply_world_material(std::get<scene_source::WorldMaterial>(work.group));
            }
            return Delivery::delivered;
        })
        : resume_world_operand<WorldPreparation>(current,[&](const auto &work,std::size_t &) {
            if (work.group.index()+1!=header.arg1) throw std::logic_error("world scene marker type mismatch");
            if (const auto *value=std::get_if<std::shared_ptr<scene_source::WorldUvValue>>(&work.group))
                gpu::prepare_world_uv(*value);
            else if(const auto *value=std::get_if<ImageUploadWork>(&work.group)) {
                const auto source=value->view();
                do {
                    if(gpu::publish_image_step(source,&value->words,value->publication,&value->pixels))return Delivery::delivered;
                } while(std::chrono::steady_clock::now()<deadline);
                return Delivery::partial;
            } else if(const auto *value=std::get_if<::at1::display_resources::Turn>(&work.group))
                apply_native_display(*value);
            else if(const auto *surface=std::get_if<SurfaceUploadWork>(&work.group))
                render_backdrop_surface(*surface);
            else if(const auto *turn=std::get_if<::at1::surface_resources::Turn>(&work.group))
                apply_native_surface(*turn);
            else render_backdrop_band(std::get<::at1::display_resources::BandImage>(work.group));
            return Delivery::delivered;
        });
    if (status==Delivery::unknown_ticket)
        throw std::logic_error("missing owned world scene operand");
    if (header.arg0)
        throw std::logic_error("world scene object overtook an unfinished material transfer");
    return status;
}

// Capture publication and guest-byte observation are separate obligations.
// The ordered marker retains the request even if its source owner no longer
// holds a receipt. A partially recorded capture keeps the selected raster.
struct NativeCaptureRequest final : ::at1::display_resources::CaptureReceipt {
    explicit NativeCaptureRequest(const ::at1::display_resources::CaptureSpan &span):source(span),frame(frame_count()) {}
    const ::at1::display_resources::CaptureSpan source;
    const std::uint64_t frame;
    const std::thread::id owner=std::this_thread::get_id();
    std::uint64_t position{}; // EE publication frontier, not the later join position
    ::at1::display_resources::RasterLease selected;
    std::uint64_t layout{};
    ::at1::display_resources::CapturedTiles result;
    std::atomic<std::uint32_t> done{};
    std::exception_ptr error;

    bool published() const noexcept override {return done.load(std::memory_order_acquire)!=0;}
    ::at1::display_resources::CapturedTiles await() const override {
        if(auto state=done.load(std::memory_order_acquire);!state) {
            const bool ee=std::this_thread::get_id()==owner;
            const hitch_history::Scope capture("capture-source-wait",ee ? "ee" : "capture",
                ee ? frame_count() : frame,source.first_tile,source.count);
            do {
                done.wait(state,std::memory_order_acquire);
                state=done.load(std::memory_order_acquire);
            } while(!state);
        }
        if(error)std::rethrow_exception(error);
        return result;
    }
};

std::shared_ptr<NativeCaptureRequest> publish_native_capture(const ::at1::display_resources::CaptureSpan &source) {
    auto request=std::make_shared<NativeCaptureRequest>(source);
    const auto receipt=reserve_fifo_payload({queue::kNativeCapture,0,0},request);
    auto &ring=queue::render();
    request->position=ring.producer_position();
    ring.finish_deferred(receipt);
    ring.flush();
    return request;
}

// A continuation is a consumer-owned observation. Even if EE publishes all
// tile spans before any rendering, adjacent markers can reuse the same
// immutable suffix. Every intervening logical command or layout change
// separates the two observations, including held work and source seals.
struct CaptureContinuation {
    std::uint64_t position{},layout{};
    std::weak_ptr<const ::at1::display_resources::DisplayResources> resources;
    ::at1::display_resources::SurfaceId color;
    unsigned next_tile{};
    std::size_t next_offset{};
    std::weak_ptr<const ::at1::display_resources::CapturePixels> pixels;
    std::weak_ptr<const gpu::hw::CapturedSceneColor> raster;

    bool reuse(NativeCaptureRequest &request,std::uint64_t current_layout) const {
        const auto &source=request.source;
        if(!source.first_tile || source.first_tile!=next_tile ||
           source.color!=color || source.resources!=resources.lock() ||
           request.position!=position+1 || current_layout!=layout)return false;
        const auto storage=pixels.lock();
        const auto image=source.retain_raster ? raster.lock() : nullptr;
        if(!storage || (source.retain_raster && !image))return false;
        request.layout=current_layout;
        request.result={storage,image,next_offset,source.count*::at1::backdrop::tile_bytes};
        return true;
    }
    void remember(const NativeCaptureRequest &request) {
        const auto next=request.source.first_tile+request.source.count;
        if(next>=::at1::backdrop::tile_count || !request.result.storage) {
            *this={};
            return;
        }
        *this={request.position,request.layout,request.source.resources,request.source.color,next,
            request.result.offset+request.result.length,request.result.storage,request.result.raster};
    }
};

std::shared_ptr<const ::at1::display_resources::CaptureReceipt>
issue_native_capture(const ::at1::display_resources::CaptureSpan &source) {
    if(!gpu_on() || !source.valid())return {};
    if(!queue::active()) {
        struct Ready final : ::at1::display_resources::CaptureReceipt {
            ::at1::display_resources::CapturedTiles value;
            explicit Ready(::at1::display_resources::CapturedTiles result):value(std::move(result)) {}
            ::at1::display_resources::CapturedTiles await() const override {return value;}
        };
        return std::make_shared<Ready>(gpu::capture_span(source));
    }
    if(queue::role()!=queue::Role::Emulation)return {};
    finish_field_placements();
    return publish_native_capture(source);
}

// Synchronous API for explicit observers and single-threaded fixtures.
::at1::display_resources::CapturedTiles capture_native_color(const ::at1::display_resources::CaptureSpan &source) {
    const auto request=issue_native_capture(source);
    if(!request)return {};
    return request->await();
}
gpu::SourceProgress consume_native_capture(const queue::Header &header,SourceDeadline deadline) {
    if(header.bytes || header.arg1)throw std::logic_error("invalid native capture marker");
    auto &slot=queue::render().front_operand<FifoPayload>();
    auto request=std::get<std::shared_ptr<NativeCaptureRequest>>(slot);
    if(!request)throw std::logic_error("missing native capture owner");
    static CaptureContinuation last; // render owner only
    try {
        if(header.arg0)throw std::logic_error("native capture overtook an unfinished transfer");
        if(gpu_on()) {
            const auto layout=authored_scene::layout.load(std::memory_order_acquire);
            if(!request->layout && last.reuse(*request,layout)) {
                // Same ordered source, no new GPU work or EE join.
            } else {
                if(!request->layout)request->layout=layout;
                const auto progress=gpu::capture_span_until(request->source,request->selected,request->result,deadline);
                if(progress!=gpu::SourceProgress::complete)return progress;
            }
        }
        last.remember(*request);
    } catch(...) {
        last={};
        request->error=std::current_exception();
    }
    slot.emplace<std::monostate>();
    request->done.store(1,std::memory_order_release);
    request->done.notify_all();
    return gpu::SourceProgress::complete;
}

bool valid_native_display(const ::at1::display_resources::Turn &turn) {
    namespace display=::at1::display_resources;
    const auto &r=turn.resources;
    return r && r->object && r->epoch && r->lifetime && r->colors[0] && r->colors[1] && r->depth &&
        r->colors[0]!=r->colors[1] && r->colors[0]!=r->depth && r->colors[1]!=r->depth &&
        r->spec==display::SurfaceSpec{640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16} &&
        r->scanout==display::Scanout{640,448,true,false} && turn.serial &&
        turn.draw_bank==(turn.source_counter&1u) && turn.present_bank==(turn.draw_bank^1u) &&
        turn.viewport==display::Viewport{0,0,640,448} && !turn.clear.depth &&
        (!turn.initializing || turn.source_counter<2);
}

void update_native_display_control(const ::at1::display_resources::Turn &turn) {
    const bool new_picture=!g_native_display_control ||
        g_native_display_control->present_bank!=turn.present_bank;
    const bool new_identity = new_picture ||
        g_native_display_control->resources->lifetime != turn.resources->lifetime ||
        g_native_display_control->resources->epoch != turn.resources->epoch;
    if (new_identity) session_timing::session.image_selected(frame_count(), turn.resources->epoch,
        turn.resources->lifetime, turn.serial, turn.source_counter);
    g_native_display_control=turn;
    if(new_picture)kernel::pace_picture();
}

bool submit_native_display(const ::at1::display_resources::Turn &turn) {
    if(!gpu_on() || !valid_native_display(turn))return false;
    if(queue::active()) {
        if(!submit_preparation(turn))return false;
    } else apply_native_display(turn);
    update_native_display_control(turn);
    return true;
}

void select_native_display(const ::at1::display_resources::Turn &turn,unsigned mask=3) {
    if(!valid_native_display(turn))throw std::logic_error("invalid native display material");
    const std::uint64_t frame=1ull<<24;
    for(unsigned i=0;i<2;++i) {
        if(!(mask&(1u<<i)))continue;
        auto &context=g_state.ctx[i];
        context.native_color=turn.resources->colors[turn.draw_bank].value;
        context.native_depth=turn.resources->depth.value;
        context.native_width=turn.resources->spec.width;
        context.native_height=turn.resources->spec.height;
        context.frame=frame;context.zbuf=10ull<<24;
        context.xyoffset=0x0000720000006c00ull;
        context.scissor=(639ull<<16)|(447ull<<48);
        context.test=i ? 0x50000u : 0x30000u;
    }
    g_state.colclamp=1;g_state.dthe=0;
    ++g_setup_generation;
}

void apply_native_display(const ::at1::display_resources::Turn &turn) {
    select_native_display(turn);
    g_native_display_render=turn;g_native_surface.reset();
    if(gpu_on())gpu::publish_display(turn);
}

bool submit_native_surface(const ::at1::surface_resources::Turn &turn) {
    if(!gpu_on() || !::at1::surface_resources::valid(turn))return false;
    if (!queue::active()) {apply_native_surface(turn);return true;}
    if (!turn.restore_display) return submit_preparation(turn);
    if (queue::role()!=queue::Role::Emulation) return false;
    // A restore names render-owned display state and has no source lease.
    // Carry only its selected contexts at the ordered draw position.
    finish_field_placements();
    queue::render().post({queue::kRestoreDisplay,turn.context_mask,0});
    return true;
}

void apply_native_surface(const ::at1::surface_resources::Turn &turn) {
    if(!::at1::surface_resources::valid(turn))throw std::logic_error("invalid native offscreen publication");
    if(turn.restore_display) {
        if(!g_native_display_render)throw std::logic_error("offscreen restore has no native display owner");
        select_native_display(*g_native_display_render,turn.context_mask);
        g_native_surface.reset();
        return;
    }
    const auto &r=*turn.resources;
    const auto color=r.spec.color==::at1::display_resources::ColorFormat::rgba8 ? 0u :
        r.spec.color==::at1::display_resources::ColorFormat::rgb8 ? 1u : 2u;
    const auto depth=r.spec.depth==::at1::display_resources::DepthFormat::unsigned32 ? 0u :
        r.spec.depth==::at1::display_resources::DepthFormat::unsigned24 ? 1u : 10u;
    for(unsigned i=0;i<2;++i) {
        if(!(turn.context_mask&(1u<<i)))continue;
        auto &context=g_state.ctx[i];
        context.native_color=r.color.value;context.native_depth=r.depth.value;
        context.native_width=r.spec.width;context.native_height=r.spec.height;
        context.frame=std::uint64_t(color)<<24;context.zbuf=(std::uint64_t(depth)<<24)|(1ull<<32);
        context.xyoffset=((2048ull-r.spec.height/2)*16<<32)|((2048ull-r.spec.width/2)*16);
        const auto &v=turn.viewport;
        context.scissor=std::uint64_t(v.left)|(std::uint64_t(v.left+v.width-1)<<16)|
            (std::uint64_t(v.top)<<32)|(std::uint64_t(v.top+v.height-1)<<48);
    }
    g_native_surface=turn.resources;
    ++g_setup_generation;
    if(gpu_on())gpu::publish_surface(turn);
}

void retire_image_bindings(std::span<const std::uint64_t> objects) {
    const auto retired=[&](std::uint64_t value) {
        return std::ranges::any_of(objects,[=](auto object) {
            return object ? value==object : !(value&at1_tim2_transfer::kNativeSourceBit);
        });
    };
    for(auto &binding:g_world_material_bindings) {
        if(retired(binding.image.object))binding.image={};
        if(retired(binding.palette.image.object))binding.palette={};
        for(auto &mip:binding.mips)if(retired(mip.object))mip={};
    }
    gpu::retire_images(objects);
}

bool submit_world_material(Cpu &cpu,unsigned,const scene_source::WorldMaterial &material) {
    return submit_screen_material(cpu,material);
}

void retire_world_geometry(std::uint32_t begin,unsigned bytes) {
    if (!bytes || !gpu_on()) return;
    finish_field_placements();
    g_field_schedules.retire(begin,bytes);
    g_source_room={};
    const auto retired=visual_time();
    if (queue::active()) queue::render().post({queue::kWorldRetire, begin, bytes, retired});
    else {
        g_visual_owners.retire(begin,bytes);
        gpu::retire_world_geometry(begin,bytes,retired);
    }
}

authored_scene::transport::Stamp native_ui_stamp() {
    // Surface selection and source material state are ordered with the draw.
    // The window canvas additionally binds its own drawable revision.
    return {scene_source::world_epoch.load(std::memory_order_acquire),1};
}

bool publish_native_ui(NativeUiWork &&work) {
    if(queue::role()!=queue::Role::Emulation)return false;
    QueuedUi item{native_ui_stamp(),UiMemory(work),std::move(work)};
    post_fifo_payload({queue::kNativeUi,0,0},std::move(item));
    return true;
}
std::uint64_t g_native_ui_accepted = 0, g_native_ui_refused = 0;
void retire_battle_numbers(const at1::battle_numbers::Draw &draw);
bool render_battle_numbers(const at1::battle_numbers::Draw &draw) {
    if (!gpu::draw_battle_numbers(gpu::canvas_target(g_state.ctx[0]),draw)) return false;
    retire_battle_numbers(draw);
    return true;
}
bool submit_battle_numbers(const at1::battle_numbers::Draw &draw) {
    if(!queue::active())return render_battle_numbers(draw);
    if(queue::role()!=queue::Role::Emulation)return false;
    post_fifo_payload({queue::kNativeUi,0,1},QueuedNumbers{native_ui_stamp(),draw});
    return true;
}
bool render_native_ui(const at1::native_ui::Canvas &canvas) {
    const char *reason=nullptr;
    const bool accepted=gpu::draw_native_ui(gpu::canvas_target(g_state.ctx[0]),canvas,&reason);
    if (accepted) {
        if (!g_native_ui_accepted++) std::fprintf(stderr, "[at1-native-ui] source-bound draw replaced; native canvas %ux%u at %d,%d\n", canvas.width, canvas.height, canvas.x, canvas.y);
    } else {
        if (!g_native_ui_refused++)
            std::fprintf(stderr,"[native-ui] canvas rejected: %s (%ux%u at %d,%d)\n",
                reason?reason:"native renderer",canvas.width,canvas.height,canvas.x,canvas.y);
    }
    return accepted;
}
bool render_dialogue(at1::dialogue_scene::Edge edge,const at1::dialogue_scene::Ticket &ticket,
                     bool blocked) {
    if (blocked) {
        gpu::dialogue_scope(at1::dialogue_scene::Edge::cancel,ticket);
        return false;
    }
    return gpu::dialogue_scope(edge,ticket);
}
bool submit_dialogue(at1::dialogue_scene::Edge edge,const at1::dialogue_scene::Ticket &ticket) {
    if (!queue::active())return render_dialogue(edge,ticket,false);
    if (queue::role()!=queue::Role::Emulation)return false;
    // A begin that was admitted must have its exact finish/cancel delivered.
    // The guest cannot retry a closing edge after leaving the source scope.
    // These are ordered required commands, not optional effect admission.
    queue::render().post({queue::kNativeDialogue, 0, std::uint32_t(edge), ticket});
    return true;
}

bool submit_native_ui(at1::native_ui::Canvas canvas) {
    if(!at1::native_ui::valid(canvas))return false;
    if(!queue::active())return render_native_ui(canvas);
    return publish_native_ui(std::move(canvas));
}

enum class WindowUiResult { staged, obsolete, refused };
WindowUiResult render_window_ui(const at1::window_ui::Canvas &canvas) {
    const bool staged=canvas.authored_hud_base ? gpu::prepend_authored_hud(canvas) : gpu::draw_window_ui(canvas);
    if(!staged) {
        // The drawable can change during staging. Check after a refusal so a
        // raced resize retires only this layer; source material stays ordered.
        return at1::window_ui::same_display(canvas.space.display,at1::window_ui::display())
            ? WindowUiResult::refused : WindowUiResult::obsolete;
    }
    if(canvas.authored_hud_base && canvas.encounter_base_owner)
        at1::encounter_hud_qa::admitted(canvas.frame,canvas.owner_epoch,
            canvas.encounter_base_owner,canvas.encounter_base_draws);
    return WindowUiResult::staged;
}
bool submit_window_ui(at1::window_ui::Canvas canvas) {
    if(!at1::window_ui::valid(canvas))return false;
    if(!queue::active())return render_window_ui(canvas)!=WindowUiResult::refused;
    return publish_native_ui(std::move(canvas));
}

void consume_native_ui(const queue::Header &header) {
    if (header.arg1==1) {
        auto &slot=queue::render().front_operand<FifoPayload>();
        const auto &numbers=std::get<QueuedNumbers>(slot);
        if (header.bytes || header.arg0) throw std::logic_error("invalid native battle numbers marker");
        if (numbers.stamp!=native_ui_stamp()) gpu::dialogue_scope(at1::dialogue_scene::Edge::cancel,{});
        else if (!render_battle_numbers(numbers.draw)) throw std::runtime_error("owned native battle numbers draw refused");
        slot.emplace<std::monostate>();
        return;
    }
    if(header.bytes || header.arg1)throw std::logic_error("invalid native UI marker");
    auto &slot=queue::render().front_operand<FifoPayload>();
    auto item=std::move(std::get<QueuedUi>(slot));
    slot.emplace<std::monostate>();
    if(header.arg0)throw std::logic_error("native UI overtook an unfinished material transfer");
    if(item.stamp!=native_ui_stamp()) {
        gpu::dialogue_scope(at1::dialogue_scene::Edge::cancel,{});
    } else if(const auto *window=std::get_if<at1::window_ui::Canvas>(&item.work)) {
        if(render_window_ui(*window)==WindowUiResult::refused)
            throw std::runtime_error("owned native window canvas draw refused");
    } else if(!render_native_ui(std::get<at1::native_ui::Canvas>(item.work))) {
        throw std::runtime_error("owned native canvas draw refused");
    }
}

void load_world_palette(const scene_source::PaletteSource &source) {
    if(!source)return;
    if(gpu_on() && !gpu::select_palette(source))
        throw std::logic_error("native palette source is unavailable");
}

void apply_screen_material(const screen_source::Draw &draw) {
    scene_source::WorldMaterial material;
    material.values=draw.material;
    material.image_source=draw.texture.image;
    material.palette_source=draw.texture.palette;
    material.surface_source=draw.texture.surface;material.surface_lease=draw.surface_lease;
    if(draw.textured) {
        // A completed Screen draw selects TEX0 in its primitive context,
        // independently of the context previously selected by a material setter.
        auto &context=material.values.contexts[draw.context];
        context.fields|=scene_source::WorldMaterialContext::texture;
        context.texture_mask=~std::uint64_t{};
        context.texture_value=draw.texture.tex0;
        context.replaces_image=true;
    }
    apply_world_material(material);
}

State screen_draw_state(const screen_source::Draw &draw) {
    State state{g_state};
    state.prim=std::uint64_t(draw.topology) | (draw.smooth?8u:0u) | (draw.textured?16u:0u) |
        (draw.fog?32u:0u) | (draw.blend?64u:0u) | (draw.antialias?128u:0u) |
        (draw.fixed_uv?256u:0u) | (draw.context<<9);
    return state;
}

Vertex screen_vertex(const screen_source::Vertex &v) {
    return {v.x,v.y,v.z,std::uint8_t(v.rgba),std::uint8_t(v.rgba>>8),
        std::uint8_t(v.rgba>>16),std::uint8_t(v.rgba>>24),v.q,v.s,v.t,v.u,v.v,v.fog};
}

Delivery consume_screen_run(const screen_source::TriangleRun &run,std::size_t &next,
                            SourceDeadline deadline,bool raster) {
    if(!next)apply_screen_material(run.draw);
    if(!raster)return Delivery::delivered;
    const at1::hud_source::Scope hud(nullptr);
    const auto state=screen_draw_state(run.draw);
    if(run.depth_mesh) {
        const auto &mesh=*run.depth_mesh;
        const auto &order=mesh.draw_order();
        return draw_members(run.face_count,next,deadline,[&](auto i) {
            const auto &face=mesh.topology()[order[run.first_face+i]];
            const auto &points=mesh.vertices();
            const std::array vertices{screen_vertex(points[face.points[0]].vertex()),screen_vertex(points[face.points[1]].vertex()),
                                      screen_vertex(points[face.points[2]].vertex())};
            gpu::draw(state,vertices.data(),3,run.draw.texture);
            ++g_primitives;
        });
    }
    if(run.topology==screen_source::TriangleRun::Topology::indexed) {
        return draw_members(run.indices.size(),next,deadline,[&](auto i) {
            const auto &face=run.indices[i];
            const std::array vertices{screen_vertex(run.vertices[face[0]]),screen_vertex(run.vertices[face[1]]),
                                      screen_vertex(run.vertices[face[2]])};
            gpu::draw(state,vertices.data(),3,run.draw.texture);
            ++g_primitives;
        });
    }
    const bool strip=run.topology==screen_source::TriangleRun::Topology::strip;
    const auto assemble=[&](std::size_t count,const auto &vertex) {
        if(count==2)return Delivery::delivered;
        auto first=vertex(strip ? next : 0);
        auto second=vertex(next+1);
        return draw_members(count-2,next,deadline,[&](auto i) {
            const auto last=vertex(i+2);
            if(!run.suppresses(i)) {
                const bool swap=strip && (i&1u);
                const std::array vertices{swap ? second : first,swap ? first : second,last};
                gpu::draw(state,vertices.data(),3,run.draw.texture);
                ++g_primitives;
            }
            if(strip)first=second;
            second=last;
        });
    };
    if(!run.grid.empty())return assemble(run.grid.size(),[&](auto i) {
        return screen_vertex(run.grid[i].vertex(run.grid_tint));
    });
    return assemble(run.vertices.size(),[&](auto i){return screen_vertex(run.vertices[i]);});
}

void draw_screen(const screen_source::Draw &draw, bool raster) {
    // The source author already completed each shape. No GS vertex queue or
    // command parser participates in this path, including diagnostic draws.
    apply_screen_material(draw);
    if(raster && !draw.material_only)draw_screen_vertices(draw,std::span(draw.vertices).first(draw.count));
}

void draw_screen_vertices(const screen_source::Draw &draw,std::span<const screen_source::Vertex> source_vertices) {
    const at1::hud_source::Scope hud(draw.hud ? &*draw.hud : nullptr);
    if(draw.canvas) {
        const char *reason=nullptr;
        const auto &canvas=*draw.canvas;
        if(!gpu::draw_native_ui(gpu::canvas_target(g_state.ctx[0]),canvas,&reason))
            throw std::runtime_error(std::string("source screen canvas refused: ")+(reason?reason:"native renderer")+
                " (x="+std::to_string(canvas.x)+", y="+std::to_string(canvas.y)+
                ", width="+std::to_string(canvas.width)+", height="+std::to_string(canvas.height)+")");
        ++g_primitives;
        return;
    }
    auto state=screen_draw_state(draw);
    if(draw.linear_cell) {
        const auto [left,top,right,bottom]=*draw.linear_cell;
        auto &c=state.ctx[draw.context];
        c.tex1=0x60; // linear magnification and minification at level zero
        c.clamp=0xau | (std::uint64_t(left)<<4) | (std::uint64_t(right)<<14) |
            (std::uint64_t(top)<<24) | (std::uint64_t(bottom)<<34);
    }
    std::array<Vertex,4> vertices;
    for(unsigned i=0;i<draw.count;++i) {
        vertices[i]=screen_vertex(source_vertices[i]);
        if (draw.linear_cell) {
            // Fixed UVs name integer GS samples. Use the cell edges with
            // centered drawable samples, then clamp every linear tap to the cell.
            vertices[i].u-=8;
            vertices[i].v-=8;
        }
    }
    const auto emit=[&](const Vertex *v,unsigned count) {
        const auto [first_u,past_u]=draw.sample_u;
        if(draw.raster_band.pending) {
            auto texture=draw.texture;
            if(auto band=resolve_backdrop_band(draw.raster_band,::at1::backdrop::texture_width(texture.tex0)))
                gpu::draw_raster_band(state,v,band);
            else {
                texture.image={::at1::backdrop::descriptor,0,0};
                gpu::draw(state,v,int(count),texture,0);
            }
        } else if(draw.raster_band) gpu::draw_raster_band(state,v,draw.raster_band);
        else gpu::draw(state,v,int(count),draw.paint ? draw.paint->texture : draw.texture,
                       std::uint32_t(first_u)|(std::uint32_t(past_u)<<16));
        ++g_primitives;
    };
    if(draw.paint) {
        const auto &paint=*draw.paint;
        auto &context=state.ctx[draw.context];
        context.tex0=paint.texture.tex0;
        context.clamp=5; // clamp to the authored level-zero image
        const auto linear=context.tex1&(1u<<5);
        context.tex1=linear|(linear<<1);
        if (paint.projective_uv) {
            const auto &uv=*paint.projective_uv;
            // Apply the crop in homogeneous coordinates so a tilted strip
            // retains the source's perspective, fog and depth interpolation.
            for (unsigned i=0;i<draw.count;++i) {
                auto &vertex=vertices[i];
                vertex.s=vertex.s*uv.scale_s+vertex.q*uv.offset_s;
                vertex.t=vertex.t*uv.scale_t+vertex.q*uv.offset_t;
            }
            for (unsigned i=2;i<draw.count;++i) emit(vertices.data()+i-2,3);
            return;
        }
        if (paint.bounds) {
            const auto &xy=*paint.bounds;
            vertices[0].x=xy[0];vertices[0].y=xy[1];
            vertices[1].x=xy[2];vertices[1].y=xy[3];
        }
        vertices[0].u=paint.uv[0];vertices[0].v=paint.uv[1];
        vertices[1].u=paint.uv[2];vertices[1].v=paint.uv[3];
        emit(vertices.data(),2);
        return;
    }
    using T=scene_source::WorldTopology;
    switch(draw.topology) {
    case T::points:
        for(unsigned i=0;i<draw.count;++i)emit(vertices.data()+i,1);
        break;
    case T::lines:
        for(unsigned i=0;i<draw.count;i+=2)emit(vertices.data()+i,2);
        break;
    case T::line_strip:
        for(unsigned i=1;i<draw.count;++i)emit(vertices.data()+i-1,2);
        break;
    case T::strip:
        for(unsigned i=2;i<draw.count;++i)emit(vertices.data()+i-2,3);
        break;
    case T::fan:
        for(unsigned i=2;i<draw.count;++i) {
            const std::array<Vertex,3> triangle{vertices[0],vertices[i-1],vertices[i]};
            emit(triangle.data(),3);
        }
        break;
    case T::triangles: case T::rectangle:emit(vertices.data(),draw.count);break;
    }
}

void consume_screen_primitive(const queue::Header &header) {
    auto &ring=queue::render();
    auto &slot=ring.front_operand<FifoPayload>();
    if (header.bytes || header.arg0) throw std::logic_error("invalid native screen primitive marker");
    const auto stamp=world_stamp(0);
    if(const auto *setter=std::get_if<QueuedMaterial>(&slot)) {
        if(setter->stamp.scene==stamp.scene)apply_world_material(setter->material);
        slot.emplace<std::monostate>();
        return;
    }
    screen_source::Draw draw;
    const auto &work=[&]() -> const QueuedPrimitive & {
        if(const auto *hud=std::get_if<QueuedHudPrimitive>(&slot)) {
            draw.hud=hud->endpoints();
            draw.linear_cell=hud->linear_cell;
            return *hud;
        }
        if(const auto *sampled=std::get_if<QueuedSampledPrimitive>(&slot)) {
            static_cast<screen_source::SamplingOverrides &>(draw)=sampled->sampling;
            return *sampled;
        }
        return std::get<QueuedPrimitive>(slot);
    }();
    if (work.stamp.scene==stamp.scene) {
        static_cast<screen_source::Primitive &>(draw)=work.primitive;
        // Two consecutive plain draws with the same selection and no
        // authored setters leave exactly the same material for the next draw.
        struct Selection {
            std::uint64_t next{};
            std::uint32_t generation{};
            unsigned context{};
            bool textured{};
            at1::hud_source::TextureSource texture{};
            authored_scene::transport::Stamp stamp{};
        };
        static Selection previous;
        // Atlas cells and replacement images override sampler state for this
        // draw. Rebuild the GPU setup on both sides of such an override.
        const bool plain=!draw.paint && !draw.linear_cell && !draw.hud && draw.material.empty();
        if (!plain || previous.next!=ring.front_sequence() || previous.generation!=g_setup_generation ||
            previous.context!=draw.context || previous.textured!=draw.textured ||
            previous.texture!=draw.texture || previous.stamp!=work.stamp)
            apply_screen_material(draw);
        if (stamp.layout==work.stamp.layout && !draw.material_only)
            draw_screen_vertices(draw,std::span(draw.vertices).first(draw.count));
        previous={ring.front_sequence()+1,g_setup_generation,draw.context,draw.textured,draw.texture,
                  plain ? work.stamp : authored_scene::transport::Stamp{}};
    }
    slot.emplace<std::monostate>();
}

void bind_field_placement_texture(const scene_source::WorldDraw &instance,bool load_palette) {
    // Every field placement authors one complete texture selection. The
    // ordered material latch still records it for subsequent native authors.
    if (instance.material) apply_world_material(*instance.material);
    if (instance.tex0) {
        const auto context=(instance.prim>>9)&1u;
        g_state.ctx[context].tex0=*instance.tex0;
        g_world_material_bindings[context]={instance.image_source,instance.palette_source,instance.mip_sources,0,{}};
        ++g_setup_generation;
        if (load_palette) load_world_palette(instance.palette_source);
    }
}

template<class Draw>
void draw_field_placement(Draw &&instance,const scene_source::Camera &camera,
                          std::uint64_t frame,bool raster,const scene_source::WorldActorPose *actor,
                          const scene_source::WorldRoomView *room,std::shared_ptr<const scene_source::VisualWorldState> visual) {
    bind_field_placement_texture(instance,!raster);
    if (raster) {
        auto publication=std::forward<Draw>(instance);
        publication.placement_visual=std::move(visual);
        const auto &binding=g_world_material_bindings[(instance.prim>>9)&1u];
        gpu::draw_world_geometry(g_state,std::move(publication),&camera,frame,actor,room,binding.surface);
    }
}

void draw_world(const scene_source::WorldDraw &draw,bool raster,const scene_source::Camera *camera,
                std::optional<std::uint64_t> frame,std::shared_ptr<const scene_source::VisualWorldState> visual) {
    if (draw.material) apply_world_material(*draw.material);
    if (draw.material_only) return;
    const auto context=(draw.prim>>9)&1u;
    auto &binding=g_world_material_bindings[context];
    const auto image=draw.image_source ? draw.image_source :
        draw.material ? draw.material->image_source : scene_source::ImageSource{};
    const auto palette=draw.palette_source ? draw.palette_source :
        draw.material ? draw.material->palette_source : scene_source::PaletteSource{};
    const auto &mips=draw.image_source ? draw.mip_sources :
        draw.material ? draw.material->mip_sources : draw.mip_sources;
    // An authored write replaces this context's binding. A draw with no
    // material write inherits the earlier source-owned resource selection.
    if (draw.tex0) {
        g_state.ctx[context].tex0=*draw.tex0;
        binding={image,palette,mips,0,{}};
        ++g_setup_generation;
        if (!raster) load_world_palette(palette);
    } else {
        if(image) {binding.image=image;binding.mips=mips;binding.surface=0;binding.surface_lease.reset();}
        else if(std::any_of(mips.begin(),mips.end(),[](const auto &mip){return bool(mip);}))binding.mips=mips;
        if(palette)binding.palette=palette;
    }
    if (!raster) return;
    if (draw.tex0 && !draw.material && !visual) {
        // A complete authored selection already matches the binding above.
        gpu::draw_world_geometry(g_state,draw,camera,frame);
        return;
    }
    auto resolved=draw;
    if(visual)resolved.placement_visual=std::move(visual);
    resolved.image_source=binding.image;resolved.palette_source=binding.palette;resolved.mip_sources=binding.mips;
    gpu::draw_world_geometry(g_state,std::move(resolved),camera,frame,nullptr,nullptr,binding.surface);
}

// Decoded once from the authored material record, separately from local
// geometry. This only updates the shared material binding; it is not a GS
// command-list replay and cannot contain transfers, signals or vertices.
void apply_world_material(const scene_source::WorldMaterial &material) {
    using V=scene_source::WorldMaterialValues;
    using C=scene_source::WorldMaterialContext;
    auto &s=g_state;
    const auto &v=material.values;
    if(v.second_context.has_value())g_second_material_context=*v.second_context;
    if(v.fields&V::scan_mask)s.scanmsk=v.scan_mask_value;
    if(v.fields&V::texture_alpha)s.texa=v.texture_alpha_value;
    if(v.fields&V::fog_color)s.fogcol=v.fog_color_value;
    if(v.fields&V::dither_matrix)s.dimx=v.dither_matrix_value;
    if(v.fields&V::dither)s.dthe=v.dither_value;
    if(v.fields&V::color_clamp)s.colclamp=v.color_clamp_value;
    if(v.fields&V::alpha_blend)s.pabe=v.alpha_blend_value;
    bool selected_binding=false;
    for(unsigned i=0;i<v.contexts.size();++i) {
        const auto &from=v.contexts[i];
        auto &to=s.ctx[i];auto &binding=g_world_material_bindings[i];
        if(from.fields&C::texture) {
            selected_binding=true;
            const auto texture=(to.tex0&~from.texture_mask)|(from.texture_value&from.texture_mask);
            if(from.replaces_image)binding={material.image_source,material.palette_source,material.mip_sources,material.surface_source,material.surface_lease};
            else {
                if((to.tex0^texture)&(63ull<<20)) {binding.image={};binding.mips={};binding.surface=0;binding.surface_lease.reset();}
                if(material.image_source) {binding.image=material.image_source;binding.mips=material.mip_sources;binding.surface=0;binding.surface_lease.reset();}
                binding.palette=material.palette_source;
            }
            if(material.surface_source) {
                binding.image={};binding.palette={};binding.mips={};
                binding.surface=material.surface_source;binding.surface_lease=material.surface_lease;
            }
            to.tex0=texture;load_world_palette(material.palette_source);
        }
        if(from.fields&C::clamp)to.clamp=from.clamp_value;
        if(from.fields&C::filter)to.tex1=from.filter_value;
        if(from.fields&C::origin)to.xyoffset=from.origin_value;
        if(from.fields&C::scissor)to.scissor=from.scissor_value;
        if(from.fields&C::blend)to.alpha=from.blend_value;
        if(from.fields&C::test)to.test=from.test_value;
        if(from.fields&C::force_alpha)to.fba=from.force_alpha_value;
        if(from.fields&C::color_policy)to.frame=from.color_value;
        if(from.fields&C::depth_policy)to.zbuf=from.depth_value;
        if(from.fields&C::first_mips)std::copy_n(material.mip_sources.begin(),3,binding.mips.begin());
        if(from.fields&C::second_mips)std::copy_n(material.mip_sources.begin()+3,3,binding.mips.begin()+3);
    }
    if(!selected_binding) {
        auto &binding=g_world_material_bindings[g_second_material_context];
        if(material.image_source) {binding.image=material.image_source;binding.mips=material.mip_sources;binding.surface=0;binding.surface_lease.reset();}
        else if(std::any_of(material.mip_sources.begin(),material.mip_sources.end(),
            [](const auto &mip){return bool(mip);}))binding.mips=material.mip_sources;
        if(material.palette_source)binding.palette=material.palette_source;
    }
    ++g_setup_generation;
}

}

std::shared_ptr<authored_scene::Receipt> authored_scene::publish_for_cutover(
        transport::Stamp stamp,::at1::effect_author::Group &&group) {
    return publish<FifoPayload>(queue::render(),stamp,std::move(group));
}

void render_surface(const ::at1::surface_resources::Turn &turn) {apply_native_surface(turn);}

void render_screen(const screen_source::Draw &draw) {
    if(!valid_screen(draw))throw std::logic_error("invalid completed native screen draw");
    draw_screen(draw);
}

bool render_screen(const screen_source::TriangleRun &run) {
    if(!valid_screen_run(run))return false;
    std::size_t next=0;
    return consume_screen_run(run,next,SourceDeadline::max(),true)==Delivery::delivered;
}

static void init_for_window([[maybe_unused]] const WindowTarget *target) {
    static bool built = false;
    if (built) return;
    gpu::SurfaceTarget surface_target{};
    if (target) surface_target = {static_cast<gpu::SurfaceTarget::Kind>(target->kind), target->display, target->window,
                                  target->surface, target->width, target->height};
    if (!gpu::init(gpu::Mode::primary, target ? &surface_target : nullptr))
        throw std::runtime_error("native GPU initialization failed; no alternate renderer is installed");
    at1_geometry::world_submit.store(submit_world_geometry,std::memory_order_release);
    at1_geometry::world_batch_submit.store(submit_world_batch,std::memory_order_release);
    at1_geometry::world_retained_submit.store(submit_world_retained,std::memory_order_release);
    at1_geometry::world_placement_submit.store(submit_world_placement,std::memory_order_release);
    at1_geometry::world_ordered_part_submit.store(submit_world_ordered_part,std::memory_order_release);
    at1_geometry::world_placement_batch_submit.store(submit_world_placement_batch,std::memory_order_release);
    at1_geometry::world_room_submit.store(submit_world_room,std::memory_order_release);
    at1_geometry::world_actor_submit.store(submit_world_actor,std::memory_order_release);
    at1_geometry::finish_world_placements.store(finish_field_placements,std::memory_order_release);
    screen_source::submit.store(submit_screen,std::memory_order_release);
    screen_source::submit_run.store(submit_screen_run,std::memory_order_release);
    screen_source::submit_material.store(submit_screen_material,std::memory_order_release);
    at1_geometry::world_material.store(submit_world_material,std::memory_order_release);
    at1_geometry::world_retire.store(retire_world_geometry,std::memory_order_release);
    at1_geometry::world_uv_prepare.store(prepare_world_uv,std::memory_order_release);
    at1_tim2_transfer::submit.store(submit_source_image,std::memory_order_release);
    at1_fmv::native::submit_pixels.store(submit_movie_pixels,std::memory_order_release);
    at1_tim2_transfer::retire.store(retire_source_images,std::memory_order_release);
    at1_backdrop_source::band_submit.store(submit_band_image,std::memory_order_release);
    at1_backdrop_source::surface_submit.store(submit_surface_image,std::memory_order_release);
    ::at1::display_resources::consumer.store(submit_native_display,std::memory_order_release);
    ::at1::surface_resources::consumer.store(submit_native_surface,std::memory_order_release);
    at1_native_capture_source::capture.store(capture_native_color,std::memory_order_release);
    at1_native_capture_source::issue.store(issue_native_capture,std::memory_order_release);
    at1::native_ui::install(submit_native_ui, at1_system_menu::rasterize_pc_glyph);
    at1::dialogue_scene::source_now.store(+[]()->std::uint64_t {
        const auto frame=frame_count();return !g_options.widescreen || frame==UINT64_MAX?0:frame+1;
    },std::memory_order_release);
    at1::dialogue_scene::enqueue.store(submit_dialogue,std::memory_order_release);
    at1::battle_numbers::submitter.store(submit_battle_numbers,std::memory_order_release);
    at1::hud_source::frame_provider.store(+[]()->std::uint64_t {
        const auto frame=frame_count();return frame==UINT64_MAX?0:frame+1;
    },std::memory_order_release);
    at1::window_ui::install(submit_window_ui);
    built = true;
}

// Headless and lazy callers retain the original no-window initialization API.
void init() { init_for_window(nullptr); }

void render_reset() {

    init();
    g_state={};
    g_render_room={};
    g_world_material_bindings={};g_second_material_context=false;
    g_native_display_render.reset();g_native_surface.reset();
    if(gpu_on())gpu::restore_display(nullptr);
    ++g_setup_generation;
    g_primitives = 0;
}

// A source reset discards material and surface ownership.
void soft_reset() {

    g_state={};
    g_render_room={};
    g_world_material_bindings={};g_second_material_context=false;
    g_native_display_render.reset();g_native_surface.reset();
    if(gpu_on())gpu::restore_display(nullptr);
    ++g_setup_generation;
}

void reset() {
    g_source_room={};
    session_timing::session.clear_image();
    g_native_display_control.reset();
    ::at1::surface_resources::reset();
    at1_surface_source::clear();
    if (queue::active()) queue::render().post_boundary({queue::kReset, 0, 0});
    else render_reset();
}

namespace at1_fmv {
const subtitles::Movie *active_subtitles(unsigned record, unsigned picture, unsigned rate) noexcept {
    return subtitle_source().find(record,picture,rate);
}
void prepare_subtitle_source() noexcept {
    try {
        subtitle_source().prepare(os::env("PS2_PLAYER_MANIFEST_OWNS_PACKS") == "1"
            ? os::env("PS2_AT1_MOVIE_SUBTITLES") : std::string{});
    } catch (const std::exception &) {
        subtitle_source().prepare({});
    }
}
}

at1::hud_source::TextureSource source_texture(unsigned context) {
    if(context>=2)throw std::logic_error("invalid source material context");
    const auto &binding=g_world_material_bindings[context];
    return {g_state.ctx[context].tex0,binding.image,binding.palette,binding.surface};
}
std::array<scene_source::ImageSource,6> source_texture_mips(unsigned context) {
    if(context>=2)throw std::logic_error("invalid source material context");
    return g_world_material_bindings[context].mips;
}
namespace {
void retire_battle_numbers(const at1::battle_numbers::Draw &draw) {
    // Other screen authors can inherit the glyph atlas and source-over blend.
    scene_source::WorldMaterial material;
    auto &context=material.values.contexts[0];
    using C=scene_source::WorldMaterialContext;
    context.fields=C::texture|C::blend;
    context.texture_value=draw.texture.tex0;
    context.texture_mask=scene_source::material_texture_fields;
    context.replaces_image=true;
    context.blend_value=0x44;
    material.image_source=draw.texture.image;
    material.palette_source=draw.texture.palette;
    apply_world_material(material);
    g_primitives+=draw.row.glyphs();
}
}

void reset_source_surfaces() {
    g_source_room={};
    session_timing::session.clear_image();
    g_native_display_control.reset();
    if(queue::active())queue::render().post_boundary({queue::kSoftReset, 0, 0});
    else soft_reset();
}

void vblank(bool start) {
    if (start) {
        const auto frame=frame_count();
        motion_ingress::ee.turn(motion_ingress::range(),frame,"ee");
        if (queue::active()) queue::render().publish_vblank(static_cast<std::uint32_t>(frame));
        else {
            motion_ingress::render.turn(motion_ingress::range(),frame,"render");
            g_render_frame=frame_count();
            if (tail_trace::range().first) draw_trace::begin_source(g_render_frame);
            const draw_trace::Current trace(draw_trace::source_frame);
            if (gpu_on()) gpu::flush();
        }
    }
}

bool attach_window(int kind, void *display, std::uint64_t window, void *surface, std::uint32_t width, std::uint32_t height) {
    const WindowTarget window_target{static_cast<WindowTarget::Kind>(kind), display, window, surface, width, height};
    init_for_window(&window_target);

    if (gpu::mode() != gpu::Mode::primary) return false;
    const gpu::SurfaceTarget target{static_cast<gpu::SurfaceTarget::Kind>(kind), display, window, surface, width, height};
    return gpu::attach_surface(target);
}

void resize_window(std::uint32_t width, std::uint32_t height) {

    gpu::resize_surface(width, height);
}

const char *configure_window_video(std::uint32_t width, std::uint32_t height,
                                   int render_percent, int present_mode, int frame_latency) {
    return gpu::configure_window_video(width, height, render_percent, present_mode, frame_latency);
}

DisplayPicture display_picture() {
    if(!g_native_display_control)return {};
    const auto &turn=*g_native_display_control;
    const auto &size=turn.resources->scanout;
    return {turn.present_color().value,size.width,size.height};
}

static std::uint32_t last_source_frame;

bool display(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    return display(display_picture(),rgba,width,height);
}
bool display(const DisplayPicture &picture, std::vector<std::uint32_t> &rgba,
             std::uint32_t &width, std::uint32_t &height) {
    if(!picture) { rgba.clear();width=height=0;return false; }
    if(gpu_on()) {
        width=picture.width;height=picture.height;
        return gpu::display({picture.native_color,width,height,false},rgba,width,height);
    }
    rgba.clear();width=height=0;return false;
}

// Only the EE waits here. The queue publishes its request to the owner and
// the completion counter publishes the owner's result back to the EE.
static std::atomic<std::uint32_t> g_flush_done{0};
static std::exception_ptr g_flush_error;

static void wait_gpu_idle() {
    if (gpu_on()) gpu::wait_idle();
}

static void serve_flush() {
    try {
        wait_gpu_idle();
    } catch (...) {
        g_flush_error = std::current_exception();
    }
    g_flush_done.fetch_add(1, std::memory_order_release);
    queue::notify(g_flush_done);
}

void flush_and_wait() {
    if (!queue::active() || queue::role() == queue::Role::Render) {
        wait_gpu_idle();
        return;
    }
    g_flush_error = {};
    const auto seen = g_flush_done.load(std::memory_order_acquire);
    const tail_trace::Scope span("ee-render-flush", frame_count(), seen);
    const hitch_history::Scope wait("render-flush", "ee", frame_count(), seen);
    queue::render().post_boundary({queue::kFlush, 0, 0});
    while (g_flush_done.load(std::memory_order_acquire) == seen) queue::wait(g_flush_done, seen);
    if (g_flush_error) std::rethrow_exception(g_flush_error);
}

void start_thread() {
    queue::render().start(4096, true);
}

namespace {
// EE only. Guest clocks are serialized; this host generation never is.
struct SourceAspectTimeline {
    std::uint64_t sealed_frame{};
    std::uint32_t queued_aspect{}; // 0 inherit, 1 original media, 2 native world
    std::uint32_t generation{};
} g_source_aspect;
}

std::uint32_t reset_source_timeline(std::uint64_t next_frame) {
    if (g_source_aspect.generation == UINT32_MAX)
        throw std::runtime_error("native presentation timeline exhausted");
    auto &wide = at1_widescreen::session();
    if (wide.enabled() && (!next_frame || next_frame == UINT64_MAX))
        throw std::runtime_error("invalid native presentation timeline start");
    wide.reset_presentation_timeline();
    at1::hud_source::roster_writer={};
    if (wide.enabled() && !wide.begin_frame(next_frame))
        throw std::runtime_error("invalid native presentation timeline start");
    g_source_aspect.sealed_frame=0;
    g_source_aspect.queued_aspect=0;
    scene_source::visual_epoch=++g_source_aspect.generation;
    return g_source_aspect.generation;
}

std::uint32_t present_frame() { return last_source_frame; }

static std::uint32_t submit_source_aspect(std::uint64_t frame) {
    auto &sealed_frame = g_source_aspect.sealed_frame;
    auto &queued_aspect = g_source_aspect.queued_aspect;
    auto &wide = at1_widescreen::session();
    if (wide.enabled() && frame > sealed_frame) {
        const auto stamp = wide.finish_frame(frame);
        const auto before = queued_aspect;
        if (stamp.frame_id != frame) {
            queued_aspect = 1;
            std::fprintf(stderr, "[at1-wide-frame] missing content stamp frame=%llu\n", static_cast<unsigned long long>(frame));
        } else if (stamp.aspect == at1_widescreen::DisplayAspect::native_4_3) queued_aspect = 1;
        else if (stamp.aspect == at1_widescreen::DisplayAspect::hor_plus_16_9) {
            // A repeated FMV framebuffer does not become wide just because no
            // new movie strip was submitted this refresh. Switch on positively
            // observed UI/scene producers in this exact source frame. Camera
            // observations are read-only; no patched matrix or global counter
            // participates in presentation ownership.
            if (queued_aspect != 1 || stamp.ui_vertices || stamp.scene_observations) queued_aspect = 2;
        } else if (stamp.aspect == at1_widescreen::DisplayAspect::unsupported_mixed) {
            queued_aspect = 1;
            std::fprintf(stderr, "[at1-wide-frame] unsupported_mixed frame=%llu\n", static_cast<unsigned long long>(frame));
        } else {
            queued_aspect = 1;
            std::fprintf(stderr, "[at1-wide-frame] missing content stamp frame=%llu\n", static_cast<unsigned long long>(frame));
        }
        if (before != queued_aspect)
            std::fprintf(stderr, "[at1-wide-frame] frame=%llu chart=%s ui=%llu movie_strips=%llu scene_observations=%llu\n",
                static_cast<unsigned long long>(frame), queued_aspect == 1 ? "original" : "world",
                static_cast<unsigned long long>(stamp.ui_vertices), static_cast<unsigned long long>(stamp.movie_draws),
                static_cast<unsigned long long>(stamp.scene_observations));
        sealed_frame = frame;
        if (!wide.begin_frame(frame + 1)) throw std::runtime_error("invalid next native presentation frame");
    }
    // Admission is source-scoped and confirms ONLY in the matching selector.
    // Unsupported renderer/UI-coordinate modes never publish guessed hitboxes.
    // Requested widescreen alone is insufficient: movie/mixed/missing stamps
    // may queue a 4:3 surface while the host normalizes clicks for 16:9.
    const bool pointer_viewport_matches = native_pointer_viewport_matches(
        g_options.widescreen, wide.enabled(), queued_aspect);
    native_pointer_submitted(frame,pointer_viewport_matches,1);
    return queued_aspect;
}

void post_present() {
    const auto frame = frame_count();
    const auto queued_aspect = submit_source_aspect(frame);
    const auto content = at1_widescreen::session().take_source_content();
    const auto &stamp=host_presentation::source_stamp;
    const auto host=stamp.token==frame ? stamp.deadline : host_presentation::Clock::now();
    const auto period=stamp.token==frame ? stamp.period : std::chrono::nanoseconds(1'000'000'000/(g_options.pal ? 50 : 60));
    const scene_source::Frame source{static_cast<std::uint32_t>(frame),g_source_aspect.generation,
        scene_source::source_time_ns(ps2::now(),kEeClock),
        std::chrono::duration_cast<std::chrono::nanoseconds>(host.time_since_epoch()).count(),
        std::chrono::duration_cast<std::chrono::nanoseconds>(period).count()};
    QueuedPicture picture{source,display_picture(),::at1::camera::latch_aspect(),field_camera::seal_visual_cameras(source.time_ns),
                          at1::hud_source::seal_roster(frame),session_timing::session.ready(source.token, source.epoch)};
    if(scene_trace::journal && scene_trace::journal->includes(source.token)) {
        scene_trace::ee(source.epoch,source.token,scene_trace::Stage::sealed,
            {scene_trace::ns(source.time_ns),scene_trace::ns(source.host_time_ns),scene_trace::ns(source.period_ns),
             picture.scanout.native_color,picture.cameras.count});
        for(const auto &binding:picture.cameras.view())
            scene_trace::ee(source.epoch,source.token,scene_trace::Stage::sealed_camera,
                {scene_trace::ns(binding.curve->end_time_ns())},&binding.curve->endpoint());
    }
    {
        const tail_trace::Scope enqueue("ee-present-enqueue", frame);
        const hitch_history::Scope publish("source-enqueue", "ee", frame, source.token, queued_aspect);
        const auto flags = queued_aspect | (content.movie_packet ? 4u : 0u) | (content.projected_scene ? 8u : 0u);
        queue::render().seal(std::make_unique<SealedPicture>(std::move(picture), flags));
    }
    session_timing::session.published(source.token, source.epoch);
    hitch_history::observe(hitch_history::Counter::source_publish, source.token);
}

Rendered render_pending(bool surface,const std::function<void(const DisplayPicture &)> &on_present, double budget_ms) {
    queue::role() = queue::Role::Render;
    // A diagnostic selected the exact retained source. Yield to the host's
    // ordinary deadline pump before later screen/display work can replace it.
    if (gpu_on() && gpu::capture_source_pending()) return Rendered::busy;
    queue::Header h;
    const std::uint8_t *payload = nullptr;
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::duration_cast<SourceDeadline::duration>(
        std::chrono::duration<double,std::milli>(budget_ms));
    // PS2_HITCH_LOG=<ms>: per picture, how long the window thread worked on each kind of message (wall clock and its own CPU time), and any
    // single message that took longer than the limit (docs/hitches.md). The picture's lines are printed when it is handed to the screen.
    static std::array<double,queue::kTypeCount+1> busy{};
    static std::array<std::uint32_t,queue::kTypeCount+1> messages{};
    static std::uint32_t last_frame = 0;
    static double cpu_at_start = 0;
    const bool hitch_on = hitch::on();
    const bool hitch_history_on = hitch_history::enabled();
    for (std::uint32_t n = 1; queue::render().peek(h, payload); ++n) {
        // One native item can consume the entire host slice. Check between
        // every complete FIFO message so the single display deadline stays
        // independent of source publication frequency.
        const auto now = n == 1 ? start : std::chrono::steady_clock::now();
        if (n > 1 && now>=deadline) return Rendered::busy;
        bool presented = false;
        auto delivery=Delivery::delivered;
        auto source_progress=gpu::SourceProgress::complete;
        hitch::Clock::time_point step_start{};
        double step_cpu = 0;
        if (hitch_on) {
            step_start = hitch::Clock::now();
            step_cpu = hitch::thread_cpu_ms();
            if (!cpu_at_start) cpu_at_start = step_cpu;
        }
        // Match an expensive queue item to the interval before the next seal.
        // The ID here is a queue-side hint, not a claim about the item author.
        const auto next_seal = h.type == queue::kPresent ? h.arg0 : tail_trace::source_frame + 1;
        const auto message_begin = tail_trace::includes(next_seal) ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
        const scene_trace::Scope scene_trace_scope(next_seal);
        const auto draw_frame=h.type==queue::kPresent ? h.arg0 : last_draw_seal+1;
        if (tail_trace::range().first) draw_trace::begin_source(draw_frame);
        const auto draw_capture=draw_trace::source_frame;
        const draw_trace::Current draw_scope(draw_capture);
        const bool trace_message = hitch_history_on && (h.type == queue::kScreenPrimitive || h.type == queue::kWorldScene || h.type == queue::kImageRetire ||
            h.type == queue::kRestoreDisplay || h.type == queue::kAuthoredScene ||
            h.type == queue::kNativeUi || h.type == queue::kPresent || h.type == queue::kFlush ||
            h.type == queue::kNativeCapture || h.type == queue::kVblank);
        const hitch_history::Scope message(trace_message ? "render-message" : nullptr, "graphics", next_seal, h.type, h.arg0,
                                          std::chrono::microseconds(250));
        switch (h.type) {
        case queue::kScreenPrimitive:
            consume_screen_primitive(h);
            break;
        case queue::kWorldScene:
            delivery=consume_world_geometry(h,payload,deadline);
            break;
        case queue::kRestoreDisplay:
            apply_native_surface({{},h.arg0,{},{},false,true});
            break;
        case queue::kImageRetire: {
            std::array<std::uint64_t,queue::Message::max_payload/sizeof(std::uint64_t)> objects;
            if (!h.bytes || h.bytes>sizeof objects || h.bytes%sizeof(std::uint64_t))
                throw std::logic_error("invalid image retirement event");
            std::memcpy(objects.data(),payload,h.bytes);
            retire_image_bindings(std::span(objects).first(h.bytes/sizeof(std::uint64_t)));
            break;
        }
        case queue::kNativeCapture:
            source_progress=consume_native_capture(h,deadline);
            break;

        case queue::kWorldRetire: {
            scene_source::VisualTime retired;
            if(h.bytes!=sizeof retired)throw std::runtime_error("invalid world retirement event");
            std::memcpy(&retired,payload,sizeof retired);
            g_visual_owners.retire(h.arg0,h.arg1);
            g_render_room={};
            gpu::retire_world_geometry(h.arg0,h.arg1,retired);
            break;
        }
        case queue::kAuthoredScene: {
            if(h.bytes)throw std::logic_error("invalid authored scene marker");
            auto &slot=queue::render().front_operand<FifoPayload>();
            const auto stamp=!h.arg0 ? authored_scene::source_stamp(g_render_frame) : authored_scene::transport::Stamp{};
            authored_scene::receive(slot,stamp,gpu::draw_authored_scene);
            break;
        }
        case queue::kReset: render_reset(); break;
        case queue::kSoftReset: soft_reset(); break;
        case queue::kVblank:
            tail_trace::source_frame = h.arg0;
            motion_ingress::render.turn(motion_ingress::range(),h.arg0,"render");
            g_render_frame=h.arg0;
            if(gpu_on())source_progress=gpu::flush_until(deadline,queue::render().vblank_intervals());
            break;
        case queue::kPresent: {
            tail_trace::source_frame = h.arg0;
            const tail_trace::Scope seal_trace("render-seal",h.arg0);
            auto *seal = static_cast<SealedPicture *>(queue::render().front_picture());
            if (!seal || h.bytes || seal->value.source.token != h.arg0)
                throw std::runtime_error("native source marker lost its owner");
            auto &picture = seal->value;
            const scene_trace::Scope source_scope(picture.source.token,picture.source.epoch);
            if(!picture.received) {
                scene_trace::graphics(scene_trace::Stage::source_received,
                    {scene_trace::ns(picture.source.time_ns),picture.scanout.native_color,picture.cameras.count});
                const tail_trace::Scope prepare("render-seal-prepare",h.arg0);
                session_timing::session.received(picture.timing);
                motion_ingress::render.seal(picture.source.token);
                if (gpu_on() && (picture.hud.party.count || picture.hud.pointer)) {
                    const auto aspect=h.arg1&3u;
                    gpu::finish_source_hud(picture.hud,aspect ? aspect==2 : g_options.widescreen);
                }
                picture.received=true;
            }
            if(surface && gpu::has_surface() && picture.scanout) {
                const auto &scan=picture.scanout;
                const gpu::DisplaySource src{scan.native_color,scan.width,scan.height,(h.arg1&4u)!=0,(h.arg1&8u)!=0};
                const auto aspect=h.arg1&3u;
                source_progress=gpu::publish_source_until(src,picture.source,aspect==1 ? 0 : aspect==2 ? 1 : -1,
                                                          picture.next_scene_aspect,picture.cameras,picture.timing,deadline);
                if(source_progress!=gpu::SourceProgress::complete) break;
            } else {
                if(surface && gpu::has_surface())gpu::advance_blank_source(picture.next_scene_aspect);
                native_pointer_presented(native_pointer_source(picture.source.epoch,picture.source.token),false);
            }
            const auto scanout=picture.scanout;
            last_source_frame=h.arg0;
            queue::render().pop();
            if(on_present)on_present(scanout);
            draw_trace::seal_source(h.arg0);
            last_draw_seal=h.arg0;
            presented = true;
            break;
        }
        case queue::kState:
            serve_state(payload); break;
        case queue::kFlush:
            serve_flush(); break;
        case queue::kNativeDialogue:
            if (h.bytes==sizeof(at1::dialogue_scene::Ticket) && h.arg1<=unsigned(at1::dialogue_scene::Edge::finish_empty_body)) {
                at1::dialogue_scene::Ticket ticket;
                std::memcpy(&ticket,payload,sizeof ticket);
                render_dialogue(static_cast<at1::dialogue_scene::Edge>(h.arg1),ticket,h.arg0!=0);
            }
            break;
        case queue::kNativeUi:
            consume_native_ui(h);
            break;
        default: break;
        }
        if (message_begin != tail_trace::Clock::time_point{}) {
            const auto end = tail_trace::Clock::now();
            if (end - message_begin >= std::chrono::milliseconds(2)) {
                tail_trace::event("render-message", next_seal, h.type, h.bytes, message_begin, end);
                if (h.type==queue::kWorldScene)
                    tail_trace::event("render-world-work",next_seal,h.arg1,0,message_begin,end);
            }
        }
        if (hitch_on) {
            const double ms = hitch::ms_since(step_start);
            const unsigned kind = std::min<unsigned>(h.type,queue::kTypeCount);
            busy[kind] += ms;
            ++messages[kind];
            if (h.type == queue::kVblank) last_frame = h.arg0;
            if (ms > hitch::threshold_ms()) {
                std::fprintf(stderr, "[hitch] window thread: one message of kind %u (arg0=%u arg1=%u, %u payload bytes) took %.1f ms (its CPU time %.1f ms), around frame %u\n",
                             h.type, h.arg0, h.arg1, h.bytes, ms, hitch::thread_cpu_ms() - step_cpu, last_frame);

            }
            if (presented) {
                double total = 0;
                for (const double b : busy) total += b;
                static std::FILE *const table = [] {  // PS2_HITCH_PICTURES=<file>: one line per picture
                    const std::string path = os::env("PS2_HITCH_PICTURES");
                    std::FILE *f = path.empty() ? nullptr : os::open(path.c_str(), "w");
                    if (f) std::fprintf(f, "frame gap_ms native_msgs native_ms other_ms flush_ms acquire_ms submit_ms present_ms\n");
                    return f;
                }();
                if (table) {
                    static hitch::Clock::time_point last_picture = hitch::Clock::now();
                    const auto now = hitch::Clock::now();
                    const hitch::PictureTimes &pt = hitch::picture_times();
                    const auto native_messages=messages[queue::kWorldScene]+messages[queue::kScreenPrimitive]+
                        messages[queue::kImageRetire]+messages[queue::kRestoreDisplay];
                    const auto native_ms=busy[queue::kWorldScene]+busy[queue::kScreenPrimitive]+
                        busy[queue::kImageRetire]+busy[queue::kRestoreDisplay];
                    std::fprintf(table, "%u %.2f %u %.2f %.2f %.2f %.2f %.2f %.2f\n", last_frame,
                                 std::chrono::duration<double, std::milli>(now-last_picture).count(), native_messages,
                                 native_ms, total-native_ms-busy[queue::kPresent], pt.flush, pt.acquire, pt.submit, pt.present);
                    last_picture = now;
                }
                if (total > hitch::threshold_ms()) {
                    std::fprintf(stderr, "[hitch] window thread, picture after frame %u: %.1f ms busy (CPU %.1f ms):", last_frame, total, hitch::thread_cpu_ms() - cpu_at_start);
                    static const char *const names[] = {"reset", "soft-reset", "vblank", "present", "state", "flush", "native-ui", "authored-scene", "world-scene", "world-retire", "dialogue", "capture", "image-retire", "restore-display", "screen-primitive", "other"};
                    static_assert(std::size(names)==queue::kTypeCount+1);
                    for (unsigned k = 0; k < messages.size(); ++k)
                        if (messages[k]) std::fprintf(stderr, " %s %u msgs %.1f ms;", names[k], messages[k], busy[k]);
                    std::fprintf(stderr, "\n");
                }
                busy.fill(0);
                messages.fill(0);
                cpu_at_start = 0;
            }
        }
        if (presented) return Rendered::presented;
        switch(source_progress) {
        case gpu::SourceProgress::waiting_gpu: return Rendered::waiting_gpu;
        case gpu::SourceProgress::waiting_worker: return Rendered::waiting;
        case gpu::SourceProgress::more: return Rendered::busy;
        case gpu::SourceProgress::complete: break;
        }
        if (delivery==Delivery::waiting) return Rendered::waiting;
        if (delivery==Delivery::partial) return Rendered::busy;
        queue::render().pop();
    }
    return Rendered::idle;
}

std::uint64_t primitives_drawn() { return g_primitives; }
std::uint64_t input_source_frame() noexcept { return g_render_frame+1; }
#ifdef AT1_SCENE_GEOMETRY_DIAG
std::uint64_t geometry_source() noexcept { return g_render_frame; }
#endif

void stats() {
    gpu::stats();
    std::fprintf(stderr, "[native-scene] %llu primitives drawn\n", static_cast<unsigned long long>(g_primitives));
}

}

namespace ps2::renderer {

namespace {

std::atomic<std::uint32_t> g_state_done{0};
std::exception_ptr g_state_error;

void native_display_state(ps2::state::Stream &s) {
    namespace display=::at1::display_resources;
    bool active=g_native_display_control.has_value();
    s.pod(active);
    if(!active) {
        if(s.loading()) {
            session_timing::session.clear_image();
            g_native_display_control.reset();g_native_display_render.reset();
        }
        return;
    }
    auto turn=g_native_display_control.value_or(display::Turn{});
    auto resources=turn.resources ? *turn.resources : display::DisplayResources{};
    s.pod(resources.object);s.pod(resources.lifetime);
    for(auto &id:resources.colors)s.pod(id.value);
    s.pod(resources.depth.value);
    s.pod(resources.spec.width);s.pod(resources.spec.height);
    s.pod(resources.spec.color);s.pod(resources.spec.depth);
    s.pod(resources.scanout.width);s.pod(resources.scanout.height);
    s.pod(resources.scanout.interlaced);s.pod(resources.scanout.frame_mode);
    s.pod(turn.serial);s.pod(turn.source_counter);s.pod(turn.draw_bank);s.pod(turn.present_bank);
    s.pod(turn.viewport.left);s.pod(turn.viewport.top);s.pod(turn.viewport.width);s.pod(turn.viewport.height);
    s.pod(turn.clear.enabled);s.pod(turn.clear.rgba);s.pod(turn.clear.depth);s.pod(turn.initializing);
    if(s.loading()) {
        // The source Owner is restored before the renderer. Reserve the same semantic
        // IDs here as well; this control value owns its immutable copy and
        // cannot accidentally bind the later source Owner's current turn.
        display::Owner restored;
        restored.restore({resources,turn.serial,turn.clear,true},
            scene_source::world_epoch.load(std::memory_order_acquire));
        turn.resources=restored.current();
        if(!valid_native_display(turn))throw std::runtime_error("invalid native display control state");
        session_timing::session.image_selected(frame_count(), turn.resources->epoch,
            turn.resources->lifetime, turn.serial, turn.source_counter);
        g_native_display_control=std::move(turn);
        g_native_display_render=g_native_display_control;
    }
}

void world_material_state(ps2::state::Stream &s) {
    for(auto &binding:g_world_material_bindings) {
        const auto image_state=[&](auto &image) {
            s.pod(image.object);s.pod(image.part);s.pod(image.bank);
            if(s.loading() && !at1_tim2_transfer::SourceIdentity{image.object,image.part,image.bank}.valid())
                throw std::runtime_error("invalid native material image state");
        };
        for(auto *image:{&binding.image,&binding.palette.image}) {
            image_state(*image);
        }
        for(auto &mip:binding.mips)image_state(mip);
        auto &palette=binding.palette;
        s.pod(palette.first);s.pod(palette.count);s.pod(palette.row);s.pod(palette.column);s.pod(palette.order);
        if(s.loading() && palette && (palette.image.part!=1 || palette.first>=512 ||
           (palette.count!=16 && palette.count!=256) || palette.row>1023 || palette.column>1008 ||
           palette.order>scene_source::PaletteSource::Order::index8))
            throw std::runtime_error("invalid native material palette state");
        s.pod(binding.surface);
        if(s.loading() && binding.surface && (binding.image || binding.palette))
            throw std::runtime_error("conflicting native material resources");
    }
}

void native_surface_state(ps2::state::Stream &s) {
    namespace surface=::at1::surface_resources;
    auto resources=s.saving() ? surface::snapshot() : std::vector<surface::Resources>{};
    auto selected=s.saving() ? at1_surface_source::snapshot() : at1_surface_source::Snapshot{};
    s.tag("offscreen-owners");
    s.pod(selected.surface);
    s.vec(resources,[&](auto &r) {
        s.pod(r.object);s.pod(r.lifetime);s.pod(r.color.value);s.pod(r.depth.value);
        s.pod(r.spec.width);s.pod(r.spec.height);s.pod(r.spec.color);s.pod(r.spec.depth);
    });
    if(s.loading()) {
        surface::restore(resources,scene_source::world_epoch.load(std::memory_order_acquire));
        at1_surface_source::restore(selected);
        g_native_surface.reset();
        for(const auto &[object,lease]:surface::owners) {
            if(g_state.ctx[0].native_color==lease->color.value)g_native_surface=lease;
            for(auto &binding:g_world_material_bindings)
                if(binding.surface==lease->color.value)binding.surface_lease=lease;
        }
    }
}

struct CheckpointRequest {
    ps2::state::Stream &stream;
    at1_tim2_transfer::Publications *receipts;
    bool (*legacy)(const at1_tim2_transfer::Upload &);
};
void render_state(const CheckpointRequest &request) {
    auto &s=request.stream;
    // Saving reads ordered host state and surface_state joins the producing
    // submission for missing planes. A restore also replaces live owners.
    if (s.loading()) {
        flush_and_wait();
        g_render_frame=frame_count();
        last_draw_seal=g_render_frame;
        draw_trace::source_frame.reset();
    }
    // Schema 54 stored the active context in bit 9 of the first raster word.
    std::uint64_t context=std::uint64_t(g_second_material_context)<<9;
    s.pod(context);
    if(s.loading())g_second_material_context=(context&(1u<<9))!=0;
    s.pod(g_state);
    world_material_state(s);
    native_display_state(s);
    native_surface_state(s);
    ++g_setup_generation;
    s.pod(g_primitives);
    gpu::image_state(s,request.receipts,request.legacy);
    if(s.loading() && gpu_on()) {
        gpu::restore_display(g_native_display_control ? &*g_native_display_control : nullptr);
    }
    gpu::surface_state(s);
}

}

void serve_state(const void *payload) {
    std::uintptr_t target;
    std::memcpy(&target, payload, sizeof target);
    try {
        render_state(*reinterpret_cast<const CheckpointRequest *>(target));
    } catch (...) {
        g_state_error = std::current_exception();
    }
    g_state_done.fetch_add(1, std::memory_order_release);
    queue::notify(g_state_done);
}

void state(ps2::state::Stream &s,at1_tim2_transfer::Publications *receipts,
           bool (*legacy)(const at1_tim2_transfer::Upload &)) {
    s.tag("native-scene");
    const CheckpointRequest request{s,receipts,legacy};
    if (!queue::active()) {
        render_state(request);
        return;
    }
    g_state_error = {};
    const auto seen = g_state_done.load(std::memory_order_acquire);
    const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(&request);
    const hitch_history::Scope wait("render-state-transfer","ee",frame_count(),seen);
    queue::render().post_boundary({queue::kState, 0, 0, target});
    while (g_state_done.load(std::memory_order_acquire) == seen) queue::wait(g_state_done, seen);
    if (g_state_error) std::rethrow_exception(g_state_error);
}

}

