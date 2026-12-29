#include "internal.hpp"
#include "../world_retirement_pages.hpp"
#include "picture.hpp"
#include "queue_payload.hpp"
#include "compact_payload.hpp"
#include "at1_geometry.hpp"
#include "at1_field_camera.hpp"
#include "at1_visual_state.hpp"
#include "at1_native_capture_source.hpp"
#include "at1_backdrop_source.hpp"
#include "at1_fmv_hooks.hpp"
#include "at1_movie_rectangle.hpp"
#include "at1_screen_rect_run.hpp"
#include "at1_widescreen.hpp"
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
#include <memory>
#include <stdexcept>
#include <tuple>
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
    std::unique_ptr<FieldGlobalEdits> edits{};
};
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
    // A HiP batch authors only a model matrix, never per-mesh particle,
    // tint, UV, fog or clipping curves. A mesh still owns its lifetime and
    // discrete material, but rows with an identical motion history can
    // advance the same immutable matrix/camera publication together.
    struct Model {
        visual_state::PoseOwner<scene_source::Matrix> owner;
        scene_source::Matrix matrix;
        CameraView state;
    };
    using ModelLease=std::shared_ptr<const Model>;
    struct ModelRow {
        std::uint64_t resource{};
        ModelLease motion;
    };
    struct ModelRun {
        ModelLease previous,current;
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
    std::unordered_map<Key,ModelRow,Hash> models;
    // Current owners are discarded together at a scene/epoch boundary.
    // Historical page coverage between boundaries is conservative; a false
    // match only takes the existing exact walk.
    WorldRetirementPages retirement_pages;
    // Objects and HiP meshes retire by resource, not instance. Keep the
    // address and its mark together, including replacements under a live key.
    auto &resource_owner(auto &rows,const scene_source::WorldDraw &draw) {
        auto [at,inserted]=rows.try_emplace(Key{draw.lifetime,draw.instance});
        auto &entry=at->second;
        if(inserted || entry.resource!=draw.resource) {
            retirement_pages.mark(std::uint32_t(draw.resource));
            entry.resource=draw.resource;
        }
        return entry;
    }
    void current(scene_source::VisualTime time,std::uint64_t scene) {
        if(epoch==time.epoch && world==scene)return;
        epoch=time.epoch;world=scene;
        objects.clear();actors.clear();models.clear();retirement_pages.clear();
    }
    static unsigned missing_fields(const scene_source::WorldDraw &source) {
        return source.visual && source.visual->object ?
            (visual_state::ObjectCurve::all&~source.visual->object->fields) : visual_state::ObjectCurve::all;
    }
    static void capture_camera(scene_source::WorldDraw &source) {
        if(source.actor_local_revision || missing_fields(source))
            source.placement_visual=source_camera_view(source.source.camera);
    }
    void publish(scene_source::WorldDraw &source,scene_source::VisualTime time,std::uint64_t scene,
                 ModelRun *run=nullptr) {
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
        // Part::draw_block and hip_scene::draw reserve the top resource
        // bit for HiP meshes. Route a serialized mesh through its same
        // owner; a batch of ordinary draws retains the full object curve.
        constexpr std::uint64_t hip_mesh_resource=std::uint64_t{1}<<63;
        if((source.resource&hip_mesh_resource) && !source.visual) {
            ModelRun single;
            publish_model(source,run ? *run : single,captured,time);
            return;
        }
        auto &entry=resource_owner(objects,source);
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
            const scene_source::WorldActorPose &pose,std::uint64_t frame,scene_source::VisualTime time,std::uint64_t scene,
            bool battle=false) {
        current(time,scene);
        // Field registrations and battle slots have independent lifetimes.
        // Preserve the allocation in the low word for range retirement.
        const auto key=(std::uint64_t(battle)<<32)|std::uint32_t(first.resource);
        auto [at,inserted]=actors.try_emplace(Key{first.lifetime,key});
        if(inserted)retirement_pages.mark(std::uint32_t(key));
        auto &entry=at->second;
        if(!entry.state || entry.frame!=frame || entry.pose!=pose || entry.state->camera!=view_state->camera) {
            // Battle matrices already place the body in view space. A camera
            // cut cannot join these endpoints. Part tint is baked into the cel.
            const bool cut=battle && entry.state &&
                (entry.state->camera->endpoint().identity!=view_state->camera->endpoint().identity ||
                 entry.state->camera->endpoint().generation!=view_state->camera->endpoint().generation);
            using Curve=visual_state::ActorCurve;
            const unsigned fields=battle ? Curve::placement|Curve::orientation : unsigned(Curve::all);
            entry.state=std::make_shared<const scene_source::VisualWorldState>(scene_source::VisualWorldState{
                time,{},entry.owner.publish(pose,time,cut,fields),view_state->camera,view_state->camera_updates});
            entry.frame=frame;entry.pose=pose;
        }
        return entry.state;
    }
    void publish_model(scene_source::WorldDraw &draw,ModelRun &run,const CameraView &view,
                       scene_source::VisualTime time) {
        auto &row=resource_owner(models,draw);
        // Never join across a missing, retired or separately edited row.
        // Match resolved matrices (not joint IDs); a span can name a
        // different immutable joint. The batch owns one frame and camera.
        if(!run.current || run.previous!=row.motion || run.current->state->camera!=view->camera ||
           run.current->state->camera_updates!=view->camera_updates ||
           std::memcmp(&run.current->matrix,&draw.model,sizeof(draw.model))) {
            run.previous=row.motion;
            auto next=std::make_shared<Model>();
            if(row.motion)next->owner=row.motion->owner;
            next->matrix=draw.model;
            const auto &curve=next->owner.publish(draw.model,time,false,draw.frame+1);
            if(row.motion && row.motion->state->object==curve && row.motion->state->camera==view->camera &&
               row.motion->state->camera_updates==view->camera_updates)
                next->state=row.motion->state;
            else next->state=std::make_shared<const scene_source::VisualWorldState>(
                scene_source::VisualWorldState{time,curve,{},view->camera,view->camera_updates});
            run.current=std::move(next);
        }
        row.motion=run.current;
        draw.visual=run.current->state;
    }
    void retire(const WorldRetirementLookup &lookup) {
        // A scene can release many allocations without publishing any
        // fallback curves. In that case even the page probe is unnecessary.
        if(objects.empty() && models.empty() && actors.empty())return;
        if(!retirement_pages.may_touch(lookup))return;
        const auto ranges=lookup.ordered().ranges();
        if(ranges.size()==1) {
            // Keep a single contiguous release on the old cheap range test.
            const auto &range=ranges.front();
            if(!range.bytes)return;
            retire_if([&](std::uint32_t address){return range.contains(address);});
        } else {
            retire_if([&](std::uint32_t address){return lookup.contains(address);});
        }
    }
private:
    void retire_if(const auto &contains) {
        // This cache has no authored retirement times. Each row either
        // survives the whole acquired prefix or loses its current owner.
        const auto retired=[&](const auto &entry) {
            return contains(std::uint32_t(entry.second.resource));
        };
        std::erase_if(objects,retired);
        std::erase_if(models,retired);
        // Actors are keyed by registration, not the resource of a part.
        std::erase_if(actors,[&](const auto &entry) {
            return contains(std::uint32_t(entry.first.instance));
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
    // Resolve once on the render thread, including across partial turns.
    CameraView &resolve(const scene_source::Camera &authored) {
        if(auto borrowed=std::get_if<Borrowed>(&view))view=(*borrowed)->resolve(authored);
        auto &state=std::get<CameraView>(view);
        if(!state)state=field_camera::detached_visual_snapshot(authored);
        return state;
    }
};
QueuedWorldCamera queue_world_camera(const scene_source::Camera &camera) {
    field_camera::Publication *entry=nullptr;
    auto state=source_camera_view(camera,&entry);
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

// Emulation-only cursor. The ordered marker owns the run until retirement.
// A matching unpublished queue receipt makes it safe to extend in place.
struct PendingFieldPlacements {
    queue::Ring *ring{};
    FieldPlacementRun *run{};
    authored_scene::transport::Stamp stamp{};
    std::uint64_t receipt{};
    std::shared_ptr<FieldPlacementRun::Schedule> writable;
    bool layer{};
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
    scene_source::ImageSource source;
    std::uint32_t width,height,format;
    // The FIFO owns the very allocation admitted by the image registry.
    // Store CT32 natively aligned so borrowed guest memory needs only this copy.
    std::vector<std::uint8_t> pixels;
    std::vector<std::uint32_t> words;
    std::optional<OwnedRamSnapshot> snapshot;
    unsigned movie_width{},movie_height{};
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
        if(movie_width) {
            at1_fmv::native::expand_compact_pixels(words,movie_width,movie_height,width,height);
            movie_width=movie_height=0;
        }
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
struct DisplayState {
    ::at1::display_resources::Turn turn;
    std::shared_ptr<queue::Ring::Revision> revision;
    bool deferred{};
};
bool state_only{};
std::uint64_t replaced_turns{};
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
        const auto &binding=g_world_material_bindings[(publication.prim>>9)&1u];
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

// Reject inactive and off-thread calls before touching source cameras,
// copying image data or extending any unpublished operand.
bool scene_producer() {
    return gpu_on() && queue::producing();
}

template<class T>
bool submit_world_work(unsigned marker,T &&owned) {
    finish_field_placements();
    post_fifo_payload({queue::kWorldScene,0,marker},std::forward<T>(owned));
    return true;
}

bool submit_field_placements(FieldPlacementRun run,Stamp stamp,bool extend=false);

static void observe_roster(const at1_geometry::WorldPlacementRoster &roster) {
    for(const auto &row:roster)if(row->material.reads_surface()) {
        queue::render().observe_scene();
        break;
    }
}

bool submit_world_placement_batch(Cpu &,unsigned,
                                  const std::shared_ptr<const at1_geometry::WorldPlacementRoster> &roster,
                                  const std::shared_ptr<const scene_source::Camera> &camera,std::uint64_t frame) {
    if (!scene_producer() || !roster || roster->empty() || !camera) return false;
    observe_roster(*roster);
    return submit_field_placements({camera,{},roster,roster->size(),frame,0},world_stamp());
}

void finish_field_placements() {
    if(!g_field_placements.ring)return;
    auto pending=std::exchange(g_field_placements,{});
    if (pending.writable) g_field_schedules.remember(std::move(pending.writable));
    if(!pending.layer)pending.ring->finish_deferred(pending.receipt);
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
        // The copied prefix is immediately followed by one new placement.
        edited->reserve(2*run.count);
        if (run.schedule) edited->assign(run.schedule->begin(),run.schedule->begin()+run.count);
        else edited->push_back(run.first);
        run.schedule=edited;
        pending.writable=std::move(edited);
    }
    pending.writable->push_back(instance);
    ++run.count;
}

bool submit_ordered_placement(const std::shared_ptr<const scene_source::WorldDraw> &instance,
                              const std::shared_ptr<const scene_source::Camera> &camera,bool coalesce,
                              std::optional<std::uint64_t> frame={},unsigned owner=0) {
    // The author validates the instance at replacement and leases the matching
    // camera publication independently.
    if (!scene_producer() || !instance || !camera) return false;
    if(instance->material.reads_surface())queue::render().observe_scene();
    const auto stamp=world_stamp();
    auto &pending=g_field_placements;
    if (coalesce && pending.ring==&queue::render() && pending.stamp==stamp && pending.ring->can_extend(pending.receipt) &&
        pending.run->camera==camera && pending.run->owner==owner && pending.run->frame==frame &&
        pending.run->count<256) {
        extend_field_placements(pending,instance);
        return true;
    }
    return submit_field_placements({camera,instance,{},1,frame,owner},stamp,coalesce);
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

template<class Primitive>
struct PrimitiveWork {
    authored_scene::transport::Stamp stamp;
    Primitive primitive;
};
using QueuedPrimitive=PrimitiveWork<screen_source::Primitive>;
using QueuedCompactPrimitive=PrimitiveWork<CompactScreenPrimitive>;
// Each ordered rectangle retains its authored endpoints and aperture.
// A run shares only the immutable selection and plain glyph style; material
// writes, including a preceding setter on the first row, are replayed.
struct QueuedRectangleParts {
    struct Row {
        std::array<screen_source::Vertex,2> vertices;
        screen_source::Projection projection;
        std::array<std::uint16_t,2> sample_u,sample_v;
    };
    Stamp stamp;
    ::at1::hud_source::TextureSource texture;
    std::uint64_t frame{};
    unsigned context{};
    std::vector<Row> rows;
    std::unique_ptr<scene_source::WorldMaterialValues> first_material;
    std::size_t next{};

    screen_source::Draw draw() const {
        screen_source::Draw result;
        result.textured=true;
        result.blend=true;
        result.count=2;
        result.texture=texture;
        result.frame=frame;
        result.context=context;
        result.material.second_context=context!=0;
        return result;
    }
};
// A projected key can acquire a camera update after the EE posts it.
// Retain the channel even when the primitive fits inline.
template<class Primitive> struct EffectPrimitive : Primitive {
    std::shared_ptr<const screen_source::EffectGeometry> geometry;
};
template<class Primitive> struct SampledPrimitive : Primitive {
    screen_source::SamplingOverrides sampling;
};
using QueuedEffectPrimitive=EffectPrimitive<QueuedPrimitive>;
using CompactEffectPrimitive=EffectPrimitive<QueuedCompactPrimitive>;
using QueuedSampledPrimitive=SampledPrimitive<QueuedPrimitive>;
using CompactSampledPrimitive=SampledPrimitive<QueuedCompactPrimitive>;
static_assert(sizeof(QueuedEffectPrimitive)<=sizeof(QueuedSampledPrimitive));
static_assert(std::is_trivially_copyable_v<QueuedSampledPrimitive> && sizeof(QueuedSampledPrimitive)<=sizeof(QueuedPicture));
// A HUD sprite has one owner ticket and two pairs of coordinates. No
// allocation accompanies an owner ticket. Only fold endpoints satisfying
// same_sprite(), which compares every field other than original/actual.
template<class Primitive> struct HudPrimitive : Primitive {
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
using QueuedHudPrimitive=HudPrimitive<QueuedPrimitive>;
using CompactHudPrimitive=HudPrimitive<QueuedCompactPrimitive>;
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
    scene_source::VisualTime time;
    std::size_t next{};
};
constexpr unsigned field_placements_marker=0xfffffffcu;
struct QueuedActor : QueuedFieldPlacements {
    scene_source::WorldActorPose pose;
};
// A roster already owns its geometry and exact texture revision. The FIFO
// pins just this segment, even when a room is replaced before consumption.
struct RoomDraw {
    Stamp stamp;
    std::shared_ptr<const scene_source::Camera> camera;
    QueuedWorldCamera visual;
    scene_source::WorldRoomView view;
};
struct RoomRange : RoomDraw {
    std::shared_ptr<const at1_geometry::WorldRoomRoster> roster;
    unsigned count;
    std::size_t next{};
};
// Ordered lighting and fog can split a multi-texture room into individual
// draws. A single tile must not pin the whole table through every CLUT edit.
struct RoomTile : RoomDraw {
    at1_geometry::WorldRoomRoster::Binding binding;
};
constexpr unsigned room_tile_marker=0xfffffffbu;
struct QueuedModelBatch {
    authored_scene::transport::Stamp stamp;
    QueuedWorldCamera camera;
    at1_geometry::WorldModelBatch draws;
    scene_source::VisualTime time;
    VisualOwners::ModelRun run{};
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
// Scene data lives in typed columns. The ordered journal names a contiguous
// view only where some other author must observe its place (upload, UI,
// readback, ...). No slot, publication or wake per model, tile or sprite.
constexpr unsigned layer_marker=7;
struct SceneLayer;
struct LiveBank final:queue::Ring::Revision,std::enable_shared_from_this<LiveBank> {
    std::vector<std::weak_ptr<SceneLayer>> layers;
    std::uint64_t receipt{};
    void release_visuals() override;
};
LiveBank *writing_bank() {
    return static_cast<LiveBank *>(queue::render().writing_scene());
}

// Material writes are the only surviving part of a replaced drawing layer.
// Keep deferred leases cold on EE. Only the render owner resolves them.
struct MaterialChanges {
    struct Link {
        scene_source::WorldMaterialLease source;
        unsigned primitive;
        bool only;
    };
    struct Texture {
        std::optional<std::uint64_t> tex0;
        scene_source::ImageSource image;
        scene_source::PaletteSource palette;
        std::array<scene_source::ImageSource,6> mips;
        unsigned primitive;
        scene_source::WorldMaterialLease material;
    };
    using Edit=std::variant<Link,Texture,scene_source::WorldMaterial>;
    std::vector<Edit> edits;
    void write(const scene_source::WorldMaterial &value) {
        if(!has_material_bindings(value)) {
            if(value.values.empty())return;
            if(!edits.empty())if(auto *last=std::get_if<scene_source::WorldMaterial>(&edits.back());
                last && !has_material_bindings(*last)) {
                last->values.overlay(value.values);
                return;
            }
        }
        edits.emplace_back(value);
    }
    void screen(const screen_source::Primitive &value) {
        if(!value.textured && value.material.empty() && !value.texture.image && !value.texture.palette)return;
        write(screen_material(value,{}));
    }
    void world(const scene_source::WorldDraw &d,bool placement=false) {
        if(d.material_only || (!d.tex0 && (placement || (!d.image_source && !d.palette_source &&
            std::ranges::none_of(d.mip_sources,[](auto x){return bool(x);}))))) {
            if(d.material)edits.emplace_back(Link{d.material,d.prim,placement || d.material_only});
            return;
        }
        if(placement && d.material)edits.emplace_back(Link{d.material,d.prim,true});
        if(placement && !d.tex0)return;
        edits.emplace_back(Texture{d.tex0,d.image_source,d.palette_source,d.mip_sources,d.prim,
            placement ? scene_source::WorldMaterialLease{} : d.material});
    }
    void capture(const QueuedUi &) {}
    void capture(const QueuedNumbers &row) {write(number_material(row.draw));}
    void capture(const QueuedMaterial &row) {write(row.material);}
    void capture(const WorldDrawSubmission &row) {world(row.draw);}
    void capture(const QueuedModelBatch &row) {
        for(const auto &span:row.draws.spans())if(span.material)world(row.draws.binding(span));
    }
    void capture(const QueuedRetainedBatch &row) {
        for(auto index:row.batch->material_rows())world(*row.batch->draws()[index]);
    }
    void capture(const QueuedFieldPlacements &row) {
        const auto &run=row.run;
        std::size_t edit=0;
        const auto before=[&](std::size_t n) {
            if(run.edits)run.edits->visit_before(n,edit,[&](const auto &globals) {
                scene_source::WorldMaterial value;
                static_cast<scene_source::WorldMaterialGlobals &>(value.values)=globals;
                write(value);
            });
        };
        for(std::size_t n=0;n<run.count;++n) {
            before(n);world(run.schedule ? *(*run.schedule)[n] : *run.first,true);
        }
        before(run.count);
    }
    void capture(const RoomTile &tile) {
        const auto &p=tile.view.visibility->placement(tile.view.member);
        edits.emplace_back(Texture{tile.binding.tex0,tile.binding.image,tile.binding.palette,{},p.primitive,{}});
    }
    void capture(const RoomRange &row) {
        for(unsigned n=0;n<row.count;++n) {
            const auto &p=row.roster->room->placement(row.view.member+n);
            const auto &t=row.roster->bindings.at(p.binding).value();
            edits.emplace_back(Texture{t.tex0,t.image,t.palette,{},p.primitive,{}});
        }
    }
    void capture(const QueuedPrimitive &row) {screen(row.primitive);}
    void capture(const QueuedCompactPrimitive &row) {screen(row.primitive.expand());}
    void capture(const QueuedScreenDraw &row) {screen(row.draw);}
    void capture(const QueuedScreenRun &row) {screen(row.run.draw);}
    void apply(std::size_t n) const {
        const auto &edit=edits[n];
        if(const auto *m=std::get_if<scene_source::WorldMaterial>(&edit))return apply_world_material(*m);
        scene_source::WorldDraw draw;
        if(const auto *link=std::get_if<Link>(&edit)) {
            draw.material=link->source;draw.prim=link->primitive;draw.material_only=link->only;
        } else {
            const auto &texture=std::get<Texture>(edit);
            draw.material=texture.material;draw.tex0=texture.tex0;draw.image_source=texture.image;
            draw.palette_source=texture.palette;draw.mip_sources=texture.mips;draw.prim=texture.primitive;
        }
        bind_world(draw,false);
    }
};

// Persistent scene topology and plain Screen primitives contain no GPU
// leases. Reuse an unchanged prefix by reference. A deletion shortens the
// visible extent; insertion or mutation forks only at the first difference.
// A published version is immutable even if it is still the producer's latest.
template<class T>
struct SceneTable {
    using Version=std::shared_ptr<std::vector<T>>;
    Version version;
    std::size_t count{};
    bool edited{};
    template<class Same>
    void append(Version &latest,T &&row,Same same,std::uint64_t &reused) {
        if(!version)version=latest;
        if(!edited) {
            if(version && count<version->size() && same((*version)[count],row)) {
                ++count;
                ++reused;
                return;
            }
            auto next=std::make_shared<std::vector<T>>();
            if(version) {
                next->reserve(version->size());
                next->insert(next->end(),version->begin(),version->begin()+count);
            }
            latest=version=std::move(next);
            edited=true;
        }
        version->push_back(std::move(row));
        ++count;
    }
    std::span<T> rows() const {return count ? std::span<T>(*version).first(count) : std::span<T>{};}
};
SceneReuse scene_reuse;
// Typed columns keep model, placement and sprite storage independent.
// The order array contains small indices, never copies of WorldDraws.
struct SceneColumns {
    using Tables=std::tuple<std::vector<QueuedModelBatch>,std::vector<QueuedRetainedBatch>,
        std::vector<QueuedFieldPlacements>,std::vector<QueuedActor>,std::vector<RoomRange>,
        std::vector<RoomTile>,std::vector<WorldDrawSubmission>,std::vector<QueuedMaterial>,
        std::vector<QueuedEffectPrimitive>,std::vector<QueuedHudPrimitive>,
        std::vector<QueuedSampledPrimitive>,std::vector<CompactEffectPrimitive>,
        std::vector<CompactHudPrimitive>,std::vector<CompactSampledPrimitive>,
        std::vector<QueuedScreenDraw>,std::vector<QueuedScreenRun>,
        std::vector<QueuedUi>,std::vector<QueuedNumbers>>;
    Tables tables;
    struct Index {
        queue::Header header;
        unsigned index;
        void *(*resolve)(SceneColumns &,unsigned);
        void (*capture)(MaterialChanges &,const SceneColumns &,unsigned);
        bool same(const Index &b) const noexcept {
            return header.type==b.header.type && header.arg0==b.header.arg0 && header.arg1==b.header.arg1 &&
                   index==b.index && resolve==b.resolve && capture==b.capture;
        }
    };
    struct Pattern {
        SceneTable<Index>::Version order;
        SceneTable<QueuedPrimitive>::Version sprites;
        SceneTable<QueuedCompactPrimitive>::Version compact_sprites;
    };
    SceneTable<Index> order;
    SceneTable<QueuedPrimitive> sprites;
    SceneTable<QueuedCompactPrimitive> compact_sprites;
    template<class T> static constexpr bool sprite_type=std::is_same_v<T,QueuedPrimitive> || std::is_same_v<T,QueuedCompactPrimitive>;
    template<class T> auto &sprite_table() {
        if constexpr(std::is_same_v<T,QueuedPrimitive>)return sprites;
        else return compact_sprites;
    }
    template<class T> const auto &sprite_table() const {
        if constexpr(std::is_same_v<T,QueuedPrimitive>)return sprites;
        else return compact_sprites;
    }
    template<class T> static auto &sprite_pattern(Pattern &latest) {
        if constexpr(std::is_same_v<T,QueuedPrimitive>)return latest.sprites;
        else return latest.compact_sprites;
    }
    template<class T> static void *resolve(SceneColumns &columns,unsigned i) {
        if constexpr(sprite_type<T>)return &columns.sprite_table<T>().rows()[i];
        else return &std::get<std::vector<T>>(columns.tables)[i];
    }
    template<class T> T *append(Pattern &latest,queue::Header header,T &&value) {
        unsigned index;
        if constexpr(sprite_type<T>) {
            auto &column=sprite_table<T>();
            index=unsigned(column.count);
            column.append(sprite_pattern<T>(latest),std::move(value),[](const T &a,const T &b) {
                return a.stamp==b.stamp && a.primitive==b.primitive;
            },scene_reuse.sprites);
        } else {
            auto &table=std::get<std::vector<T>>(tables);
            index=unsigned(table.size());
            table.push_back(std::move(value));
        }
        order.append(latest.order,Index{header,index,resolve<T>,[](MaterialChanges &changes,const SceneColumns &rows,unsigned n) {
            if constexpr(sprite_type<T>)changes.capture(rows.sprite_table<T>().rows()[n]);
            else changes.capture(std::get<std::vector<T>>(rows.tables)[n]);
        }},[](const Index &a,const Index &b){return a.same(b);},scene_reuse.indices);
        return static_cast<T *>(resolve<T>(*this,index));
    }
    void clear() {
        order={};sprites={};compact_sprites={};
        std::apply([](auto &...columns){(columns.clear(),...);},tables);
    }
};
struct SceneInput {
    SceneColumns &columns;
    const SceneColumns::Index &row;
    template<class T> T *front_operand_if() const {
        return row.resolve==SceneColumns::resolve<T> ?
            static_cast<T *>(row.resolve(columns,row.index)) : nullptr;
    }
    template<class T> T &front_operand() const {
        auto *value=front_operand_if<T>();
        if(!value)throw std::logic_error("wrong scene component");
        return *value;
    }
};

// Each reusable table has exactly one owner. After a bank is replaced the
// producer can immediately reuse its capacity even with the GPU stopped.
struct ScenePool {
    // EE only. A change of display lifetime cannot inherit the prior scene.
    std::vector<SceneColumns::Pattern> patterns;
    std::uint64_t lifetime{};
    std::size_t used{};
    void begin(std::uint64_t next) {
        if(next!=lifetime)patterns.clear();
        else patterns.resize(used);
        lifetime=next;
        used=0;
    }
    std::size_t next_pattern() {
        if(used==patterns.size())patterns.emplace_back();
        return used++;
    }
    std::array<std::atomic<SceneColumns *>,4> free{};
    ~ScenePool() {for(auto &slot:free)delete slot.load();}
    std::unique_ptr<SceneColumns> take() {
        for(auto &slot:free)if(auto *p=slot.exchange(nullptr,std::memory_order_acquire))
            return std::unique_ptr<SceneColumns>(p);
        return std::make_unique<SceneColumns>();
    }
    void put(std::unique_ptr<SceneColumns> columns) {
        if(!columns)return;
        columns->clear();
        for(auto &slot:free) {
            SceneColumns *empty=nullptr;
            if(slot.compare_exchange_strong(empty,columns.get(),std::memory_order_release)){
                columns.release();
                return;
            }
        }
    }
};
struct SceneLayer {
    std::shared_ptr<ScenePool> pool;
    Stamp stamp;
    std::unique_ptr<SceneColumns> columns;
    MaterialChanges changes;
    std::size_t next{};
    std::size_t pattern{};
    std::shared_ptr<LiveBank> writer;
    enum class Use { fresh, deferred, drawing } use=Use::fresh;
    bool independent() const {
        // Only ordinary display geometry and sprites. Canvas, effect, HUD
        // and pointer proofs have to be resolved before source selection.
        const auto &t=columns->tables;
        return std::get<std::vector<QueuedHudPrimitive>>(t).empty() &&
               std::get<std::vector<CompactHudPrimitive>>(t).empty() &&
               std::get<std::vector<QueuedEffectPrimitive>>(t).empty() &&
               std::get<std::vector<CompactEffectPrimitive>>(t).empty() &&
               std::get<std::vector<QueuedScreenDraw>>(t).empty() &&
               std::get<std::vector<QueuedScreenRun>>(t).empty() &&
               std::get<std::vector<QueuedUi>>(t).empty() &&
               std::get<std::vector<QueuedNumbers>>(t).empty();
    }
    SceneLayer(std::shared_ptr<ScenePool> owner,Stamp value)
        : pool(std::move(owner)),stamp(value),columns(pool->take()) {}
    ~SceneLayer() {pool->put(std::move(columns));}
    void strip() {
        for(const auto &row:columns->order.rows())row.capture(changes,*columns,row.index);
        pool->put(std::move(columns));
    }
};
void LiveBank::release_visuals() {
    for(auto &layer:layers)if(auto view=layer.lock())view->strip();
}
using LayerLease=std::shared_ptr<SceneLayer>;
std::shared_ptr<ScenePool> scene_pool() { static auto pool=std::make_shared<ScenePool>();return pool; }
template<class T>
std::pair<T *,std::uint64_t> retain_component(LiveBank &bank,queue::Header header,T &&value) {
    auto &ring=queue::render();
    auto *view=ring.can_extend(bank.receipt) ? ring.deferred_operand<LayerLease>(bank.receipt).get() : nullptr;
    if(!view || view->stamp!=value.stamp) {
        auto layer=std::make_shared<SceneLayer>(scene_pool(),value.stamp);
        view=layer.get();
        view->writer=bank.shared_from_this();
        view->pattern=view->pool->next_pattern();
        ++scene_reuse.layers;
        bank.layers.emplace_back(layer);
        bank.receipt=reserve_fifo_payload({queue::kWorldScene,0,layer_marker},std::move(layer));
    }
    auto &pattern=view->pool->patterns[view->pattern];
    return {view->columns->append(pattern,header,std::move(value)),bank.receipt};
}

template<class T>
void submit_ui(T &&item,unsigned kind) {
    finish_field_placements();
    const queue::Header header{queue::kNativeUi,0,kind};
    if(auto *bank=writing_bank())retain_component(*bank,header,std::move(item));
    else post_fifo_payload(header,std::move(item));
}
void enqueue_ui(QueuedUi &&item) {submit_ui(std::move(item),0);}
void enqueue_ui(QueuedNumbers &&item) {submit_ui(std::move(item),1);}

template<class T>
bool submit_component(unsigned marker,T &&value) {
    finish_field_placements();
    if(auto *bank=writing_bank()) {
        retain_component(*bank,{queue::kWorldScene,0,marker},std::move(value));
        return true;
    }
    return submit_world_work(marker,std::move(value));
}

bool submit_world_geometry(Cpu &,unsigned,const scene_source::WorldDraw &source) {
    if (!scene_producer() || !scene_source::valid(source))return false;
    if(source.material.reads_surface())queue::render().observe_scene();
    auto publication=source;
    VisualOwners::capture_camera(publication);
    return submit_component(0,WorldDrawSubmission{world_stamp(),std::move(publication),visual_time()});
}

// A scalar prefix can share the first ordered draw that observes it. Plain
// draws keep their smaller operand. Only an unpublished adjacent setter
// can become this prefix, so it cannot cross another draw or source seal.
template<class Draw,class Values>
struct WithMaterial {
    Draw draw;
    Values values;
    bool applied{};
};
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
    const queue::Header message{queue::kWorldScene,0,marker};
    if(auto *bank=writing_bank())return retain_component(*bank,message,std::move(draw));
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
        const auto &globals=static_cast<const scene_source::WorldMaterialGlobals &>(values);
        if(const auto packed=SmallGlobals::pack_write(globals))return join(*packed);
        return join(globals);
    }
    const auto receipt=reserve_fifo_payload(message,std::move(draw));
    return {&ring.deferred_operand<T>(receipt),receipt};
}
template<class T>
void post_world_operand(unsigned marker,T draw) {
    const auto submitted=defer_world_operand(marker,std::move(draw));
    if(!writing_bank())queue::render().finish_deferred(submitted.second);
}

// A field publication owns its camera and visited instance leases. It never
// allocates a full WorldDraw or screen canvas just to retain a placement.
bool submit_field_placements(FieldPlacementRun run,Stamp stamp,bool extend) {
    finish_field_placements();
    const auto time=run.owner ? visual_time() : scene_source::VisualTime{};
    auto [queued,receipt]=defer_world_operand(field_placements_marker,
        QueuedFieldPlacements{stamp,queue_world_camera(*run.camera),std::move(run),time});
    auto &ring=queue::render();
    if(extend) {
        g_field_schedules.admit(stamp.scene);
        g_field_placements={&ring,&queued->run,stamp,receipt,{},writing_bank()!=nullptr};
    } else if(!writing_bank())ring.finish_deferred(receipt);
    return true;
}

bool submit_world_actor(Cpu &,unsigned,const std::shared_ptr<const at1_geometry::WorldPlacementRoster> &roster,
                        const std::shared_ptr<const scene_source::Camera> &camera,std::uint64_t frame,
                        const scene_source::WorldActorPose &pose) {
    if (!scene_producer() || !roster || roster->empty() || !camera || !scene_source::valid(pose)) return false;
    observe_roster(*roster);
    return submit_component(0,QueuedActor{{world_stamp(),queue_world_camera(*camera),
        {camera,{},roster,roster->size(),frame,0},visual_time()},pose});
}

bool submit_world_batch(Cpu &,unsigned,at1_geometry::WorldModelBatch &&draws) {
    if(!scene_producer() || !draws.size() ||
       (draws.has_geometry() && (!scene_source::valid(draws.camera) || !scene_source::finite(draws.model))))return false;
    if(draws.reads_surface())queue::render().observe_scene();
    if(!draws.has_geometry())draws.animation.reset();
    auto camera=draws.has_geometry() ? queue_world_camera(draws.camera) : QueuedWorldCamera{};
    return submit_component(model_batch_marker,QueuedModelBatch{
        world_stamp(),std::move(camera),std::move(draws),visual_time()});
}

bool submit_world_retained(Cpu &,unsigned,const std::shared_ptr<const at1_geometry::WorldBatchLease> &lease,
                           const scene_source::Camera &camera,std::uint64_t frame) {
    if(!scene_producer() || !lease || !frame || !scene_source::valid(camera))return false;
    finish_field_placements();
    if(lease->reads_surface())queue::render().observe_scene();
    post_world_operand(retained_batch_marker,QueuedRetainedBatch{world_stamp(),lease,queue_world_camera(camera),camera,frame});
    return true;
}

bool submit_world_room(Cpu &,const std::shared_ptr<const at1_geometry::WorldRoomRoster> &roster,
                       const std::shared_ptr<const scene_source::Camera> &camera,unsigned first,
                       unsigned count,const scene_source::WorldRoomView &view) {
    if(!scene_producer() || !roster || !camera || first>roster->size() || !count ||
       count>roster->size()-first || !scene_source::finite(view.billboard))return false;
    finish_field_placements();
    RoomDraw draw{world_stamp(),camera,queue_world_camera(*camera),view};
    draw.view.member=first;
    if(count==1 && view.visibility==roster->room) {
        const auto slot=roster->room->placement(first).binding;
        post_world_operand(room_tile_marker,RoomTile{std::move(draw),roster->bindings.at(slot).value()});
    } else post_world_operand(room_range_marker,RoomRange{std::move(draw),roster,count});
    return true;
}

template<class T>
void submit_screen_operand(T &&value,bool replace_prefix,queue::Type type=queue::kScreenPrimitive) {
    const queue::Header message{type,0,0};
    if(auto *bank=writing_bank()) {
        retain_component(*bank,message,std::move(value));
        return;
    }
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
    queue::render().observe_scene(); // decoded movie rectangles are an ordered stream
    auto &ring=queue::render();
    const queue::Header message{queue::kScreenPrimitive,0,0};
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
    if(!scene_producer() || !valid_screen(source))return false;
    if(source.texture.surface || source.surface_lease || source.raster_band)queue::render().observe_scene();
    const auto &hud=source.hud;
    const bool inline_hud=!hud || (!source.paint && at1::hud_source::same_sprite(hud->first,hud->second));
    const bool inline_effect=!source.effect_geometry || (!hud && !source.linear_cell && !source.paint);
    if (inline_effect && inline_hud && !source.effect_alternative && !source.surface_lease &&
        !source.texture.surface && !source.canvas && !source.caption && !source.raster_band) {
        finish_field_placements();
        const auto stamp=world_stamp();
        QueuedPrimitive primitive{stamp,source};
        // These source proofs can resolve a device-owned guest RAM write.
        // Acquire the unpublished material only after all such observations.
        at1_widescreen::Patch::result_leaf_aperture(cpu,primitive.primitive);
        const auto phase=!source.effect_geometry && !hud && !source.linear_cell && !source.paint
            ? at1_fmv::movie_column(cpu,source) : at1_fmv::Column::none;
        auto *prefix=pending_material(stamp);
        if(prefix) {
            auto values=prefix->material.values;
            values.overlay(primitive.primitive.material);
            primitive.primitive.material=values;
        }
        if(phase!=at1_fmv::Column::none) {
            // The movie is presented in a classic viewport already. Do not
            // squeeze the decoded image into that viewport a second time.
            primitive.primitive.projection=screen_source::Projection::viewport;
            submit_movie_column(std::move(primitive),prefix!=nullptr,phase==at1_fmv::Column::last);
            return true;
        }
        const auto submit=[&]<class Work>(Work row) {
            if(source.effect_geometry)
                submit_screen_operand(EffectPrimitive<Work>{std::move(row),source.effect_geometry},prefix!=nullptr);
            else if(hud)
                submit_screen_operand(HudPrimitive<Work>{std::move(row),hud->first,hud->second.original,
                                      hud->second.actual,source.linear_cell},prefix!=nullptr);
            else if(source.linear_cell || source.paint)
                submit_screen_operand(SampledPrimitive<Work>{std::move(row),source},prefix!=nullptr);
            else submit_screen_operand(std::move(row),prefix!=nullptr);
        };
        if(auto packed=CompactScreenPrimitive::pack(primitive.primitive))submit(QueuedCompactPrimitive{stamp,std::move(*packed)});
        else submit(std::move(primitive));
        return true;
    }
    QueuedScreenDraw queued{world_stamp(),source,{}};
    if(queued.draw.canvas)queued.raster=capture_ui_raster(*queued.draw.canvas);
    return submit_screen_resource(queued,queued.draw.material);
}

struct PendingRectangleParts {
    std::uint64_t receipt{};
    unsigned remaining{};
};
PendingRectangleParts pending_rectangle_parts;
void finish_rectangle_parts() noexcept {
    if(!queue::producing())return;
    if(pending_rectangle_parts.receipt)
        queue::render().finish_deferred(pending_rectangle_parts.receipt);
    pending_rectangle_parts={};
}

bool plain_rectangle_part(const screen_source::Draw &source) {
    return source.context<2 && source.topology==scene_source::WorldTopology::rectangle &&
        source.count==2 && source.fixed_uv && source.textured && source.blend &&
        !source.smooth && !source.fog && !source.antialias && !source.material_only &&
        source.material.second_context==(source.context!=0) &&
        !source.material.fields && !source.material.writes_contexts() &&
        source.projection==screen_source::Projection::scene && !source.effect_geometry &&
        !source.effect_alternative && !source.surface_lease && !source.texture.surface &&
        !source.hud && !source.canvas && !source.caption && !source.raster_band &&
        !source.linear_cell && !source.paint;
}

bool submit_rectangle_part(Cpu &cpu,const screen_source::Draw &source,unsigned remaining) {
    // Live scene banks retain unchanged sprite rows across source turns. Leave
    // that independent reuse path intact. Only the exact ordered FIFO can
    // merge an unpublished run without changing published scene ownership.
    if(!scene_producer())return false;
    const auto single=[&] {
        finish_rectangle_parts();
        return submit_screen(cpu,source);
    };
    if(writing_bank() || !remaining || remaining>127 ||
       !plain_rectangle_part(source) || !valid_screen(source) ||
       at1_fmv::movie_column(cpu,source)!=at1_fmv::Column::none)
        return single();

    finish_field_placements();
    const auto stamp=world_stamp();
    auto &ring=queue::render();
    auto &pending=pending_rectangle_parts;
    if(remaining==1 && !ring.can_extend(pending.receipt))return single();
    // Aperture authentication can observe deferred guest RAM. That observer
    // may publish and consume our previous prefix. Resolve the entire row
    // before acquiring a mutable receipt, then check admission again.
    screen_source::Primitive projected=source;
    at1_widescreen::Patch::result_leaf_aperture(cpu,projected);
    const QueuedRectangleParts::Row row{{projected.vertices[0],projected.vertices[1]},projected.projection,
                                        projected.sample_u,projected.sample_v};
    if(ring.can_extend(pending.receipt) && pending.remaining==remaining+1) {
        auto &work=ring.deferred_operand<QueuedRectangleParts>(pending.receipt);
        if(work.stamp==stamp && work.texture==source.texture &&
           work.frame==source.frame && work.context==source.context) {
            work.rows.push_back(row);
            pending.remaining=remaining;
            if(remaining==1)finish_rectangle_parts();
            return true;
        }
    }
    // A source observer, another command or changed selection seals the prior
    // prefix. The following draw belongs to its own ordered marker.
    finish_rectangle_parts();
    if(remaining==1)return submit_screen(cpu,source);
    QueuedRectangleParts work;
    work.stamp=stamp;work.texture=source.texture;work.frame=source.frame;work.context=source.context;
    work.rows.reserve(remaining);
    work.rows.push_back(row);
    constexpr queue::Header message{queue::kWorldScene,0,0};
    std::uint64_t receipt{};
    if(const auto *prefix=pending_material(stamp)) {
        auto merged=prefix->material.values;
        merged.overlay(source.material);
        work.first_material=std::make_unique<scene_source::WorldMaterialValues>(merged);
        if(!ring.replace_deferred_operand(pending_material_receipt,message,std::move(work)))
            throw std::logic_error("unpublished rectangle material lost its ordered marker");
        receipt=std::exchange(pending_material_receipt,0);
    } else receipt=reserve_fifo_payload(message,std::move(work));
    pending={receipt,remaining};
    return true;
}

bool submit_screen_material(Cpu &,const scene_source::WorldMaterial &source) {
    if(!scene_producer())return false;
    // A binding holding an offscreen allocation keeps its ordered resource
    // lease. Image and palette identifiers alone are immutable values.
    if(source.surface_source || source.surface_lease) {
        queue::render().observe_scene();
        QueuedMaterial queued{world_stamp(),source};
        return submit_screen_resource(queued,queued.material.values);
    }
    const auto stamp=world_stamp();
    const bool binds=has_material_bindings(source);
    // The global setter is ordered work, but does not need its own marker
    // between placements already grouped under one unpublished run. Keep
    // its exact row position even if an observer closes the run before the
    // next placement. Bindings and more complex writes use their usual path.
    auto &pending=g_field_placements;
    const auto *bank=writing_bank();
    const bool same_owner=pending.layer ? bank && bank->receipt==pending.receipt : !bank;
    if(!binds && !source.values.writes_contexts() && pending.ring && same_owner &&
       pending.stamp==stamp && pending.ring->can_extend(pending.receipt)) {
        if(const auto small=SmallGlobals::pack_write(source.values)) {
            auto &run=*pending.run;
            if(!run.edits)run.edits=std::make_unique<FieldGlobalEdits>();
            if(run.edits->append(run.count,*small))return true;
        }
    }
    finish_field_placements();
    if(writing_bank())return submit_component(0,QueuedMaterial{stamp,source});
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
    if (!scene_producer() || !value) return false;
    return submit_world_work(uv_marker,value);
}

bool submit_source_image(Cpu &,unsigned,const at1_tim2_transfer::Upload &source) {
    if(!scene_producer() || !source.valid())return false;
    return submit_world_work(image_marker,ImageUploadWork{source});
}

bool submit_image_snapshot(Cpu &,unsigned,const at1_tim2_transfer::Upload &layout,OwnedRamSnapshot &&pixels) {
    if(!scene_producer())return false;
    return submit_world_work(image_marker,ImageUploadWork{layout,std::move(pixels)});
}

bool submit_movie_pixels(Cpu &,unsigned,at1_fmv::native::CompactPixels &&payload) {
    if(!scene_producer() || !payload.valid())return false;
    ImageUploadWork work{payload.layout,std::move(payload.words)};
    work.movie_width=payload.width;work.movie_height=payload.height;
    return submit_world_work(image_marker,std::move(work));
}

void retire_source_images(Cpu &,std::uint64_t object) {
    if(!gpu_on())return;
    if (!queue::producing())
        throw std::logic_error("native image retirement crossed its source owner");
    // Descriptor releases carry no pixels or job leases. Consecutive
    // releases occupy the payload of one ordinary FIFO message.
    static std::uint64_t receipt{};
    auto &ring=queue::render();
    if (ring.can_extend(receipt) && ring.deferred_operand<queue::ImageRetirements>(receipt).append(object)) return;
    ring.finish_deferred(receipt);
    finish_field_placements();
    receipt=reserve_fifo_payload({queue::kImageRetire,0,0},queue::ImageRetirements{{object},1});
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
    if(!scene_producer() || !image.valid())return false;
    return submit_world_work(band_marker,image);
}

bool submit_surface_image(Cpu &,const at1_backdrop_source::SurfaceImage &source) {
    if(!scene_producer() || !source.valid())return false;
    queue::render().observe_scene();
    return submit_world_work(backdrop_marker,source);
}

bool submit_screen_run(Cpu &,screen_source::TriangleRun run) {
    if(!scene_producer())return false;
    if(!valid_screen_run(run))return false;
    if(run.draw.texture.surface || run.draw.surface_lease)queue::render().observe_scene();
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

// Inspect the suffix only after acquiring its seal. The display marker may
// already be visible while EE is still appending layers to the same bank.
void select_scanout(queue::Header &header,std::uint64_t through) {
    auto &ring=queue::render();
    if((header.arg1!=display_marker && header.arg1!=layer_marker) ||
       !g_native_display_render || g_native_surface)return;
    ring.select_before_writer(header,through,[&](const queue::Ring::Picture &seal,std::uint64_t end) {
        const auto &picture=static_cast<const SealedPicture &>(seal).value;
        if(!picture.scanout || (seal.header.arg1&4u) || picture.hud.pointer || picture.hud.party.count ||
           !gpu::has_surface() || !gpu::can_defer_writer(picture.source,picture.next_scene_aspect))return false;
        if(header.arg1==display_marker) {
            // Complete display turn. The preceding writer owns the visible
            // color. No upload, retirement or other work may lie in between.
            auto &state=ring.front_operand<DisplayState>();
            auto *bank=static_cast<LiveBank *>(state.revision.get());
            if(!bank || bank->ordinal!=through || end!=ring.consumed_work()+2 ||
               state.turn.resources!=g_native_display_render->resources ||
               state.turn.present_color()!=g_native_display_render->draw_color() ||
               state.turn.present_color().value!=picture.scanout.native_color ||
               bank->acquire()!=queue::Ring::Revision::reading ||
               bank->receipt!=end || bank->layers.size()!=1)return false;
            const auto view=bank->layers.front().lock();
            if(!view || !view->independent())return false;
            state.deferred=true;
        } else {
            // Ordered work split the turn. Only its final layer is movable.
            auto &view=*ring.front_operand<LayerLease>();
            if(state_only || view.writer->ordinal!=through || end!=ring.consumed_work()+1 ||
               view.use!=SceneLayer::Use::fresh || !view.columns || !view.independent() ||
               picture.scanout.native_color!=g_native_display_render->present_color().value)return false;
            view.use=SceneLayer::Use::deferred;
        }
        return true;
    });
}

Delivery consume_preparation(unsigned marker,SourceDeadline deadline,std::uint64_t through) {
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
    case display_marker: {
        const auto &state=ring.front_operand<DisplayState>();
        const auto phase=state.revision ? state.revision->acquire() : queue::Ring::Revision::reading;
        if(phase==queue::Ring::Revision::retiring)return Delivery::partial;
        state_only=phase==queue::Ring::Revision::compact;
        if(state.deferred && state.revision->replaced_at.load(std::memory_order_relaxed)<=through) {
            state.revision->release_visuals();
            state_only=true;
        }
        if(state_only) {
            ++replaced_turns;
            // Do not interpolate a synthetic path across keys we did not sample.
            g_visual_owners.current({},0);
        }
        apply_native_display(state.turn);
        break;
    }
    case backdrop_marker: render_backdrop_surface(ring.front_operand<SurfaceUploadWork>()); break;
    case surface_marker: apply_native_surface(ring.front_operand<::at1::surface_resources::Turn>()); break;
    case band_marker: render_backdrop_band(ring.front_operand<::at1::display_resources::BandImage>()); break;
    default: throw std::logic_error("unknown world preparation marker");
    }
    return Delivery::delivered;
}

template<class T>
T &world_operand(SceneInput &input,Stamp) {return input.front_operand<T>();}
template<class T>
T &world_operand(queue::Ring &ring,Stamp stamp) {
    if(auto *plain=ring.template front_operand_if<T>())return *plain;
    const auto apply=[&](auto &joined) -> T & {
        if(!joined.applied && joined.draw.stamp.scene==stamp.scene) {
            if constexpr(std::is_same_v<decltype(joined.values),scene_source::WorldMaterialGlobals>) {
                apply_world_globals(joined.values);
                ++g_setup_generation;
            } else if constexpr(std::is_same_v<decltype(joined.values),SmallGlobals>) {
                apply_world_globals(joined.values.expand());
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
    if(auto *packed=ring.template front_operand_if<WithMaterial<T,SmallGlobals>>())return apply(*packed);
    if(auto *globals=ring.template front_operand_if<WithMaterial<T,scene_source::WorldMaterialGlobals>>())
        return apply(*globals);
    return apply(ring.template front_operand<WithMaterial<T,scene_source::WorldMaterialValues>>());
}

template<class Input>
Delivery draw_component(Input &ring,unsigned marker,SourceDeadline deadline) {
    const auto stamp=graphics_world_stamp();
    const auto deliver=[&](auto &item,auto visit) {
        if(!stamp || item.stamp.scene!=stamp.scene)return Delivery::stale;
        return visit(item,!state_only && item.stamp.layout==stamp.layout);
    };
    auto *trace=draw_trace::current;
    const auto placements=[&](auto &work,std::size_t count,bool roster,auto draw) {
        if(trace && !work.next) {
            if(roster){++trace->placement_rosters;trace->placement_roster_draws+=count;}
            else {++trace->field_placement_runs;trace->field_placement_run_draws+=count;}
        }
        return draw_members(count,work.next,deadline,draw);
    };
    if constexpr(std::is_same_v<Input,queue::Ring>) {
        if(auto *parts=ring.template front_operand_if<QueuedRectangleParts>())
            return deliver(*parts,[&](QueuedRectangleParts &item,bool raster) {
                auto draw=item.draw();
                const auto selection=draw.material;
                if(!item.next && item.first_material)draw.material=*item.first_material;
                return draw_members(item.rows.size(),item.next,deadline,[&](auto ordinal) {
                    const auto &row=item.rows[ordinal];
                    draw.vertices[0]=row.vertices[0];
                    draw.vertices[1]=row.vertices[1];
                    draw.projection=row.projection;
                    draw.sample_u=row.sample_u;draw.sample_v=row.sample_v;
                    // Admission excluded movie columns and only the scene
                    // and source-right-edge projections are possible.
                    apply_screen_material(draw);
                    if(raster)draw_screen_vertices(draw,std::span(draw.vertices).first(2));
                    if(!ordinal && item.first_material)draw.material=selection;
                });
            });
    }
    auto *actor=marker==0 ? ring.template front_operand_if<QueuedActor>() : nullptr;
    if(actor || marker==field_placements_marker) {
        auto &work=actor ? static_cast<QueuedFieldPlacements &>(*actor) : world_operand<QueuedFieldPlacements>(ring,stamp);
        return deliver(work,[&](QueuedFieldPlacements &item,bool raster) {
            auto &run=item.run;
            if(actor && !state_only && !item.next) {
                auto &state=item.camera.resolve(*run.camera);
                state=g_visual_owners.actor(*run.schedule->front(),state,actor->pose,*run.frame,actor->time,stamp.scene);
            } else if(run.owner && run.first->actor_local_revision && !state_only && !item.next) {
                // Material callbacks may split a body into several ordered
                // runs. All parts share the first observation of this pose.
                const auto &part=*run.first;
                auto &state=item.camera.resolve(*run.camera);
                state=g_visual_owners.actor(part,state,{part.anchor,part.billboard},*run.frame,item.time,stamp.scene,true);
            }
            const auto visual=raster ? item.camera.resolve(*run.camera) : nullptr;
            const auto before=[&](std::size_t ordinal) {
                if(run.edits)run.edits->apply_before(ordinal,[](const auto &globals) {
                    apply_world_globals(globals);++g_setup_generation;
                });
            };
            const auto result=placements(item,run.count,run.frame.has_value(),[&](auto i) {
                before(i);
                const auto &instance=run.schedule ? (*run.schedule)[i] : run.first;
                draw_field_placement(*instance,*run.camera,run.frame.value_or(run.camera->sample),raster,
                                     actor ? &actor->pose : nullptr,nullptr,visual);
            });
            // No next draw is required for a setter to take effect. On a
            // partial delivery, the exact next row owns its pending edits.
            if(result==Delivery::delivered)before(run.count);
            return result;
        });
    }
    if(marker==room_tile_marker)return deliver(world_operand<RoomTile>(ring,stamp),[&](RoomTile &tile,bool raster) {
        if(trace){++trace->placement_rosters;++trace->placement_roster_draws;}
        const auto &member=tile.view.visibility->placement(tile.view.member);
        const auto &camera=*tile.camera;
        draw_field_placement(at1_geometry::WorldRoomRoster::placement(member,tile.binding),camera,camera.sample,
                             raster,nullptr,&tile.view,raster ? tile.visual.resolve(camera) : nullptr);
        return Delivery::delivered;
    });
    if(marker==room_range_marker)return deliver(world_operand<RoomRange>(ring,stamp),[&](RoomRange &range,bool raster) {
        const auto &camera=*range.camera;
        const auto visual=raster ? range.visual.resolve(camera) : nullptr;
        return placements(range,range.count,true,[&](auto) {
            draw_field_placement((*range.roster)[range.view.member],camera,camera.sample,raster,nullptr,&range.view,visual);
            ++range.view.member;
        });
    });
    const auto batch=[&](auto &work,std::size_t count,auto draw) {
        if(trace && !work.next && (count>1 || marker==retained_batch_marker)) {
            ++trace->world_batches;trace->world_batch_draws+=count;
        }
        return draw_members(count,work.next,deadline,draw);
    };
    if(marker==model_batch_marker)return deliver(ring.template front_operand<QueuedModelBatch>(),[&](QueuedModelBatch &item,bool raster) {
        if(state_only) {
            // The authored spans carry every material write. The discarded
            // meshes need no expansion, joint resolution or pose publication.
            for(const auto &span:item.draws.spans())if(span.material)bind_world(item.draws.binding(span),false);
            return Delivery::delivered;
        }
        const auto visual=item.draws.has_geometry() ? item.camera.resolve(item.draws.camera) : nullptr;
        return batch(item,item.draws.size(),[&](auto i) {
            auto draw=item.draws[unsigned(i)];
            if(draw.material_only) {
                static const auto empty=std::make_shared<const scene_source::VisualWorldState>(
                    scene_source::VisualWorldState{{},{},{},std::make_shared<const visual_state::CameraCurve>(
                        scene_source::Camera{},scene_source::Camera{},true)});
                draw.placement_visual=empty;
            } else draw.placement_visual=visual;
            g_visual_owners.publish(draw,item.time,stamp.scene,&item.run);
            draw_world(std::move(draw),raster);
        });
    });
    if(marker==retained_batch_marker)return deliver(world_operand<QueuedRetainedBatch>(ring,stamp),[&](QueuedRetainedBatch &item,bool raster) {
        const auto visual=raster ? item.visual.resolve(item.camera) : nullptr;
        const auto &draws=item.batch->draws();
        return batch(item,draws.size(),[&](auto i) {
            // Retained rows are immutable. Fork just the row that will be
            // patched with this sample's camera and inherited bindings.
            if(raster)draw_retained_world(*item.batch,i,item.camera,item.frame,visual);
            else bind_world(*draws[i],false);
        });
    });
    if(auto *world=ring.template front_operand_if<WorldDrawSubmission>())return deliver(*world,[&](WorldDrawSubmission &item,bool raster) {
        if(state_only)bind_world(item.draw,false);
        else {
            g_visual_owners.publish(item.draw,item.time,stamp.scene);
            draw_world(std::move(item.draw),raster);
        }
        return Delivery::delivered;
    });
    if(auto *screen=ring.template front_operand_if<QueuedScreenDraw>())return deliver(*screen,[&](QueuedScreenDraw &item,bool raster) {
        if(raster && item.draw.canvas)restore_ui_raster(*item.draw.canvas,item.raster);
        draw_screen(item.draw,raster);
        return Delivery::delivered;
    });
    if(auto *run=ring.template front_operand_if<QueuedScreenRun>())return deliver(*run,[&](QueuedScreenRun &item,bool raster) {
        return consume_screen_run(item.run,item.next,deadline,raster);
    });
    if(auto *setter=ring.template front_operand_if<QueuedMaterial>())return deliver(*setter,[](QueuedMaterial &item,bool) {
        apply_world_material(item.material);
        return Delivery::delivered;
    });
    throw std::logic_error("missing owned world scene operand");
}

template<class Input>
void draw_primitive(Input &ring,const queue::Header &header,std::uint64_t sequence) {
    if (header.arg0) throw std::logic_error("invalid native screen primitive marker");
    const auto stamp=graphics_world_stamp();
    if(const auto *setter=ring.template front_operand_if<QueuedMaterial>()) {
        if(setter->stamp.scene==stamp.scene)apply_world_material(setter->material);
        return;
    }
    screen_source::Draw draw;
    Stamp work_stamp;
    const auto assign=[&](const auto &work) {
        work_stamp=work.stamp;
        if constexpr(std::is_same_v<std::decay_t<decltype(work.primitive)>,CompactScreenPrimitive>)
            static_cast<screen_source::Primitive &>(draw)=work.primitive.expand();
        else static_cast<screen_source::Primitive &>(draw)=work.primitive;
    };
    const auto receive=[&]<class Work>() {
        if(const auto *hud=ring.template front_operand_if<HudPrimitive<Work>>()) {
            draw.hud=hud->endpoints();draw.linear_cell=hud->linear_cell;assign(*hud);return true;
        }
        if(const auto *sampled=ring.template front_operand_if<SampledPrimitive<Work>>()) {
            static_cast<screen_source::SamplingOverrides &>(draw)=sampled->sampling;assign(*sampled);return true;
        }
        if(auto *effect=ring.template front_operand_if<EffectPrimitive<Work>>()) {
            draw.effect_geometry=std::move(effect->geometry);assign(*effect);return true;
        }
        if(const auto *plain=ring.template front_operand_if<Work>()) {assign(*plain);return true;}
        return false;
    };
    if(!receive.template operator()<QueuedCompactPrimitive>() && !receive.template operator()<QueuedPrimitive>())
        throw std::logic_error("missing ordered screen primitive");
    if (work_stamp.scene==stamp.scene) {
        at1_fmv::sample_enlarged_frame(draw);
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
        if constexpr(std::is_same_v<Input,SceneInput>) {
            if(!sequence)previous={};
        }
        // Atlas cells and replacement images override sampler state for this
        // draw. Rebuild the GPU setup on both sides of such an override.
        const bool plain=!draw.paint && !draw.linear_cell && !draw.hud && draw.material.empty();
        if (!plain || previous.next!=sequence || previous.generation!=g_setup_generation ||
            previous.context!=draw.context || previous.textured!=draw.textured ||
            previous.texture!=draw.texture || previous.stamp!=work_stamp)
            apply_screen_material(draw);
        if (!state_only && stamp.layout==work_stamp.layout && !draw.material_only)
            draw_screen_vertices(draw,std::span(draw.vertices).first(draw.count));
        previous={sequence+1,g_setup_generation,draw.context,draw.textured,draw.texture,
                  plain ? work_stamp : authored_scene::transport::Stamp{}};
    }
}

Delivery draw_layer(SceneLayer &view,SourceDeadline deadline) {
    if(view.stamp.scene!=graphics_world_epoch())return Delivery::stale;
    if(!view.columns) {
        if(view.changes.edits.empty())return Delivery::delivered;
        return draw_members(view.changes.edits.size(),view.next,deadline,[&](auto n){view.changes.apply(n);});
    }
    const auto order=view.columns->order.rows();
    // Invalidate the plain-sprite shortcut outside this local drawing order.
    if(!view.next)++g_setup_generation;
    do {
        const auto &row=order[view.next];
        SceneInput input{*view.columns,row};
        if(row.header.type==queue::kNativeUi) {
            if(row.header.arg1)consume_numbers(input.front_operand<QueuedNumbers>());
            else consume_canvas(input.front_operand<QueuedUi>());
        } else if(row.header.type==queue::kScreenPrimitive)
            draw_primitive(input,row.header,view.next);
        else {
            const auto result=draw_component(input,row.header.arg1,deadline);
            if(result==Delivery::partial || result==Delivery::waiting)return result;
        }
        ++view.next;
    } while(view.next<order.size() && std::chrono::steady_clock::now()<deadline);
    if(view.next<order.size())return Delivery::partial;
    ++g_setup_generation;
    return Delivery::delivered;
}
void consume_screen_primitive(const queue::Header &header) {
    auto &ring=queue::render();
    draw_primitive(ring,header,ring.front_sequence());
}
Delivery consume_world_geometry(const queue::Header &header,SourceDeadline deadline,std::uint64_t through) {
    if(header.arg0)throw std::logic_error("invalid world marker");
    auto &ring=queue::render();
    const auto marker=header.arg1;
    if(marker==layer_marker) {
        auto &view=*ring.front_operand<LayerLease>();
        using Use=SceneLayer::Use;
        // A later pin can skip a writer that was protected by the earlier
        // selection. Never discard work on an exact drain or halfway through
        // a model batch, even when the row cursor is still zero.
        if(view.use==Use::deferred && view.writer->replaced_at.load(std::memory_order_relaxed)<=through) {
            view.strip();
            g_visual_owners.current({},0);
        }
        view.use=Use::drawing;
        return draw_layer(view,deadline);
    }
    if(marker && marker<room_tile_marker)return consume_preparation(marker,deadline,through);
    return draw_component(ring,marker,deadline);
}
void retire_world_geometry(std::uint32_t begin,unsigned bytes) {
    if (!bytes || !gpu_on()) return;
    if(!queue::producing())throw std::logic_error("world retirement crossed its source owner");
    finish_field_placements();
    g_field_schedules.retire(begin,bytes);
    post_fifo_payload({queue::kWorldRetire,begin,bytes},visual_time());
}

bool queue_display(const ::at1::display_resources::Turn &turn) {
    if(!queue::producing())return false;
    auto &ring=queue::render();
    auto revision=ring.live_scene() && turn.clear.enabled && !turn.initializing ? std::make_shared<LiveBank>() : nullptr;
    if(revision)scene_pool()->begin(turn.resources->lifetime);
    ring.write_scene(turn.resources->lifetime,turn.draw_bank,revision);
    return submit_world_work(display_marker,DisplayState{turn,std::move(revision)});
}
bool queue_surface(const ::at1::surface_resources::Turn &turn) {
    if(!queue::producing())return false;
    queue::render().observe_scene();
    return submit_world_work(surface_marker,turn);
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
    static const screen_source::RectangleParts rectangle_parts{submit_rectangle_part,finish_rectangle_parts};
    screen_source::rectangle_parts.store(&rectangle_parts,std::memory_order_release);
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

unsigned consume_world_retire() {
    WorldRetirements batch;
    const auto count=queue::render().visit_front_run<scene_source::VisualTime>(queue::kWorldRetire,
        [&](const queue::Header &h,scene_source::VisualTime time) {
            return batch.append(h.arg0,h.arg1,time);
        });
    assert(count);
    const WorldRetirementLookup lookup(batch);
    g_visual_owners.retire(lookup);
    gpu::retire_world_geometry(lookup);
    return count;
}

void consume_authored_scene(const queue::Header &h) {
    auto &slot=queue::render().front_operand<authored_scene::Marker>();
    const auto stamp=!h.arg0 ? authored_scene::source_stamp(g_render_frame) : authored_scene::transport::Stamp{};
    const auto &request=*slot.request;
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
    return publish(queue::render(),stamp,std::move(group),target,
        +[](const Receipt &receipt,bool complete) {
            // Only the EE owns these entries until flush. A suspend, earlier
            // publication, outside draw or target switch keeps the source order.
            auto &ring=queue::render();
            const auto &request=static_cast<const Request &>(receipt);
            if(!ring.unpublished(request.held))return;
            unsigned display_contexts=0;
            std::array<bool,2> on_display{true,true};
            const auto belongs=[&](const queue::Header &h,const queue::Ring::Operand &operand) {
                if(h.arg0)return false;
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
