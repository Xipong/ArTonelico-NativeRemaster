#define PS2_GPU 1
#include "at1_geometry.hpp"
#include "at1_scene_source.hpp"
#include "at1_room_visibility.hpp"
#include "at1_screen_source.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_backdrop_source.hpp"
#include "at1_display_resources.hpp"
#include "at1_surface_resources.hpp"
#include "at1_native_capture.hpp"
#include "authored_scene.hpp"
#include "renderer.hpp"
#include "presentation.hpp"
#include "ps2/at1_draw_trace.hpp"
#include "ps2/at1_tail_trace.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <variant>

namespace ps2 {
namespace renderer {
State g_state{};
namespace {
namespace bus = queue;
namespace display = ::at1::display_resources;
std::uint64_t last_draw_seal{};

enum class Operation { prepare, uv, material, draw, retire, present, image, palette, image_retire, display, pure_image, pure_palette, pure_image_retire, capture, surface };
struct Observation {
    Operation operation;
    unsigned id;
    bool raster = false;
    bool operator==(const Observation &) const = default;
};
std::optional<Observation> observed;
struct Placement {
    std::uint64_t instance,camera;
    std::uint32_t tint=0x80808080u;
    std::uint64_t frame=camera;
    bool raster=true;
    bool operator==(const Placement &) const = default;
};
std::vector<Placement> observed_placements;
std::vector<std::uint32_t> observed_room_tints;
std::vector<std::uint64_t> room_texture_binds;
std::vector<Observation> *world_batch_draws{};
struct RetainedObservation {
    unsigned id,material;
    std::uint64_t camera,frame;
    bool raster,material_only;
    bool operator==(const RetainedObservation &) const = default;
};
std::vector<RetainedObservation> retained_draws;
std::vector<unsigned> prepared_mesh_batch;
unsigned material_id;
std::array<unsigned, 2> resident_images{}, resident_pure_images{};
bool require_images{}, require_pure_images{};
std::atomic<unsigned> source_stalls{};
std::array<display::DisplayResources,2> display_resources;
std::optional<display::Turn> display_control;
unsigned display_control_updates{};
display::DisplayResources capture_resources;
unsigned capture_mode{},capture_first{},capture_count{},capture_bank{};
std::uint64_t surface_target{};
std::vector<std::uint8_t> surface_pixels;
constexpr scene_source::ImageSource image_source{0xadeae0+320*7,0,0};
constexpr scene_source::ImageSource material_image_source{0xadeae0+320*9,0,0};
constexpr scene_source::ImageSource pure_image_source{at1_tim2_transfer::kNativeSourceBit|0x10001u,0,0};
constexpr scene_source::ImageSource pure_material_source{at1_tim2_transfer::kNativeSourceBit|0x10002u,0,0};
constexpr std::array<scene_source::ImageSource,6> mip_sources{{
    {at1_tim2_transfer::kNativeSourceBit|0x20001u,0,0},
    {at1_tim2_transfer::kNativeSourceBit|0x20002u,0,0},
    {at1_tim2_transfer::kNativeSourceBit|0x20003u,0,0},
    {at1_tim2_transfer::kNativeSourceBit|0x20004u,0,0},
    {at1_tim2_transfer::kNativeSourceBit|0x20005u,0,0},
    {at1_tim2_transfer::kNativeSourceBit|0x20006u,0,0},
}};
constexpr scene_source::PaletteSource palette_source{{image_source.object,1,3},16,16,2,4,
    scene_source::PaletteSource::Order::index4};
constexpr scene_source::PaletteSource material_palette_source{{material_image_source.object,1,5},0,256,1,0,
    scene_source::PaletteSource::Order::index8};
std::uint64_t texture_address(unsigned id) { return 0x2005800621310000ull | ((id*17u)&0x3fffu); }
void record(Operation operation, unsigned id, bool raster = false) {
    assert(!observed);
    observed = Observation{operation, id, raster};
}
bool gpu_on() { return true; }
// The producer asks for a diagnostic frame only when it must wait for a
// lease. Observe that boundary so the test releases its consumer after the
// real publication path has exhausted credits, without timing a thread.
[[maybe_unused]] std::uint64_t frame_count() { ++source_stalls; return 1; }

std::array<std::uint8_t, 32> image_pixels(unsigned id) {
    std::array<std::uint8_t, 32> pixels;
    for(unsigned i=0;i<pixels.size();++i) pixels[i]=(id*17u+i*31u)&255u;
    std::memcpy(pixels.data(), &id, sizeof id);
    return pixels;
}

namespace gpu {
std::optional<scene_source::RoomViewport> room_viewport(const Context &context) {
    if(!context.native_width || !context.native_height)return {};
    return scene_source::RoomViewport{context.native_width,context.native_height,1.f};
}
display::CapturedTiles capture_span(const display::CaptureSpan &source) {
    assert(source.valid() && source.resources->object==capture_resources.object &&
        source.resources->epoch==capture_resources.epoch && source.resources->lifetime==capture_resources.lifetime &&
        source.resources->colors==capture_resources.colors && source.resources->depth==capture_resources.depth &&
        source.color==capture_resources.colors[capture_bank] &&
        source.first_tile==capture_first && source.count==capture_count);
    std::vector<std::uint8_t> output(source.count*::at1::backdrop::tile_bytes);
    if(capture_mode==1 || capture_mode==2) {
        std::fill_n(output.begin(),17,0xef); // a backend may fail after a partial staging write
        if(capture_mode==1)return {};
        throw std::runtime_error("capture device failed");
    }
    for(unsigned i=0;i<output.size();++i)output[i]=(capture_first*13u+capture_count*17u+i*31u)&255u;
    record(Operation::capture,capture_first);
    return {std::move(output),{}};
}
void publish_image(const at1_tim2_transfer::Upload &source) {
    assert(source.valid() && source.width==4 && source.height==2 && source.format==0);
    const bool direct=source.source.object==pure_image_source.object;
    assert((direct || source.source.object==image_source.object) && source.source.part<=1);
    const auto part=source.source.part;
    unsigned id;
    std::memcpy(&id, source.pixels.data(), sizeof id);
    const auto expected=image_pixels(id);
    assert(source.pixels.size()==expected.size() &&
           std::equal(source.pixels.begin(), source.pixels.end(), expected.begin()));
    assert(source.source.bank==(part ? id%7u : 0u));
    (direct ? resident_pure_images : resident_images)[part]=id;
    record(direct ? (part ? Operation::pure_palette : Operation::pure_image) :
        (part ? Operation::palette : Operation::image), id);
}
void upload_surface_rgb24(std::uint64_t target,unsigned width,unsigned height,
                          std::span<const std::uint8_t> pixels,bool,display::RasterLease raster) {
    assert(target==surface_target && width==640 && height==448);
    assert(!raster && std::ranges::equal(pixels,surface_pixels));
    record(Operation::surface,1);
}
void retire_images(std::uint64_t object) {
    assert(!object || object==image_source.object || object==pure_image_source.object);
    if(object==pure_image_source.object)resident_pure_images={};
    else resident_images={};
    record(object==pure_image_source.object ? Operation::pure_image_retire : Operation::image_retire, unsigned(object));
}
void prepare_world_geometry(const scene_source::WorldMeshResource &source) {
    assert(source.geometry && source.geometry->revision == source.resource);
    record(Operation::prepare, source.resource);
}
void prepare_world_geometry_batch(std::span<const scene_source::WorldMeshResource> sources) {
    for (const auto &source:sources) {
        assert(source.geometry && source.geometry->revision==source.resource);
        prepared_mesh_batch.push_back(unsigned(source.resource));
    }
}
void prepare_world_uv(const std::shared_ptr<scene_source::WorldUvValue> &value) {
    assert(value->source && value->source->frame == value->frame);
    record(Operation::uv, value->frame);
}
void retire_world_geometry(std::uint32_t begin, unsigned bytes) {
    assert(bytes == 1);
    record(Operation::retire, begin);
}
} // namespace gpu

void draw_world(const scene_source::WorldDraw &source,bool raster,const scene_source::Camera *camera,
                std::optional<std::uint64_t> frame) {
    if(camera) {
        assert(frame);
        if(source.material)material_id=source.material->values.fog_color_value;
        retained_draws.push_back({unsigned(source.instance),material_id,camera->sample,*frame,raster,source.material_only});
        return;
    }
    if (world_batch_draws) {
        assert(source.geometry && source.geometry->revision==7);
        world_batch_draws->push_back({Operation::draw,unsigned(source.instance),raster});
        return;
    }
    assert(source.geometry && source.geometry->revision == source.instance);
    assert(source.material && source.material->revision == source.instance);
    assert(material_id == source.instance);
    const bool pure=source.image_source==pure_image_source;
    assert(source.image_source == (pure ? pure_image_source : image_source));
    assert(source.material->image_source == (pure ? pure_material_source : material_image_source));
    auto expected_palette=palette_source,expected_material_palette=material_palette_source;
    if(pure) {
        expected_palette.image.object=pure_image_source.object;
        expected_material_palette.image.object=pure_material_source.object;
    }
    assert(source.palette_source == expected_palette);
    assert(source.material->palette_source == expected_material_palette);
    assert(source.mip_sources == mip_sources && source.material->mip_sources == mip_sources);
    assert(source.tex0 == texture_address(source.instance));
    assert(source.source.camera.sample == source.instance && source.frame == source.instance);
    if(require_images) assert(resident_images[0]==source.instance && resident_images[1]==source.instance);
    if(require_pure_images) assert(pure && resident_pure_images[0]==source.instance && resident_pure_images[1]==source.instance);
    record(Operation::draw, source.instance, raster);
}

void bind_field_placement_texture(const scene_source::WorldDraw &instance,bool load_palette) {
    assert(!load_palette);
    room_texture_binds.push_back(instance.instance);
}

void draw_field_placement(const scene_source::WorldDraw &instance,const scene_source::Camera &camera,
                          std::uint64_t frame,bool raster,const scene_source::WorldActorPose *actor,
                          const scene_source::WorldRoomView *room) {
    auto sampled=instance;
    if (actor) scene_source::apply_actor_pose(sampled,*actor);
    if (room) observed_room_tints.push_back(room->rgba);
    if (!sampled.geometry) {
        observed_placements.push_back({sampled.instance,camera.sample,sampled.tint,frame,raster});
        return;
    }
    sampled.frame=frame;
    sampled.source.camera=camera;
    draw_world(sampled,raster,nullptr,{});
}

void draw_screen(const screen_source::Draw &,bool) {std::abort();}

void apply_native_surface(const ::at1::surface_resources::Turn &) {std::abort();}
void apply_native_display(const display::Turn &turn) {
    assert(turn.resources && turn.serial>=1 && turn.serial<=6);
    const unsigned ordinal=unsigned(turn.serial)-1;
    const auto &expected=display_resources[ordinal>=4];
    const auto &resources=*turn.resources;
    assert(resources.object==expected.object && resources.epoch==expected.epoch &&
           resources.lifetime==expected.lifetime && resources.colors==expected.colors &&
           resources.depth==expected.depth && resources.spec==expected.spec && resources.scanout==expected.scanout);
    const auto counter=ordinal<4 ? ordinal : ordinal-4;
    assert(turn.source_counter==counter);
    assert(turn.draw_bank==(counter&1u) && turn.present_bank==(turn.draw_bank^1u));
    assert((turn.viewport==display::Viewport{0,0,640,448}));
    assert(turn.initializing==(counter<2));
    assert(turn.clear.enabled==(counter!=3) && turn.clear.rgba==0x80123400u+std::min(counter,2u) &&
           turn.clear.depth==0);
    record(Operation::display,ordinal);
}

void update_native_display_control(const display::Turn &turn) {
    display_control=turn;
    ++display_control_updates;
}

void retire_image_binding(std::uint64_t object) {gpu::retire_images(object);}

void apply_world_material(const scene_source::WorldMaterial &tail) {
    assert(tail.values.fields == scene_source::WorldMaterialValues::fog_color);
    assert(tail.image_source == material_image_source);
    assert(tail.palette_source == material_palette_source);
    material_id = tail.values.fog_color_value;
    record(Operation::material, material_id);
}

/* WORLD_OWNER */

void consume(Operation operation, unsigned id, bool raster = false, bool stale = false) {
    bus::role() = bus::Role::Render;
    auto &render = bus::render();
    bus::Header h;
    const std::uint8_t *payload;
    while (!render.peek(h, payload)) render.wait_for_work(10);
    switch (h.type) {
    /* GS_WORLD */
    case bus::kPresent:
        record(Operation::present, h.arg0);
        break;
    default:
        assert(false);
    }
    if (stale) assert(!observed);
    else assert((observed == Observation{operation, id, raster}));
    observed.reset();
    render.pop(h);
}

struct Leases {
    std::weak_ptr<const scene_source::WorldGeometry> mesh;
    std::weak_ptr<const scene_source::WorldMaterial> material;
    std::weak_ptr<scene_source::WorldUvValue> uv;
};

Leases publish(unsigned id, bool pure=false) {
    bus::role() = bus::Role::Emulation;
    auto mesh = std::make_shared<scene_source::WorldGeometry>();
    mesh->revision = id;
    mesh->count = 1;
    auto uv = std::make_shared<scene_source::WorldUvValue>();
    uv->frame = id;
    auto expression = std::make_shared<scene_source::WorldUvExpression>();
    expression->frame = id;
    uv->source = std::move(expression);
    auto material = std::make_shared<scene_source::WorldMaterial>();
    material->revision = id;
    material->image_source = pure ? pure_material_source : material_image_source;
    material->palette_source = material_palette_source;
    if(pure)material->palette_source.image.object=pure_material_source.object;
    material->mip_sources = mip_sources;

    scene_source::WorldDraw draw;
    draw.resource = draw.instance = draw.lifetime = id;
    draw.geometry = mesh;
    draw.material = material;
    draw.image_source = pure ? pure_image_source : image_source;
    draw.palette_source = palette_source;
    if(pure)draw.palette_source.image.object=pure_image_source.object;
    draw.mip_sources = mip_sources;
    draw.tex0 = texture_address(id);
    draw.source.version = scene_source::qmap_version;
    draw.source.kind = scene_source::qmap_quad;
    draw.source.camera.identity = draw.source.camera.generation = draw.source.camera.sample = 1;
    draw.source.camera.sample = id;
    draw.frame = id;

    Cpu cpu;
    assert(prepare_world_geometry({id, id, mesh}));
    assert(prepare_world_uv(cpu, 0, uv));
    scene_source::WorldMaterial tail;
    tail.values.fields=scene_source::WorldMaterialValues::fog_color;tail.values.fog_color_value=id;
    tail.image_source=material_image_source;
    tail.palette_source=material_palette_source;
    assert(submit_world_material(cpu, 0, tail));
    tail.image_source={};tail.palette_source={};
    if (id&1u) {
        assert(submit_world_geometry(cpu, 0, draw));
    } else {
        const auto camera=draw.source.camera;
        draw.frame=draw.source.camera.sample=1;
        auto instance=std::make_shared<const scene_source::WorldDraw>(draw);
        auto sample=std::make_shared<const scene_source::Camera>(camera);
        assert(submit_world_placement(cpu,0,instance,sample,false));
    }
    // The queued source survives reuse of the producer's draw, camera and
    // GS address. The immutable material carries its own source owner too.
    draw.image_source = {};
    draw.palette_source = {};
    draw.mip_sources = {};
    draw.tex0 = 0;
    draw.source.camera.sample = 0;
    retire_world_geometry(id, 1);
    return {mesh, material, uv};
}

void expect_group(unsigned id, const Leases &leases, bool raster = true, bool stale = false) {
    assert(!leases.mesh.expired() && !leases.material.expired() && !leases.uv.expired());
    consume(Operation::prepare, id);
    assert(!leases.mesh.expired());
    consume(Operation::uv, id);
    assert(leases.uv.expired());
    consume(Operation::material, id, false, stale);
    consume(Operation::draw, id, raster, stale);
    assert(leases.mesh.expired() && leases.material.expired());
    consume(Operation::retire, id);
}

void backlog() {
    // Before the renderer can consume anything, queue 192 draws, 192 materials and 384
    // resource/UV preparations on the same ordered bus.
    constexpr unsigned count = 192;
    std::array<Leases, count> leases;
    for (unsigned i = 1; i <= count; ++i) {
        leases[i - 1] = publish(i);
        if (i == count / 2) bus::post_boundary(bus::kPresent, i, 0, nullptr, 0);
    }
    for (unsigned i = 1; i <= count; ++i) {
        expect_group(i, leases[i - 1]);
        if (i == count / 2) consume(Operation::present, i);
    }
    assert(bus::render().empty());
}

void consume_placements(std::span<const Placement> expected) {
    bus::role()=bus::Role::Render;
    auto &ring=bus::render();
    bus::Header header{};
    const std::uint8_t *payload{};
    assert(ring.peek(header,payload) && header.type==bus::kWorldScene);
    consume_world_geometry(header,payload);
    ring.pop(header);
    assert(std::ranges::equal(observed_placements,expected));
    observed_placements.clear();
}

void consecutive_placements() {
    bus::role()=bus::Role::Emulation;
    auto first_camera=std::make_shared<scene_source::Camera>();
    first_camera->identity=1;first_camera->generation=1;first_camera->sample=8;
    auto second_camera=std::make_shared<scene_source::Camera>(*first_camera);
    second_camera->sample=9;
    auto first=std::make_shared<scene_source::WorldDraw>();first->instance=4;first->resource=0x10000;
    auto second=std::make_shared<scene_source::WorldDraw>();second->instance=5;second->resource=0x20000;
    auto third=std::make_shared<scene_source::WorldDraw>();third->instance=6;third->resource=0x30000;
    auto edited=std::make_shared<scene_source::WorldDraw>(*second);edited->tint=0xfeedface;
    Cpu cpu{};
    assert(submit_world_placement(cpu,0,first,first_camera,true));
    assert(submit_world_placement(cpu,0,second,first_camera,true));
    assert(submit_world_placement(cpu,0,third,first_camera,true));
    bus::post(bus::kPresent,77,0,nullptr,0);
    assert(submit_world_placement(cpu,0,first,second_camera,true));
    assert(submit_world_placement(cpu,0,second,second_camera,true));
    // A flush freezes this prefix before the rest of the cached list can run.
    bus::render().flush();
    assert(submit_world_placement(cpu,0,first,second_camera,true));
    assert(submit_world_placement(cpu,0,edited,second_camera,true));
    assert(submit_world_placement(cpu,0,first,second_camera,true));
    finish_field_placements();
    retire_world_geometry(third->resource,1);
    first.reset();second.reset();third.reset();edited.reset();first_camera.reset();second_camera.reset();
    consume_placements(std::array{Placement{4,8},Placement{5,8},Placement{6,8}});
    consume(Operation::present,77);
    consume_placements(std::array{Placement{4,9},Placement{5,9}});
    consume_placements(std::array{Placement{4,9},Placement{5,9,0xfeedface},Placement{4,9}});
    consume(Operation::retire,0x30000);
    assert(bus::render().empty());
}

void ordered_battle_parts() {
    bus::role()=bus::Role::Emulation;
    auto camera=std::make_shared<scene_source::Camera>();
    camera->identity=1;camera->generation=1;camera->sample=8;
    auto first=std::make_shared<scene_source::WorldDraw>();first->instance=4;
    auto second=std::make_shared<scene_source::WorldDraw>();second->instance=5;
    auto third=std::make_shared<scene_source::WorldDraw>();third->instance=6;
    auto other=std::make_shared<scene_source::WorldDraw>();other->instance=7;
    Cpu cpu{};
    assert(submit_world_ordered_part(cpu,1,first,camera,23));
    assert(submit_world_ordered_part(cpu,1,second,camera,23));
    scene_source::WorldMaterial tail;
    tail.values.fields=scene_source::WorldMaterialValues::fog_color;tail.values.fog_color_value=27;
    tail.image_source=material_image_source;tail.palette_source=material_palette_source;
    assert(submit_world_material(cpu,0,tail));
    assert(submit_world_ordered_part(cpu,1,third,camera,23));
    assert(submit_world_ordered_part(cpu,2,other,camera,23));
    assert(submit_world_ordered_part(cpu,2,other,camera,24));
    finish_field_placements();
    first.reset();second.reset();third.reset();other.reset();camera.reset();
    consume_placements(std::array{Placement{4,8,0x80808080,23},Placement{5,8,0x80808080,23}});
    consume(Operation::material,27);
    consume_placements(std::array{Placement{6,8,0x80808080,23}});
    consume_placements(std::array{Placement{7,8,0x80808080,23}});
    consume_placements(std::array{Placement{7,8,0x80808080,24}});
    assert(bus::render().empty());
}

void owned_world_batches() {
    auto mesh=std::make_shared<scene_source::WorldGeometry>();
    mesh->revision=7;mesh->count=1;
    auto camera=std::make_shared<scene_source::Camera>();
    camera->identity=1;camera->generation=1;camera->sample=8;
    const auto source=[&](unsigned id) {
        scene_source::WorldDraw draw;
        draw.resource=draw.lifetime=1;draw.instance=id;draw.geometry=mesh;
        draw.source.version=scene_source::qmap_version;draw.source.kind=scene_source::qmap_quad;
        draw.source.camera=*camera;
        return draw;
    };
    auto &ring=bus::render();
    bus::role()=bus::Role::Emulation;
    Cpu cpu{};
    std::vector invalid{source(1),scene_source::WorldDraw{}};
    assert(!submit_world_batch(cpu,0,std::move(invalid)) && ring.empty());
    assert(submit_world_batch(cpu,0,{source(1),source(3),source(2)}));
    bus::post(bus::kPresent,51,0,nullptr,0);
    auto first=std::make_shared<scene_source::WorldDraw>();first->instance=4;
    auto second=std::make_shared<scene_source::WorldDraw>();second->instance=6;
    auto edited=std::make_shared<scene_source::WorldDraw>(*second);edited->tint=0xfeedface;
    edited->actor_opacity=64;
    auto roster=std::make_shared<const at1_geometry::WorldPlacementRoster>(
        at1_geometry::WorldPlacementRoster{first,second});
    const std::weak_ptr<const at1_geometry::WorldPlacementRoster> original=roster;
    assert(submit_world_placement_batch(cpu,0,roster,camera,0));
    assert(submit_world_placement_batch(cpu,0,roster,camera,100));
    roster=std::make_shared<const at1_geometry::WorldPlacementRoster>(
        at1_geometry::WorldPlacementRoster{first,edited});
    assert(submit_world_placement_batch(cpu,0,roster,camera,101));
    const scene_source::WorldActorPose pose{{0,0,0,1},{},0x40ccbbaa};
    assert(submit_world_actor(cpu,0,roster,camera,102,pose));
    ++authored_scene::layout;

    const auto consume_batch=[&] {
        bus::role()=bus::Role::Render;
        bus::Header header{};
        const std::uint8_t *payload{};
        assert(ring.peek(header,payload) && header.type==bus::kWorldScene);
        consume_world_geometry(header,payload);
        ring.pop(header);
    };
    std::vector<Observation> draws;
    world_batch_draws=&draws;
    consume_batch();
    world_batch_draws=nullptr;
    assert((draws==std::vector{Observation{Operation::draw,1},Observation{Operation::draw,3},
                               Observation{Operation::draw,2}}));
    consume(Operation::present,51);
    consume_batch();
    assert(!original.expired());
    consume_batch();
    assert(original.expired());
    consume_batch();
    consume_batch();
    assert((observed_placements==std::vector{
        Placement{4,8,0x80808080,0,false},Placement{6,8,0x80808080,0,false},
        Placement{4,8,0x80808080,100,false},Placement{6,8,0x80808080,100,false},
        Placement{4,8,0x80808080,101,false},Placement{6,8,0xfeedface,101,false},
        Placement{4,8,0x40ccbbaa,102,false},Placement{6,8,0x20ccbbaa,102,false}}));
    observed_placements.clear();
    assert(ring.empty());
}

void owned_room_batches() {
    using Roster=at1_geometry::WorldRoomRoster;
    auto group=std::make_shared<Roster::Group>(3);
    for(unsigned i=0;i<group->size();++i)(*group)[i].instance=41+i;
    auto roster=std::make_shared<Roster>();
    roster->order=std::make_shared<const Roster::Order>(Roster::Order{{0,2},{0,0},{0,1}});
    roster->bindings={group};
    group.reset();
    auto camera=std::make_shared<scene_source::Camera>();
    camera->identity=1;camera->generation=1;camera->sample=70;
    scene_source::WorldRoomView view;
    view.billboard={{{1,0,0,0},{0,1,0,0},{0,0,1,0}}};
    view.rgba=0x10203040u;
    const std::weak_ptr<const Roster> roster_lifetime=roster;
    const std::weak_ptr<const scene_source::Camera> camera_lifetime=camera;
    bus::role()=bus::Role::Emulation;
    auto &ring=bus::render();
    Cpu cpu{};
    assert(!submit_world_room(cpu,roster,camera,0,0,view));
    assert(!submit_world_room(cpu,roster,camera,2,2,view));
    assert(!submit_world_room(cpu,roster,camera,4,1,view) && ring.empty());
    assert(submit_world_room(cpu,roster,camera,1,2,view));
    view.rgba=0x50607080u;
    assert(submit_world_room(cpu,roster,camera,0,1,view));
    view.rgba=0;
    roster.reset();camera.reset();
    assert(!roster_lifetime.expired() && !camera_lifetime.expired());
    consume_placements(std::array{Placement{41,70},Placement{42,70}});
    assert((observed_room_tints==std::vector<std::uint32_t>{0x10203040u,0x10203040u}));
    observed_room_tints.clear();
    assert(!roster_lifetime.expired() && !camera_lifetime.expired());
    consume_placements(std::array{Placement{43,70}});
    assert((observed_room_tints==std::vector<std::uint32_t>{0x50607080u}));
    observed_room_tints.clear();
    assert(roster_lifetime.expired() && camera_lifetime.expired());
    assert(ring.empty() && room_texture_binds.empty());
}

void retained_world_batches() {
    scene_source::Camera camera;
    camera.identity=1;camera.generation=1;camera.sample=8;
    auto mesh=std::make_shared<scene_source::WorldGeometry>();
    mesh->revision=7;mesh->count=1;
    auto material=std::make_shared<scene_source::WorldMaterial>();
    material->values.fields=scene_source::WorldMaterialValues::fog_color;
    material->values.fog_color_value=25;
    scene_source::WorldDraw transition;
    transition.resource=transition.lifetime=1;transition.instance=3;
    transition.material_only=true;transition.material=material;
    scene_source::WorldDraw inherited;
    inherited.resource=inherited.lifetime=1;inherited.instance=5;inherited.geometry=mesh;
    inherited.source.version=scene_source::qmap_version;inherited.source.kind=scene_source::qmap_quad;
    inherited.source.camera=camera;inherited.frame=11;
    auto roster=std::make_shared<const at1_geometry::WorldBatchLease>(at1_geometry::WorldBatchLease::Draws{
        std::make_shared<const scene_source::WorldDraw>(std::move(transition)),
        std::make_shared<const scene_source::WorldDraw>(std::move(inherited))});
    const std::weak_ptr<const at1_geometry::WorldBatchLease> lifetime=roster;
    auto &ring=bus::render();
    bus::role()=bus::Role::Emulation;
    Cpu cpu{};
    assert(submit_world_retained(cpu,0,roster,camera,140));
    bus::post(bus::kPresent,17,0,nullptr,0);
    ++authored_scene::layout;
    camera.sample=9;
    assert(submit_world_retained(cpu,0,roster,camera,141));
    roster.reset();
    const auto consume_batch=[&] {
        bus::role()=bus::Role::Render;
        bus::Header header{};
        const std::uint8_t *payload{};
        assert(ring.peek(header,payload) && header.type==bus::kWorldScene);
        consume_world_geometry(header,payload);
        ring.pop(header);
    };
    consume_batch();
    assert(!lifetime.expired());
    consume(Operation::present,17);
    consume_batch();
    assert(lifetime.expired() && ring.empty());
    assert((retained_draws==std::vector{RetainedObservation{3,25,8,140,false,true},
        RetainedObservation{5,25,8,140,false,false},RetainedObservation{3,25,9,141,true,true},
        RetainedObservation{5,25,9,141,true,false}}));
    retained_draws.clear();
}

void owned_mesh_batch() {
    auto &ring=bus::render();
    bus::role()=bus::Role::Emulation;
    const auto source=[](unsigned id) {
        auto mesh=std::make_shared<scene_source::WorldGeometry>();
        mesh->revision=id;mesh->count=1;
        return scene_source::WorldMeshResource{id,1,std::move(mesh)};
    };
    at1_geometry::WorldMeshBatch invalid{source(91),{}};
    assert(!prepare_world_geometry_batch(std::move(invalid)) && ring.empty());
    at1_geometry::WorldMeshBatch meshes{source(91),source(93),source(92)};
    const std::weak_ptr<const scene_source::WorldGeometry> first=meshes.front().geometry;
    assert(prepare_world_geometry_batch(std::move(meshes)));
    retire_world_geometry(91,1);
    ++scene_source::world_epoch;

    bus::role()=bus::Role::Render;
    bus::Header header{};
    const std::uint8_t *payload{};
    assert(!first.expired() && ring.peek(header,payload) && header.type==bus::kWorldScene);
    consume_world_geometry(header,payload);
    ring.pop(header);
    assert((prepared_mesh_batch==std::vector<unsigned>{91,93,92}) && first.expired());
    consume(Operation::retire,91);
    assert(ring.empty());
}

void placement_surface_lifetime() {
    for(const bool surface_first : {true,false}) {
        bus::role()=bus::Role::Emulation;
        auto camera=std::make_shared<scene_source::Camera>();
        camera->identity=1;camera->generation=1;camera->sample=8;
        auto first=std::make_shared<scene_source::WorldDraw>();first->instance=4;
        auto middle=std::make_shared<scene_source::WorldDraw>();middle->instance=5;
        auto last=std::make_shared<scene_source::WorldDraw>();last->instance=6;
        auto surface=std::make_shared<int>(7);
        const std::weak_ptr<const void> lease=surface;
        auto material=std::make_shared<scene_source::WorldMaterial>();
        material->surface_source=7;
        material->surface_lease=std::move(surface);
        (surface_first ? first : last)->material=std::move(material);
        Cpu cpu{};
        assert(submit_world_placement(cpu,0,first,camera,true));
        assert(submit_world_placement(cpu,0,middle,camera,true));
        assert(submit_world_placement(cpu,0,last,camera,true));
        finish_field_placements();
        first.reset();middle.reset();last.reset();
        assert(!lease.expired());
        bus::role()=bus::Role::Render;
        auto &ring=bus::render();
        bus::Header header{};
        const std::uint8_t *payload{};
        assert(ring.peek(header,payload) && header.type==bus::kWorldScene);
        consume_world_geometry(header,payload);
        ring.pop(header);
        assert((observed_placements==std::vector{Placement{4,8},Placement{5,8},Placement{6,8}}));
        observed_placements.clear();
        assert(lease.expired());
        assert(ring.empty());
    }
}

void publish_pixels(unsigned id, bool palette=false, bool pure=false) {
    auto pixels=image_pixels(id);
    at1_tim2_transfer::Upload source{{pure ? pure_image_source.object : image_source.object, unsigned(palette), palette ? id%7u : 0u},
        4,2,0,pixels};
    Cpu cpu{};
    assert(submit_source_image(cpu,0,source));
    // The guest reuses its RAM and descriptor before the render thread sees
    // the marker. It must still receive the value published at this turn.
    pixels.fill(0xec);
    source.source={};source.width=source.height=0;
}

void image_order() {
    constexpr unsigned count=4;
    std::array<Leases,count> leases;
    Cpu cpu{};
    for(unsigned id=1;id<=count;++id) {
        bus::role()=bus::Role::Emulation;
        publish_pixels(id);
        publish_pixels(id,true);
        leases[id-1]=publish(id);
        retire_source_images(cpu,image_source.object);
    }
    require_images=true;
    for(unsigned id=1;id<=count;++id) {
        consume(Operation::image,id);
        consume(Operation::palette,id);
        expect_group(id,leases[id-1]);
        consume(Operation::image_retire,unsigned(image_source.object));
    }
    require_images=false;

    // Immutable resource values have no dependency on a scene
    // epoch: reset and retirement retain their order on the ordinary bus.
    bus::role()=bus::Role::Emulation;
    publish_pixels(19);
    publish_pixels(19,true);
    scene_source::world_epoch.fetch_add(1);
    retire_source_images(cpu,0);
    consume(Operation::image,19);
    consume(Operation::palette,19);
    consume(Operation::image_retire,0);
    assert(bus::render().empty());
}

void pure_image_order() {
    constexpr unsigned count=4;
    std::array<Leases,count> leases;
    Cpu cpu{};
    for(unsigned id=1;id<=count;++id) {
        bus::role()=bus::Role::Emulation;
        publish_pixels(id,false,true);
        publish_pixels(id,true,true);
        leases[id-1]=publish(id,true);
        retire_source_images(cpu,pure_image_source.object);
    }
    require_pure_images=true;
    for(unsigned id=1;id<=count;++id) {
        consume(Operation::pure_image,id);
        consume(Operation::pure_palette,id);
        expect_group(id,leases[id-1]);
        consume(Operation::pure_image_retire,unsigned(pure_image_source.object));
    }
    require_pure_images=false;
    assert(bus::render().empty());
}

void surface_order() {
    bus::role()=bus::Role::Emulation;
    display::Owner owner;
    display_resources[0]=*owner.initialize(0xade000,scene_source::world_epoch.load(),
        {640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},{640,448,true,false});
    std::weak_ptr<const display::DisplayResources> lifetime=owner.current();
    assert(submit_native_display(owner.turn(0,{true,0x80123400u,0},true)));
    surface_target=owner.current()->colors[1].value;
    surface_pixels.resize(640*448*3);
    for(unsigned i=0;i<surface_pixels.size();++i)surface_pixels[i]=std::uint8_t(i*71+29);
    auto mutable_pixels=surface_pixels;
    at1_backdrop_source::SurfaceImage source{owner.current(),owner.current()->colors[1],640,448,mutable_pixels};
    Cpu cpu{};
    assert(submit_surface_image(cpu,source));
    publish_pixels(31);
    std::fill(mutable_pixels.begin(),mutable_pixels.end(),0xec);
    source.resources.reset();source.width=source.height=0;owner.reset();
    consume(Operation::display,0);display_control.reset();
    assert(!lifetime.expired());
    consume(Operation::surface,1);
    assert(lifetime.expired());
    consume(Operation::image,31);
    assert(bus::render().empty());
}

void capture_order() {
    constexpr display::SurfaceSpec spec{640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16};
    constexpr display::Scanout scanout{640,448,true,false};
    for(unsigned failure=0;failure<3u;++failure) {
        display::Owner owner;
        display_resources[0]=capture_resources=*owner.initialize(0xade000,1,spec,scanout);
        std::weak_ptr<const display::DisplayResources> lifetime=owner.current();
        capture_mode=failure;capture_first=38;capture_count=4;capture_bank=1;
        display::CaptureSpan source{owner.current(),owner.current()->colors[1],capture_first,capture_count};
        std::vector<std::uint8_t> result;
        Leases leases;
        bool threw=false;
        std::thread author([&] {
            bus::role()=bus::Role::Emulation;
            bus::render().hold();
            assert(submit_native_display(owner.turn(0,{true,0x80123400u,0},true)));
            Cpu cpu{};
            auto camera=std::make_shared<scene_source::Camera>();
            camera->identity=1;camera->generation=1;camera->sample=8;
            const auto place=[&](unsigned id) {
                auto draw=std::make_shared<scene_source::WorldDraw>();
                draw->instance=id;
                assert(submit_world_placement(cpu,0,draw,camera,true));
            };
            place(4);place(5);
            leases=publish(19);
            place(6);
            scene_source::WorldMaterial tail;
            tail.values.fields=scene_source::WorldMaterialValues::fog_color;tail.values.fog_color_value=19;
            tail.image_source=material_image_source;tail.palette_source=material_palette_source;
            assert(submit_world_material(cpu,0,tail));
            place(7);
            assert(bus::render().empty());
            try {result=capture_native_color(source).rgb;}
            catch(const std::runtime_error &) {threw=true;}
            catch(const std::logic_error &) {threw=true;}
        });
        auto &incoming=bus::render();
        bus::Header header;const std::uint8_t *payload;
        while(!incoming.peek(header,payload))incoming.wait_for_work(10);
        consume(Operation::display,0);
        consume_placements(std::array{Placement{4,8},Placement{5,8}});
        expect_group(19,leases);
        consume_placements(std::array{Placement{6,8}});
        consume(Operation::material,19);
        consume_placements(std::array{Placement{7,8}});
        // The published capture marker proves the source has been copied.
        // Revoke every producer-owned reference before consuming the request.
        while(!bus::render().peek(header,payload))bus::render().wait_for_work(10);
        assert(header.type==bus::kNativeCapture);
        source.resources.reset();source.first_tile=source.count=0;owner.reset();display_control.reset();
        assert(!lifetime.expired());
        consume(Operation::capture,capture_first,false,failure!=0);
        author.join();
        assert(threw==(failure>=2));
        assert(result.size()==(failure ? 0u : capture_count*::at1::backdrop::tile_bytes));
        for(unsigned i=0;i<result.size();++i)
            assert(result[i]==((capture_first*13u+capture_count*17u+i*31u)&255u));
        assert(lifetime.expired());
        assert(bus::render().empty());
    }
    // An unaccepted producer request must not enqueue a marker or wait.
    bus::role()=bus::Role::Emulation;
    display::Owner owner;owner.initialize(0xade000,1,spec,scanout);
    const display::CaptureSpan source{owner.current(),owner.current()->colors[0],::at1::backdrop::tile_count-1,2};
    assert(capture_native_color(source).rgb.empty());
    assert(bus::render().empty());
}

void display_order() {
    constexpr display::SurfaceSpec spec{640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16};
    constexpr display::Scanout scanout{640,448,true,false};
    constexpr unsigned count=6;
    display::Owner owner;
    std::array<std::weak_ptr<const display::DisplayResources>,2> weak;
    std::array<Leases,count> leases;
    const auto controls=display_control_updates;
    Cpu cpu{};
    for(unsigned ordinal=0;ordinal<count;++ordinal) {
        bus::role()=bus::Role::Emulation;
        if(ordinal==0 || ordinal==4) {
            const auto group=unsigned(ordinal>=4);
            display_resources[group]=*owner.initialize(0xade000,scene_source::world_epoch.load(),spec,scanout);
            weak[group]=owner.current();
        }
        const auto counter=ordinal<4 ? ordinal : ordinal-4;
        auto turn=owner.turn(counter,{counter!=3,0x80123400u+counter,0},counter<2);
        assert(submit_native_display(turn));
        turn.resources.reset();turn.serial=0;turn.viewport={};turn.clear={};
        publish_pixels(ordinal+1);
        publish_pixels(ordinal+1,true);
        leases[ordinal]=publish(ordinal+1);
        retire_source_images(cpu,image_source.object);
    }
    owner.reset();
    assert(display_control_updates==controls+count && display_control->serial==count);
    assert(!weak[0].expired() && !weak[1].expired());
    assert(display_resources[0].colors!=display_resources[1].colors &&
           display_resources[0].lifetime!=display_resources[1].lifetime);
    require_images=true;
    for(unsigned ordinal=0;ordinal<count;++ordinal) {
        consume(Operation::display,ordinal);
        if(ordinal==3)assert(weak[0].expired());
        consume(Operation::image,ordinal+1);
        consume(Operation::palette,ordinal+1);
        expect_group(ordinal+1,leases[ordinal]);
        consume(Operation::image_retire,unsigned(image_source.object));
    }
    require_images=false;
    assert(!weak[1].expired()); // The EE control still owns its last selection.
    display_control.reset();
    assert(weak[1].expired());

    bus::role()=bus::Role::Emulation;
    owner.initialize(0xade000,scene_source::world_epoch.load(),spec,scanout);
    const auto turn=owner.turn(0,{true,0x80000000u,0},true);
    auto invalid=turn;invalid.draw_bank=1;
    assert(!submit_native_display(invalid));
    assert(display_control_updates==controls+count);
    assert(bus::render().empty());
}

void image_backpressure() {
    constexpr unsigned count=4096;
    source_stalls.store(0);
    std::atomic<unsigned> published{};
    std::thread author([&] {
        bus::role()=bus::Role::Emulation;
        bus::render().hold();
        Cpu cpu{};
        for(unsigned id=1;id<=count;++id) {
            publish_pixels(id);
            if(!(id%32u))retire_source_images(cpu,image_source.object);
            published.store(id,std::memory_order_release);
        }
        bus::render().flush();
    });
    while(!source_stalls.load(std::memory_order_acquire))std::this_thread::yield();
    assert(published.load(std::memory_order_acquire)>0 && published.load(std::memory_order_acquire)<count);
    for(unsigned id=1;id<=count;++id) {
        consume(Operation::image,id);
        if(!(id%32u))consume(Operation::image_retire,unsigned(image_source.object));
    }
    author.join();
    assert(published==count && source_stalls>0);
    assert(bus::render().empty());
}

void resize_and_world_change() {
    const auto before_resize = publish(1);
    authored_scene::invalidate_layout();
    const auto after_resize = publish(2);
    expect_group(1, before_resize, false);
    expect_group(2, after_resize);

    const auto before_reset = publish(3);
    scene_source::world_epoch.fetch_add(1);
    const auto after_reset = publish(4);
    expect_group(3, before_reset, false, true);
    expect_group(4, after_reset);
    assert(bus::render().empty());
}
} // namespace
} // namespace renderer
} // namespace ps2

int main() {
    namespace bus = ps2::renderer::queue;
    bus::render().start(1u << 20);
    ps2::renderer::backlog();
    ps2::renderer::consecutive_placements();
    ps2::renderer::ordered_battle_parts();
    ps2::renderer::owned_world_batches();
    ps2::renderer::owned_room_batches();
    ps2::renderer::retained_world_batches();
    ps2::renderer::owned_mesh_batch();
    ps2::renderer::placement_surface_lifetime();
    ps2::renderer::image_order();
    ps2::renderer::pure_image_order();
    ps2::renderer::surface_order();
    ps2::renderer::capture_order();
    ps2::renderer::display_order();
    ps2::renderer::image_backpressure();
    ps2::renderer::resize_and_world_change();
}
