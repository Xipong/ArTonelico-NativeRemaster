#include "internal.hpp"
#include "picture.hpp"
#include "queue_payload.hpp"
#include "at1_geometry.hpp"
#include "at1_field_camera.hpp"
#include "at1_visual_state.hpp"
#include "at1_native_capture_source.hpp"
#include "at1_backdrop_source.hpp"
#include "at1_fmv_hooks.hpp"
#include "at1_movie_rectangle.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_system_menu.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_window_ui.hpp"
#include "../../async_raster_spool.hpp"
#include "../gpu/native_image_resources.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/at1_draw_trace.hpp"
#include "ps2/system.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace ps2::renderer::source {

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
// The ordered operand owns one immutable draw, including its geometry,
// material, animation and image leases. Copies of a resource share its
// existing allocation all the way to the consumer.
struct WorldDrawSubmission {
    mutable scene_source::WorldDraw draws;
    scene_source::VisualTime time;
};
// Two full 4x dense canvases are the ordinary resident budget. The
// independent storage owner takes overflow without a disk operation on EE.
constexpr auto max_raster_bytes = std::size_t(at1::native_ui::max_canvas_width) *
    at1::native_ui::max_canvas_height * 4 * 4 * sizeof(std::uint32_t);
AsyncRasterSpool &ui_rasters() {
    // The diagnostic owner must outlive the asynchronous storage worker.
    if(hitch_history::enabled())(void)hitch_history::history();
    static AsyncRasterSpool spool{2*max_raster_bytes,4*max_raster_bytes};
    return spool;
}
using RasterSnapshot=AsyncRasterSpool::Snapshot;
RasterSnapshot capture_ui_raster(at1::native_ui::Canvas &canvas) {
    return ui_rasters().capture(canvas.rgba,[frame=frame_count()](std::size_t bytes,auto write) {
        const hitch_history::Scope io("ui-raster-write","storage",frame,bytes);
        write();
    });
}
void restore_ui_raster(at1::native_ui::Canvas &canvas,RasterSnapshot &raster) {
    if(raster.deferred()) {
        raster.restore(canvas.rgba,[](std::size_t bytes,const auto &read) {
            const hitch_history::Scope io("ui-raster-read","graphics",0,bytes);
            read();
        });
    }
}
struct QueuedScreenDraw {
    screen_source::Draw draw;
    RasterSnapshot raster;
    explicit QueuedScreenDraw(screen_source::Draw &&value):draw(std::move(value)) {
        if(draw.canvas)raster=capture_ui_raster(*draw.canvas);
    }
};
using WorldPayload=std::variant<WorldDrawSubmission,
    ActorPlacementRun,RoomPlacementRun,QueuedScreenDraw,
    screen_source::TriangleRun,scene_source::WorldMaterial>;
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
    std::shared_ptr<const State> retained_;
    // Render thread only. A scene tape can keep the sampled state after
    // the FIFO consumes this receipt without holding any transport credit.
    std::weak_ptr<const State> resolved_;
public:
    explicit WorldCameraReceipt(const std::shared_ptr<const State> &state)
        :first_(state),updates_(state->camera_updates) {}
    void preserve() override {
        if(!retained_)retained_=first_.lock();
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
    using Full=std::shared_ptr<const State>;
    using Borrowed=std::shared_ptr<field_camera::PendingMatrixCamera>;
    struct Detached {};
    std::variant<Full,Borrowed,Detached> view;
    std::shared_ptr<const State> resolve(const scene_source::Camera &authored) const {
        if(auto full=std::get_if<Full>(&view))return *full;
        if(auto borrowed=std::get_if<Borrowed>(&view))return (*borrowed)->resolve(authored);
        return render_camera_view(authored,{});
    }
};
QueuedWorldCamera queue_world_camera(const scene_source::Camera &camera,CameraView state,
                                    field_camera::Publication *entry) {
    if(!state) {
        if(scene_source::valid(camera))return {QueuedWorldCamera::Detached{}};
        return {};
    }
    if(entry && entry->first_matrix && entry->draw_state==state &&
       !std::memcmp(&entry->camera,&camera,sizeof camera)) {
        if(auto pending=entry->pending_matrix.lock())return {std::move(pending)};
        auto receipt=std::make_shared<WorldCameraReceipt>(state);
        entry->pending_matrix=receipt;
        return {std::move(receipt)};
    }
    return {std::move(state)};
}

struct WorldWork : WorldPayload {
    using WorldPayload::WorldPayload;
    QueuedWorldCamera placement_view;

