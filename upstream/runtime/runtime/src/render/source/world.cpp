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
#include "ui_storage.hpp"
#include "../gpu/native_image_resources.hpp"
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
    return publication ? field_camera::visual_snapshot(*publication,camera.time) : nullptr;
}
CameraView render_camera_view(const scene_source::Camera &camera,CameraView captured) {
    return captured ? std::move(captured) : field_camera::detached_visual_snapshot(camera);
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
    CameraView visual; // detached value resolves once at ordered consumption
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
        selected={next.directory,next.camera,next.visual,0,{}};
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
                {source.anchor,source.billboard,source.actor_rgba},source.frame,time,scene);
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
using Stamp=authored_scene::transport::Stamp;
struct WorldDrawSubmission {
    Stamp stamp;
    scene_source::WorldDraw draw;
    scene_source::VisualTime time;
};
struct QueuedScreenDraw {
    Stamp stamp;
    screen_source::Draw draw;
    RasterSnapshot raster;
};
struct QueuedScreenRun {
    Stamp stamp;
    screen_source::TriangleRun run;
    std::size_t next{};
};

struct QueuedWorldCamera {
    using Borrowed=std::shared_ptr<field_camera::PendingMatrixCamera>;
    std::variant<CameraView,Borrowed> view;
    CameraView resolve(const scene_source::Camera &authored) const {
        if(auto borrowed=std::get_if<Borrowed>(&view))return (*borrowed)->resolve(authored);
        return render_camera_view(authored,std::get<CameraView>(view));
    }
};
QueuedWorldCamera queue_world_camera(const scene_source::Camera &camera,CameraView state,
                                     field_camera::Publication *entry) {
    if(state && entry && entry->first_matrix && entry->draw_state==state &&
       !std::memcmp(&entry->camera,&camera,sizeof camera)) {
        auto receipt=entry->pending_matrix.lock();
        if(!receipt) {
            receipt=std::make_shared<field_camera::PendingMatrixCamera>(state);
            entry->pending_matrix=receipt;
        }
        return {std::move(receipt)};
    }
    return {std::move(state)};
}
QueuedWorldCamera queue_world_camera(const scene_source::Camera &camera) {
    field_camera::Publication *owner=nullptr;
    auto visual=source_camera_view(camera,&owner);
    return queue_world_camera(camera,std::move(visual),owner);
}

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
    gpu::hw::native_image::Publication publication; // ordered render consumer
    at1_tim2_transfer::SourceIdentity source;
    std::uint32_t width,height,format;
    // The FIFO owns the very allocation admitted by the image registry.
    // Store CT32 natively aligned so borrowed guest memory needs only this copy.
    std::vector<std::uint8_t> pixels;
    std::vector<std::uint32_t> words;
    std::optional<OwnedRamSnapshot> snapshot;
    ImageUploadWork()=default;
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
    bool resolve() {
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
// These operations belong to the ordered journal even across world cutovers.
// Preserve the numeric trace markers. Each cell owns just its concrete input.
enum Preparation : unsigned { uv_marker=1, image_marker, display_marker, backdrop_marker, surface_marker, band_marker };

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
Stamp world_stamp() {
    const auto stamp=authored_scene::source_stamp(scene_source::world_epoch.load(std::memory_order_acquire));
    if(!stamp)throw std::runtime_error("invalid world publication stamp");
    return stamp;
}
Stamp graphics_world_stamp() {
    return authored_scene::source_stamp(graphics_world_epoch());
}

template<class T>
bool submit_world_work(unsigned marker,T &&owned) {
    if(!queue::producing())return false;
    finish_field_placements();
    post_fifo_payload({queue::kWorldScene,0,marker},std::forward<T>(owned));
    return true;
}

bool submit_field_placements(FieldPlacementRun run,bool extend=false);

bool submit_world_geometry(Cpu &,unsigned,const scene_source::WorldDraw &source) {
    if (!gpu_on() || !scene_source::valid(source)) return false;
    auto publication=source;
    VisualOwners::capture_camera(publication);
    return submit_world_work(0,WorldDrawSubmission{world_stamp(),std::move(publication),visual_time()});
}

bool submit_world_placement_batch(Cpu &,unsigned,
                                  const std::shared_ptr<const at1_geometry::WorldPlacementRoster> &roster,
                                  const std::shared_ptr<const scene_source::Camera> &camera,std::uint64_t frame) {
    if (!gpu_on() || !roster || roster->empty() || !camera) return false;
    return submit_field_placements(FieldPlacementRun{camera,{},roster,roster->size(),frame,0,{}});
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
    if (!coalesce)
        return submit_field_placements({camera,instance,{},1,frame,owner,{}});
    if (!queue::producing()) return false;
    auto &ring=queue::render();
    const auto stamp=world_stamp();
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


struct QueuedPrimitive {
    authored_scene::transport::Stamp stamp;
    screen_source::Primitive primitive;
};
// A projected key can acquire a camera update after the EE posts it.
// Retain the channel even when the primitive fits inline.
struct QueuedEffectPrimitive : QueuedPrimitive {
    std::shared_ptr<const screen_source::EffectGeometry> geometry;
};
struct QueuedSampledPrimitive : QueuedPrimitive {
    screen_source::SamplingOverrides sampling;
};
static_assert(sizeof(QueuedEffectPrimitive)<=sizeof(QueuedSampledPrimitive));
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
struct QueuedActor : QueuedFieldPlacements {
    scene_source::WorldActorPose pose;
    scene_source::VisualTime time;
};
struct QueuedRoomSelection {
    QueuedWorldCamera camera;
    RoomSelection value;
    // A standalone roster has no directory. It supplies its own visibility view.
    std::shared_ptr<const scene_source::RoomVisibility> visibility;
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
    at1_geometry::WorldModelBatch draws;
    scene_source::VisualTime time;
    CameraView visual;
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
    if(!queue::producing())return false;
    finish_field_placements();
    const auto stamp=world_stamp();
    auto [queued,receipt]=defer_world_operand(field_placements_marker,
        QueuedFieldPlacements{stamp,queue_world_camera(*run.camera),std::move(run)});
    auto &ring=queue::render();
    if(extend) {
        g_field_schedules.admit(stamp.scene);
        g_field_placements={&ring,&queued->run,stamp,receipt,{}};
    } else ring.finish_deferred(receipt);
    return true;
}

bool submit_world_actor(Cpu &,unsigned,const std::shared_ptr<const at1_geometry::WorldPlacementRoster> &roster,
                        const std::shared_ptr<const scene_source::Camera> &camera,std::uint64_t frame,
                        const scene_source::WorldActorPose &pose) {
    if (!gpu_on() || !roster || roster->empty() || !camera || !scene_source::valid(pose)) return false;
    return submit_world_work(0,QueuedActor{{world_stamp(),queue_world_camera(*camera),
        {camera,{},roster,roster->size(),frame,0,{}}},pose,visual_time()});
}

bool submit_world_batch(Cpu &,unsigned,at1_geometry::WorldModelBatch &&draws) {
    if(!gpu_on() || !draws.size() ||
       (draws.has_geometry() && (!scene_source::valid(draws.camera) || !scene_source::finite(draws.model))))return false;
    if(!draws.has_geometry())draws.animation.reset();
    auto camera=draws.has_geometry() ? queue_world_camera(draws.camera) : QueuedWorldCamera{};
    return submit_world_work(model_batch_marker,QueuedModelBatch{
        world_stamp(),std::move(camera),std::move(draws),visual_time(),{}});
}

bool submit_world_retained(Cpu &,unsigned,const std::shared_ptr<const at1_geometry::WorldBatchLease> &lease,
                           const scene_source::Camera &camera,std::uint64_t frame) {
    if(!gpu_on() || !lease || !frame || !scene_source::valid(camera) || !queue::producing())return false;
    finish_field_placements();
    post_world_operand(retained_batch_marker,QueuedRetainedBatch{world_stamp(),lease,queue_world_camera(camera),camera,frame});
    return true;
}

bool submit_world_room(Cpu &,const std::shared_ptr<const at1_geometry::WorldRoomDirectory> &directory,
                       unsigned room,const std::shared_ptr<const at1_geometry::WorldRoomRoster> &roster,
                       const std::shared_ptr<const scene_source::Camera> &camera,unsigned first,
                       unsigned count,const scene_source::WorldRoomView &view) {
    if(!gpu_on() || !roster || !camera || first>roster->size() || !count ||
       count>roster->size()-first || !scene_source::finite(view.billboard))return false;
    if(!queue::producing())return false;
    finish_field_placements();
    const auto stamp=world_stamp();
    RoomRange range{stamp,room,roster->segment,first,count,view.billboard,view.rgba,view.fog,view.authored_alpha,{},{}};
    if(!directory || room>=directory->size() || !roster->segments ||
       (*directory)[room]!=roster->segments || view.visibility!=roster->room) {
        range.selection=std::make_unique<QueuedRoomSelection>(QueuedRoomSelection{
            queue_world_camera(*camera),{{},camera,{},room,roster},view.visibility});
        post_fifo_payload({queue::kWorldScene,0,room_range_marker},std::move(range));
        return true;
    }
    field_camera::Publication *camera_owner=nullptr;
    const auto visual=source_camera_view(*camera,&camera_owner);
    const bool new_directory=g_source_room.scene!=stamp.scene || g_source_room.directory.lock()!=directory;
    if(new_directory)g_source_room.textures.clear();
    const RoomSection section{room,roster->segment};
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
            queue_world_camera(*camera,visual,camera_owner),{directory,camera,{},room,textures},{}});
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
void submit_screen_operand(T &&value,bool replace_prefix,queue::Type type=queue::kScreenPrimitive) {
    const queue::Message message{type,0,0};
    if(!replace_prefix)return post_fifo_payload(message,std::forward<T>(value));
    auto &ring=queue::render();
    if(!ring.replace_deferred_operand(pending_material_receipt,message,std::forward<T>(value)))
        throw std::logic_error("unpublished screen primitive lost its ordered marker");
    ring.finish_deferred(std::exchange(pending_material_receipt,0));
}

// Merge the prefix into a private copy. If the typed cell cannot be prepared,
// the unpublished material is still intact at its original ordered position.
template<class T>
bool submit_screen_resource(T &owned,scene_source::WorldMaterialValues &values) {
    if(!queue::producing())return false;
    finish_field_placements();
    auto *prefix=pending_material(owned.stamp);
    if(prefix) {
        auto merged=prefix->material.values;
        merged.overlay(values);
        values=merged;
    }
    submit_screen_operand(std::move(owned),prefix!=nullptr,queue::kWorldScene);
    return true;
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
    if (!queue::producing()) return false;
    const auto &hud=source.hud;
    const bool inline_hud=!hud || (!source.paint && at1::hud_source::same_sprite(hud->first,hud->second));
    const bool inline_effect=!source.effect_geometry || (!hud && !source.linear_cell && !source.paint);
    if (inline_effect && inline_hud && !source.effect_alternative && !source.surface_lease &&
        !source.texture.surface && !source.canvas && !source.caption && !source.raster_band) {
        finish_field_placements();
        const auto stamp=world_stamp();
        auto *prefix=pending_material(stamp);
        QueuedPrimitive primitive{stamp,source};
        if(prefix) {
            auto &values=prefix->material.values;
            values.overlay(primitive.primitive.material);
            primitive.primitive.material=values;
        }
        if(source.effect_geometry)
            submit_screen_operand(QueuedEffectPrimitive{std::move(primitive),source.effect_geometry},prefix!=nullptr);
        else if(hud)
            submit_screen_operand(QueuedHudPrimitive{std::move(primitive),hud->first,hud->second.original,
                                  hud->second.actual,source.linear_cell},prefix!=nullptr);
        else if(source.linear_cell || source.paint)
            submit_screen_operand(QueuedSampledPrimitive{std::move(primitive),source},prefix!=nullptr);
        else if(const auto phase=at1_fmv::movie_column(cpu,source);phase!=at1_fmv::Column::none) {
            // The movie is presented in a classic viewport already. Do not
            // squeeze the decoded image into that viewport a second time.
            primitive.primitive.viewport_space=true;
            submit_movie_column(std::move(primitive),prefix!=nullptr,phase==at1_fmv::Column::last);
        } else
            submit_screen_operand(std::move(primitive),prefix!=nullptr);
        return true;
    }
    QueuedScreenDraw queued{world_stamp(),source,{}};
    if(queued.draw.canvas)queued.raster=capture_ui_raster(*queued.draw.canvas);
    return submit_screen_resource(queued,queued.draw.material);
}

bool submit_screen_material(Cpu &,const scene_source::WorldMaterial &source) {
    if(!gpu_on() || !queue::producing())return false;
    // A binding holding an offscreen allocation keeps its ordered resource
    // lease. Image and palette identifiers alone are immutable values.
    if(source.surface_lease) {
        QueuedMaterial queued{world_stamp(),source};
        return submit_screen_resource(queued,queued.material.values);
    }
    finish_field_placements();
    const auto stamp=world_stamp();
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

bool prepare_world_uv(Cpu &,unsigned,const std::shared_ptr<scene_source::WorldUvValue> &value) {
    if (!gpu_on() || !value) return false;
    return submit_world_work(uv_marker,value);
}

bool submit_source_image(Cpu &,unsigned,const at1_tim2_transfer::Upload &source) {
    if(!gpu_on() || !source.valid())return false;
    return submit_world_work(image_marker,ImageUploadWork{source});
}

bool submit_image_snapshot(Cpu &,unsigned,const at1_tim2_transfer::Upload &layout,OwnedRamSnapshot &&pixels) {
    if(!gpu_on())return false;
    return submit_world_work(image_marker,ImageUploadWork{layout,std::move(pixels)});
}

bool submit_movie_pixels(Cpu &,unsigned,const at1_tim2_transfer::Upload &source,std::vector<std::uint32_t> &&rgba) {
    if(!gpu_on() || !source.valid())return false;
    return submit_world_work(image_marker,ImageUploadWork{source,std::move(rgba)});
}

void retire_source_images(Cpu &,std::uint64_t object) {
    if(!gpu_on())return;
    if (!queue::producing())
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
    return submit_world_work(band_marker,image);
}

bool submit_surface_image(Cpu &,const at1_backdrop_source::SurfaceImage &source) {
    if(!gpu_on() || !source.valid())return false;
    return submit_world_work(backdrop_marker,source);
}

bool submit_screen_run(Cpu &,screen_source::TriangleRun run) {
    if(!gpu_on())return false;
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
    QueuedScreenRun queued{world_stamp(),std::move(run)};
    return submit_screen_resource(queued,queued.run.draw.material);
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

Delivery consume_preparation(unsigned marker,SourceDeadline deadline) {
    auto &ring=queue::render();
    switch(marker) {
    case uv_marker: gpu::prepare_world_uv(ring.front_operand<std::shared_ptr<scene_source::WorldUvValue>>()); break;
    case image_marker: {
        auto &image=ring.front_operand<ImageUploadWork>();
        if(!image.resolve())return Delivery::waiting;
        const auto source=image.view();
        do {
            if(gpu::publish_image_step(source,&image.words,image.publication,&image.pixels))return Delivery::delivered;
        } while(std::chrono::steady_clock::now()<deadline);
        return Delivery::partial;
    }
    case display_marker: apply_native_display(ring.front_operand<::at1::display_resources::Turn>()); break;
    case backdrop_marker: render_backdrop_surface(ring.front_operand<SurfaceUploadWork>()); break;
    case surface_marker: apply_native_surface(ring.front_operand<::at1::surface_resources::Turn>()); break;
    case band_marker: render_backdrop_band(ring.front_operand<::at1::display_resources::BandImage>()); break;
    default: throw std::logic_error("unknown world preparation marker");
    }
    return Delivery::delivered;
}

// The FIFO owns each cell, including its cursor, until the render loop pops
// it. An expired layout still contributes material state in original order.
Delivery consume_world_geometry(const queue::Header &header,const std::uint8_t *,SourceDeadline deadline) {
    if(header.bytes || header.arg0)throw std::logic_error("invalid world marker");
    const auto marker=header.arg1;
    if(marker && marker<field_placements_marker)return consume_preparation(marker,deadline);
    auto &ring=queue::render();
    const auto stamp=graphics_world_stamp();
    const auto deliver=[&](auto &item,auto visit) {
        if(!stamp || item.stamp.scene!=stamp.scene)return Delivery::stale;
        return visit(item,item.stamp.layout==stamp.layout);
    };
    auto *trace=draw_trace::current;
    const auto placements=[&](auto &work,std::size_t count,bool roster,auto draw) {
        if(trace && !work.next) {
            if(roster){++trace->placement_rosters;trace->placement_roster_draws+=count;}
            else {++trace->field_placement_runs;trace->field_placement_run_draws+=count;}
        }
        return draw_members(count,work.next,deadline,draw);
    };
    auto *actor=marker==0 ? ring.front_operand_if<QueuedActor>() : nullptr;
    if(actor || marker==field_placements_marker) {
        auto &work=actor ? static_cast<QueuedFieldPlacements &>(*actor) : world_operand<QueuedFieldPlacements>(ring,stamp);
        return deliver(work,[&](QueuedFieldPlacements &item,bool raster) {
            auto &run=item.run;
            if(!run.visual && (raster || actor)) {
                run.visual=item.camera.resolve(*run.camera);
                if(actor)run.visual=g_visual_owners.actor(*run.schedule->front(),run.visual,actor->pose,
                    *run.frame,actor->time,stamp.scene);
            }
            return placements(item,run.count,run.frame.has_value(),[&](auto i) {
                const auto &instance=run.schedule ? (*run.schedule)[i] : run.first;
                draw_field_placement(*instance,*run.camera,run.frame.value_or(run.camera->sample),raster,
                                     actor ? &actor->pose : nullptr,nullptr,run.visual);
            });
        });
    }
    if(marker==room_range_marker)return deliver(world_operand<RoomRange>(ring,stamp),[&](RoomRange &range,bool raster) {
        if(range.selection && !range.selection->value.visual) {
            auto &selection=*range.selection;
            auto &value=selection.value;
            if(value.directory || raster)value.visual=selection.camera.resolve(*value.camera);
            if(value.directory) {
                g_render_room.bind(value);
                range.selection.reset();
            }
        }
        const auto &binding=range.selection ? range.selection->value : g_render_room.selected;
        const auto &segment=range.selection ? binding.textures->room : binding.directory->at(range.room)->at(range.segment);
        const auto *textures=range.selection ? binding.textures.get() :
            range.binding ? nullptr : g_render_room.textures.at({range.room,range.segment}).get();
        scene_source::WorldRoomView view{range.billboard,range.rgba,range.authored_alpha,range.fog,
            range.selection ? range.selection->visibility : segment};
        return placements(range,range.count,true,[&](auto i) {
            view.member=range.first+unsigned(i);
            const auto &member=segment->placement(view.member);
            const auto &texture=textures ? textures->bindings.at(member.binding).value() : *range.binding;
            draw_field_placement(at1_geometry::WorldRoomRoster::placement(member,texture),*binding.camera,
                binding.camera->sample,raster,nullptr,&view,binding.visual);
        });
    });
    const auto batch=[&](auto &work,std::size_t count,auto draw) {
        if(trace && !work.next && (count>1 || marker==retained_batch_marker)) {
            ++trace->world_batches;trace->world_batch_draws+=count;
        }
        return draw_members(count,work.next,deadline,draw);
    };
    if(marker==model_batch_marker)return deliver(ring.front_operand<QueuedModelBatch>(),[&](QueuedModelBatch &item,bool raster) {
        if(item.draws.has_geometry() && !item.visual)item.visual=item.camera.resolve(item.draws.camera);
        return batch(item,item.draws.size(),[&](auto i) {
            auto draw=item.draws[unsigned(i)];
            if(draw.material_only) {
                static const auto empty=std::make_shared<const scene_source::VisualWorldState>(
                    scene_source::VisualWorldState{{},{},{},std::make_shared<const visual_state::CameraCurve>(
                        scene_source::Camera{},scene_source::Camera{},true)});
                draw.placement_visual=empty;
            } else draw.placement_visual=item.visual;
            g_visual_owners.publish(draw,item.time,stamp.scene);
            draw_world(draw,raster);
        });
    });
    if(marker==retained_batch_marker)return deliver(world_operand<QueuedRetainedBatch>(ring,stamp),[&](QueuedRetainedBatch &item,bool raster) {
        const auto visual=item.visual.resolve(item.camera);
        const auto &draws=item.batch->draws();
        return batch(item,draws.size(),[&](auto i) {draw_world(*draws[i],raster,&item.camera,item.frame,visual);});
    });
    if(auto *world=ring.front_operand_if<WorldDrawSubmission>())return deliver(*world,[&](WorldDrawSubmission &item,bool raster) {
        g_visual_owners.publish(item.draw,item.time,stamp.scene);
        draw_world(item.draw,raster);
        return Delivery::delivered;
    });
    if(auto *screen=ring.front_operand_if<QueuedScreenDraw>())return deliver(*screen,[&](QueuedScreenDraw &item,bool raster) {
        if(raster && item.draw.canvas)restore_ui_raster(*item.draw.canvas,item.raster);
        draw_screen(item.draw,raster);
        return Delivery::delivered;
    });
    if(auto *run=ring.front_operand_if<QueuedScreenRun>())return deliver(*run,[&](QueuedScreenRun &item,bool raster) {
        return consume_screen_run(item.run,item.next,deadline,raster);
    });
    if(auto *setter=ring.front_operand_if<QueuedMaterial>())return deliver(*setter,[](QueuedMaterial &item,bool) {
        apply_world_material(item.material);
        return Delivery::delivered;
    });
    throw std::logic_error("missing owned world scene operand");
}

void retire_world_geometry(std::uint32_t begin,unsigned bytes) {
    if (!bytes || !gpu_on()) return;
    if(!queue::producing())throw std::logic_error("world retirement crossed its source owner");
    finish_field_placements();
    g_field_schedules.retire(begin,bytes);
    g_source_room={};
    queue::render().post({queue::kWorldRetire,begin,bytes,visual_time()});
}

void consume_screen_primitive(const queue::Header &header) {
    auto &ring=queue::render();
    if (header.bytes || header.arg0) throw std::logic_error("invalid native screen primitive marker");
    const auto stamp=graphics_world_stamp();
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
        if(auto *effect=ring.front_operand_if<QueuedEffectPrimitive>()) {
            draw.effect_geometry=std::move(effect->geometry);
            return *effect;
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
bool queue_display(const ::at1::display_resources::Turn &turn) { return submit_world_work(display_marker,turn); }
bool queue_surface(const ::at1::surface_resources::Turn &turn) { return submit_world_work(surface_marker,turn); }

void reset_source_rooms() { g_source_room = {}; }
void reset_render_rooms() { g_render_room = {}; }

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
    at1_geometry::world_material.store([](Cpu &cpu,unsigned,const scene_source::WorldMaterial &material) {
        return submit_screen_material(cpu,material);
    },std::memory_order_release);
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
    at1_native_capture_source::issue.store(issue_native_capture,std::memory_order_release);
    install_ui_consumers();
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
                    const auto matches=[&](Stamp stamp) {
                        return stamp.scene==request.world && stamp.layout==request.layout;
                    };
                    if(auto *screen=operand.get<QueuedScreenDraw>()) {
                        if(!matches(screen->stamp) || screen->draw.effect_alternative.get()!=&receipt)return false;
                        if(!screen->draw.material_only && on_display[screen->draw.context])
                            display_contexts|=1u<<screen->draw.context;
                        return true;
                    }
                    const auto *material=operand.get<QueuedMaterial>();
                    return material && matches(material->stamp);
                }
                auto *surface=operand.get<::at1::surface_resources::Turn>();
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
