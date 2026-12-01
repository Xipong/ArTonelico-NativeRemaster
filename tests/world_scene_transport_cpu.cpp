#define PS2_GPU 1
#include "at1_scene_source.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_backdrop_source.hpp"
#include "at1_display_resources.hpp"
#include "at1_native_capture.hpp"
#include "authored_scene.hpp"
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
namespace gif {
bool path3_ready = true;
bool authored_path3_boundary() { return path3_ready; }
bool native_ui_transfer_ready() { return path3_ready; }
}

namespace gs {
namespace {
namespace bus = queue;
namespace display = ::at1::display_resources;

enum class Operation { prepare, uv, material, draw, retire, present, image, palette, image_retire, display, pure_image, pure_palette, pure_image_retire, capture, surface };
struct Observation {
    Operation operation;
    unsigned id;
    bool raster = false;
    bool operator==(const Observation &) const = default;
};
std::optional<Observation> observed;
unsigned material_id;
std::array<unsigned, 2> resident_images{}, resident_pure_images{};
bool require_images{}, require_pure_images{};
std::atomic<unsigned> source_stalls{};
std::array<display::DisplayResources,2> display_resources;
std::optional<display::Turn> display_control;
unsigned display_control_updates{};
display::DisplayResources capture_resources;
unsigned capture_mode{},capture_x{},capture_y{},capture_bank{};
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
bool capture_tile(const display::CaptureTile &source,std::span<std::uint8_t,768> output) {
    assert(source.valid() && source.resources->object==capture_resources.object &&
        source.resources->epoch==capture_resources.epoch && source.resources->lifetime==capture_resources.lifetime &&
        source.resources->colors==capture_resources.colors && source.resources->depth==capture_resources.depth &&
        source.color==capture_resources.colors[capture_bank] && source.x==capture_x && source.y==capture_y);
    if(capture_mode==1 || capture_mode==2) {
        std::fill_n(output.begin(),17,0xef); // a backend may fail after a partial staging write
        if(capture_mode==1)return false;
        throw std::runtime_error("capture device failed");
    }
    for(unsigned i=0;i<output.size();++i)output[i]=(capture_x*13u+capture_y*17u+i*31u)&255u;
    record(Operation::capture,capture_x|(capture_y<<16));
    return true;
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
void upload_surface_rgb24(std::uint64_t target,unsigned width,unsigned height,std::span<const std::uint8_t> pixels) {
    assert(target==surface_target && width==640 && height==448);
    assert(std::ranges::equal(pixels,surface_pixels));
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
void prepare_world_uv(const std::shared_ptr<scene_source::WorldUvValue> &value) {
    assert(value->source && value->source->frame == value->frame);
    record(Operation::uv, value->frame);
}
void retire_world_geometry(std::uint32_t begin, unsigned bytes) {
    assert(bytes == 1);
    record(Operation::retire, begin);
}
} // namespace gpu

void draw_world(const scene_source::WorldDraw &source, bool raster) {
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
    assert(source.source.camera.sample == source.instance);
    if(require_images) assert(resident_images[0]==source.instance && resident_images[1]==source.instance);
    if(require_pure_images) assert(pure && resident_pure_images[0]==source.instance && resident_pure_images[1]==source.instance);
    record(Operation::draw, source.instance, raster);
}

[[maybe_unused]] void apply_world_material(const scene_source::WorldMaterial &) {}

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

void apply_world_tail(const scene_source::MaterialTail &tail) {
    assert(tail.mask == scene_source::material_fog);
    assert(tail.image_source == material_image_source);
    assert(tail.palette_source == material_palette_source);
    material_id = tail.fog;
    record(Operation::material, material_id);
}

/* WORLD_OWNER */

void relay_world(bool stale_capture=false) {
    bus::role() = bus::Role::Ingress;
    auto &in = bus::ingress();
    auto &out = bus::render();
    bus::Header h;
    const std::uint8_t *payload;
    while (in.peek(h, payload)) {
        if(stale_capture && h.type==bus::kNativeCapture)gif::path3_ready=false;
        switch (h.type) {
        /* INGRESS_WORLD */
        default:
            out.post(static_cast<bus::Type>(h.type), h.arg0, h.arg1, payload, h.bytes);
            break;
        }
        in.pop(h);
    }
    out.flush();
    if(stale_capture)gif::path3_ready=true;
}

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

    Cpu cpu;
    assert(prepare_world_geometry({id, id, mesh}));
    assert(prepare_world_uv(cpu, 0, uv));
    scene_source::MaterialTail tail{.mask = scene_source::material_fog, .fog = id};
    tail.image_source=material_image_source;
    tail.palette_source=material_palette_source;
    assert(submit_world_material(cpu, 0, tail));
    tail.image_source={};tail.palette_source={};
    assert(submit_world_geometry(cpu, 0, draw));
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
    consume(Operation::material, id);
    consume(Operation::draw, id, raster, stale);
    assert(leases.mesh.expired() && leases.material.expired());
    consume(Operation::retire, id);
}

void backlog(bool relay) {
    // Before the renderer can consume anything, queue 384 draws and 768
    // resource/UV preparations on the same ordered bus.
    constexpr unsigned count = 384;
    std::array<Leases, count> leases;
    for (unsigned i = 1; i <= count; ++i) {
        leases[i - 1] = publish(i);
        if (i == count / 2) bus::post(bus::kPresent, i, 0, nullptr, 0);
    }
    std::thread relay_owner;
    if (relay) {
        assert(bus::render().empty());
        relay_owner = std::thread(relay_world,false);
    }
    for (unsigned i = 1; i <= count; ++i) {
        expect_group(i, leases[i - 1]);
        if (i == count / 2) consume(Operation::present, i);
    }
    if (relay_owner.joinable()) {
        relay_owner.join();
        assert(bus::ingress().empty());
    }
    assert(bus::render().empty());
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

void image_order(bool relay) {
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
    if(relay)relay_world();
    require_images=true;
    for(unsigned id=1;id<=count;++id) {
        consume(Operation::image,id);
        consume(Operation::palette,id);
        expect_group(id,leases[id-1]);
        consume(Operation::image_retire,unsigned(image_source.object));
    }
    require_images=false;

    // Resource values have no dependency on a held GIF packet or a scene
    // epoch: reset and retirement retain their order on the ordinary bus.
    bus::role()=bus::Role::Emulation;
    gif::path3_ready=false;
    publish_pixels(19);
    publish_pixels(19,true);
    scene_source::world_epoch.fetch_add(1);
    retire_source_images(cpu,0);
    if(relay)relay_world();
    consume(Operation::image,19);
    consume(Operation::palette,19);
    consume(Operation::image_retire,0);
    gif::path3_ready=true;
    assert(bus::render().empty() && (!relay || bus::ingress().empty()));
}

void pure_image_order(bool relay) {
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
    if(relay)relay_world();
    require_pure_images=true;
    for(unsigned id=1;id<=count;++id) {
        consume(Operation::pure_image,id);
        consume(Operation::pure_palette,id);
        expect_group(id,leases[id-1]);
        consume(Operation::pure_image_retire,unsigned(pure_image_source.object));
    }
    require_pure_images=false;
    assert(bus::render().empty() && (!relay || bus::ingress().empty()));
}

void surface_order(bool relay) {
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
    if(relay)relay_world();
    consume(Operation::display,0);display_control.reset();
    assert(!lifetime.expired());
    consume(Operation::surface,1);
    assert(lifetime.expired());
    consume(Operation::image,31);
    assert(bus::render().empty() && (!relay || bus::ingress().empty()));
}

void capture_order(bool relay) {
    constexpr display::SurfaceSpec spec{640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16};
    constexpr display::Scanout scanout{640,448,true,false};
    for(unsigned failure=0;failure<(relay?4u:3u);++failure) {
        display::Owner owner;
        display_resources[0]=capture_resources=*owner.initialize(0xade000,1,spec,scanout);
        std::weak_ptr<const display::DisplayResources> lifetime=owner.current();
        display::CaptureTile source{owner.current(),owner.current()->colors[1],16,32};
        capture_mode=failure;capture_x=16;capture_y=32;capture_bank=1;
        std::array<std::uint8_t,768> result;result.fill(0xa5);
        Leases leases;
        bool accepted=false,threw=false;
        std::thread author([&] {
            bus::role()=bus::Role::Emulation;
            bus::outbox().hold();
            Cpu cpu{};
            assert(submit_native_display(owner.turn(0,{true,0x80123400u,0},true)));
            leases=publish(19);
            try {accepted=capture_native_color(cpu,source,result);}
            catch(const std::runtime_error &) {threw=true;}
            catch(const std::logic_error &) {threw=true;}
        });
        auto &incoming=relay?bus::ingress():bus::render();
        bus::Header header;const std::uint8_t *payload;
        while(!incoming.peek(header,payload))incoming.wait_for_work(10);
        if(relay)relay_world(failure==3);
        consume(Operation::display,0);expect_group(19,leases);
        // The published capture marker proves the source has been copied.
        // Revoke every producer-owned reference before consuming the request.
        while(!bus::render().peek(header,payload))bus::render().wait_for_work(10);
        assert(header.type==bus::kNativeCapture);
        source.resources.reset();source.x=source.y=0;owner.reset();display_control.reset();
        assert(!lifetime.expired());
        consume(Operation::capture,capture_x|(capture_y<<16),false,failure!=0);
        author.join();
        assert(accepted==(failure==0) && threw==(failure>=2));
        for(unsigned i=0;i<result.size();++i)
            assert(result[i]==(failure ? 0xa5u : ((capture_x*13u+capture_y*17u+i*31u)&255u)));
        assert(lifetime.expired());
        assert(bus::render().empty() && (!relay || bus::ingress().empty()));
    }
    // An unaccepted producer request must not enqueue a marker or wait.
    bus::role()=bus::Role::Emulation;
    display::Owner owner;owner.initialize(0xade000,1,spec,scanout);
    const display::CaptureTile source{owner.current(),owner.current()->colors[0],0,0};
    std::array<std::uint8_t,768> result{};Cpu cpu{};
    gif::path3_ready=false;assert(!capture_native_color(cpu,source,result));gif::path3_ready=true;
    assert(bus::render().empty() && (!relay || bus::ingress().empty()));
}

void display_order(bool relay) {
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
    if(relay)relay_world();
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
    gif::path3_ready=false;
    assert(!submit_native_display(turn));
    gif::path3_ready=true;
    assert(display_control_updates==controls+count);
    if(relay) {
        assert(submit_native_display(turn));
        gif::path3_ready=false;
        relay_world();
        bus::role()=bus::Role::Render;
        bus::Header header;const std::uint8_t *payload;
        assert(bus::render().peek(header,payload));
        bool rejected=false;
        try {consume_world_geometry(header,payload);}
        catch(const std::logic_error &) {rejected=true;}
        assert(rejected && !observed);
        bus::render().pop(header);
        display_control.reset();
        gif::path3_ready=true;
    }
    assert(bus::render().empty() && (!relay || bus::ingress().empty()));
}

void image_backpressure(bool relay) {
    constexpr unsigned count=4096;
    source_stalls.store(0);
    std::atomic<unsigned> published{};
    std::atomic<bool> done{};
    std::thread author([&] {
        bus::role()=bus::Role::Emulation;
        bus::outbox().hold();
        Cpu cpu{};
        for(unsigned id=1;id<=count;++id) {
            publish_pixels(id);
            if(!(id%32u))retire_source_images(cpu,image_source.object);
            published.store(id,std::memory_order_release);
        }
        bus::outbox().flush();
        done.store(true,std::memory_order_release);
    });
    while(!source_stalls.load(std::memory_order_acquire))std::this_thread::yield();
    assert(published.load(std::memory_order_acquire)>0 && published.load(std::memory_order_acquire)<count);
    std::thread forwarding;
    if(relay)forwarding=std::thread([&] {
        while(!done.load(std::memory_order_acquire) || !bus::ingress().empty()) {
            relay_world();
            if(!done.load(std::memory_order_acquire))bus::ingress().wait_for_work(1);
        }
    });
    for(unsigned id=1;id<=count;++id) {
        consume(Operation::image,id);
        if(!(id%32u))consume(Operation::image_retire,unsigned(image_source.object));
    }
    author.join();
    if(forwarding.joinable())forwarding.join();
    assert(published==count && source_stalls>0);
    assert(bus::render().empty() && (!relay || bus::ingress().empty()));
}

void resize_and_world_change() {
    const auto before_resize = publish(1);
    authored_scene::invalidate_layout();
    const auto after_resize = publish(2);
    relay_world();
    expect_group(1, before_resize, false);
    expect_group(2, after_resize);

    const auto before_reset = publish(3);
    scene_source::world_epoch.fetch_add(1);
    const auto after_reset = publish(4);
    relay_world();
    expect_group(3, before_reset, false, true);
    expect_group(4, after_reset);
    assert(bus::render().empty());
}
} // namespace
} // namespace gs
} // namespace ps2

int main() {
    namespace bus = ps2::gs::queue;
    bus::render().start(1u << 20);
    ps2::gs::backlog(false);
    ps2::gs::image_order(false);
    ps2::gs::pure_image_order(false);
    ps2::gs::surface_order(false);
    ps2::gs::capture_order(false);
    ps2::gs::display_order(false);
    ps2::gs::image_backpressure(false);
    bus::ingress().start(1u << 20);
    ps2::gs::backlog(true);
    ps2::gs::image_order(true);
    ps2::gs::pure_image_order(true);
    ps2::gs::surface_order(true);
    ps2::gs::capture_order(true);
    ps2::gs::display_order(true);
    ps2::gs::image_backpressure(true);
    ps2::gs::resize_and_world_change();
}