    void capture_camera() {
        const scene_source::Camera *camera=nullptr;
        if(const auto *actor=std::get_if<ActorPlacementRun>(this))camera=actor->placements.camera.get();
        else if(const auto *room=std::get_if<RoomPlacementRun>(this))camera=room->camera.get();
        if(camera) {
            field_camera::Publication *owner=nullptr;
            auto visual=source_camera_view(*camera,&owner);
            placement_view=queue_world_camera(*camera,std::move(visual),owner);
        }
    }
};
// Emulation-only cursor. The ordered marker owns the run until retirement.
// A matching unpublished queue receipt makes it safe to extend in place.
struct PendingFieldPlacements {
    queue::Ring *ring{};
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
            return !instance->material.cacheable_placement();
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
    mutable std::optional<OwnedRamSnapshot> snapshot;
    explicit ImageUploadWork(const at1_tim2_transfer::Upload &value)
        :source(value.source),width(value.width),height(value.height),format(value.format) {
        if (format==0 && std::endian::native==std::endian::little) {
            words.resize(value.pixels.size()/4);
            std::memcpy(words.data(),value.pixels.data(),value.pixels.size());
        } else pixels.assign(value.pixels.begin(),value.pixels.end());
    }
    ImageUploadWork(const at1_tim2_transfer::Upload &value,std::vector<std::uint32_t> &&rgba)
        :source(value.source),width(value.width),height(value.height),format(value.format),words(std::move(rgba)) {}
    ImageUploadWork(const at1_tim2_transfer::Upload &value,OwnedRamSnapshot &&pending)
        :source(value.source),width(value.width),height(value.height),format(value.format),snapshot(std::move(pending)) {}
    bool resolve() const {
        if(!snapshot)return true;
        if(!snapshot->ready())return false;
        if(format==0 && std::endian::native==std::endian::little) {
            words.resize(snapshot->size()/sizeof(std::uint32_t));
            snapshot->copy_to({reinterpret_cast<std::uint8_t *>(words.data()),snapshot->size()});
        } else pixels=std::move(*snapshot).take();
        snapshot.reset();
        return true;
    }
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
template<class Draw>
void draw_field_placement(Draw &&,const scene_source::Camera &,
                          std::uint64_t frame,bool raster=true,const scene_source::WorldActorPose *actor=nullptr,
                          const scene_source::WorldRoomView *room=nullptr,
                          std::shared_ptr<const scene_source::VisualWorldState> visual={});
// A retired generation contributes exactly the commands through its last
// published picture or RGB observation. Work after that cut can still be
// revoked. Both owners share one small token per timeline, never per draw.
struct WorldGeneration {
    explicit WorldGeneration(std::uint64_t value):epoch(value) {}
    const std::uint64_t epoch;
    std::atomic<std::uint64_t> required_work_end{UINT64_MAX};
};
using GenerationLease=std::shared_ptr<const WorldGeneration>;
auto source_generation=std::make_shared<WorldGeneration>(1);
GenerationLease render_generation=source_generation;
std::uint64_t observed_work_end{}; // EE only

std::uint64_t graphics_world_epoch() {
    return queue::render().consumed_work()<render_generation->required_work_end.load(std::memory_order_acquire)
        ? render_generation->epoch : 0;
}
authored_scene::transport::Stamp world_stamp(unsigned kind) {
    return kind ? authored_scene::transport::Stamp{1,1} :
        authored_scene::source_stamp(scene_source::world_epoch.load(std::memory_order_acquire));
}
authored_scene::transport::Stamp graphics_world_stamp(unsigned kind) {
    return kind ? authored_scene::transport::Stamp{1,1} : authored_scene::source_stamp(graphics_world_epoch());
}

void finish_field_placements();

template<class Work>
bool submit_world_work(unsigned kind,Work &&owned);
bool submit_field_placements(FieldPlacementRun run,bool extend=false);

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
    if constexpr(std::is_same_v<Run,FieldPlacementRun>)return submit_field_placements(std::move(run));
    else return submit_world_work(0,WorldWork{std::move(run)});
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

void extend_field_placements(PendingFieldPlacements &pending,const FieldPlacementRun::Instance &instance) {
    auto &run=*pending.run;
    if (run.count==1) {
        const auto prior=g_field_schedules.find(run.first);
        if(prior!=g_field_schedules.recent.end() && (*prior)->size()>1 &&
           (**prior)[1]==instance)
            run.schedule=*prior;
    }
    if (!pending.writable && run.schedule && run.count<run.schedule->size() &&
        (*run.schedule)[run.count]==instance) {
        ++run.count;
        return;
    }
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
        return submit_field_placements({camera,instance,{},1,frame,owner,{}});
    if (queue::role()!=queue::Role::Emulation) return false;
    auto &ring=queue::render();
    const auto stamp=world_stamp(0);
    auto &pending=g_field_placements;
    if (pending.ring==&ring && pending.stamp==stamp && ring.can_extend(pending.receipt) &&
        pending.run->camera==camera && pending.run->owner==owner && pending.run->frame==frame &&
        pending.run->count<256) {
        extend_field_placements(pending,instance);
        return true;
    }
    return submit_field_placements({camera,instance,{},1,frame,owner,{}},true);
}

bool submit_world_placement(Cpu &,unsigned,const std::shared_ptr<const scene_source::WorldDraw> &instance,
                            const std::shared_ptr<const scene_source::Camera> &camera,bool coalesce) {
    return submit_ordered_placement(instance,camera,coalesce);
}

bool submit_world_ordered_part(Cpu &,unsigned actor,const std::shared_ptr<const scene_source::WorldDraw> &instance,
                               const std::shared_ptr<const scene_source::Camera> &camera,std::uint64_t frame) {
    return submit_ordered_placement(instance,camera,true,frame,actor);
}

bool has_material_bindings(const scene_source::WorldMaterial &source) {
    using C=scene_source::WorldMaterialContext;
    return source.image_source || source.palette_source || source.surface_source || source.surface_lease ||
        std::ranges::any_of(source.mip_sources,[](const auto &image){return bool(image);}) ||
        std::ranges::any_of(source.values.contexts,[](const auto &c){
            return c.fields&(C::texture|C::first_mips|C::second_mips);
        });
}


struct QueuedUi {
    authored_scene::transport::Stamp stamp;
    RasterSnapshot raster;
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
struct QueuedFieldPlacements {
    authored_scene::transport::Stamp stamp;
    QueuedWorldCamera camera;
    FieldPlacementRun run;
    std::size_t next{};
};
constexpr unsigned field_placements_marker=0xfffffffcu;
struct QueuedRoomSelection {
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
    QueuedWorldCamera camera;
    WorldBatchSubmission work;
    std::size_t next{};
};
constexpr unsigned model_batch_marker=0xfffffffdu;
static_assert(sizeof(QueuedModelBatch)<=sizeof(QueuedSampledPrimitive));
struct QueuedRetainedBatch {
    authored_scene::transport::Stamp stamp;
    std::shared_ptr<const at1_geometry::WorldBatchLease> batch;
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
template<class Draw,class Values>
struct WithMaterial {
    Draw draw;
    Values values;
    bool applied{};
};
// Every marker owns its actual typed cell. The authored-effect receipt
// keeps its small optional variant because its completion guard has no
// default constructor; ordinary draws no longer reserve that variant.
using AuthoredOperand=std::variant<std::monostate,authored_scene::Marker>;

template<class Work>
bool submit_world_work(unsigned kind,Work &&owned) {
    if(queue::role()!=queue::Role::Emulation)return false;
    if(g_field_placements.ring)finish_field_placements();
    const auto stamp=world_stamp(kind);
    if(!stamp)throw std::runtime_error("invalid world publication stamp");
    if constexpr(std::is_same_v<Work,WorldWork>)
        owned.capture_camera();
    auto work=std::make_unique<QueuedWorld<Work>>(QueuedWorld<Work>{stamp,std::move(owned)});
    post_fifo_payload({queue::kWorldScene,0,kind},std::move(work));
    return true;
}

// A scalar setter owns no resource. Until its FIFO slot is published the
// author may complete that very operand with the next material or primitive.
std::uint64_t pending_material_receipt;
QueuedMaterial *pending_material(authored_scene::transport::Stamp stamp) {
    auto &ring=queue::render();
    if(!ring.can_extend(pending_material_receipt))return nullptr;
    auto &pending=ring.deferred_operand<QueuedMaterial>(pending_material_receipt);
    return pending.stamp==stamp ? &pending : nullptr;
}
template<class T>
std::pair<T *,std::uint64_t> defer_world_operand(unsigned marker,T draw) {
    auto &ring=queue::render();
    const queue::Message message{queue::kWorldScene,0,marker};
    if(const auto *prefix=pending_material(draw.stamp)) {
        const auto join=[&]<class Values>(const Values &values) {
            WithMaterial<T,Values> joined{std::move(draw),values};
            const auto receipt=pending_material_receipt;
            if(!ring.replace_deferred_operand(receipt,message,std::move(joined)))
                throw std::logic_error("unpublished scalar material lost its ordered marker");
            pending_material_receipt=0;
            return std::pair{&ring.deferred_operand<WithMaterial<T,Values>>(receipt).draw,receipt};
        };
        const auto &values=prefix->material.values;
        if(values.writes_contexts())return join(values);
        return join(static_cast<const scene_source::WorldMaterialGlobals &>(values));
    }
    const auto receipt=reserve_fifo_payload(message,std::move(draw));
    return {&ring.deferred_operand<T>(receipt),receipt};
}
template<class T>
void post_world_operand(unsigned marker,T draw) {
    const auto submitted=defer_world_operand(marker,std::move(draw));
    queue::render().finish_deferred(submitted.second);
}

// A field publication owns its camera and visited instance leases. It never
// allocates a full WorldDraw or screen canvas just to retain a placement.
bool submit_field_placements(FieldPlacementRun run,bool extend) {
    if(queue::role()!=queue::Role::Emulation)return false;
    finish_field_placements();
    const auto stamp=world_stamp(0);
    if(!stamp)throw std::runtime_error("invalid field placement stamp");
    field_camera::Publication *owner=nullptr;
    auto visual=source_camera_view(*run.camera,&owner);
    auto camera=queue_world_camera(*run.camera,std::move(visual),owner);
    auto [queued,receipt]=defer_world_operand(field_placements_marker,
        QueuedFieldPlacements{stamp,std::move(camera),std::move(run)});
    auto &ring=queue::render();
    if(extend) {
        g_field_schedules.admit(stamp.scene);
        g_field_placements={&ring,&queued->run,stamp,receipt,{}};
    } else ring.finish_deferred(receipt);
    return true;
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
    const auto stamp=world_stamp(0);
    auto camera=queue_world_camera(work.draws.camera,std::move(work.visual),camera_owner);
    QueuedModelBatch draw{stamp,std::move(camera),std::move(work)};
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
    const auto stamp=world_stamp(0);
    QueuedRetainedBatch draw{stamp,lease,queue_world_camera(camera,std::move(visual),camera_owner),camera,frame};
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
        range.selection=std::make_unique<QueuedRoomSelection>(QueuedRoomSelection{
            queue_world_camera(*camera,visual,camera_owner),{directory,camera,{},room,textures}});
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
        if(!ring.replace_deferred_operand(pending_material_receipt,{queue::kScreenPrimitive,0,0},std::forward<T>(value)))
            throw std::logic_error("unpublished screen primitive lost its ordered marker");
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
    WorldWork work=[&]() -> WorldWork {
        if constexpr(std::is_same_v<T,screen_source::Draw>)return QueuedScreenDraw(std::move(owned));
        else return std::move(owned);
    }();
    if(auto *prefix=pending_material(stamp)) {
        auto queued=std::make_unique<QueuedWorld<WorldWork>>(QueuedWorld<WorldWork>{stamp,std::move(work)});
        auto &values=[&]() -> scene_source::WorldMaterialValues & {
            if constexpr(std::is_same_v<T,screen_source::TriangleRun>)return std::get<T>(queued->group).draw.material;
            else if constexpr(std::is_same_v<T,screen_source::Draw>)return std::get<QueuedScreenDraw>(queued->group).draw.material;
            else return std::get<T>(queued->group).values;
        }();
        // Prepare the complete resource owner before retyping the original
        // marker. A failed allocation cannot mutate the existing prefix.
        auto merged=prefix->material.values;
        merged.overlay(values);
        values=merged;
        if(!ring.replace_deferred_operand(pending_material_receipt,{queue::kWorldScene,0,0},std::move(queued)))
            throw std::logic_error("unpublished screen material lost its marker");
        ring.finish_deferred(pending_material_receipt);
        pending_material_receipt=0;
        return true;
    }
    return submit_world_work(0,std::move(work));
}

// Only the producer may extend its latest unpublished operand. A checkpoint,
// image upload, vblank or intervening draw makes the preceding columns final.
void submit_movie_column(QueuedPrimitive column,bool replace_prefix,bool last) {
    static std::uint64_t receipt;
    auto &ring=queue::render();
    const queue::Message message{queue::kScreenPrimitive,0,0};
    if(replace_prefix) {
        if(!ring.replace_deferred_operand(pending_material_receipt,message,std::move(column)))
            throw std::logic_error("unpublished movie material lost its ordered marker");
        receipt=std::exchange(pending_material_receipt,0);
    } else {
        auto *prior=ring.can_extend(receipt) ? &ring.deferred_operand<QueuedPrimitive>(receipt) : nullptr;
        if(!prior || prior->stamp!=column.stamp || !at1_fmv::extend_rectangle(prior->primitive,column.primitive))
            receipt=reserve_fifo_payload(message,std::move(column));
    }
    if(last) {
        ring.finish_deferred(receipt);
        receipt=0;
    }
}

bool submit_screen(Cpu &cpu,const screen_source::Draw &source) {
    if(!gpu_on() || !valid_screen(source))return false;
    if(!queue::active()) {draw_screen(source);return true;}
    if (queue::role()!=queue::Role::Emulation) return false;
    const auto &hud=source.hud;
    const bool inline_hud=!hud || (!source.paint && at1::hud_source::same_sprite(hud->first,hud->second));
    if (!source.effect_alternative && !source.surface_lease && !source.texture.surface && inline_hud && !source.canvas && !source.raster_band) {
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
        else if(const auto phase=at1_fmv::movie_column(cpu,source);phase!=at1_fmv::Column::none)
            submit_movie_column(std::move(primitive),prefix!=nullptr,phase==at1_fmv::Column::last);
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

bool submit_image_snapshot(Cpu &,unsigned,const at1_tim2_transfer::Upload &layout,OwnedRamSnapshot &&pixels) {
    if(!gpu_on())return false;
    if(!queue::active()) {
        auto source=layout;
        source.pixels=pixels.resolve();
        gpu::publish_image(source);
        return true;
    }
    return submit_preparation(ImageUploadWork{layout,std::move(pixels)});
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

void render_backdrop_band(const ::at1::display_resources::BandImage &image) {
    if(auto band=resolve_backdrop_band(image.band)) {
        gpu::publish_band_image({std::move(band),image.width});
    } else {
        using namespace ::at1::backdrop;
        const auto bytes=image.band.pending->linear_band(image.band.top,image.width,image.band.padding);
        gpu::publish_image({{descriptor,0,0},image.width,band_height,1,bytes});
    }
}

void render_backdrop_surface(const SurfaceUploadWork &surface) {
    auto raster=surface.source->shared().raster;
    auto pixels=raster ? nullptr : surface.source->surface_words();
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
T &world_operand(queue::Ring &ring,authored_scene::transport::Stamp stamp) {
    if(auto *plain=ring.front_operand_if<T>())return *plain;
    const auto apply=[&](auto &joined) -> T & {
        if(!joined.applied && joined.draw.stamp.scene==stamp.scene) {
            if constexpr(std::is_same_v<decltype(joined.values),scene_source::WorldMaterialGlobals>) {
                apply_world_globals(joined.values);
                ++g_setup_generation;
            } else {
                scene_source::WorldMaterial material;
                material.values=joined.values;
                apply_world_material(material);
            }
            joined.applied=true;
        }
        return joined.draw;
    };
    if(auto *globals=ring.front_operand_if<WithMaterial<T,scene_source::WorldMaterialGlobals>>())
        return apply(*globals);
    return apply(ring.front_operand<WithMaterial<T,scene_source::WorldMaterialValues>>());
}

Delivery consume_field_placements(const queue::Header &header,SourceDeadline deadline) {
    if(header.bytes || header.arg0)throw std::logic_error("invalid field placement marker");
    const auto stamp=graphics_world_stamp(0);
    auto &work=world_operand<QueuedFieldPlacements>(queue::render(),stamp);
    if(work.stamp.scene!=stamp.scene)return Delivery::stale;
    auto &run=work.run;
    const bool raster=work.stamp.layout==stamp.layout;
    if(raster && !run.visual)run.visual=work.camera.resolve(*run.camera);
    if(auto *trace=draw_trace::current;trace && !work.next) {
        if(run.frame){++trace->placement_rosters;trace->placement_roster_draws+=run.count;}
        else {++trace->field_placement_runs;trace->field_placement_run_draws+=run.count;}
    }
    return draw_members(run.count,work.next,deadline,[&](auto i){draw_member(run,i,raster);});
}

Delivery consume_model_batch(const queue::Header &header,SourceDeadline deadline) {
    if(header.bytes || header.arg0)throw std::logic_error("invalid model batch marker");
    auto &batch=queue::render().front_operand<QueuedModelBatch>();
    const auto stamp=graphics_world_stamp(0);
    if(batch.stamp.scene!=stamp.scene) {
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
    return status;
}

Delivery consume_retained_batch(const queue::Header &header,SourceDeadline deadline) {
    if(header.bytes || header.arg0)throw std::logic_error("invalid retained batch marker");
    auto &ring=queue::render();
    const auto stamp=graphics_world_stamp(0);
    auto &batch=world_operand<QueuedRetainedBatch>(ring,stamp);
    if(batch.stamp.scene!=stamp.scene) {
        return Delivery::stale;
    }
    const auto &draws=batch.batch->draws();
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
    return status;
}

Delivery consume_room_range(const queue::Header &header,SourceDeadline deadline) {
    if(header.bytes || header.arg0)throw std::logic_error("invalid room range marker");
    auto &ring=queue::render();
    const auto stamp=graphics_world_stamp(0);
    auto &range=world_operand<RoomRange>(ring,stamp);
    if(stamp.scene!=range.stamp.scene) {
        return Delivery::stale;
    }
    if(range.selection) {
        auto &selection=*range.selection;
        selection.value.visual=selection.camera.resolve(*selection.value.camera);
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
    return status;
}

template<class Work,class Visit>
Delivery resume_world_operand(authored_scene::transport::Stamp current,Visit &&visit) {
    using Pointer=std::unique_ptr<QueuedWorld<Work>>;
    auto &ring=queue::render();
    auto *owned=ring.front_operand_if<Pointer>();
    if(!owned || !*owned)return Delivery::unknown_ticket;
    auto &work=**owned;
    const auto retire=[&] {owned->reset();};
    if(!current || work.stamp.scene!=current.scene) {
        retire();
        return Delivery::stale;
    }
    try {
        const auto result=visit(work,work.next);
        if(result!=Delivery::partial && result!=Delivery::waiting)retire();
        return result;
    } catch(...) {
        retire();
        throw;
    }
}

Delivery consume_world_geometry(const queue::Header &header,[[maybe_unused]] const std::uint8_t *payload,SourceDeadline deadline) {
    using namespace authored_scene::transport;
    if(header.arg1==field_placements_marker)return consume_field_placements(header,deadline);
    if(header.arg1==room_range_marker)return consume_room_range(header,deadline);
    if(header.arg1==model_batch_marker)return consume_model_batch(header,deadline);
    if(header.arg1==retained_batch_marker)return consume_retained_batch(header,deadline);
    if (header.bytes || header.arg1>std::variant_size_v<WorldPreparation>)
        throw std::logic_error("invalid owned world scene marker");
    const auto stamp=graphics_world_stamp(header.arg1);
    const auto current=header.arg0 ? Stamp{} : stamp;
    const auto status=header.arg1==0
        ? resume_world_operand<WorldWork>(current,[&](auto &work,std::size_t &next) {
            const bool raster=work.stamp.layout==stamp.layout;
            auto *trace=draw_trace::current;
            if(const auto *world=std::get_if<WorldDrawSubmission>(&work.group)) {
                g_visual_owners.publish(world->draws,world->time,work.stamp.scene);
                draw_world(world->draws,raster);
            } else {
                const auto placements=[&](const auto &run) {
                    const auto count=member_count(run);
                    if(trace && !next) {
                        ++trace->placement_rosters;trace->placement_roster_draws+=count;
                    }
                    return draw_members(count,next,deadline,[&](auto i) {draw_member(run,i,raster);});
                };
                const auto resolve=[&](const auto &run) {
                    if(!run.visual)run.visual=work.group.placement_view.resolve(*run.camera);
                };
                if(const auto *actor=std::get_if<ActorPlacementRun>(&work.group)) {
                    if(!next) {
                        resolve(actor->placements);
                        prepare_actor(*actor,work.stamp.scene);
                    }
                    return placements(*actor);
                }
                if(const auto *room=std::get_if<RoomPlacementRun>(&work.group)) {
                    if(raster)resolve(*room);
                    return placements(*room);
                }
                if(auto *screen=std::get_if<QueuedScreenDraw>(&work.group)) {
                    if(raster && screen->draw.canvas)restore_ui_raster(*screen->draw.canvas,screen->raster);
                    draw_screen(screen->draw,raster);
                }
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
                if(!value->resolve())return Delivery::waiting;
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
    QueuedUi item{native_ui_stamp(),{},std::move(work)};
    if(auto *canvas=std::get_if<at1::native_ui::Canvas>(&item.work)) {
        item.raster=capture_ui_raster(*canvas);
    }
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
    return WindowUiResult::staged;
}
bool submit_window_ui(at1::window_ui::Canvas canvas) {
    if(!at1::window_ui::valid(canvas))return false;
    if(!queue::active())return render_window_ui(canvas)!=WindowUiResult::refused;
    return publish_native_ui(std::move(canvas));
}

void consume_native_ui(const queue::Header &header) {
    const authored_scene::transport::Stamp current{graphics_world_epoch(),1};
    if (header.arg1==1) {
        const auto &numbers=queue::render().front_operand<QueuedNumbers>();
        if (header.bytes || header.arg0) throw std::logic_error("invalid native battle numbers marker");
        if (numbers.stamp!=current) gpu::dialogue_scope(at1::dialogue_scene::Edge::cancel,{});
        else if (!render_battle_numbers(numbers.draw)) throw std::runtime_error("owned native battle numbers draw refused");
        return;
    }
    if(header.bytes || header.arg1)throw std::logic_error("invalid native UI marker");
    auto item=std::move(queue::render().front_operand<QueuedUi>());
    if(header.arg0)throw std::logic_error("native UI overtook an unfinished material transfer");
    if(item.stamp!=current) {
        gpu::dialogue_scope(at1::dialogue_scene::Edge::cancel,{});
    } else if(const auto *window=std::get_if<at1::window_ui::Canvas>(&item.work)) {
        if(render_window_ui(*window)==WindowUiResult::refused)
            throw std::runtime_error("owned native window canvas draw refused");
    } else {
        auto &canvas=std::get<at1::native_ui::Canvas>(item.work);
        restore_ui_raster(canvas,item.raster);
        if(!render_native_ui(canvas))throw std::runtime_error("owned native canvas draw refused");
    }
}
void consume_screen_primitive(const queue::Header &header) {
    auto &ring=queue::render();
    if (header.bytes || header.arg0) throw std::logic_error("invalid native screen primitive marker");
    const auto stamp=graphics_world_stamp(0);
    if(const auto *setter=ring.front_operand_if<QueuedMaterial>()) {
        if(setter->stamp.scene==stamp.scene)apply_world_material(setter->material);
        return;
    }
    screen_source::Draw draw;
    const auto &work=[&]() -> const QueuedPrimitive & {
        if(const auto *hud=ring.front_operand_if<QueuedHudPrimitive>()) {
            draw.hud=hud->endpoints();
            draw.linear_cell=hud->linear_cell;
            return *hud;
        }
        if(const auto *sampled=ring.front_operand_if<QueuedSampledPrimitive>()) {
            static_cast<screen_source::SamplingOverrides &>(draw)=sampled->sampling;
            return *sampled;
        }
        return ring.front_operand<QueuedPrimitive>();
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

bool queue_display(const ::at1::display_resources::Turn &turn) { return submit_preparation(turn); }
bool queue_surface(const ::at1::surface_resources::Turn &turn) { return submit_preparation(turn); }

void reset_source_rooms() { g_source_room = {}; }
void reset_render_rooms() { g_render_room = {}; }
void start_ui_storage() { (void)ui_rasters(); }
void print_ui_storage_stats() {
    if(queue::active()) {
        const auto &spool=ui_rasters();
        std::fprintf(stderr,"[ui-raster-storage] resident=%llu pending=%llu peak_pending=%llu written=%llu failures=%llu\n",
            static_cast<unsigned long long>(spool.resident_bytes()),
            static_cast<unsigned long long>(spool.pending_bytes()),
            static_cast<unsigned long long>(spool.peak_pending_bytes()),
            static_cast<unsigned long long>(spool.written_bytes()),
            static_cast<unsigned long long>(spool.failed_writes()));
    }
}

void install_consumers() {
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
    at1_tim2_transfer::submit_snapshot.store(submit_image_snapshot,std::memory_order_release);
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
}

void consume_world_epoch() {
    render_generation = std::move(queue::render().front_operand<GenerationLease>());
}

void consume_world_retire(const queue::Header &h, const std::uint8_t *payload) {
    scene_source::VisualTime retired;
    if(h.bytes!=sizeof retired)throw std::runtime_error("invalid world retirement event");
    std::memcpy(&retired,payload,sizeof retired);
    g_visual_owners.retire(h.arg0,h.arg1);
    g_render_room={};
    gpu::retire_world_geometry(h.arg0,h.arg1,retired);
}

void consume_authored_scene(const queue::Header &h) {
    if(h.bytes)throw std::logic_error("invalid authored scene marker");
    auto &slot=queue::render().front_operand<AuthoredOperand>();
    const auto stamp=!h.arg0 ? authored_scene::source_stamp(g_render_frame) : authored_scene::transport::Stamp{};
    const auto &request=*std::get<authored_scene::Marker>(slot).request;
    authored_scene::receive(slot,stamp,[&](auto group,auto scene,auto serial,auto target) {
        if(!request.world || request.world!=graphics_world_epoch())return false;
        for(unsigned context=0;context<2;++context)if(request.display_contexts&(1u<<context)) {
            const auto &bound=g_state.ctx[context];
            if(bound.native_color!=target.color || bound.native_depth!=target.depth)return false;
        }
        return gpu::draw_authored_scene(std::move(group),scene,serial,target);
    });
}

} // namespace ps2::renderer::source

namespace ps2::renderer {
using namespace source;

std::shared_ptr<authored_scene::Receipt> authored_scene::publish_for_cutover(
        transport::Stamp stamp,::at1::effect_author::Group &&group) {
    if(!g_native_display_control)return {};
    const auto &turn=*g_native_display_control;
    if(turn.resources->epoch!=scene_source::world_epoch.load(std::memory_order_acquire))return {};
    const Target target{turn.resources->colors[turn.draw_bank].value,turn.resources->depth.value};
    if(!target)return {};
    finish_field_placements();
    return publish<AuthoredOperand>(queue::render(),stamp,std::move(group),target,
        +[](const Receipt &receipt,bool complete) {
            // Only the EE owns these entries until flush. A suspend, earlier
            // publication, outside draw or target switch keeps the source order.
            auto &ring=queue::render();
            const auto &request=static_cast<const Request &>(receipt);
            if(!ring.unpublished(request.held))return;
            unsigned display_contexts=0;
            std::array<bool,2> on_display{true,true};
            const auto belongs=[&](const queue::Header &h,const queue::Ring::Operand &operand) {
                if(h.bytes || h.arg0)return false;
                if(h.type==queue::kScreenPrimitive)return operand.get<QueuedMaterial>()!=nullptr;
                if(h.type!=queue::kWorldScene)return false;
                if(!h.arg1) {
                    using Pointer=std::unique_ptr<QueuedWorld<WorldWork>>;
                    auto *work=operand.get<Pointer>();
                    if(!work || !*work)return false;
                    const auto &queued=**work;
                    if(queued.stamp.scene!=request.world || queued.stamp.layout!=request.layout)return false;
                    const auto &item=queued.group;
                    if(auto *screen=std::get_if<QueuedScreenDraw>(&item)) {
                        if(screen->draw.effect_alternative.get()!=&receipt)return false;
                        if(!screen->draw.material_only && on_display[screen->draw.context])
                            display_contexts|=1u<<screen->draw.context;
                        return true;
                    }
                    return std::holds_alternative<scene_source::WorldMaterial>(item);
                }
                using Pointer=std::unique_ptr<QueuedWorld<WorldPreparation>>;
                auto *work=operand.get<Pointer>();
                if(!work || !*work)return false;
                auto *surface=std::get_if<::at1::surface_resources::Turn>(&(**work).group);
                if(!surface || surface->effect_serial!=receipt.serial)return false;
                for(unsigned context=0;context<on_display.size();++context)
                    if(surface->context_mask&(1u<<context))on_display[context]=surface->restore_display;
                return true;
            };
            request.certified=complete && ring.all_after_operands(request.held,belongs) && display_contexts;
            request.display_contexts=display_contexts;
            ring.flush();
        },turn.resources->epoch);
}

void advance_world_epoch() {
    const auto epoch=scene_source::world_epoch.load(std::memory_order_relaxed);
    if(epoch==UINT64_MAX)throw std::overflow_error("native world epoch exhausted");
    auto next=std::make_shared<WorldGeneration>(epoch+1);
    auto &ring=queue::render();
    if(ring.active()) {
        finish_field_placements();
        ring.prepare_operand<GenerationLease>()=next;
        const auto boundary=ring.defer_post({queue::kWorldEpoch,0,0});
        source_generation->required_work_end.store(observed_work_end,std::memory_order_release);
        ring.finish_deferred(boundary);
        ring.flush();
    } else render_generation=next;
    observed_work_end=0;
    source_generation=std::move(next);
    scene_source::world_epoch.store(source_generation->epoch,std::memory_order_release);
}

} // namespace ps2::renderer
