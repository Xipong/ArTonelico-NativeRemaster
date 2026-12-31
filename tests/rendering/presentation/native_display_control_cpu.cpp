#include "../../fixtures/retail_ee_image.hpp"
#include "../../fixtures/ram_probe.hpp"
#include "at1_texture_manager.hpp"
#include "at1_display_resources.hpp"
#include "at1_dialogue_scene.hpp"
#include "at1_field_camera.hpp"
#ifdef AT1_RETAIL_EFFECT_LEAF
#include "at1_effect_surface_source.hpp"
#include "at1_surface_geometry_source.hpp"
#endif
#include "at1_native_capture_source.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_screen_source.hpp"
#include "at1_screen_rect_run.hpp"
#include "at1_texture_labels.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_battle_pointer.hpp"
#include "at1_geometry.hpp"
#include "at1_guest_source_ram.hpp"
#include "at1_widescreen.hpp"
#include "ps2/memory.hpp"
#include "at1_hud_source.hpp"
#include "at1_surface_source.hpp"
#include "at1_tim2_transfer.hpp"
#include "render/gpu/gpu.hpp"
#include "render/queue.hpp"
#include "render/source/internal.hpp"
#include "presentation.hpp"
#include "visual_clock.hpp"
#include "render/authored_scene.hpp"
#include "ps2/state.hpp"
#include "ps2/at1_session_timing.hpp"
#include "ps2/native_pointer.hpp"

#include <array>
#include <bit>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <limits>
#include <fstream>
#include <future>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <vector>
#include <thread>
#include <utility>

// The renderer owns the display, scene and restore logic. This fixture only
// supplies the EE clock and observes callbacks at the GPU boundary.
#define AT1_FIXTURE_ABORT_MMIO
#include "../../fixtures/ee_ram_only.hpp"
namespace ps2 {
Options g_options{};

std::uint64_t fixture_frame=1;
std::uint64_t frame_count(){return fixture_frame;}
std::uint64_t now(){return fixture_frame*(kEeClock/60);}
std::vector<std::uint64_t> submitted_pointer_frames;
std::vector<std::pair<std::uint64_t,bool>> pointer_receipts;
BattleReceipt pending_battle;
BattleReceipt native_pointer_submitted(std::uint64_t frame,bool,unsigned) {
    submitted_pointer_frames.push_back(frame);
    return std::exchange(pending_battle,{});
}
void native_pointer_presented(std::uint64_t source,bool success,bool,desktop_input::GeometryReceipt,BattleReceipt) {
    pointer_receipts.emplace_back(source,success);
}
namespace kernel {unsigned pictures{};void pace_picture(){++pictures;}}
namespace hw {unsigned crt_mode(){return 2;}void intc_raise(unsigned){std::abort();}}
namespace at1_system_menu {bool rasterize_pc_glyph(char32_t,at1::native_ui::Glyph&){std::abort();}}
namespace at1_texture_labels {
// Source journal cases must not enter the separate System caption producer.
bool draw_system_source(Cpu &,std::uint32_t,screen_source::Draw &){std::abort();}
}
namespace at1_scene_capture {void reset_battle_hse(){std::abort();}}
}

namespace ps2::renderer::gpu {
bool initialized=false;
unsigned publications{},source_palettes{};
bool allow_palette=true;
std::optional<::at1::display_resources::Turn> published,restored;
std::optional<::at1::surface_resources::Turn> surface;
scene_source::WorldDraw drawn;
std::uint64_t sampled_surface{};
std::vector<scene_source::WorldDraw> actor_draws;
struct RoomSample {unsigned segment_member;std::uint64_t instance,tex0,camera;float fog;std::uint32_t fog_color;};
std::vector<RoomSample> room_draws;
std::vector<std::array<std::uint64_t,3>> retained_draws;
std::vector<std::pair<std::uint64_t,std::uint64_t>> retained_fog_and_blend;
std::vector<std::uint64_t> retained_material_versions;
std::vector<std::shared_ptr<const scene_source::VisualWorldState>> retained_cameras;
bool observe_retained{};
bool observe_direct_on_retained{};
bool observe_model_cameras{};
unsigned world_calls{};
MaterialState raster;
scene_source::PaletteSource selected;
DisplaySource scanned{};
scene_source::Frame presented_source;
enum class RestoreStep { images, display, surfaces };
std::vector<RestoreStep> restored_in_order;
unsigned registry_state=57;

bool init(const WindowTarget *) {initialized=true;return true;}
unsigned idle_waits{};
void wait_idle() {++idle_waits;}
void service_capture_readbacks() {} // No Vulkan mappings in this source-only fixture.
bool capture_source_pending() {return false;}
std::vector<std::uint64_t> flush_frames;
SourceProgress flush_progress = SourceProgress::complete;
std::vector<std::uint64_t> flush_intervals;
SourceProgress flush_until(std::chrono::steady_clock::time_point,std::uint64_t intervals) {
    flush_intervals.push_back(intervals);
    flush_frames.push_back(renderer::render_source_frame());
    assert(renderer::input_source_frame()==flush_frames.back()+1);
    return flush_progress;
}
extern std::vector<std::uint64_t> *effect_raster_order;
std::vector<std::pair<std::uint64_t,std::uint64_t>> effect_turns;
std::shared_ptr<const at1::effect_author::Group> retained_effect;
bool draw_authored_scene(std::shared_ptr<const at1::effect_author::Group> group,std::uint64_t frame,std::uint64_t serial,at1_authored_effect_ingress::Target target) {
    assert(group && frame==551 && serial && target);
    effect_turns.emplace_back(frame,serial);
    if(group->owner!=1)return false;
    retained_effect=std::move(group);
    return true;
}
void publish_display(const ::at1::display_resources::Turn &turn){published=turn;++publications;}
void publish_surface(const ::at1::surface_resources::Turn &turn){surface=turn;}
void restore_display(const ::at1::display_resources::Turn *turn) {
    restored_in_order.push_back(RestoreStep::display);
    if(turn)restored=*turn;else restored.reset();
}
void surface_state(state::Stream &stream) {
    if(stream.loading())restored_in_order.push_back(RestoreStep::surfaces);
}
bool select_palette(const scene_source::PaletteSource &palette) {
    ++source_palettes;selected=palette;return allow_palette;
}
std::vector<std::uint64_t> retirements;
void retire_images(std::span<const std::uint64_t> objects){retirements.insert(retirements.end(),objects.begin(),objects.end());}
void draw_world_geometry(const MaterialState &state,scene_source::WorldDraw &&draw,const scene_source::Camera *camera,
                         std::optional<std::uint64_t> frame,const scene_source::WorldActorPose *actor,
                         const scene_source::WorldRoomView *room,std::uint64_t texture_surface) {
    ++world_calls;
    if(room) {
        assert(camera && room->visibility && room->visibility->placement(room->member).instance==draw.instance);
        room_draws.push_back({room->member,draw.instance,draw.tex0.value(),camera->sample,room->fog,std::uint32_t(g_state.fogcol)});
    }
    if(observe_retained && (camera || observe_direct_on_retained)) {
        retained_draws.push_back({draw.instance,camera ? camera->sample : draw.source.camera.sample,frame.value_or(draw.frame)});
        retained_material_versions.push_back(draw.material ? draw.material->revision : 0);
        retained_fog_and_blend.emplace_back(state.fogcol,state.ctx[1].alpha);
        retained_cameras.push_back(draw.placement_visual);
    }
    if(observe_model_cameras)retained_cameras.push_back(draw.placement_visual ? draw.placement_visual : draw.visual);
    raster=state;drawn=draw;sampled_surface=texture_surface;
    if(camera) {
        drawn.source.camera=*camera;
        drawn.frame=frame.value_or(camera->sample);
    }
    if(actor) {
        scene_source::apply_actor_pose(drawn,*actor);
        actor_draws.push_back(drawn);
    }
}
void draw_retained_world_geometry(const MaterialState &state,scene_source::WorldDraw &&draw,
                                  const scene_source::Camera &camera,std::uint64_t frame,std::uint64_t texture_surface) {
    assert(scene_source::valid(draw,&camera));
    draw_world_geometry(state,std::move(draw),&camera,frame,nullptr,nullptr,texture_surface);
}

std::uint64_t readback_color{};
bool read_surface_color(std::uint64_t color,std::vector<std::uint32_t>&,unsigned &width,unsigned &height) {
    assert(published);
    readback_color=color;
    width=published->resources->scanout.width*2;
    height=published->resources->scanout.height*2;
    return true;
}
bool surface_available=true;
unsigned blanks{};
bool has_surface(){return surface_available;}
bool stable_projection=true;
bool can_defer_writer(scene_source::Frame,::at1::camera::AspectRatio){return stable_projection;}
std::vector<at1::hud_source::FrameRoster> received_hud;
void finish_source_hud(const at1::hud_source::FrameRoster &hud,bool) {received_hud.push_back(hud);}
std::vector<std::uint32_t> unshown;
bool advance_unshown_source(scene_source::Frame source,::at1::camera::AspectRatio) {
    unshown.push_back(source.token);
    return true;
}
void advance_blank_source(::at1::camera::AspectRatio){++blanks;}
int scanned_aspect=-1;
SourceProgress source_progress=SourceProgress::complete;
SourceProgress publish_source_until(const DisplaySource &source,scene_source::Frame frame,int aspect,::at1::camera::AspectRatio,
                          const visual_state::CameraFrame &,const session_timing::SourceReceipt &,std::chrono::steady_clock::time_point) {
    if (source_progress!=SourceProgress::complete) return source_progress;
    scanned_aspect=aspect;
    scanned=source;presented_source=frame;return SourceProgress::complete;
}
void image_state(state::Stream &stream,at1_tim2_transfer::Publications *) {
    if(stream.loading())restored_in_order.push_back(RestoreStep::images);
    stream.pod(registry_state);
}

std::vector<std::vector<std::uint8_t>> queued_image_bytes;
std::vector<std::uint32_t> queued_image_materials;
bool publish_image_step(const at1_tim2_transfer::Upload &upload,std::vector<std::uint32_t> *words,
                        hw::native_image::Publication &,std::vector<std::uint8_t> *bytes) {
    assert(upload.valid());
    if (upload.format==0 && std::endian::native==std::endian::little) {
        assert(words && reinterpret_cast<const std::uint8_t *>(words->data())==upload.pixels.data());
    } else {
        assert(bytes && bytes->data()==upload.pixels.data());
    }
    queued_image_bytes.emplace_back(upload.pixels.begin(),upload.pixels.end());
    queued_image_materials.push_back(g_state.fogcol);
    return true;
}

// These endpoints only satisfy registrations made by init_graphics.
// Reject unexpected work instead of simulating a renderer operation.
void prepare_world_uv(const std::shared_ptr<scene_source::WorldUvValue> &){std::abort();}
std::vector<WorldRetirements> world_retirements;
void retire_world_geometry(const WorldRetirementLookup &lookup) {
    assert(observe_model_cameras);
    world_retirements.push_back(lookup.ordered());
}
bool check_pending_backdrop{};
unsigned pending_bands{},pending_surfaces{};
void publish_image(const at1_tim2_transfer::Upload &upload,std::vector<std::uint32_t> *words){
    assert(!words);
    using namespace ::at1::backdrop;
    assert(check_pending_backdrop && upload.source.object==descriptor && upload.width==band_view_width &&
           upload.height==band_height && upload.pixels.size()==band_view_width*band_height*pixel_bytes);
    assert(upload.pixels[0]==3 && upload.pixels[16*pixel_bytes]==4);
    ++pending_bands;
}
void upload_surface_pixels(std::uint64_t,unsigned width,unsigned height,
                           std::shared_ptr<const std::vector<std::uint32_t>> words,bool,
                           ::at1::display_resources::RasterLease raster,::at1::display_resources::RasterGrid){
    assert(check_pending_backdrop && !raster && words && words->size()==width*height);
    assert((*words)[0]==0x030303 && (*words)[16]==0x040404 && (*words)[width*16]==0x2b2b2b);
    ++pending_surfaces;
}
::at1::display_resources::CapturedTiles capture_span(const ::at1::display_resources::CaptureSpan &){std::abort();}
unsigned capture_attempts{},capture_versions{};
bool fixture_capture_raster{},capture_fog_bytes{};
std::shared_ptr<const ::at1::display_resources::CapturePixels> capture_pixels;
std::weak_ptr<const hw::CapturedSceneColor> fixture_raster;
SourceProgress capture_span_until(const ::at1::display_resources::CaptureSpan &span,
        ::at1::display_resources::RasterLease &,::at1::display_resources::CapturedTiles &result,
        std::chrono::steady_clock::time_point) {
    if(++capture_attempts==1)return SourceProgress::more;
    if(capture_attempts==2)return SourceProgress::waiting_worker;
    if(capture_attempts==3)return SourceProgress::waiting_gpu;
    struct Pixels final : ::at1::display_resources::CapturePixels {
        std::vector<std::uint8_t> data;
        std::span<const std::uint8_t> read() const override {return data;}
    };
    auto pixels=std::make_shared<Pixels>();
    pixels->data.resize((::at1::backdrop::tile_count-span.first_tile)*::at1::backdrop::tile_bytes);
    ++capture_versions;
    for(unsigned i=span.first_tile;i<::at1::backdrop::tile_count;++i)
        std::fill_n(pixels->data.begin()+(i-span.first_tile)*::at1::backdrop::tile_bytes,::at1::backdrop::tile_bytes,
                    static_cast<std::uint8_t>(capture_fog_bytes ? g_state.fogcol : i+capture_versions));
    capture_pixels=pixels;
    ::at1::display_resources::RasterLease raster;
    if(fixture_capture_raster) {
        auto image=std::make_shared<unsigned>(capture_versions);
        raster={image,reinterpret_cast<const hw::CapturedSceneColor *>(image.get())};
    }
    fixture_raster=raster;
    result={pixels,std::move(raster),0,span.count*::at1::backdrop::tile_bytes};
    return SourceProgress::complete;
}
unsigned band_draws{};
void publish_band_image(const ::at1::display_resources::BandImage &band) {assert(band.valid());}
void draw_raster_band(const State &,const Vertex *,const ::at1::display_resources::RasterBand &band) {
    assert(band.valid());
    ++band_draws;
}
std::optional<scene_source::RoomViewport> room_viewport(const Context &) {
    // Room visibility certification belongs to the GPU path, not this fixture.
    std::abort();
}
unsigned cancelled_dialogues{};
std::vector<std::string> ui_draws;
bool draw_battle_numbers(const at1::native_ui::CanvasTarget &,const at1::battle_numbers::Draw &,const char **) {
    ui_draws.emplace_back("numbers");
    return true;
}
bool observe_dialogue_edges{};
std::vector<std::pair<at1::dialogue_scene::Edge,at1::dialogue_scene::Ticket>> dialogue_edges;
bool dialogue_scope(at1::dialogue_scene::Edge edge,const at1::dialogue_scene::Ticket &ticket) {
    if(observe_dialogue_edges) {
        dialogue_edges.emplace_back(edge,ticket);
        return true;
    }
    assert(edge==at1::dialogue_scene::Edge::cancel);
    ++cancelled_dialogues;
    return false;
}
bool draw_window_ui(const at1::window_ui::Canvas &canvas) {
    assert(!canvas.authored_hud_base); // this source-only probe submits ordinary window layers
    if (!at1::window_ui::same_display(canvas.space.display,at1::window_ui::display())) return false;
    ui_draws.emplace_back("window");
    return true;
}
}

namespace {
using namespace ps2;
using namespace ps2::renderer;
namespace display=::at1::display_resources;
constexpr display::SurfaceSpec spec{640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16};
constexpr display::Scanout scanout{spec.width,spec.height,true,false};
constexpr std::uint64_t display_owner=0x1000,offscreen_owner=0x2000;
constexpr scene_source::ImageSource image_a{0x3000,0,0},image_b{0x4000,0,0};
constexpr scene_source::PaletteSource palette_a{{image_a.object,1,3},32,16,2,0,
    scene_source::PaletteSource::Order::linear};
constexpr scene_source::PaletteSource palette_b{{image_b.object,1,1},0,256,0,0,
    scene_source::PaletteSource::Order::index8};
constexpr std::uint64_t tex0=(0x14ull<<20)|(0x220ull<<37)|(2ull<<61);
Cpu ee;

// Material probes inspect each committed operation. The same producer can
// also publish a whole frame before the consumer advances (masked fold).
bool step_commands=false;
void drain_commands() {
    queue::render().flush();
    while(ps2::renderer::render_pending(false,{},1000)==Rendered::busy) {}
    queue::role()=queue::Role::Emulation;
}
void publish(const display::Turn &turn) {
    assert(display::consumer.load()(turn));
    if(step_commands)drain_commands();
}

void publish(const ::at1::surface_resources::Turn &turn) {
    assert(::at1::surface_resources::consumer.load()(turn));
    if(step_commands)drain_commands();
}

void publish(const scene_source::WorldMaterial &material) {
    assert(at1_geometry::world_material.load()(ee,0,material));
    if(step_commands)drain_commands();
}

scene_source::WorldMaterial texture(unsigned context,const scene_source::ImageSource &image,
                                    const scene_source::PaletteSource &palette) {
    scene_source::WorldMaterial material;
    auto &source=material.values.contexts[context];
    source.fields=scene_source::WorldMaterialContext::texture;
    source.texture_value=tex0;
    source.texture_mask=scene_source::material_texture_fields;
    source.replaces_image=true;
    material.image_source=image;
    material.palette_source=palette;
    return material;
}

void draw(unsigned context) {
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    geometry->revision=1;
    geometry->count=3;
    geometry->topology=scene_source::WorldTopology::triangles;
    scene_source::WorldDraw command;
    command.resource=1;
    command.instance=context+1;
    command.lifetime=1;
    command.geometry=geometry;
    command.frame=frame_count();
    command.prim=3u|(context<<9);
    command.source.version=scene_source::qmap_version;
    command.source.kind=scene_source::qmap_quad;
    command.source.camera.identity=1;
    command.source.camera.generation=1;
    command.source.camera.sample=command.frame;
    assert(at1_geometry::world_submit.load()(ee,0,command));
    if(step_commands)drain_commands();
}

void retire(std::uint64_t object) {
    at1_tim2_transfer::retire.load()(ee,object);
    if(step_commands)drain_commands();
}

bool present_source() {
    queue::role()=queue::Role::Emulation;
    ps2::post_present();
    bool shown=false;
    const auto result=ps2::renderer::render_pending(true,[&](const DisplayPicture &picture) {
        shown=bool(picture) && gpu::surface_available;
    },1000);
    assert(result==ps2::Rendered::presented);
    queue::role()=queue::Role::Emulation;
    return shown;
}

queue::Ring &start_emulation(std::size_t slots, bool elastic=false) {
    auto &ring = queue::render();
    ring.start(slots, elastic);
    queue::role() = queue::Role::Emulation;
    return ring;
}

// A busy consumer may still have work after the last queue entry was popped.
void consume_queue() {
    while (!queue::render().empty()) ps2::renderer::render_pending(false, {}, 1000);
}

void process_until_not_busy(double budget_ms) {
    while (ps2::renderer::render_pending(false, {}, budget_ms) == Rendered::busy) {}
}

void scene_residency(unsigned interval=0) {
    auto &ring=start_emulation(4,true);
    ring.use_live_scene();
    reset_source_timeline(fixture_frame);
    display::Owner owner;
    owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    constexpr unsigned ticks=120,objects=32,rows=8;
    using Block=at1_geometry::WorldModelMeshes;
    std::vector<std::weak_ptr<const Block>> history;
    std::vector<std::uint64_t> screen;
    gpu::effect_raster_order=&screen;
    const auto write=[&](unsigned n) {
        queue::role()=queue::Role::Emulation;
        fixture_frame=n;
        publish(owner.turn(n,{true,0x80000000u+n,0}));
        auto mesh=std::make_shared<scene_source::WorldGeometry>();
        mesh->revision=n;mesh->count=3;mesh->topology=scene_source::WorldTopology::triangles;
        auto block=std::make_shared<const Block>(0,1,std::vector<Block::Mesh>(rows,{456,mesh,3}));
        history.push_back(block);
        scene_source::Camera camera;
        camera.identity=7;camera.generation=8;camera.sample=n;
        for(unsigned object=0;object<objects;++object) {
            at1_geometry::WorldModelBatch batch{block,object+1,0,0,camera,{},{}};
            batch.append(0,{},{},rows);
            assert(at1_geometry::world_batch_submit.load()(ee,0,std::move(batch)));
            screen_source::Draw quad;
            quad.count=2;quad.vertices[0]={1728*16,1824*16,0,0x80808080u};
            quad.vertices[1]={1760*16,1840*16,0,0x80808080u};
            if(n==1 && !object) {
                quad.material.fields=scene_source::WorldMaterialValues::fog_color;
                quad.material.fog_color_value=79;
            }
            assert(screen_source::submit.load()(ee,quad));
        }
        ps2::post_present();
        ps2::renderer::vblank();
    };
    using Clock=std::chrono::steady_clock;
    const auto start=Clock::now();
    if(interval) {
        // The same EE load with a drawable every tick or every other tick.
        // Include the last pending writer in both the measurement and counts.
        unsigned callbacks{};
        for(unsigned n=1;n<=ticks;++n) {
            write(n);
            if(n%interval)continue;
            const auto through=ps2::pin_latest_scene();
            const auto receive=[&](const DisplayPicture &image) {
                ++callbacks;
                assert(image.native_color==gpu::scanned.native_color && gpu::presented_source.token==n);
            };
            while(ps2::renderer::render_pending(true,receive,1000,{through,false})==Rendered::busy) {}
            assert(callbacks==n/interval);
            if(n>1) {
                assert(gpu::drawn.frame==n-1 && gpu::raster.fogcol==79);
                assert(gpu::raster.ctx[0].native_color==gpu::scanned.native_color);
            }
        }
        drain_commands();
        const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
        const unsigned writers=interval==1 ? ticks : ticks/interval+1;
        assert(gpu::publications==writers);
        assert(gpu::world_calls==writers*objects*rows && screen.size()==writers*objects);
        assert(gpu::drawn.frame==ticks && screen.back()==79 && ring.empty());
        std::printf("interval=%u callbacks=%u clears=%u world=%u screen=%zu elapsed_us=%lld\n",
            interval,callbacks,gpu::publications,gpu::world_calls,screen.size(),static_cast<long long>(elapsed));
        return;
    }
    for(unsigned n=1;n<=ticks;++n)write(n);
    const auto built=Clock::now();
    const auto markers=ring.producer_work_end();
    const auto held=std::ranges::count_if(history,[](const auto &block){return !block.expired();});
    assert(markers==ticks*2 && held==2);
    assert(source::scene_reuse.layers==ticks && source::scene_reuse.indices==(ticks-1)*objects*2);
    assert(source::scene_reuse.sprites>=(ticks-2)*objects);
    assert(!gpu::publications && !gpu::world_calls);
    assert(ps2::pin_latest_scene()==ticks);
    // Producer wraps both banks after selection but before the first draw.
    std::thread producer([&]{
        for(unsigned n=ticks+1;n<=ticks+4;++n)write(n);
    });
    producer.join();
    assert(!history[ticks-2].expired() && !history[ticks-1].expired());
    assert(history[ticks].expired() && history[ticks+1].expired());
    unsigned callbacks{};
    const auto consume=[&](unsigned through) {
        for(;;) {
            auto result=ps2::renderer::render_pending(true,[&](const DisplayPicture &){++callbacks;},1,{through,false});
            if(result==Rendered::presented)break;
            assert(result==Rendered::busy);
        }
        assert(gpu::drawn.frame==through-1 && gpu::raster.fogcol==79 && screen.back()==79);
    };
    const auto ready=Clock::now();
    consume(ticks);
    const auto drawn=Clock::now();
    assert(callbacks==1 && gpu::world_calls==objects*rows && screen.size()==objects);
    assert(ring.pending_pictures()==4);
    std::printf("ticks=%u markers=%llu held=%lld producer_us=%lld consumer_us=%lld\n",
        ticks,static_cast<unsigned long long>(markers),static_cast<long long>(held),
        static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(built-start).count()),
        static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(drawn-ready).count()));
    consume(unsigned(ps2::pin_latest_scene()));
    assert(callbacks==2 && !ring.pending_pictures() && gpu::world_calls==2*objects*rows);
    drain_commands();
    assert(gpu::drawn.frame==ticks+4 && gpu::world_calls==3*objects*rows);
}

void rectangle_parts_scene() {
    auto &ring=start_emulation(64,true);
    ring.use_live_scene();
    reset_source_timeline(fixture_frame);
    display::Owner owner;
    owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    std::vector<std::uint64_t> screen;
    gpu::effect_raster_order=&screen;
    const auto *parts=screen_source::rectangle_parts.load();
    auto quad=screen_source::Draw{};
    quad.count=2;quad.textured=quad.blend=true;quad.material.second_context=false;
    quad.texture={0x91400000,{0x10000,0,0},{{0x10000,1,3},0,16}};
    quad.vertices[0]={1728*16,1824*16,0,0x80808080u,8,24};
    quad.vertices[1]={1760*16,1840*16,0,0x80808080u,520,280};
    for(unsigned n=1;n<=4;++n) {
        queue::role()=queue::Role::Emulation;
        fixture_frame=n;
        publish(owner.turn(n,{true,0x80000000u+n,0}));
        assert(ring.writing_scene());
        auto material=scene_source::WorldMaterial{};
        material.values.fields=scene_source::WorldMaterialGlobals::fog_color;
        material.values.fog_color_value=n;
        publish(material);
        const auto first=ring.producer_work_end();
        for(unsigned i=0;i<5;++i)assert(parts->part(ee,quad,5-i));
        parts->finish();
        // Live-bank sprite table, not a new ordered FIFO marker per glyph.
        assert(ring.producer_work_end()==first && ring.writing_scene());
        if(n==4) {
            // Real live mode can require ordered FIFO after an observer
            // invalidates both banks. That same path must support runs.
            ring.observe_scene();
            assert(!ring.writing_scene());
            material.values.fog_color_value=79;
            publish(material);
            const auto prior=ring.producer_work_end();
            for(unsigned i=0;i<5;++i)assert(parts->part(ee,quad,5-i));
            parts->finish();
            assert(ring.producer_work_end()==prior);
        }
        ps2::post_present();
        ps2::renderer::vblank();
        assert(ps2::pin_latest_scene()==n);
        auto result=Rendered::busy;
        while(result==Rendered::busy)
            result=ps2::renderer::render_pending(true,[](const DisplayPicture &){},1000,{n,false});
        assert(result==Rendered::presented);
    }
    assert(source::scene_reuse.sprites>=10);
    drain_commands();
    assert(ring.empty());
    // Four live writers plus the ordered continuation of the fourth, exact
    // material inheritance after the dependency transition.
    assert(screen.size()==25);
    for(unsigned i=0;i<20;++i)assert(screen[i]==1+i/5);
    for(unsigned i=20;i<25;++i)assert(screen[i]==79);
    gpu::effect_raster_order=nullptr;
}

void writer_dependencies() {
    auto &ring=start_emulation(4,true);
    ring.use_live_scene();
    reset_source_timeline(fixture_frame);
    display::Owner owner;
    auto resources=owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    const auto write=[&](unsigned n) {
        queue::role()=queue::Role::Emulation;
        fixture_frame=n;
        publish(owner.turn(n,{true,0x80000000u+n,0}));
        if(n==8) {
            draw(0);
            retire(108); // A barrier splits the independent suffix.
        }
        if(!(n&1)) {
            scene_source::WorldMaterial fog;
            fog.values.fields=scene_source::WorldMaterialValues::fog_color;
            fog.values.fog_color_value=n;
            publish(fog);
        }
        draw(0);
        ps2::post_present();
        ps2::renderer::vblank();
    };
    const auto run=[&](std::uint64_t through,bool maintenance=false) {
        for(unsigned attempt=0;attempt<500;++attempt) {
            auto result=ps2::renderer::render_pending(true,{},0,{through,maintenance});
            if(result!=Rendered::busy)return result;
        }
        std::abort();
    };
    write(1);write(2);
    gpu::source_progress=gpu::SourceProgress::waiting_gpu;
    assert(run(ps2::pin_latest_scene())==Rendered::waiting_gpu);
    assert(gpu::world_calls==1 && gpu::drawn.frame==1);
    write(3);write(4);
    gpu::source_progress=gpu::SourceProgress::complete;
    assert(run(2)==Rendered::presented && gpu::world_calls==1);
    assert(run(ps2::pin_latest_scene())==Rendered::presented);
    assert(gpu::world_calls==2 && gpu::drawn.frame==3 && gpu::raster.fogcol==2);
    // A one-tick request must now draw the exact writer kept for this color.
    write(5);
    assert(run(ps2::pin_latest_scene())==Rendered::presented);
    assert(gpu::world_calls==3 && gpu::drawn.frame==4 && gpu::raster.fogcol==4);
    // Even an unsealed readback must see all prior draws with no drawable.
    queue::role()=queue::Role::Emulation;
    auto capture=at1_native_capture_source::issue.load()({resources,resources->colors[1],0,1});
    assert(capture && ring.observation_pending());
    assert(run(0,true)==Rendered::waiting);
    assert(run(0,true)==Rendered::waiting_gpu);
    assert(run(0,true)==Rendered::idle);
    assert(gpu::world_calls==4 && gpu::drawn.frame==5 && capture->published());
    // Changing the projection needs both colors complete before sealing.
    gpu::stable_projection=false;
    write(6);write(7);
    assert(run(ps2::pin_latest_scene())==Rendered::presented);
    assert(gpu::drawn.frame==7 && gpu::world_calls==6 && gpu::raster.fogcol==6);
    gpu::stable_projection=true;
    write(8);
    assert(run(ps2::pin_latest_scene())==Rendered::presented);
    assert(gpu::world_calls==7 && gpu::retirements==std::vector<std::uint64_t>{108});
    assert(gpu::raster.fogcol==6);
    write(9);write(10);
    assert(run(ps2::pin_latest_scene())==Rendered::presented);
    assert(gpu::world_calls==8 && gpu::drawn.frame==9 && gpu::raster.fogcol==8);
    // A replacement outside the pinned prefix cannot erase the selected color.
    write(11);
    const auto pinned=ps2::pin_latest_scene();
    write(12);
    assert(run(pinned)==Rendered::presented);
    assert(gpu::world_calls==9 && gpu::drawn.frame==10 && gpu::raster.fogcol==10);
    assert(run(ps2::pin_latest_scene())==Rendered::presented);
    assert(gpu::world_calls==10 && gpu::drawn.frame==11);
    drain_commands();
    assert(gpu::world_calls==11 && gpu::drawn.frame==12 && gpu::raster.fogcol==12);
}

void latest_scene(bool exact) {
    auto &ring=start_emulation(4,true);
    if(!exact)ring.use_live_scene();
    const auto epoch=reset_source_timeline(fixture_frame);
    display::Owner owner;
    const auto resources=owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    std::vector<std::uint64_t> screen;
    gpu::effect_raster_order=&screen;
    using Block=at1_geometry::WorldModelMeshes;
    auto mesh=std::make_shared<scene_source::WorldGeometry>();
    mesh->revision=1;mesh->count=3;mesh->topology=scene_source::WorldTopology::triangles;
    auto block=std::make_shared<const Block>(0,1,std::vector<Block::Mesh>{{456,mesh,3},{457,mesh,3}});
    auto fog=std::make_shared<scene_source::WorldMaterial>();
    fog->values.fields=scene_source::WorldMaterialValues::fog_color;
    fog->values.fog_color_value=79;
    const auto tick=[&](unsigned n,bool clear=true) {
        queue::role()=queue::Role::Emulation;
        fixture_frame=n;
        publish(owner.turn(n,{clear,0x80000000u+n,0}));
        scene_source::Camera camera;
        camera.identity=7;camera.generation=8;camera.sample=n;
        at1_geometry::WorldModelBatch batch{block,0,0,0,camera,{},{}};
        batch.append(0,{},n==1 ? fog : nullptr);
        batch.append(1,{},{});
        assert(at1_geometry::world_batch_submit.load()(ee,0,std::move(batch)));
        draw(0);
        screen_source::Draw quad;
        quad.count=2;quad.vertices[0]={1728*16,1824*16,0,0x80808080u};
        quad.vertices[1]={1760*16,1840*16,0,0x80808080u};
        assert(screen_source::submit.load()(ee,quad));
        retire(100+n);
        ps2::post_present();
        ps2::renderer::vblank();
    };
    for(unsigned n=1;n<=6;++n)tick(n);
    assert(ring.pending_pictures()==6 && !gpu::world_calls);
    unsigned callbacks{};
    const auto receive=[&](const DisplayPicture &image) {
        ++callbacks;
        assert(image.native_color==gpu::scanned.native_color);
    };
    const auto run=[&](std::uint64_t selection,bool maintenance=false) {
        for(unsigned tries=0;tries<1000;++tries) {
            auto result=ps2::renderer::render_pending(true,receive,0,{selection,maintenance});
            if(result!=Rendered::busy)return result;
        }
        std::abort();
    };
    if(exact) {
        for(unsigned n=1;n<=6;++n) {
            assert(run(0)==Rendered::presented);
            assert(gpu::presented_source.token==n);
        }
    } else {
        assert(run(6,true)==Rendered::idle);
        assert(ps2::pin_latest_scene()==6);
        assert(!gpu::world_calls && !gpu::publications && !callbacks && screen.empty());
        assert(ring.pending_pictures()==2 && gpu::retirements.size()==4);
        gpu::source_progress=gpu::SourceProgress::waiting_gpu;
        assert(run(6)==Rendered::waiting_gpu && callbacks==0 && ring.pending_pictures()==1);
        assert(gpu::unshown==std::vector<std::uint32_t>({1,2,3,4,5}));
        assert(pointer_receipts.size()==5);
        for(unsigned n=1;n<=5;++n)
            assert(pointer_receipts[n-1]==std::make_pair(native_pointer_source(epoch,n),false));
        // A later publication cannot revoke a target already being recorded.
        tick(7);
        gpu::source_progress=gpu::SourceProgress::complete;
        assert(run(6)==Rendered::presented && ring.pending_pictures()==1);
    }
    const auto banks=exact?6u:2u;
    assert(gpu::publications==banks && gpu::world_calls==banks*3 && screen.size()==banks);
    assert(gpu::drawn.frame==6 && gpu::raster.fogcol==79 && screen.back()==79);
    assert(gpu::presented_source.token==6 && gpu::scanned.native_color==resources->colors[1].value);
    assert(gpu::retirements.size()==6 && callbacks==(exact?6u:1u));
    std::printf("ticks=6 world=%u screen=%zu publications=%u replaced=%llu\n",
        gpu::world_calls,screen.size(),gpu::publications,static_cast<unsigned long long>(source::replaced_turns));
    if(exact)return;
    // No full overwrite can be inferred through a partial turn or RGB reader.
    tick(8,false);
    tick(9);
    const auto capture=at1_native_capture_source::issue.load()({resources,resources->colors[1],0,1});
    assert(capture && ring.observation_pending());
    tick(10);tick(11);
    while(ring.pending_pictures()) {
        const auto result=run(11);
        assert(result==Rendered::presented || render_waiting(result));
    }
    assert(capture->published() && !ring.observation_pending());
    assert(gpu::world_calls==21 && gpu::publications==7 && callbacks==2);
    assert(gpu::presented_source.token==11 && gpu::retirements.size()==11);
    gpu::effect_raster_order=nullptr;
}

void queued_effects() {
    display::Owner owner;owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    auto &ring = start_emulation(4, true);
    publish(owner.turn(0,{false,0,0},true));
    drain_commands();
    ring.publish_vblank(551);
    const auto stamp=authored_scene::source_stamp(551);
    std::array<std::shared_ptr<authored_scene::Receipt>,8> receipts;
    const at1::effect_author::Pass *source_passes{};
    std::vector<std::uint64_t> order;
    gpu::effect_raster_order=&order;
    const auto raster_before=ps2::primitives_drawn();
    const auto source_draw=[&](std::shared_ptr<const authored_scene::Receipt> alternative,unsigned fog) {
        screen_source::Draw draw;draw.count=2;draw.vertices[1]={16,16,17,0x80808080};
        draw.effect_alternative=std::move(alternative);
        draw.material.fields=scene_source::WorldMaterialValues::fog_color;
        draw.material.fog_color_value=fog;
        assert(screen_source::submit.load()(ee,draw));
    };
    for(unsigned i=0;i<receipts.size();++i) {
        at1::effect_author::Group group;
        group.owner=i+1;
        group.passes.emplace_back(at1::effect_author::Clear{});
        if(!i)source_passes=group.passes.data();
        const auto target=i==2 ? authored_scene::transport::Stamp{551,stamp.layout+1} : stamp;
        auto receipt=authored_scene::publish_for_cutover(target,std::move(group));
        assert(receipt);
        receipts[i]=std::move(receipt);
        // Only a closed, still-private range can take the authored route.
        source_draw(receipts[i],10+i);
        if(i==3) {source_draw({},20);source_draw(receipts[i],21);}
        if(i==4)ring.flush(); // a checkpoint/picture may observe this prefix
        receipts[i]->close_source(*receipts[i],true);
    }
    // All eight HSE groups now own a recording turn, above the ordinary
    // four-slot quota. A ninth can be retried with its intact source graph.
    at1::effect_author::Group retry;
    retry.owner=9;
    retry.passes.emplace_back(at1::effect_author::Clear{});
    assert(!authored_scene::publish_for_cutover(stamp,std::move(retry)));
    assert(retry.owner==9 && retry.passes.size()==1 && gpu::effect_turns.empty());
    // Source geometry for accepted, refused and stale markers plus an
    // unrelated writer can all be queued before graphics takes its first turn.
    source_draw(receipts[1],1);source_draw(receipts[2],2);source_draw({},3);
    source_draw(receipts[0],4);
    assert(ps2::primitives_drawn()==raster_before && gpu::effect_turns.empty());
    consume_queue();
    assert(receipts[0]->accepted());
    assert((order==std::vector<std::uint64_t>{11,12,13,20,21,14,15,16,17,1,2,3}));
    gpu::effect_raster_order=nullptr;
    assert(ps2::primitives_drawn()==raster_before+12 && g_state.fogcol==4);
    // A canonical scratch writer and a display pair with a different depth
    // owner remain visible even when they belong to this accepted invocation.
    queue::role()=queue::Role::Emulation;
    auto scratch=at1::surface_resources::create(offscreen_owner,scene_source::world_epoch.load(),spec);
    publish(at1::surface_resources::Turn{scratch,1,{0,0,640,448},{},true,false});
    source_draw(receipts[0],5);
    consume_queue();
    assert(ps2::primitives_drawn()==raster_before+13 && g_state.ctx[0].native_color==scratch->color.value);
    g_state.ctx[0].native_color=receipts[0]->target.color;
    queue::role()=queue::Role::Emulation;source_draw(receipts[0],6);
    consume_queue();
    assert(ps2::primitives_drawn()==raster_before+14 && g_state.ctx[0].native_depth!=receipts[0]->target.depth);
    for(unsigned i=1;i<receipts.size();++i)assert(!receipts[i]->accepted());
    assert(gpu::effect_turns.size()==receipts.size()-3);
    unsigned turn=0;
    for(unsigned i=0;i<receipts.size();++i)
        if(i!=2 && i!=3 && i!=4)assert(gpu::effect_turns[turn++].second==receipts[i]->serial);
    queue::role()=queue::Role::Emulation;
    publish(at1::surface_resources::Turn{{},1,{},{},false,true});
    auto retried=authored_scene::publish_for_cutover(stamp,std::move(retry));
    assert(retried);source_draw(retried,7);retried->close_source(*retried,true);
    consume_queue();
    assert(!retried->accepted() && gpu::effect_turns.back().second==retried->serial);
    receipts={};
    assert(gpu::retained_effect->passes.data()==source_passes);
}

#ifdef AT1_RETAIL_EFFECT_LEAF
void surface_callee(Cpu &c,unsigned target) {
    // The two-dimensional source branch never calls the 3D projector.
    assert(target==0x1119f0);
    at1_surface_geometry_source::draw(c,false);
}
void retail_plain(Cpu &c) {
#include "hse_batch_plain.inc"
}
void retail_effect_batch() {
    namespace cut=at1_effect_graph_cut;
    const auto *elf_path=std::getenv("AT1_ELF");
    if (!elf_path) throw std::runtime_error("AT1_ELF required");
    ee_fixture::load_retail_payload(elf_path,g_ram);
    source_memory_revision::replace_ram(g_ram);
    auto &display=at1_display_source::owner;
    display.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    auto &ring = start_emulation(4096, true);
    publish(display.turn(0,{false,0,0},true));
    drain_commands();
    ring.publish_vblank(551);
    constexpr unsigned root=0x1d00000,effect=0x1810000,actor=effect+512,gp=0x1900000;
    st32(effect+8,actor);st32(effect+20,0);st32(effect+36,0);st64(effect+256,0x500);
    st64(root+8,0x1db8e8);st16(gp-26614,32);st16(gp-26612,16);st8(gp-26615,0);
    st16(actor+12,320);st16(actor+14,224);st32(actor+16,23);st32(actor+116,0x80706050);
    st32(actor+140,std::bit_cast<unsigned>(1.0f));st32(actor+144,std::bit_cast<unsigned>(1.0f));
    for(bool overlap:{false,true}) {
        Cpu c{};set32(c.r[29],root);set32(c.r[28],gp);set32(c.r[31],0x17f190);
        set32(c.r[16],effect);set32(c.r[4],actor);set32(c.r[5],1);c.budget=100000;
        assert(cut::can_begin(c,cut::Author::plain));
        at1::effect_author::Group group;group.owner=1;group.passes.emplace_back(at1::effect_author::Clear{});
        const auto offered=authored_scene::publish_for_cutover(authored_scene::source_stamp(551),std::move(group));
        assert(offered);
        const auto raster=ps2::primitives_drawn();
        const auto accepted=gpu::effect_turns.size();
        {
            cut::Scoped active(c,{1,551,offered},cut::Author::plain);
            const auto wrapper=root-128;
            set32(c.r[29],wrapper);st64(wrapper+104,0x17f190);st64(wrapper+32,effect);
            set32(c.r[31],0x179b38);at1_effect_surface_source::clear(c);
            set32(c.r[31],0x179bcc);at1_effect_surface_source::restore_display(c);
            const auto paint=[&] {
                set32(c.r[31],0x179d14);set32(c.r[4],display_owner);set32(c.r[5],actor);
                c.r[6].d[0]=0x620200000ull;retail_plain(c);assert(c.pc==0x179d14);
            };
            paint();
            if(overlap) {
                screen_source::Draw other;other.count=2;other.vertices[1]={16,16,0,0x80808080};
                assert(screen_source::submit.load()(c,other));paint();
            }
            set32(c.r[29],root);set32(c.r[16],effect);cut::finish(c,cut::Author::plain);
        }
        // Real retail geometry has returned while graphics is still paused.
        assert(!cut::pending() && gpu::effect_turns.size()==accepted);
        consume_queue();
        assert(offered->accepted()==!overlap && gpu::effect_turns.size()==accepted+unsigned(!overlap));
        assert(ps2::primitives_drawn()==raster+(overlap?3:0));
        queue::role()=queue::Role::Emulation;
    }
}
#endif

void queued_capture() {
    display::Owner owner;
    auto resources=owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    queue::render().start();
    std::atomic_bool finished{};
    std::thread producer([&] {
        const auto read=[&](unsigned first,unsigned bank,unsigned version) {
            const auto receipt=at1_native_capture_source::issue.load()({resources,resources->colors[bank],first,1});
            assert(receipt);
            const auto result=receipt->await();
            const auto bytes=result.rgb();
            assert(bytes.size()==::at1::backdrop::tile_bytes &&
                   std::ranges::all_of(bytes,[&](const auto b){return b==first+version;}));
        };
        read(0,0,1);
        read(1,0,1); // same producer position; no join
        queue::render().hold();
        // An unpublished dialogue cancellation still orders the next read.
        queue::render().prepare_operand<at1::dialogue_scene::Ticket>().serial=1;
        queue::render().post({queue::kNativeDialogue,0,unsigned(at1::dialogue_scene::Edge::cancel)});
        read(2,0,2);
        read(3,0,2);
        authored_scene::invalidate_layout();
        read(4,0,3);
        read(5,1,4);
        read(0,1,5); // a new capture invocation
        read(1,1,5);
        owner.restore(owner.snapshot(),scene_source::world_epoch.load());
        resources=owner.current(); // restored lease reuses the same numeric surface IDs
        read(2,1,6);
        finished.store(true,std::memory_order_release);
    });
    unsigned worker_waits{},gpu_waits{},owned_markers{};
    while(!finished.load(std::memory_order_acquire)) {
        queue::Header header{};
        if(queue::render().peek(header) && header.type==queue::kNativeCapture) {
            assert(!header.arg0 && !header.arg1);
            ++owned_markers;
        }
        const auto status=ps2::renderer::render_pending(true,{},1000);
        worker_waits+=status==Rendered::waiting;
        gpu_waits+=status==Rendered::waiting_gpu;
        std::this_thread::yield();
    }
    producer.join();
    assert(queue::render().empty() && owned_markers && worker_waits==1 && gpu_waits==1 && gpu::capture_versions==6);
}

void capture_across_world_epochs() {
    auto &ring = start_emulation(4, true);
    gpu::capture_fog_bytes=true;
    const auto set_fog=[](unsigned color) {
        scene_source::WorldMaterial material;
        material.values.fields=scene_source::WorldMaterialValues::fog_color;
        material.values.fog_color_value=color;
        publish(material);
    };
    constexpr unsigned base=0x10000, extent=::at1::backdrop::tile_bytes;
    const auto saved=[&](unsigned color) {
        display::Owner owner;
        const auto resources=owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
        set_fog(color);
        const auto capture=at1_native_capture_source::issue.load()({resources,resources->colors[0],0,1});
        publish_device_ram(base,extent,capture->guest_bytes());
        auto snapshot=snapshot_deferred_ram_region(base,extent);
        assert(snapshot && !snapshot->ready());
        // An ordinary indexed texture from this capture keeps its own revision,
        // even after a later capture replaces the same RAM in a new world.
        const at1_tim2_transfer::RamUpload image{{{0x6020},16,1,0x13,{}},base,16};
        assert(image.publish(ee,0));
        fill_ram(base,0,extent);
        return std::move(*snapshot);
    };
    auto first=saved(0x43);
    set_fog(0x80);
    ps2::renderer::advance_world_epoch();
    auto second=saved(0x29);
    set_fog(0xff);
    ps2::renderer::advance_world_epoch();
    display::Owner picture_owner;
    picture_owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    publish(picture_owner.turn(0,{true,0x80112233,0},true));
    reset_source_timeline(fixture_frame);
    set_fog(0x75);
    ps2::post_present();
    set_fog(0xaa);
    ps2::renderer::advance_world_epoch();
    assert(!gpu::capture_versions && !deferred_ram::pending.load());
    unsigned pictures{};
    while(!ring.empty())ps2::renderer::render_pending(false,[&](const DisplayPicture &picture) {
        assert(picture && g_state.fogcol==0x75);
        ++pictures;
    },1000);
    assert(gpu::capture_versions==2 && pictures==1 && g_state.fogcol==0x75);
    assert(gpu::queued_image_bytes.size()==2);
    assert(gpu::queued_image_bytes[0]==std::vector<std::uint8_t>(16,0x43));
    assert(gpu::queued_image_bytes[1]==std::vector<std::uint8_t>(16,0x29));
    assert(std::ranges::all_of(first.resolve(),[](auto b){return b==0x43;}));
    assert(std::ranges::all_of(second.resolve(),[](auto b){return b==0x29;}));
}

void queued_capture_ram() {
    namespace source=at1_native_capture_source;
    namespace backdrop=::at1::backdrop;
    queue::render().start(4,true);
    queue::role()=queue::Role::Emulation;
    constexpr unsigned base=0x1000000,sp=0x1e00000,code=0x134420;
    constexpr unsigned destination=base+backdrop::current_offset;
    const std::array<std::uint8_t,4> words{1,2,3,4};
    const std::array<source::CaptureGuard,1> guards{{{code,words}}};
    const source::CaptureBinding binding{guards};
    source_memory_revision::replace_ram(ram_identity());
    copy_to_ram(code,words.data(),words.size());
    at1_display_source::owner.initialize(backdrop::display,scene_source::world_epoch.load(),spec,scanout);
    store_ram(0x58e058,base);
    store_ram(backdrop::display+32,0u);
    store_ram(sp+168,std::uint64_t{0x2bef84});
    fill_ram(destination,0x55,2*backdrop::tile_bytes);
    const auto revision=ram_revision::stamp(destination,2*backdrop::tile_bytes,true);
    Cpu cpu{};
    cpu.r[19].d[0]=cpu.r[21].d[0]=cpu.r[22].d[0]=0xade670;
    cpu.r[20].d[0]=backdrop::display;
    cpu.r[29].w[0]=sp;
    // A disconnected or refusing owner cannot advance this capture, expose
    // old pixels as a new image or publish a deferred RAM projection.
    cpu.r[16].w[0]=destination;
    cpu.budget=0;
    const auto publish=source::issue.exchange(nullptr);
    for(unsigned attempt=0;attempt<2;++attempt) {
        bool refused=false;
        try { source::capture_native_span(cpu,binding); }
        catch(const std::runtime_error &error) { refused=std::string_view(error.what())=="native capture was not accepted"; }
        assert(refused && !cpu.budget && !cpu.r[17].w[0] && !deferred_ram::pending.load());
        source::issue.store(+[](const display::CaptureSpan &) {return std::shared_ptr<const display::CaptureReceipt>{};});
    }
    source::issue.store(publish);
    for(unsigned tile=0;tile<2;++tile) {
        cpu.budget=0;
        cpu.r[16].w[0]=destination+tile*backdrop::tile_bytes;
        cpu.r[17].w[0]=tile;
        source::capture_native_span(cpu,binding);
        assert(cpu.pc==0x134538 && cpu.r[17].w[0]==tile+1 &&
               cpu.budget==-35 && !cpu.r[2].d[0]);
    }
    // Both authenticated source writes have logically completed. They
    // invalidated the RAM proof, but the consumer has not run at all.
    assert(deferred_ram::pending.load() && gpu::capture_attempts==0);
    assert(ram_revision::stamp(destination,2*backdrop::tile_bytes,false)>revision);
    // A cold or invalidated source proof must not join an unrelated capture.
    // The consumer is stopped here; an accidental whole-RAM borrow hangs.
    assert(ram_source_hash(code,words.size())==0x5734a87du);
    st32(0x5000,0x12345678);
    assert(ld32(0x5000)==0x12345678 && ld32(0x58e058)==base);
    assert(g_ram[destination]==0x55 && g_ram[destination+backdrop::tile_bytes]==0x55);
    auto recorded=snapshot_deferred_ram_region(destination+backdrop::tile_bytes-1,5);
    assert(recorded && !recorded->ready());
    consume_queue();
    queue::role()=queue::Role::Emulation;
    // The renderer owns the capture receipts, not guest RAM. Reading the
    // first interval completes only its prefix, not the later tile.
    assert(gpu::capture_versions==2 && g_ram[destination]==0x55);
    auto early=snapshot_deferred_ram_region(destination,4);
    std::thread observer([&] {
        assert(early && early->ready());
        const auto rgb=early->resolve();
        assert(std::all_of(rgb.begin(),rgb.end(),[](auto value){return value==1;}));
    });
    observer.join();
    assert(deferred_ram::pending.load() && g_ram[destination]==0x55);
    assert(ld32(destination)==0x01010101);
    const auto second=destination+backdrop::tile_bytes;
    assert(g_ram[second]==0x55 && deferred_ram::pending.load());
    const std::array<std::uint8_t,1> edit{0x99};
    copy_to_ram(second+3,edit.data(),edit.size());
    assert(ld32(second)==0x99030303 && deferred_ram::pending.load());
    assert(ld8(second+4)==3 && !deferred_ram::pending.load());
    std::thread recorder([&] {
        assert(recorded->ready());
        const auto rgb=recorded->resolve();
        const std::array<std::uint8_t,5> observed{1,3,3,3,3};
        assert(std::equal(rgb.begin(),rgb.end(),observed.begin(),observed.end()));
    });
    recorder.join();

    // A native bulk reader can hold a pointer before a device publication.
    // The copy boundary must still observe its actual source interval.
    auto *borrow=ram_access_range(destination,4);
    unsigned completions=0;
    publish_ram_probe(destination,4,[&](std::uint8_t *output) {
        ++completions;std::memset(output,0x7b,4);
    });
    copy_to_ram(0x5004,borrow,4);
    assert(!completions && ld32(0x5004)==0x7b7b7b7b && completions==1);
    publish_ram_probe(destination,4,[&](std::uint8_t *output) {
        ++completions;std::memset(output,0x22,4);
    });
    publish_ram_probe(second,4,[&](std::uint8_t *output) {
        ++completions;std::memset(output,0x33,4);
    });
    assert(PS2_RAM[second]==0x33 && completions==3 &&
           g_ram[destination]==0x22 && !deferred_ram::pending.load());

    // Publication order need not match address order. Reading a write at
    // the upper boundary must leave older-address later writes pending.
    constexpr unsigned high=0x1e00000,low=0x1300000;
    std::vector<unsigned> order;
    const auto put=[&](unsigned at,unsigned value) {
        publish_ram_probe(at,1,[&,value](std::uint8_t *dst){*dst=std::uint8_t(value);order.push_back(value);});
    };
    put(high,11);put(low,22);put(low+16,33);
    ram_observe(low-4,4);
    ram_observe(low+8,1);
    ram_observe(high+1,1);
    assert(order.empty());
    assert(ld8(high)==11 && (order==std::vector<unsigned>{11}));
    put(high+32,44);
    assert(ld8(low+16)==33 && (order==std::vector<unsigned>{11,33}));
    assert(ld8(low)==22 && (order==std::vector<unsigned>{11,33,22}));
    assert(ld8(high+32)==44 && (order==std::vector<unsigned>{11,33,22,44}));
    assert(!deferred_ram::pending.load());

    // Publish a complete snapshot while the renderer is stopped. Neither
    // surface nor IMAGE admission may observe the capture's guest bytes.
    namespace bg=ps2::at1_backdrop_source;
    auto resources=at1_display_source::owner.current();
    cpu.budget=100000;
    cpu.r[16].w[0]=destination;
    cpu.r[17].w[0]=0;
    source::capture_native_span(cpu,binding);
    const auto pending=bg::pending_backdrop.image(resources,base);
    assert(pending && deferred_ram::pending.load() && gpu::capture_versions==2);
    (void)bg::band_view(resources,base,0,true,false); // old bank cannot join the current writer
    (void)at1_tim2_transfer::publications(); // identity is not a guest-byte read
    assert(deferred_ram::pending.load() && gpu::capture_versions==2);
    const bg::SurfaceImage image{resources,resources->colors[1],backdrop::width,backdrop::height,
        false,display::RasterGrid::guest,pending};
    assert(bg::surface_submit.load()(cpu,image));
    const display::RasterBand band{{},0,0,display::RasterGrid::guest,{},pending};
    assert(bg::band_submit.load()({band,backdrop::band_view_width}));
    assert(gpu::capture_versions==2 && !gpu::pending_surfaces && !gpu::pending_bands);
    gpu::check_pending_backdrop=true;
    consume_queue();
    queue::role()=queue::Role::Emulation;
    assert(gpu::pending_surfaces==1 && gpu::pending_bands==1 && deferred_ram::pending.load());
    assert(ld32(destination)==0x03030303);
    assert(bg::pending_backdrop.image(resources,base)==pending);
    // A real subsequent write invalidates admission but cannot change the
    // already queued immutable version.
    store_ram<std::uint8_t>(destination,0xee);
    assert(!bg::pending_backdrop.image(resources,base));
    assert(pending->mixed()[0]==3 && ld8(destination)==0xee);

    // Normal raster reuse never asks to map guest RGB. Two ordered spans
    // can name the same raster/storage even while packing is unfinished.
    struct Unmapped final : display::CapturePixels {
        std::span<const std::uint8_t> read() const override {std::abort();}
    };
    struct Ordered final : display::CaptureReceipt {
        display::CapturedTiles result;
        bool ready{};
        bool published() const noexcept override {return ready;}
        display::CapturedTiles await() const override {assert(ready);return result;}
        std::shared_ptr<const display::CaptureByteReceipt> guest_bytes() const override {
            assert(ready);return std::make_shared<const display::ReadyCaptureBytes>(result);
        }
    };
    const auto storage=std::make_shared<Unmapped>();
    const display::RasterLease raster(storage,reinterpret_cast<const
        ps2::renderer::gpu::hw::CapturedSceneColor *>(storage.get()));
    auto first=std::make_shared<Ordered>(), tail=std::make_shared<Ordered>();
    std::weak_ptr<Ordered> first_receipt=first,tail_receipt=tail;
    first->result={storage,raster,0,backdrop::tile_bytes};
    tail->result={storage,raster,backdrop::tile_bytes,backdrop::rgb_bytes-backdrop::tile_bytes};
    display::BackdropSnapshot shared;
    assert(shared.append(0,1,first));
    assert(!shared.append(2,1,tail));
    assert(shared.append(1,backdrop::tile_count-1,tail));
    bool refused_early=false;
    try {(void)shared.shared();} catch(const std::logic_error &) {refused_early=true;}
    assert(refused_early);
    first->ready=tail->ready=true;
    first.reset();
    tail.reset();
    assert(!first_receipt.expired() && !tail_receipt.expired());
    assert(shared.shared().raster==raster && shared.shared().storage==storage && shared.mixed().empty());
    assert(first_receipt.expired() && tail_receipt.expired());
    assert(shared.complete() && shared.shared().raster==raster);

    // A mixed image retains its owned guest bytes after every source pixel
    // allocation has retired. Failure on the second read leaves the first
    // receipt alive and the original publication retryable.
    struct Mapped final : display::CapturePixels {
        std::vector<std::uint8_t> bytes;
        std::span<const std::uint8_t> read() const override {return bytes;}
    };
    auto a=std::make_shared<Mapped>(), b=std::make_shared<Mapped>();
    a->bytes.assign(backdrop::tile_bytes,0x18);
    first=std::make_shared<Ordered>();
    tail=std::make_shared<Ordered>();
    first->ready=tail->ready=true;
    first->result={a,{},0,backdrop::tile_bytes};
    tail->result={b,{},0,backdrop::rgb_bytes-backdrop::tile_bytes};
    display::BackdropSnapshot mixed;
    assert(mixed.append(0,1,first) && mixed.append(1,backdrop::tile_count-1,tail));
    first_receipt=first;
    tail_receipt=tail;
    std::weak_ptr<Mapped> first_pixels=a,tail_pixels=b;
    a.reset();
    first.reset();
    tail.reset();
    bool refused_pixels=false;
    try {(void)mixed.mixed();} catch(const std::logic_error &) {refused_pixels=true;}
    assert(refused_pixels && !first_receipt.expired() && !tail_receipt.expired());
    b->bytes.assign(backdrop::rgb_bytes-backdrop::tile_bytes,0x54);
    b.reset();
    const auto rgb=mixed.mixed();
    assert(rgb.size()==backdrop::rgb_bytes &&
           std::ranges::all_of(rgb.first(backdrop::tile_bytes),[](auto v){return v==0x18;}) &&
           std::ranges::all_of(rgb.subspan(backdrop::tile_bytes),[](auto v){return v==0x54;}));
    assert(first_receipt.expired() && tail_receipt.expired() && first_pixels.expired() && tail_pixels.expired());
    assert(!mixed.shared().raster && mixed.mixed().data()==rgb.data());

    // Retire while a render pass is stopped. RAM writes must still complete
    // on demand, but must not restore old descriptor/raster provenance.
    gpu::fixture_capture_raster=true;
    const auto publish_one=[&] {
        cpu.budget=0;
        cpu.r[16].w[0]=destination;
        cpu.r[17].w[0]=0;
        cpu.r[18].w[0]=0;
        source::capture_native_span(cpu,binding);
    };
    publish_one();
    assert(deferred_ram::pending.load() && gpu::capture_versions==3);
    bg::retire_capture();
    assert(deferred_ram::pending.load() && !bg::pending_backdrop.snapshot);
    constexpr unsigned separate_allocation=0x10000;
    store_ram(separate_allocation-4,64u|1u);
    static bool retired=false;
    const auto old_retire=at1_geometry::world_retire.exchange(+[](std::uint32_t at,unsigned bytes) {
        assert(at==separate_allocation-8 && bytes==64);
        retired=true;
    });
    at1_geometry::world_allocation_freed(separate_allocation,guest_source_ram());
    at1_geometry::world_retire.store(old_retire);
    assert(retired && deferred_ram::pending.load() && gpu::capture_versions==3);
    consume_queue();
    queue::role()=queue::Role::Emulation;
    // The projected RAM interval and a replay snapshot retain exact RGB,
    // but no longer keep the retired, independently owned physical raster.
    auto held_bytes=snapshot_deferred_ram_region(destination,backdrop::tile_bytes);
    assert(held_bytes && held_bytes->ready() && gpu::fixture_raster.expired());
    assert(ld8(destination)==4 && !bg::pending_backdrop.snapshot);
    publish_one();
    consume_queue();
    queue::role()=queue::Role::Emulation;
    assert(ld8(destination)==5 && bg::pending_backdrop.snapshot && !gpu::fixture_raster.expired());
    const auto held_rgb=held_bytes->resolve();
    assert(held_rgb.size()==backdrop::tile_bytes &&
        std::ranges::all_of(held_rgb,[](auto byte){return byte==4;}));

    // Closing a complete capture must publish its previous-bank provenance.
    // Even a later queued write to those same bytes is not part of this
    // metadata fence; its effects remain observable at a real RAM read.
    cpu.budget=100000;
    cpu.r[16].w[0]=destination;
    cpu.r[17].w[0]=cpu.r[18].w[0]=0;
    source::capture_native_span(cpu,binding);
    const auto fresh=bg::pending_backdrop.image(resources,base);
    assert(fresh && deferred_ram::pending.load());
    // Even overlapping edits and bank rotation succeed with the consumer
    // stopped. A later equal-value edit may still recover the original raster.
    store_ram<std::uint8_t>(destination+16,0x74);
    auto edited=bg::surface_view(resources,base);
    bg::end_current_capture();
    assert(!bg::pending_backdrop.snapshot && bg::previous_capture.snapshot==fresh && bg::previous_capture.base==base);
    assert(ld8(destination+16)==0x74 && gpu::capture_versions==5);
    consume_queue();
    queue::role()=queue::Role::Emulation;
    assert(fresh->shared().storage==gpu::capture_pixels && !edited->shared().raster);
    assert(edited->pixels(16,1)[0]==0x74 && ld8(destination+17)==6);

}

void source_frames(const char *path) {
    std::ifstream input(path,std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    constexpr unsigned file_offset=0x1000, ram_base=0x100000, segment_size=9938616;
    assert(elf.size()>=file_offset+segment_size);
    std::memcpy(g_ram+ram_base,elf.data()+file_offset,segment_size);
    auto &wide=at1_widescreen::session();
    std::string error;
    assert(wide.bind_cold_boot(elf,error));
    g_options.widescreen=true;
    display::Owner owner;owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    const auto first=owner.turn(0,{true,0x80112233,0},true);
    publish(first);
    const auto retained=display_picture();
    const auto second=owner.turn(1,{false,0,0});
    publish(second);
    step_commands=false;
    ++fixture_frame;
    const auto epoch=reset_source_timeline(fixture_frame);
    wide.movie_packet();
    assert(present_source());
    assert(gpu::scanned.movie_observed && !gpu::scanned.projected_scene && gpu::scanned_aspect==0);
    assert(gpu::scanned.native_color==second.present_color().value);
    const auto stamped=gpu::presented_source;
    std::vector<unsigned> pixels;unsigned width{},height{};
    assert(ps2::renderer::display(retained,pixels,width,height));
    assert(gpu::readback_color==first.present_color().value &&
           gpu::scanned.native_color==second.present_color().value);
    assert(gpu::presented_source.token==stamped.token && gpu::presented_source.epoch==stamped.epoch &&
           gpu::presented_source.time_ns==stamped.time_ns);
    assert(gpu::presented_source.token==fixture_frame && gpu::presented_source.epoch==epoch);
    ++fixture_frame;
    ps2::post_present();
    gpu::source_progress=gpu::SourceProgress::more;
    unsigned captures=0;
    const auto capture=[&](const DisplayPicture &){++captures;};
    assert(render_pending(true,capture,0)==ps2::Rendered::busy);
    assert(!queue::render().empty() && !captures && gpu::presented_source.token==stamped.token);
    gpu::source_progress=gpu::SourceProgress::waiting_worker;
    assert(render_pending(true,capture,0)==ps2::Rendered::waiting);
    gpu::source_progress=gpu::SourceProgress::waiting_gpu;
    assert(render_pending(true,capture,0)==ps2::Rendered::waiting_gpu);
    gpu::source_progress=gpu::SourceProgress::complete;
    assert(render_pending(true,capture,0)==ps2::Rendered::presented);
    assert(queue::render().empty() && captures==1 && gpu::presented_source.token==fixture_frame);
    queue::role()=queue::Role::Emulation;
    assert(!gpu::scanned.movie_observed && !gpu::scanned.projected_scene && gpu::scanned_aspect==0);
    ++fixture_frame;
    wide.observe_projection_3d(ee);
    assert(present_source());
    assert(!gpu::scanned.movie_observed && gpu::scanned.projected_scene && gpu::scanned_aspect==1);
    // A source can restart its epoch and reuse a token while the previous
    // ticket is still blocked at that exact frame. Both sources keep their
    // authored scanout and are delivered exactly once in FIFO order.
    ++fixture_frame;
    ps2::post_present();
    gpu::source_progress=gpu::SourceProgress::waiting_gpu;
    assert(render_pending(true,capture,0)==ps2::Rendered::waiting_gpu);
    queue::role()=queue::Role::Emulation;
    const auto restarted=reset_source_timeline(fixture_frame);
    ps2::post_present();
    gpu::source_progress=gpu::SourceProgress::complete;
    assert(render_pending(true,capture,0)==ps2::Rendered::presented);
    assert(captures==2 && gpu::presented_source.epoch==epoch && gpu::presented_source.token==fixture_frame);
    assert(render_pending(true,capture,0)==ps2::Rendered::presented);
    assert(captures==3 && queue::render().empty());
    queue::role()=queue::Role::Emulation;
    assert(gpu::presented_source.epoch!=epoch && gpu::presented_source.epoch==restarted);
    assert(gpu::presented_source.token==fixture_frame && !gpu::scanned.movie_observed);
}

void masked_material(bool queued) {
    using C=scene_source::WorldMaterialContext;
    step_commands=!queued;
    reset_source_timeline(fixture_frame);
    constexpr std::uint64_t initial=0x123456789abcdef0ull;
    auto base=texture(0,image_a,palette_a);
    base.values.contexts[0].texture_mask=UINT64_MAX;
    base.values.contexts[0].texture_value=initial;
    publish(base);

    scene_source::WorldMaterial scalar;
    auto &prefix=scalar.values.contexts[0];
    prefix.fields=C::blend;prefix.blend_value=42;
    prefix.texture_mask=UINT64_MAX;prefix.texture_value=UINT64_MAX;prefix.replaces_image=true;
    scalar.values.contexts[1].replaces_image=true;
    assert(!scalar.values.replaces_image());
    auto composed=scalar.values;
    composed.contexts[1].overlay_texture(0x13,0x1f,true);
    composed.contexts[1].overlay_texture(0x2a,0x3c,false);
    composed.overlay(scalar.values);
    assert(composed.replaces_image() && composed.contexts[1].texture_mask==0x3f &&
           composed.contexts[1].texture_value==0x2b);
    publish(scalar);
    scene_source::WorldMaterial patch;
    auto &next=patch.values.contexts[0];
    next.fields=C::texture;next.texture_mask=3;next.texture_value=2;
    publish(patch);
    draw(0);
    if(queued)assert(!present_source());
    assert(g_state.ctx[0].tex0==((initial&~3ull)|2) && g_state.ctx[0].alpha==42);
    assert(gpu::drawn.image_source==image_a && !gpu::drawn.palette_source);
}

void queued_images() {
    queue::render().start();
    queue::role()=queue::Role::Emulation;
    reset_source_timeline(fixture_frame);
    const auto submit=at1_tim2_transfer::submit.load();
    std::array<std::uint8_t,4> guest{0x10,0x32,0x54,0xf6};
    assert(submit(ee,0,{{0x3000},7,1,0x14,guest}));
    guest={0x42,0x64,0x86,0xa8};
    assert(submit(ee,0,{{0x3000},1,1,0,guest}));
    guest.fill(0xff);
    assert(gpu::queued_image_bytes.empty());
    assert(!present_source());
    const std::vector<std::vector<std::uint8_t>> expected{{0x10,0x32,0x54,0xf6},{0x42,0x64,0x86,0xa8}};
    assert(gpu::queued_image_bytes==expected);

    // The texture manager can publish a capture-backed TIM2 revision while
    // both the render owner and the producing GPU fence are suspended.
    struct Pixels final : DeviceRamBytes {
        bool released{};
        bool readable() const override {return released;}
        void copy(std::size_t extent,std::size_t offset,std::span<std::uint8_t> out) const override {
            assert(released && extent==16);
            for(auto &byte:out)byte=std::uint8_t(offset++);
        }
    };
    constexpr unsigned descriptor=0x6020,address=0x7080;
    store_ram(descriptor+8,std::uint16_t(0));store_ram(descriptor+22,std::uint16_t(4));
    store_ram(descriptor+24,std::uint16_t(1));store_ram(descriptor+96,address);
    auto captured=std::make_shared<Pixels>();
    publish_device_ram(address,16,captured);
    store_ram(address+3,std::uint8_t(0x33));
    at1_texture_manager::ensure(ee,descriptor,false,0);
    fill_ram(address,0xff,16);
    assert(submit(ee,0,{{0x3000},1,1,0,guest}));
    queue::render().flush();
    assert(ps2::renderer::render_pending(false,{},1000)==Rendered::waiting_gpu);
    assert(gpu::queued_image_bytes==expected);
    captured->released=true;
    assert(ps2::renderer::render_pending(false,{},1000)==Rendered::idle);
    assert(gpu::queued_image_bytes.size()==4);
    for(unsigned i=0;i<16;++i)assert(gpu::queued_image_bytes[2][i]==(i==3?0x33:i));
    assert(gpu::queued_image_bytes[3]==std::vector<std::uint8_t>(4,0xff));

    // The battle-number blend proof needs the slash and digit columns, even
    // while other pixels of its indexed atlas still belong to a capture.
    queue::role()=queue::Role::Emulation;
    constexpr auto atlas=at1_tim2_transfer::battle_atlas_descriptor;
    constexpr unsigned atlas_ram=0x210000;
    auto corner=std::make_shared<Pixels>();
    publish_device_ram(atlas_ram,16,corner);
    for(unsigned y=0;y<13;++y)
        store_ram(atlas_ram+(at1_tim2_transfer::battle_stats_slash_v+y)*256+
                  at1_tim2_transfer::battle_stats_slash_u+8,std::uint8_t(1));
    const at1_tim2_transfer::RamUpload atlas_upload{{{atlas},256,128,0x13,{}},atlas_ram,256*128};
    assert(atlas_upload.publish(ee,0));
    std::array<std::uint8_t,1024> palette{};
    palette[3]=128;
    assert(at1_tim2_transfer::publish(ee,0,{{atlas,1,0},16,16,0,palette}));
    assert(at1_tim2_transfer::battle_atlas_ready({atlas,0,0},{atlas,1,0}));
    fill_ram(atlas_ram,0,256*128);
    corner->released=true;
    queue::render().flush();
    assert(ps2::renderer::render_pending(false,{},1000)==Rendered::idle);
    assert(gpu::queued_image_bytes.size()==6 && gpu::queued_image_bytes[4][15]==15);

    // Drop the renderer's copy here so that a weak reference observes only
    // the blend proof after the EE overwrites the original address.
    using namespace at1_tim2_transfer;
    const auto old_host=at1_tim2_transfer::submit.exchange(+[](Cpu &,unsigned,const Upload &){return true;});
    const auto old_sink=submit_snapshot.exchange(+[](Cpu &,unsigned,const Upload &,OwnedRamSnapshot &&){return true;});
    struct HeldByte final : DeviceRamBytes {
        std::uint8_t pixel;
        bool released{},reset_renderer{};
        mutable unsigned copies{};
        explicit HeldByte(std::uint8_t v):pixel(v) {}
        bool readable() const override {return released;}
        void copy(std::size_t extent,std::size_t offset,std::span<std::uint8_t> out) const override {
            assert(released && extent==1 && offset==0 && out.size()==1);
            ++copies;
            if(reset_renderer)reset_publications();
            out[0]=pixel;
        }
    };
    constexpr unsigned slash=(battle_stats_slash_v*256+battle_stats_slash_u+8);
    constexpr unsigned clut=atlas_ram+256*128;
    const auto image=ps2::scene_source::ImageSource{atlas};
    const auto bank=[&](unsigned i){return ps2::scene_source::ImageSource{atlas,1,i};};
    const auto upload_bank=[&](unsigned i) {
        const RamUpload pal{{bank(i),16,16,0,{}},clut,1024};
        assert(pal.publish(ee,0));
    };
    const auto hold=[&](unsigned at,std::uint8_t byte) {
        auto source=std::make_shared<HeldByte>(byte);
        publish_device_ram(at,1,source);
        return source;
    };
    for(unsigned y=0;y<13;++y)store_ram(atlas_ram+slash+256*y,std::uint8_t(1));
    auto slash_byte=hold(atlas_ram+slash,1);
    assert(atlas_upload.publish(ee,0)); // the sampled slash itself is held
    fill_ram(atlas_ram,0,256*128);
    fill_ram(clut,0,1024);
    auto accepted=hold(clut+3,128);
    upload_bank(1);
    fill_ram(clut,0,1024);
    auto invalid=hold(clut+3,129);
    upload_bank(2);
    fill_ram(clut,0,1024);

    assert(!battle_atlas_ready(image,bank(9)));
    invalid->released=true;
    assert(!battle_atlas_ready(image,bank(2)) && invalid->copies==1);
    assert(slash_byte->copies==0 && accepted->copies==0);
    slash_byte->released=accepted->released=true;
    assert(battle_atlas_ready(image,bank(1)) && battle_atlas_ready(image,bank(1)));
    assert(slash_byte->copies==1 && accepted->copies==1);
    // The CPU-owned texels and the held slash belong to the same old image.
    // The now-zero atlas would overlap the black index-zero palette.
    assert(atlas_upload.publish(ee,0));
    assert(!battle_atlas_ready(image,bank(1)));

    auto retired=hold(clut+3,128);
    std::weak_ptr<HeldByte> proof_only=retired;
    upload_bank(4);
    fill_ram(clut,0,1024);
    retired.reset();
    assert(!proof_only.expired());
    invalidate(atlas,1);
    assert(proof_only.expired() && !battle_atlas_ready(image,bank(4)));

    auto replaced=hold(atlas_ram+slash,1);
    proof_only=replaced;
    assert(atlas_upload.publish(ee,0));
    fill_ram(atlas_ram,0,256*128);
    replaced.reset();
    assert(!proof_only.expired());
    assert(atlas_upload.publish(ee,0)); // supersede an unread image
    assert(proof_only.expired());

    auto resetting=hold(clut+3,0);
    upload_bank(5);
    fill_ram(clut,0,1024);
    resetting->released=resetting->reset_renderer=true;
    assert(!battle_atlas_ready(image,bank(5)) && resetting->copies==1);
    assert(!published(image) && !battle_atlas_ready(image,bank(5)));
    submit_snapshot.store(old_sink);
    at1_tim2_transfer::submit.store(old_host);

}

void owned_world_journal() {
    auto &ring = start_emulation(4, true);
    reset_source_timeline(fixture_frame);
    const auto submit=at1_tim2_transfer::submit.load();
    const auto submit_run=screen_source::submit_run.load();
    constexpr unsigned count=1100;
    for(unsigned i=0;i<count;++i) {
        ring.hold();
        scene_source::WorldMaterial prefix;
        prefix.values.fields=scene_source::WorldMaterialValues::fog_color;
        prefix.values.fog_color_value=i+7;
        publish(prefix);
        screen_source::TriangleRun run;
        run.draw.topology=scene_source::WorldTopology::triangles;
        run.draw.count=3;run.draw.context=1;
        run.vertices={{10,10,1,0x80808080},{20,10,1,0x80808080},{10,20,1,0x80808080}};
        assert(submit_run(ee,std::move(run)));
        std::array<std::uint8_t,4> guest{std::uint8_t(i),std::uint8_t(i>>8),0x42,0x80};
        assert(submit(ee,0,{{0x3000},1,1,0,guest}));
        guest.fill(0xff);
    }
    ring.flush();
    assert(gpu::queued_image_bytes.empty() && gpu::queued_image_materials.empty());
    process_until_not_busy(0);
    assert(ring.empty() && gpu::queued_image_bytes.size()==count && gpu::queued_image_materials.size()==count);
    for(unsigned i=0;i<count;++i) {
        const std::vector<std::uint8_t> expected{std::uint8_t(i),std::uint8_t(i>>8),0x42,0x80};
        assert(gpu::queued_image_bytes[i]==expected && gpu::queued_image_materials[i]==i+7);
    }
}

void owned_dialogue_edges() {
    namespace dialogue=at1::dialogue_scene;
    auto &ring = start_emulation(4, true);
    g_options.widescreen=true;
    ::at1::camera::publish_x_scale(::at1::camera::x_scale({16,9}));
    gpu::observe_dialogue_edges=true;
    const dialogue::Placement placement{{8,40,226,150},-54,8};
    constexpr unsigned count=64;
    const auto first_serial=dialogue::producer::serial;
    ring.hold();
    for(unsigned i=0;i<count;++i) {
        dialogue::begin(1,0x1000,0x2000,placement);
        assert(dialogue::producer::open.ticket.serial==first_serial+i+1);
        if(i%3!=2)dialogue::admit_body(1,0x1000,0x2000,i%3==0);
        dialogue::leave(0x1000,1,0x2000,true);
        assert(!dialogue::producer::open.ticket.serial);
    }
    // Both endpoints of every scope must survive the nominal bus limit.
    assert(ring.empty() && gpu::dialogue_edges.empty());
    ring.flush();
    assert(ps2::renderer::render_pending(false,{},1000)==Rendered::idle);
    assert(ring.empty() && gpu::dialogue_edges.size()==count*2);
    for(unsigned i=0;i<count;++i) {
        const auto &[begin,ticket]=gpu::dialogue_edges[2*i];
        const auto &[finish,closed]=gpu::dialogue_edges[2*i+1];
        const auto expected=i%3==0 ? dialogue::Edge::finish :
            i%3==1 ? dialogue::Edge::finish_empty_body : dialogue::Edge::cancel;
        assert(begin==dialogue::Edge::begin && finish==expected &&
               ticket==closed && ticket.serial==first_serial+i+1);
    }
}

void blank_sources() {
    queue::render().start();
    // Even several consecutive markers with no scanout must retire exactly
    // the frame registered by the real renderer, never admit mouse geometry.
    const auto epoch=reset_source_timeline(fixture_frame);
    for(unsigned n=0;n<12;++n,++fixture_frame) {
        gpu::surface_available=n<6;
        assert(!display_picture());
        assert(!present_source());
        assert(submitted_pointer_frames.size()==n+1 && submitted_pointer_frames.back()==fixture_frame);
        assert(pointer_receipts.size()==n+1);
        assert(pointer_receipts.back()==std::make_pair(native_pointer_source(epoch,fixture_frame),false));
    }
    assert(gpu::blanks==6);

    // Hold the real FIFO consumer for twelve source ticks. The admitted HUD
    // parts and the actions attached to each picture must survive the stall.
    namespace hud=at1::hud_source;
    namespace pg=at1::presented_geometry;
    const auto first=fixture_frame;
    for(unsigned i=0;i<12;++i,++fixture_frame) {
        const hud::ScenePartyTicket ticket{900+i,fixture_frame,hud::epoch.load(),{}};
        assert(hud::begin_party(ticket));
        hud::publish_party(ticket,i+1);
        pg::begin({fixture_frame,90,7,0,13},ticket.epoch);
        assert(pg::issue()==0);
        pg::Source source;
        source.ticket=pg::active;source.actions=std::make_shared<const unsigned>(i);
        pg::add(source,{10,20,110,70});
        assert(pg::publish(std::move(source)));
        ps2::post_present();
    }
    assert(gpu::received_hud.empty() && queue::render().pending_pictures()==12);
    unsigned delivered=0;
    for(unsigned batch=0;batch<3;++batch) {
        const auto witness=[&](const DisplayPicture &) {
            const auto i=delivered++;
            const auto &hud=gpu::received_hud.at(i);
            assert(hud.frame==first+i && hud.party.ticket.invocation==900+i && hud.party.count==i+1);
            assert(hud.pointer && hud.pointer->ticket.identity.source==first+i &&
                   *std::static_pointer_cast<const unsigned>(hud.pointer->actions)==i);
        };
        for(unsigned i=0;i<4;++i)
            assert(ps2::renderer::render_pending(true,witness,1000)==ps2::Rendered::presented);
        assert(delivered==4*(batch+1) && queue::render().pending_pictures()==12-delivered);
    }
    assert(queue::render().empty());
}

void saturated_source_edges() {
    auto &ring = queue::render();
    ring.start(4);
    const auto epoch = reset_source_timeline(fixture_frame);
    for (unsigned turn = 1; turn <= 9; ++turn, ++fixture_frame) {
        // Keep every command slot occupied until both the source and VBlank
        // return to the EE. The GPU must still see these retirements first.
        queue::role() = queue::Role::Emulation;
        ring.hold();
        for (std::uint64_t i = 0; i < ring.capacity(); ++i) {
            ring.prepare_operand<queue::ImageRetirements>()={{i},1};
            ring.post({queue::kImageRetire, 0, 0});
        }
        assert(!ring.try_post({queue::kReset, 0, 0}));
        ps2::post_present();
        ps2::renderer::vblank();
        assert(ps2::renderer::render_pending(true, {}, 1000) == Rendered::presented);
        assert(gpu::retirements.size() == turn * ring.capacity());
        assert(pointer_receipts.back() == std::make_pair(native_pointer_source(epoch, fixture_frame), false));
        assert(gpu::flush_frames.size() == (turn - 1) * 2);
        gpu::flush_progress = gpu::SourceProgress::waiting_gpu;
        assert(ps2::renderer::render_pending(true, {}, 1000) == Rendered::waiting_gpu);
        gpu::flush_progress = gpu::SourceProgress::complete;
        assert(ps2::renderer::render_pending(true, {}, 1000) == Rendered::idle);
        assert(gpu::flush_frames.back() == fixture_frame && ring.empty());
    }
    // An idle clock has no intermediate draw observer. Sampling an edge that
    // already began a GPU flush pins that edge, including across a time rewind.
    queue::role() = queue::Role::Emulation;
    for (unsigned frame = 100; frame < 2000; ++frame) ring.publish_vblank(frame);
    gpu::flush_progress = gpu::SourceProgress::waiting_gpu;
    assert(ps2::renderer::render_pending(true, {}, 1000) == Rendered::waiting_gpu);
    assert(gpu::flush_frames.back() == 1999 && gpu::flush_intervals.back()==1900);
    ring.publish_vblank(0);
    gpu::flush_progress = gpu::SourceProgress::complete;
    assert(ps2::renderer::render_pending(true, {}, 1000) == Rendered::idle);
    assert(gpu::flush_frames[gpu::flush_frames.size()-2] == 1999 && gpu::flush_frames.back() == 0);
    assert(gpu::flush_intervals[gpu::flush_intervals.size()-2]==1900 && gpu::flush_intervals.back()==1);
    assert(ring.empty());
}

// Window and headless PLAYER both initialize their real journal through start_render_thread().
void stalled_presentation() {
    ps2::start_render_thread();
    auto &ring=queue::render();
    assert(ring.capacity()==4096);
    const unsigned turns=unsigned(ring.capacity())+513;
    using VisualClock=host_presentation::VisualClock;
    using namespace std::chrono;
    constexpr auto tick=nanoseconds(1'000'000'000/60);
    const auto ns=[](auto t){return duration_cast<nanoseconds>(t.time_since_epoch()).count();};
    // Restoring a timeline may reuse the token of the last paced source.
    const auto before=VisualClock::Clock::now();
    host_presentation::source_stamp={fixture_frame,before-seconds(1),tick};
    const auto epoch=reset_source_timeline(fixture_frame);
    display::Owner owner;
    owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    std::array<std::uint64_t,2> colors{};
    // Sparse images on both sides of the physical queue capacity. A stalled
    // reader must see only the exact battle map attached to each source.
    const auto battle_turn=[&](unsigned n) {return n==0 || n==32 || n==turns-1;};
    auto submit=[&](unsigned n) {
        if (battle_turn(n)) {
            auto map=std::make_shared<at1_battle_pointer::Snapshot>();
            map->frame=fixture_frame;
            pending_battle=std::move(map);
        }
        const auto turn=owner.turn(n,{true,0x80000000u+n,0});
        colors[n&1]=turn.present_color().value;
        publish(turn);
        ps2::post_present();
        ps2::renderer::vblank();
    };
    queue::role()=queue::Role::Emulation;
    const auto first=fixture_frame;
    ps2::renderer::profile_frame_boundary(first,first);
    assert(!gpu::idle_waits && !ps2::renderer::profile_report_pending());
    submit(0);
    const auto first_end=VisualClock::Clock::now();
    gpu::source_progress=gpu::SourceProgress::waiting_gpu;
    assert(ps2::renderer::render_pending(true,{},1000)==Rendered::waiting_gpu);
    assert(gpu::publications==1 && !gpu::presented_source.token);
    assert(gpu::idle_waits==1);
    queue::role()=queue::Role::Emulation;
    // A preempted SDL counter observation yields no deadline. The source
    // must still carry its publication edge, before the stalled GPU resumes.
    const auto retry=VisualClock::Clock::now();
    host_presentation::source_stamp={++fixture_frame,{},tick};
    submit(1);
    const auto retry_end=VisualClock::Clock::now();
    const auto paced=retry_end+tick;
    host_presentation::source_stamp={first+2,paced,tick};
    for(unsigned n=2;n<turns;++n) {
        ++fixture_frame;
        submit(n);
    }
    ps2::renderer::profile_frame_boundary(first,fixture_frame);
    assert(gpu::idle_waits==1 && ps2::renderer::profile_report_pending());
    ring.prepare_operand<queue::ImageRetirements>()={{771},1};
    ring.post({queue::kImageRetire,0,0});
    assert(kernel::pictures==turns && submitted_pointer_frames.size()==turns);
    assert(gpu::publications==1 && !gpu::presented_source.token);
    assert(!ring.try_post({queue::kReset,0,0}));
    gpu::source_progress=gpu::SourceProgress::complete;
    for(unsigned n=0;n<turns;++n) {
        assert(ps2::renderer::render_pending(true,{},1000)==Rendered::presented);
        assert(gpu::presented_source.token==first+n && gpu::presented_source.epoch==epoch);
        if (n<3) {
            const auto &s=gpu::presented_source;
            if (n==0) assert(ns(before)<=s.host_time_ns && s.host_time_ns<=ns(first_end));
            if (n==1) assert(ns(retry)<=s.host_time_ns && s.host_time_ns<=ns(retry_end));
            if (n==2) assert(s.host_time_ns==ns(paced));
            VisualClock clock;
            clock.publish(s.epoch,s.time_ns,s.host_time_ns,s.period_ns);
            assert(clock.sample(paced+tick).time_ns==s.time_ns);
        }
        if(n)assert(gpu::flush_frames.back()==first+n-1);
        assert(gpu::scanned.native_color==colors[n&1] && gpu::published->source_counter==n);
        assert(bool(gpu::scanned.battle)==battle_turn(n));
        if (battle_turn(n)) assert(gpu::scanned.battle->frame==first+n);
        assert(gpu::published->clear.rgba==0x80000000u+n);
    }
    while(ps2::renderer::profile_report_pending())ps2::renderer::render_pending(true,{},0);
    assert(gpu::flush_frames.back()==fixture_frame && gpu::publications==turns && gpu::idle_waits==2);
    assert(!ring.empty() && gpu::retirements.empty());
    assert(ps2::renderer::render_pending(true,{},1000)==Rendered::idle);
    assert(ring.empty() && gpu::retirements==std::vector<std::uint64_t>{771});

    // A real work slice must reach the end marker without consuming even
    // one following message. The start marker must not cut the slice short.
    for (bool surface : {false,true}) {
        queue::role()=queue::Role::Emulation;
        const auto waits=gpu::idle_waits;
        ps2::renderer::profile_frame_boundary(first,first);
        ring.publish_vblank(first);
        ps2::renderer::profile_frame_boundary(first,first+1);
        ring.publish_vblank(first+1);
        assert(ps2::renderer::profile_report_pending());
        if(surface) {
            gpu::flush_progress=gpu::SourceProgress::waiting_worker;
            assert(ps2::renderer::render_pending(surface,{},1000)==Rendered::waiting);
            assert(ps2::renderer::profile_report_pending() && gpu::idle_waits==waits+1);
            gpu::flush_progress=gpu::SourceProgress::waiting_gpu;
            assert(ps2::renderer::render_pending(surface,{},1000)==Rendered::waiting_gpu);
            assert(ps2::renderer::profile_report_pending() && gpu::idle_waits==waits+1);
            gpu::flush_progress=gpu::SourceProgress::complete;
        }
        assert(ps2::renderer::render_pending(surface,{},1000)==Rendered::busy);
        assert(!ps2::renderer::profile_report_pending() && gpu::idle_waits==waits+2);
        assert(gpu::flush_frames.back()==first && !ring.empty());
        assert(ps2::renderer::render_pending(surface,{},1000)==Rendered::idle);
        assert(gpu::flush_frames.back()==first+1 && ring.empty());
    }

    // F9 can stop EE at a boundary with no successor and the drawable
    // held. Each read must wake maintenance without publishing a fake seal.
    const auto consumed=ring.consumed_pictures();
    const auto selected=gpu::scanned.native_color;
    unsigned reports=0;
    for(unsigned n=0;n<4;++n) {
        queue::role()=queue::Role::Emulation;
        ring.hold();
        request_report_picture([&](const DisplayPicture &picture) {
            assert(queue::role()==queue::Role::Render && picture.native_color==selected);
            std::vector<unsigned> pixels;
            unsigned width{},height{};
            assert(ps2::renderer::display(picture,pixels,width,height));
            assert(gpu::readback_color==selected && width==2*spec.width && height==2*spec.height);
            ++reports;
        });
        assert(!ring.pending_pictures() && ring.observation_pending() && reports==n);
        assert(ps2::renderer::render_pending(false,{},1000,{0,true})==Rendered::idle);
        assert(ring.empty() && !ring.observation_pending() && reports==n+1);
        assert(ring.consumed_pictures()==consumed && gpu::scanned.native_color==selected);
    }
}

void display_control() {
    display::Owner owner;owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    const auto first=owner.turn(0,{true,0x80112233,0},true);
    g_state.ctx[0].tex0=37;g_state.ctx[1].alpha=43;g_state.fogcol=53;
    publish(first);
    assert(session_timing::session.snapshot(session_timing::Metric::image_publish_gap).samples==0);
    const auto picture=display_picture();
    assert(picture.native_color==first.present_color().value && kernel::pictures==1);
    assert(picture.width==spec.width && picture.height==spec.height);
    assert(gpu::publications==1 && gpu::published->resources==first.resources);
    assert(gpu::published->clear.rgba==first.clear.rgba);
    assert(g_state.ctx[0].tex0==37 && g_state.ctx[1].alpha==43 && g_state.fogcol==53);
    publish(first);
    assert(display_picture().native_color==picture.native_color && kernel::pictures==1);
    assert(session_timing::session.snapshot(session_timing::Metric::image_publish_gap).samples==0);

    const auto second=owner.turn(1,{false,0,0});
    publish(second);
    assert(kernel::pictures==2 && second.clear.rgba==first.clear.rgba);
    const auto selected=session_timing::session.snapshot(session_timing::Metric::image_publish_gap);
    assert(selected.samples==1 && selected.worst[0].image.serial==second.serial &&
           selected.worst[0].image.lifetime==second.resources->lifetime);
    std::vector<unsigned> pixels;unsigned width{},height{};
    assert(ps2::renderer::display(picture,pixels,width,height));
    assert(gpu::readback_color==first.present_color().value && width==2*spec.width && height==2*spec.height);

    owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    const auto replacement=owner.turn(1,{true,0x80445566,0},true);
    publish(replacement);
    assert(kernel::pictures==2 && display_picture().native_color==replacement.present_color().value);
    const auto replaced=session_timing::session.snapshot(session_timing::Metric::image_publish_gap);
    assert(replaced.samples==2);
    assert(replaced.worst[0].image.lifetime==replacement.resources->lifetime ||
           replaced.worst[1].image.lifetime==replacement.resources->lifetime);
    assert(picture.native_color==first.present_color().value);
    const DisplayPicture absent{};
    assert(!ps2::renderer::display(absent,pixels,width,height) && pixels.empty() && !width && !height);
    auto invalid=first;invalid.present_bank=invalid.draw_bank;
    const auto publications=gpu::publications;
    assert(!display::consumer.load()(invalid));
    assert(gpu::publications==publications && display_picture().native_color==replacement.present_color().value);
}

void offscreen() {
    namespace surface=::at1::surface_resources;
    const auto scanout_before=display_picture();
    const auto &active=*gpu::published;
    auto lease=surface::create(offscreen_owner,scene_source::world_epoch.load(),
        {128,64,display::ColorFormat::rgba5551,display::DepthFormat::unsigned32});
    const surface::Turn turn{lease,3,{0,0,lease->spec.width,lease->spec.height},{true,0,0},true,false};
    const auto pictures=kernel::pictures,publications=gpu::publications;
    publish(turn);
    draw(0);draw(1);
    assert(gpu::raster.ctx[0].native_color==lease->color.value &&
           gpu::raster.ctx[1].native_width==lease->spec.width &&
           gpu::raster.ctx[0].native_height==lease->spec.height);
    assert(gpu::surface->resources==lease && display_picture().native_color==scanout_before.native_color);
    at1_surface_source::select_texture(lease);
    scene_source::WorldMaterial material;
    at1_surface_source::material(material,(2ull<<20)|(7ull<<26)|(6ull<<30));
    publish(material);
    const auto source=source_texture(0);
    assert(source.surface==lease->color.value && !source.image);
    draw(0);
    assert(gpu::sampled_surface==lease->color.value && !gpu::drawn.image_source);
    surface::Turn restore;restore.restore_display=true;
    publish(restore);
    draw(0);
    assert(gpu::raster.ctx[0].native_color==active.draw_color().value &&
           gpu::raster.ctx[0].native_width==spec.width && gpu::raster.ctx[0].native_height==spec.height);
    assert(kernel::pictures==pictures && gpu::publications==publications);
    at1_surface_source::clear();
}

void materials() {
    // Surface selection and its texture latch are distinct. Reset the latter
    // at its public boundary before authoring the independent image contexts.
    publish(texture(0,image_a,palette_a));
    assert(gpu::selected==palette_a);
    draw(0);
    assert(!gpu::sampled_surface && gpu::drawn.image_source==image_a && gpu::drawn.palette_source==palette_a);
    auto material=texture(1,image_b,palette_b);
    publish(material);
    draw(0);assert(gpu::drawn.image_source==image_a);
    draw(1);assert(gpu::drawn.image_source==image_b && gpu::drawn.palette_source==palette_b);
    const auto publications=gpu::source_palettes;
    scene_source::WorldMaterial change;
    auto &changed=change.values.contexts[1];
    changed.fields=scene_source::WorldMaterialContext::texture;
    changed.texture_mask=scene_source::material_texture_fields;
    changed.texture_value=tex0^(0x10ull<<37);
    publish(change);draw(1);
    assert(gpu::drawn.image_source==image_b && !gpu::drawn.palette_source);
    assert(gpu::source_palettes==publications);
    changed.texture_value=(tex0&~(63ull<<20))|(0x13ull<<20);
    publish(change);draw(1);
    assert(!gpu::drawn.image_source && !gpu::drawn.palette_source);
    publish(material);retire(image_b.object);
    draw(1);assert(!gpu::drawn.image_source);
    draw(0);assert(gpu::drawn.image_source==image_a);

    gpu::allow_palette=false;bool rejected=false;
    try {ps2::renderer::source::apply_world_material(texture(0,image_a,palette_a));}catch(const std::logic_error&){rejected=true;}
    assert(rejected);gpu::allow_palette=true;
    retire(0);
    draw(0);assert(!gpu::drawn.image_source);
    draw(1);assert(!gpu::drawn.image_source);

    // A context-only publication selects where a later resource-only update lands.
    scene_source::WorldMaterial selection;
    selection.values.second_context=true;
    publish(selection);
    scene_source::WorldMaterial inherited;
    inherited.image_source=image_b;
    publish(inherited);
    draw(1);assert(gpu::drawn.image_source==image_b);
    draw(0);assert(!gpu::drawn.image_source);
    selection.values.second_context=false;
    publish(selection);
    inherited.image_source=image_a;
    publish(inherited);
    draw(0);assert(gpu::drawn.image_source==image_a);
    draw(1);assert(gpu::drawn.image_source==image_b);

    const scene_source::ImageSource native{at1_tim2_transfer::kNativeSourceBit|0x101ull,0,0};
    std::array<scene_source::ImageSource,6> mips{};
    for(unsigned i=0;i<mips.size();++i)mips[i]={native.object+i+1,0,0};
    material=texture(1,native,{});
    material.mip_sources=mips;
    auto &material_fields=material.values.contexts[1].fields;
    material_fields|=scene_source::WorldMaterialContext::first_mips|scene_source::WorldMaterialContext::second_mips;
    publish(material);retire(0);draw(1);
    assert(gpu::drawn.image_source==native && gpu::drawn.mip_sources==mips);
    scene_source::WorldMaterial mip_write;
    mip_write.values.contexts[1].fields=scene_source::WorldMaterialContext::first_mips;
    publish(mip_write);draw(1);
    for(unsigned i=0;i<3;++i)assert(!gpu::drawn.mip_sources[i]);
    for(unsigned i=3;i<6;++i)assert(gpu::drawn.mip_sources[i]==mips[i]);
    publish(material);retire(mips[4].object);draw(1);
    assert(!gpu::drawn.mip_sources[4] && gpu::drawn.mip_sources[3]==mips[3]);
}

void room_ranges() {
    using Roster=at1_geometry::WorldRoomRoster;
    auto &ring = start_emulation(1024);
    std::vector<std::shared_ptr<const Roster>> rosters;
    for(unsigned i=0;i<3;++i) {
        std::vector<scene_source::RoomPlacement> placements(2);
        placements[0].instance=100*i;
        placements[1].instance=100*i+1;
        placements[1].binding=unsigned(i!=0);
        auto r=std::make_shared<Roster>();
        r->room=std::make_shared<const scene_source::RoomVisibility>(std::move(placements));
        r->bindings.push_back(Roster::Binding{10+i,{},{}});
        if(i)r->bindings.push_back(Roster::Binding{20+i,{},{}});
        rosters.push_back(std::move(r));
    }
    scene_source::Camera camera;
    camera.identity=7;camera.sample=11;
    auto lease=std::make_shared<const scene_source::Camera>(camera);
    std::weak_ptr<const Roster> old_multi=rosters[1];
    auto submit=[&](unsigned i) {
        const unsigned section=i%3;
        scene_source::WorldMaterial material;
        material.values.fields=scene_source::WorldMaterialValues::fog_color;
        material.values.fog_color_value=i+29;
        publish(material);
        scene_source::WorldRoomView view{};
        view.visibility=rosters[section]->room;
        view.fog=float(i);
        assert(at1_geometry::world_room_submit.load()(ee,rosters[section],lease,0,2,view));
    };
    for(unsigned i=0;i<900;++i) {
        if(i==150) {
            auto edit=std::make_shared<Roster>(*rosters[1]);
            edit->bindings[1]->tex0=99;
            rosters[1]=std::move(edit);
        }
        if(i==450) {
            camera.sample=12;
            lease=std::make_shared<const scene_source::Camera>(camera);
        }
        submit(i);
    }
    ring.flush();
    assert(!old_multi.expired() && gpu::room_draws.empty());
    process_until_not_busy(0);
    assert(gpu::room_draws.size()==1800 && old_multi.expired());
    for(unsigned i=0;i<900;++i) for(unsigned j=0;j<2;++j) {
        const auto &sample=gpu::room_draws[2*i+j];
        const unsigned section=i%3;
        auto texture=!j || !section ? 10+section : 20+section;
        if(i>=150 && j && section==1)texture=99;
        assert(sample.segment_member==j && sample.instance==100*section+j && sample.tex0==texture &&
               sample.camera==(i<450 ? 11u : 12u) && sample.fog==float(i) && sample.fog_color==i+29);
    }
    queue::role()=queue::Role::Emulation;
    // The source can reload while the renderer still holds the previous view.
    submit(901);
    ps2::renderer::advance_world_epoch();
    submit(902);
    ring.flush();
    assert(ps2::renderer::render_pending(false,{},1000)==Rendered::idle &&
           gpu::room_draws.size()==1802 && gpu::room_draws.back().fog==902.f);

    // Queue distinct camera versions while graphics is stopped. A subsequent
    // scene change must discard the old segment and all its draws.
    queue::role()=queue::Role::Emulation;
    auto pending_roster=std::make_shared<Roster>(*rosters[1]);
    std::weak_ptr<const Roster> retired_roster=pending_roster;
    scene_source::Matrix view{};
    const auto new_camera=[&](unsigned i) {
        ++fixture_frame;
        view[3][0]=float(i);
        return std::make_shared<const scene_source::Camera>(*field_camera::hold_matrices(0x1000,view,{}));
    };
    const auto submit_room=at1_geometry::world_room_submit.load();
    scene_source::WorldRoomView aperture{};
    aperture.visibility=rosters[1]->room;
    for(unsigned i=0;i<512;++i)
        assert(submit_room(ee,rosters[1],new_camera(i),0,2,aperture));
    const auto tail_camera=new_camera(512);
    ring.flush();
    std::promise<void> started;
    auto next=std::async(std::launch::async,[&] {
        queue::role()=queue::Role::Emulation;
        started.set_value();
        const bool ok=submit_room(ee,pending_roster,tail_camera,0,2,aperture);
        ring.flush();
        return ok;
    });
    started.get_future().wait();
    assert(next.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    ps2::renderer::advance_world_epoch();
    process_until_not_busy(1000);
    assert(next.get());
    pending_roster.reset();
    process_until_not_busy(1000);
    assert(ring.empty() && gpu::room_draws.size()==1802);
    assert(retired_roster.expired()); // no stale render-side selection
    queue::role()=queue::Role::Emulation;
    aperture.fog=903;
    assert(submit_room(ee,rosters[1],new_camera(513),0,2,aperture));
    ring.flush();
    process_until_not_busy(1000);
    assert(ring.empty() && gpu::room_draws.size()==1804 && gpu::room_draws.back().fog==903.f &&
           gpu::room_draws.back().tex0==99);

    // Independent first-matrix registrations cannot all have growing
    // histories. Even if their slots are recycled before rendering starts,
    // a range must not wait on a historical camera credit for its fixed key.
    queue::role()=queue::Role::Emulation;
    reset_source_timeline(fixture_frame);
    gpu::observe_model_cameras=true;
    std::vector<scene_source::Camera> originals;
    for(unsigned i=0;i<540;++i) {
        ++fixture_frame;
        view[3][0]=float(i);
        const auto key=*field_camera::hold_matrices(0x2000+unsigned(i%17),view,{});
        originals.push_back(key);
        const auto lease=std::make_shared<const scene_source::Camera>(key);
        aperture.fog=float(i);
        assert(submit_room(ee,rosters[1],lease,0,2,aperture));
    }
    assert(gpu::retained_cameras.empty());
    ring.flush();
    process_until_not_busy(0);
    assert(ring.empty() && gpu::retained_cameras.size()==originals.size()*2);
    for(unsigned i=0;i<originals.size();++i)for(unsigned j=0;j<2;++j) {
        const auto &state=gpu::retained_cameras[2*i+j];
        scene_source::Camera sampled;
        assert(state && state->camera && state->camera->endpoint()==originals[i]);
        assert(visual_state::evaluate_camera(sampled,*state,originals[i].time.time_ns+1) && sampled==originals[i]);
        const auto &draw=gpu::room_draws[1804+2*i+j];
        assert(draw.instance==100+j && draw.tex0==(j ? 99u : 11u) && draw.fog==float(i));
    }

    // Queued replacement tables own real capacity. Camera changes and
    // repeated draws of one immutable table must not reserve it again.
    queue::role()=queue::Role::Emulation;
    const auto first_pending=gpu::room_draws.size();
    const auto make_table=[&](unsigned value) {
        auto table=std::make_shared<Roster>(*rosters[1]);
        table->bindings.reserve(512u*at1_geometry::WorldModelMeshes::capacity/2);
        table->bindings[1]->tex0=value;
        return table;
    };
    const auto table_a=make_table(200),table_b=make_table(201),table_c=make_table(202);
    aperture.fog=1000;
    assert(submit_room(ee,table_a,lease,0,2,aperture));
    aperture.fog=1001;
    assert(submit_room(ee,table_b,lease,0,2,aperture));
    auto next_camera=std::make_shared<const scene_source::Camera>(*lease);
    aperture.fog=1002;
    assert(submit_room(ee,table_b,next_camera,0,2,aperture));
    // Reusing a queued immutable table does not copy its capacity.
    aperture.fog=1003;
    assert(submit_room(ee,table_a,next_camera,0,2,aperture));
    ring.flush();

    std::promise<void> replaces_full;
    auto replacement=std::async(std::launch::async,[&] {
        queue::role()=queue::Role::Emulation;
        auto requested=aperture;
        requested.fog=1004;
        replaces_full.set_value();
        const auto accepted=submit_room(ee,table_c,next_camera,0,2,requested);
        ring.flush();
        return accepted;
    });
    replaces_full.get_future().wait();
    assert(replacement.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    assert(replacement.get());
    process_until_not_busy(1000);
    assert(ring.empty() && gpu::room_draws.size()==first_pending+10);
    const std::array<unsigned,5> versions{200,201,201,200,202};
    for(unsigned i=0;i<versions.size();++i)for(unsigned j=0;j<2;++j) {
        const auto &draw=gpu::room_draws[first_pending+2*i+j];
        assert(draw.instance==100+j && draw.tex0==(j ? versions[i] : 11u) && draw.fog==1000.f+i);
    }

    // One tile retains only its selected texture, even with a large table.
    queue::role()=queue::Role::Emulation;
    auto isolated=make_table(777);
    std::weak_ptr<const Roster> unused_table=isolated;
    assert(submit_room(ee,isolated,next_camera,1,1,aperture));
    isolated.reset();
    assert(unused_table.expired());
    ring.flush();
    process_until_not_busy(1000);
    assert(ring.empty() && gpu::room_draws.back().instance==101 && gpu::room_draws.back().tex0==777);
}

struct TestModelJoint final : scene_source::WorldJointPose {
    scene_source::JointMatrices value{};
    const scene_source::JointMatrices &matrices() const override {return value;}
};

void model_batch_contract() {
    using Block=at1_geometry::WorldModelMeshes;
    using Batch=at1_geometry::WorldModelBatch;
    const auto rejects=[](auto action) {
        try {action();} catch(const std::logic_error &) {return true;}
        return false;
    };
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    geometry->revision=1;geometry->count=3;geometry->topology=scene_source::WorldTopology::triangles;
    assert(rejects([&]{Block block(0,0,{{1,geometry,1}});}));
    assert(rejects([&]{Block block(0,1,{{0,geometry,1}});}));
    assert(rejects([&]{Block block(std::numeric_limits<unsigned>::max(),1,{{1,geometry,1}});}));
    auto invalid=std::make_shared<scene_source::WorldGeometry>(*geometry);
    invalid->count=4;
    assert(rejects([&]{Block block(0,1,{{1,invalid,1}});}));
    const auto block=std::make_shared<const Block>(8,123, std::vector<Block::Mesh>{
        {456,geometry,1},{457,geometry,2},{458,{},0},{459,geometry,4}});
    const auto material=std::make_shared<const scene_source::WorldMaterial>();
    scene_source::Camera camera;
    camera.identity=7;camera.generation=8;camera.sample=9;
    Batch batch{block,0,16,2,camera,{},{}};
    assert(rejects([&]{batch.append(7,{},material);}));
    assert(rejects([&]{batch.append(12,{},material);}));
    assert(rejects([&]{batch.append(10,{},{});}));
    assert(rejects([&]{(void)batch[0];}));
    batch.append(8,{},material);
    batch.append(9,{},{});
    batch.append(10,{},material);
    batch.append(11,{},material);
    assert(batch.size()==4 && batch.spans().size()==3 && batch.has_geometry());
    assert(batch[0].material==material && !batch[1].material && batch[2].material_only && !batch[3].material_only);
    for(unsigned i=0;i<batch.size();++i) {
        const auto draw=batch[i];
        assert(scene_source::valid(draw) && draw.resource==456+i && draw.lifetime==123 &&
               draw.instance==9+i && draw.frame==9);
        if(!draw.material_only)assert(draw.source.camera==camera && draw.prim==(16u|block->rows[i].primitive));
    }
    using Retained=at1_geometry::WorldBatchLease;
    const auto row=std::make_shared<const scene_source::WorldDraw>(batch[0]);
    assert(rejects([&]{Retained oversized(Retained::Draws(Block::capacity+1,row));}));
    Retained::Draws reserved(1,row);
    reserved.reserve(Block::capacity+100);
    Retained compact(std::move(reserved));
    assert(compact.draws().size()==1 && compact.draws().capacity()<=Block::capacity && compact.draws()[0]==row);
    // A retained subset uses its source block to validate identity, and owns
    // only the mesh rows that it actually submits.
    auto exclusive=std::make_shared<scene_source::WorldGeometry>(*geometry);
    std::weak_ptr<const scene_source::WorldGeometry> omitted=exclusive;
    auto source=std::make_shared<const Block>(block->first,block->lifetime,
        std::vector<Block::Mesh>{block->rows.front(),{999,std::move(exclusive),0}});
    Retained subset({row},nullptr,source);
    source.reset();
    assert(omitted.expired() && subset.draws().front()->geometry==row->geometry);
    const auto submit=at1_geometry::world_batch_submit.load();
    batch.camera.generation=0;
    assert(!submit(ee,0,std::move(batch)));
    batch.camera=camera;
    batch.model[3][2]=std::numeric_limits<float>::quiet_NaN();
    assert(!submit(ee,0,std::move(batch)));
    batch.model[3][2]=0;
    auto &ring = start_emulation(64,true);
    assert(submit(ee,0,std::move(batch)) && batch.size()==0 && rejects([&]{(void)batch[0];}));
    ring.flush();
    process_until_not_busy(0);
    assert(gpu::drawn.resource==459 && gpu::drawn.material==material && gpu::drawn.frame==9);

    // The seal validates the row, not a future camera or a lazy joint result.
    auto joint=std::make_shared<TestModelJoint>();
    joint->value.world=scene_source::WorldPose{}.model;
    auto program=std::make_shared<scene_source::WorldModelState>();
    program->program=6;program->joint=joint;
    auto part=*row;
    part.program=program;
    auto retained=std::make_shared<const Retained>(Retained::Draws{
        std::make_shared<const scene_source::WorldDraw>(part)});
    const auto post=at1_geometry::world_retained_submit.load();
    queue::role()=queue::Role::Emulation;
    auto invalid_camera=camera;
    invalid_camera.projection[1][2]=std::numeric_limits<float>::quiet_NaN();
    const auto before=ring.producer_position();
    assert(!post(ee,0,retained,invalid_camera,10) && ring.producer_position()==before);
    auto view=camera;
    view.projection[1][2]=7.f;
    assert(post(ee,0,retained,view,10));
    ring.flush();
    view=invalid_camera;
    joint->value.world[3][0]=42.f;
    process_until_not_busy(0);
    assert(ring.empty() && gpu::drawn.frame==10 && gpu::drawn.source.camera.projection[1][2]==7.f &&
           gpu::drawn.model[3][0]==42.f && retained->draws().front()->model==part.model);

    queue::role()=queue::Role::Emulation;
    assert(post(ee,0,retained,camera,11));
    ring.flush();
    joint->value.world[3][0]=std::numeric_limits<float>::quiet_NaN();
    bool refused=false;
    try {process_until_not_busy(0);} catch(const std::runtime_error &) {
        refused=true;
        if(!ring.empty())ring.pop(); // discard the failed command before the next fixture
    }
    assert(refused && gpu::drawn.frame==10 && ring.empty());
}

void model_batch_motion() {
    using Block=at1_geometry::WorldModelMeshes;
    using Batch=at1_geometry::WorldModelBatch;
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    geometry->revision=1;geometry->count=3;geometry->topology=scene_source::WorldTopology::triangles;
    constexpr auto hip=std::uint64_t{1}<<63;
    const auto block=std::make_shared<const Block>(0,17,std::vector<Block::Mesh>{
        {hip|100,geometry,0},{hip|200,geometry,0},{hip|300,geometry,0}});
    auto joint=std::make_shared<TestModelJoint>();
    joint->value.world=scene_source::WorldPose{}.model;
    joint->value.world[3][0]=12.f;
    auto distinct=std::make_shared<scene_source::WorldModelState>();
    distinct->joint=joint;
    auto &ring=queue::render();
    gpu::observe_model_cameras=true;
    const auto post=[&](float x,bool edited) {
        queue::role()=queue::Role::Emulation;
        ++fixture_frame;
        auto model=scene_source::WorldPose{}.model;
        model[3][0]=x;
        scene_source::Camera camera;
        camera.identity=7;camera.generation=8;camera.sample=fixture_frame;
        Batch batch{block,11,0,0,camera,model,{}};
        batch.append(0,{},{});
        batch.append(1,edited ? distinct : nullptr,{});
        batch.append(2,{},{});
        assert(at1_geometry::world_batch_submit.load()(ee,0,std::move(batch)));
        return scene_source::source_time_ns(ps2::now(),kEeClock);
    };
    const auto a=post(0,false);
    const auto b=post(4,true);
    at1_geometry::world_retire.load()(300,1);
    const auto c=post(8,false);
    ++fixture_frame;
    auto model=scene_source::WorldPose{}.model;
    model[3][0]=16;
    scene_source::Camera camera;
    camera.identity=7;camera.generation=8;camera.sample=fixture_frame;
    Batch scalar{block,11,0,0,camera,model,{}};
    scalar.append(0,{},{});
    assert(at1_geometry::world_submit.load()(ee,0,scalar[0]));
    const auto d=scene_source::source_time_ns(ps2::now(),kEeClock);
    const auto e=post(24,false);
    ring.flush();
    process_until_not_busy(0); // retire and resume between individual members
    assert(gpu::retained_cameras.size()==13);
    const auto sample=[&](unsigned row,std::int64_t time) {
        scene_source::WorldPose pose;
        gpu::retained_cameras.at(row)->object->sample(pose,time);
        return pose.model[3][0];
    };
    // A changed joint and a retired sibling must not inherit another
    // mesh's interval just because all three now end at the same pose.
    assert(std::abs(sample(6,(b+c)/2)-6.f)<1e-5f);
    assert(std::abs(sample(7,(b+c)/2)-10.f)<1e-5f);
    assert(sample(8,(b+c)/2)==8.f);
    assert(std::abs(sample(4,(a+b)/2)-6.f)<1e-5f);
    assert(std::abs(sample(9,(c+d)/2)-12.f)<1e-5f); // batch to scalar
    assert(std::abs(sample(10,(d+e)/2)-20.f)<1e-5f); // scalar to batch
    assert(sample(1,c)==0.f); // earlier immutable publication unchanged
    assert(gpu::world_retirements.size()==1);
    const auto first=gpu::world_retirements.front().ranges();
    assert(first.size()==1 && first[0].begin==300 && first[0].bytes==1 && first[0].retired.time_ns==b);

    // Cross both a consumer batch and an elastic storage page. An image,
    // a clock edge and a source seal each split the visible prefix.
    queue::role()=queue::Role::Emulation;
    ring.hold();
    const auto release=at1_geometry::world_retire.load();
    const auto clock=fixture_frame;
    for(unsigned i=0;i<70;++i) {
        ++fixture_frame;
        release(500+i,2);
    }
    retire(91);
    release(701,1);
    ring.publish_vblank(unsigned(fixture_frame));
    ring.hold();
    release(702,1);
    ps2::post_present();
    release(703,1);
    ring.flush();
    process_until_not_busy(0);
    assert(gpu::world_retirements.back().ranges().back().begin==702);
    process_until_not_busy(0);
    assert(ring.empty());
    unsigned delivered=0;
    for(unsigned i=1;i<gpu::world_retirements.size();++i) {
        for(const auto &item:gpu::world_retirements[i].ranges()) {
            if(delivered<70) {
                const auto time=scene_source::source_time_ns((clock+delivered+1)*(kEeClock/60),kEeClock);
                assert(item.begin==500+delivered && item.bytes==2);
                assert(item.retired.epoch==scene_source::visual_epoch && item.retired.time_ns==time);
            } else {
                assert(gpu::world_retirements[i].ranges().size()==1);
                assert(item.begin==701+delivered-70 && item.bytes==1);
            }
            ++delivered;
        }
    }
    assert(delivered==73 && !gpu::retirements.empty() && gpu::retirements.back()==91);
}

void model_resource_accounting() {
    using Block=at1_geometry::WorldModelMeshes;
    using Batch=at1_geometry::WorldModelBatch;
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    geometry->revision=1;geometry->count=3;geometry->topology=scene_source::WorldTopology::triangles;
    auto meshes=std::make_shared<const Block>(0,37,std::vector<Block::Mesh>{{81,geometry,0}});
    auto material=std::make_shared<const scene_source::WorldMaterial>();
    scene_source::Camera camera;
    camera.identity=7;camera.generation=8;camera.sample=9;
    const auto submit=at1_geometry::world_batch_submit.load();
    const auto publish=[&](unsigned rows) {
        Batch batch{meshes,11,0,0,camera,{},{}};
        for(unsigned i=0;i<rows;++i)batch.append(0,{},material);
        return submit(ee,0,std::move(batch));
    };
    auto &ring = start_emulation(2048);
    for(unsigned i=0;i<1024;++i)assert(publish(1));
    ring.flush();
    ps2::renderer::advance_world_epoch();
    process_until_not_busy(0);

    queue::role()=queue::Role::Emulation;
    for(unsigned i=0;i<512;++i)assert(publish(Block::capacity));
    // A standalone mesh with no program/material bindings remains admissible
    // while all ordered parameter rows are held by independent submissions.
    Batch instance{meshes,12,0,0,camera,{},{}};
    instance.append(0,{},{});
    const auto direct=at1_geometry::world_submit.load();
    assert(direct(ee,0,instance[0]));
    ring.flush();
    std::promise<void> started;
    auto more=std::async(std::launch::async,[&] {
        queue::role()=queue::Role::Emulation;
        started.set_value();
        const bool ok=publish(1);
        ring.flush();
        return ok;
    });
    started.get_future().wait();
    // Every independent set of material rows remains publishable with no renderer.
    assert(more.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    ps2::renderer::advance_world_epoch();
    assert(more.get());
    process_until_not_busy(0);
    assert(ring.empty() && !gpu::drawn.geometry); // old draws retain their publication epoch
    queue::role()=queue::Role::Emulation;
    assert(publish(1));
    ring.flush();
    process_until_not_busy(0);
    assert(gpu::drawn.geometry==geometry && gpu::drawn.material==material && gpu::drawn.resource==81);

    // Scalar draws preserve their original epoch across many unique meshes.
    queue::role()=queue::Role::Emulation;
    auto scalar=instance[0];
    scalar.resource=999;
    for(unsigned i=0;i<512;++i) {
        scalar.geometry=std::make_shared<const scene_source::WorldGeometry>(*geometry);
        assert(direct(ee,0,scalar));
    }
    scalar.geometry=std::make_shared<const scene_source::WorldGeometry>(*geometry);
    ring.flush();
    std::promise<void> scalar_started;
    auto resumed=std::async(std::launch::async,[&] {
        queue::role()=queue::Role::Emulation;
        scalar_started.set_value();
        const bool ok=direct(ee,0,scalar);
        ring.flush();
        return ok;
    });
    scalar_started.get_future().wait();
    assert(resumed.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    ps2::renderer::advance_world_epoch();
    assert(resumed.get());
    process_until_not_busy(0);
    assert(ring.empty() && gpu::drawn.resource==81);
}

void matrix_camera_residency() {
    using Meshes=at1_geometry::WorldModelMeshes;
    using Model=at1_geometry::WorldModelBatch;
    using Retained=at1_geometry::WorldBatchLease;
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    geometry->revision=1;geometry->count=3;geometry->topology=scene_source::WorldTopology::triangles;
    auto meshes=std::make_shared<const Meshes>(0,1,std::vector<Meshes::Mesh>{{17,geometry,0}});
    scene_source::Matrix matrix{};
    const auto publish_camera=[&](unsigned context,float translation) {
        ++fixture_frame;
        matrix[3][0]=translation;
        return *field_camera::hold_matrices(context,matrix,{});
    };
    const auto first=publish_camera(1,0);
    const auto material=std::make_shared<const scene_source::WorldMaterial>();
    Model original{meshes,1,0,0,first,{},{}};
    original.append(0,{},material);
    auto retained=std::make_shared<const Retained>(Retained::Draws{
        std::make_shared<const scene_source::WorldDraw>(original[0])});
    const auto submit=at1_geometry::world_retained_submit.load();
    const auto submit_model=at1_geometry::world_batch_submit.load();
    auto &ring = start_emulation(2048);
    gpu::observe_model_cameras=true;
    assert(submit(ee,0,retained,first,1));
    auto seal=field_camera::seal_visual_cameras(first.time.time_ns+1);
    assert(seal.count==1);
    const auto successor=publish_camera(1,42);
    assert(seal.bindings[0].curve->forward() && seal.bindings[0].curve->forward()->endpoint()==successor);
    std::vector<scene_source::Camera> expected{first};
    std::weak_ptr<const visual_state::CameraCurve> evicted;
    visual_state::CameraBinding sealed_terminal;
    // Each rebinding gets a new generation/cut, even for the same matrices.
    // The FIFO has room for all of them without any graphics consumption.
    for(unsigned i=0;i<768;++i) {
        const auto context=2+i%17;
        auto camera=publish_camera(context,float(context));
        expected.push_back(camera);
        // Identifiers alone do not prove the inline operand is the exact
        // camera captured by the source registration.
        if(i==7)camera.projection[0][0]=73;
        if(i==0)evicted=field_camera::visual_lease(camera);
        if(i==1)sealed_terminal=field_camera::visual_publication(camera)->visual.seal(camera.time.time_ns+1);
        if(i%2) {
            Model model{meshes,1,0,0,camera,{},{}};
            model.append(0,{},material);
            assert(submit_model(ee,0,std::move(model)));
        } else {
            assert(submit(ee,0,retained,camera,fixture_frame));
        }
    }
    assert(evicted.expired() && gpu::retained_cameras.empty());
    ring.flush();
    process_until_not_busy(0);
    assert(gpu::retained_cameras.size()==expected.size());
    const auto &original_camera=gpu::retained_cameras.front();
    assert(original_camera->camera==seal.bindings[0].curve && original_camera->camera_updates==seal.bindings[0].channel);
    scene_source::Camera sampled;
    assert(visual_state::evaluate_camera(sampled,*original_camera,successor.time.time_ns) && sampled==successor);
    assert(gpu::retained_cameras[2]->camera==sealed_terminal.curve && gpu::retained_cameras[2]->camera_updates==sealed_terminal.channel);
    // Both kinds of batch keep every generation and timestamp on either
    // side of the terminal key, including keys from recycled registrations.
    for(unsigned i=1;i<expected.size();++i) {
        const auto &state=*gpu::retained_cameras[i];
        const auto &camera=expected[i];
        assert(state.camera->endpoint()==camera);
        for(const auto time:{camera.time.time_ns-1,camera.time.time_ns,camera.time.time_ns+1}) {
            assert(visual_state::evaluate_camera(sampled,state,time) && sampled==camera);
        }
    }

    // Retain independent camera histories before a focus probe.
    // An intermediate target probe and a genuine timeline cut are not
    // successors to the borrowed first key and must not wait for graphics.
    queue::role()=queue::Role::Emulation;
    reset_source_timeline(fixture_frame);
    constexpr unsigned context=0x10000,other=0x12000,object=0x14000,world=0x16000;
    const auto held=publish_camera(context,0.f);
    const auto held_state=field_camera::visual_snapshot(held);
    const auto original_message_count=gpu::retained_cameras.size();
    assert(submit(ee,0,retained,held,fixture_frame));
    const auto roster=std::make_shared<const at1_geometry::WorldPlacementRoster>(
        at1_geometry::WorldPlacementRoster{retained->draws().front()});
    const auto place=at1_geometry::world_placement_batch_submit.load();
    for(unsigned i=0;i<512;++i) {
        const auto camera=std::make_shared<const scene_source::Camera>(publish_camera(other,float(i+1)));
        assert(place(ee,0,roster,camera,fixture_frame));
    }
    const scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    copy_to_ram(world,identity.data(),sizeof identity);
    copy_to_ram(context+80,identity.data(),sizeof identity);
    // Producer ownership of the queue/camera registry moves to the peer
    // for this check alone. The renderer is stopped.
    auto next_key=std::async(std::launch::async,[&] {
        queue::role()=queue::Role::Emulation;
        const auto serial=field_camera::publication_serial;
        field_camera::publish(ee,context,object,world,field_camera::CameraWrite::focus_probe);
        const auto *probe=field_camera::find(context);
        assert(probe && probe->sample==serial+1 && probe->view==identity);
        const auto fresh_epoch=reset_source_timeline(fixture_frame);
        const auto new_camera=publish_camera(context,0.f);
        assert(new_camera.time.epoch==fresh_epoch && held.time.epoch!=fresh_epoch);
        assert(submit(ee,0,retained,new_camera,fixture_frame));
        // Even an otherwise unchanged matrix must not be returned from the
        // old display timeline.
        matrix[3][0]=512.f;
        const auto *same=field_camera::hold_matrices(other,matrix,{});
        assert(same && same->time.epoch==fresh_epoch);
        ring.flush();
        return new_camera;
    });
    assert(next_key.wait_for(std::chrono::seconds(2))==std::future_status::ready &&
           "focus probe or timeline reset waited for an obsolete camera history");
    const auto new_camera=next_key.get();
    process_until_not_busy(1000);
    assert(ring.empty() && gpu::retained_cameras.size()==original_message_count+514);
    const auto &old_draw=gpu::retained_cameras[original_message_count];
    const auto &new_draw=gpu::retained_cameras.back();
    assert(old_draw->camera==held_state->camera && !old_draw->camera->forward() && old_draw->camera->endpoint()==held);
    assert(new_draw->camera->endpoint()==new_camera && new_draw->camera_updates!=old_draw->camera_updates);
}

void retained_versions(bool replace_camera) {
    using Batch=at1_geometry::WorldBatchLease;
    auto &ring = start_emulation(2048);
    gpu::observe_retained=true;
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    geometry->revision=1;geometry->count=3;geometry->topology=scene_source::WorldTopology::triangles;
    scene_source::Camera camera;
    camera.identity=1;camera.generation=1;camera.sample=1;
    scene_source::WorldDraw part;
    part.resource=1;part.lifetime=1;part.geometry=geometry;
    part.source.version=scene_source::qmap_version;part.source.kind=scene_source::qmap_quad;
    part.source.camera=camera;
    std::vector<std::shared_ptr<const Batch>> batches;
    for(unsigned i=0;i<512;++i) {
        part.instance=i+1;
        if(!replace_camera)part.geometry=std::make_shared<const scene_source::WorldGeometry>(*geometry);
        batches.push_back(std::make_shared<const Batch>(
            Batch::Draws{std::make_shared<const scene_source::WorldDraw>(part)}));
    }
    const auto submit=at1_geometry::world_retained_submit.load();
    const auto start=ring.producer_position();
    for(unsigned i=0;i<1024;++i) {
        scene_source::WorldMaterial material;
        material.values.fields=scene_source::WorldMaterialValues::fog_color;
        material.values.fog_color_value=i;
        publish(material);
        camera.sample=1+i/2;
        assert(submit(ee,0,batches[i%512],camera,i+2000));
    }
    assert(ring.producer_position()-start==1024);
    // Detached cameras are already present inline. A new roster should
    // charge its backing geometry, not pretend every wrapper is another mesh.
    screen_source::TriangleRun fan;
    fan.draw.count=3;
    fan.draw.topology=scene_source::WorldTopology::triangles;
    fan.vertices.resize(3);
    fan.grid.reserve(1000); // spare storage on an inactive arm
    assert(screen_source::submit_run.load()(ee,std::move(fan)));
    auto first=*batches.front()->draws().front();
    if(!replace_camera)first.geometry=std::make_shared<const scene_source::WorldGeometry>(*geometry);
    auto next_batch=std::make_shared<const Batch>(Batch::Draws{std::make_shared<const scene_source::WorldDraw>(first)});
    if(replace_camera)++camera.sample;
    std::weak_ptr<const Batch> last=batches.back();
    batches.clear();
    assert(!last.expired() && gpu::retained_draws.empty());
    ring.flush();
    std::promise<void> started;
    auto next=std::async(std::launch::async,[&] {
        queue::role()=queue::Role::Emulation;
        started.set_value();
        return submit(ee,0,next_batch,camera,3024);
    });
    started.get_future().wait();
    // Both an inline camera edit and a genuinely new mesh publish while graphics is stopped.
    assert(next.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    assert(gpu::retained_cameras.empty());
    assert(next.get());
    process_until_not_busy(0);
    assert(last.expired() && gpu::retained_draws.size()==1025);
    assert(gpu::retained_cameras.size()==1025 && gpu::retained_cameras.front() &&
           gpu::retained_cameras[0]==gpu::retained_cameras[1]);
    for(unsigned i=0;i<1024;++i)
        assert(gpu::retained_cameras[i]->camera->end_sample()==i/2+1);
    assert(gpu::retained_cameras.back()->camera->endpoint()==camera &&
           !gpu::retained_cameras.back()->camera_updates);
    const std::array<std::uint64_t,3> final_draw{1,camera.sample,3024};
    assert(gpu::retained_draws.back()==final_draw);
    for(unsigned i=0;i<1024;++i) {
        const std::array<std::uint64_t,3> expected{i%512+1,i/2+1,i+2000};
        assert(gpu::retained_draws[i]==expected);
    }
}


void retained_parameter_edits() {
    using Batch=at1_geometry::WorldBatchLease;
    auto &ring = start_emulation(1024);
    gpu::observe_retained=true;
    const auto submit=at1_geometry::world_retained_submit.load();
    scene_source::Camera camera;
    camera.identity=7;camera.generation=3;camera.sample=19;
    scene_source::WorldGeometry mesh;
    mesh.revision=1;mesh.count=3;mesh.topology=scene_source::WorldTopology::triangles;
    constexpr unsigned width=at1_geometry::WorldModelMeshes::capacity,edits=48;

    const auto build=[&](unsigned base) {
        Batch::Draws draws;
        for(unsigned row=0;row<width;++row) {
            auto part=std::make_shared<scene_source::WorldDraw>();
            part->resource=1;part->lifetime=1;part->instance=base+row;
            part->geometry=std::make_shared<const scene_source::WorldGeometry>(mesh);
            part->source.version=scene_source::qmap_version;part->source.kind=scene_source::qmap_quad;
            part->source.camera=camera;
            draws.push_back(std::move(part));
        }
        return std::make_shared<const Batch>(std::move(draws));
    };
    auto first=build(1);
    auto second=build(width+1);
    assert(submit(ee,0,first,camera,1));
    for(unsigned i=1;i<=edits;++i) {
        auto updated=first->draws();
        auto row=std::make_shared<scene_source::WorldDraw>(*updated.back());
        auto material=std::make_shared<scene_source::WorldMaterial>();
        material->revision=1000+i;
        row->material=std::move(material);
        updated.back()=std::move(row);
        first=std::make_shared<const Batch>(std::move(updated),first.get());
        assert(submit(ee,0,first,camera,i+1));
    }
    assert(submit(ee,0,second,camera,edits+2));
    // A new geometry version remains publishable with both prior sets pinned.
    auto updated=first->draws();
    auto row=std::make_shared<scene_source::WorldDraw>(*updated.back());
    const auto final_geometry=std::make_shared<const scene_source::WorldGeometry>(mesh);
    row->geometry=final_geometry;
    updated.back()=std::move(row);
    const auto replacement=std::make_shared<const Batch>(std::move(updated),first.get());
    first.reset();
    second.reset();
    ring.flush();

    std::promise<void> started;
    auto next=std::async(std::launch::async,[&] {
        queue::role()=queue::Role::Emulation;
        started.set_value();
        const auto accepted=submit(ee,0,replacement,camera,edits+3);
        ring.flush();
        return accepted;
    });
    started.get_future().wait();
    assert(next.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    assert(next.get());
    process_until_not_busy(1000);
    assert(ring.empty() && gpu::retained_draws.size()==std::size_t(width)*(edits+3));
    for(unsigned frame=1;frame<=edits+3;++frame)for(unsigned row=0;row<width;++row) {
        const auto index=(frame-1)*width+row;
        const std::array<std::uint64_t,3> expected{
            1+row+(frame==edits+2 ? width : 0),camera.sample,frame};
        const auto revision=row==width-1 && frame>1 && frame!=edits+2 ?
            1000+std::min(frame-1,edits) : 0;
        assert(gpu::retained_draws[index]==expected && gpu::retained_material_versions[index]==revision);
    }
    assert(gpu::drawn.geometry==final_geometry);
}

void retained_with_pending_direct_block() {
    using Meshes=at1_geometry::WorldModelMeshes;
    using Model=at1_geometry::WorldModelBatch;
    using Retained=at1_geometry::WorldBatchLease;
    auto &ring = start_emulation(16);
    scene_source::Camera camera;
    camera.identity=7;camera.generation=3;camera.sample=19;
    scene_source::WorldGeometry mesh;
    mesh.revision=1;mesh.count=3;mesh.topology=scene_source::WorldTopology::triangles;
    const auto geometry=[&] {return std::make_shared<const scene_source::WorldGeometry>(mesh);};
    using Draw=scene_source::WorldDraw;
    const auto create=[&](unsigned first,unsigned count) {
        Retained::Draws draws;
        for(unsigned i=0;i<count;++i) {
            auto row=std::make_shared<Draw>();
            row->instance=row->resource=first+i;row->lifetime=1;row->geometry=geometry();
            row->source.version=scene_source::qmap_version;row->source.kind=scene_source::qmap_quad;
            row->source.camera=camera;
            draws.push_back(std::move(row));
        }
        return std::make_shared<const Retained>(std::move(draws));
    };
    auto shared=geometry();
    auto block=std::make_shared<const Meshes>(0,1,std::vector<Meshes::Mesh>{{700,shared,0}});
    Model direct{block,2,0,0,camera,{},{}};
    direct.append(0,{},{});
    const auto row=std::make_shared<const Draw>(direct[0]);
    auto alias=std::make_shared<const Retained>(Retained::Draws{row},nullptr,block);
    auto wrong=std::make_shared<Draw>(*row);wrong->geometry=geometry();
    try { (void)Retained(Retained::Draws{wrong},alias.get(),block);assert(false); }
    catch(const std::invalid_argument &) {}

    const auto post=at1_geometry::world_retained_submit.load();
    gpu::observe_retained=true;
    gpu::observe_direct_on_retained=true;
    assert(post(ee,0,create(1,256),camera,1));
    assert(post(ee,0,create(257,255),camera,2));
    assert(at1_geometry::world_batch_submit.load()(ee,0,std::move(direct)));
    ring.flush();
    const auto drain = [] { process_until_not_busy(1000); };
    const auto launch=[&](const std::shared_ptr<const Retained> &draws,unsigned frame) {
        return std::async(std::launch::async,[&,draws,frame] {
            queue::role()=queue::Role::Emulation;
            const auto admitted=post(ee,0,draws,camera,frame);
            ring.flush();
            return admitted;
        });
    };
    auto using_existing=launch(alias,4);
    assert(using_existing.wait_for(std::chrono::seconds(2))==std::future_status::ready && using_existing.get());

    auto cold=create(900,1);
    const auto unqueued=std::make_shared<const Meshes>(899,1,
        std::vector<Meshes::Mesh>{{900,cold->draws().front()->geometry,0}});
    auto fresh=launch(std::make_shared<const Retained>(cold->draws(),nullptr,unqueued),5);
    assert(fresh.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    drain();
    assert(fresh.get());
    drain();
    assert(ring.empty() && gpu::retained_draws.size()==514);
    assert(gpu::retained_draws[511][0]==row->instance && gpu::retained_draws[512][0]==row->instance);
    assert(gpu::retained_draws[512][2]==4 && gpu::retained_draws[513][0]==900 && gpu::retained_draws[513][2]==5);
}

auto placement_part() {
    auto geometry = std::make_shared<scene_source::WorldGeometry>();
    geometry->revision = 1;
    geometry->count = 3;
    geometry->topology = scene_source::WorldTopology::triangles;
    scene_source::WorldDraw part;
    part.resource = 1;
    part.instance = 21;
    part.lifetime = 1;
    part.geometry = geometry;
    part.source.version = scene_source::qmap_version;
    part.source.kind = scene_source::actor_strip;
    part.image_source = image_a;
    part.tex0 = tex0;
    return std::pair{std::move(geometry), std::move(part)};
}

void actor_placements() {
    start_emulation(8);
    auto [geometry, part] = placement_part();
    part.actor_opacity=96;
    auto first=std::make_shared<const scene_source::WorldDraw>(part);
    part.instance=22;part.actor_opacity=60;
    auto second=std::make_shared<const scene_source::WorldDraw>(part);
    auto roster=std::make_shared<const at1_geometry::WorldPlacementRoster>(
        at1_geometry::WorldPlacementRoster{first,second});
    scene_source::Camera sample;
    sample.identity=2;sample.generation=3;sample.sample=4;
    auto camera=std::make_shared<const scene_source::Camera>(sample);
    scene_source::WorldActorPose pose;
    pose.anchor={5,6,7,1};
    pose.billboard={{{1,0,0,0},{0,1,0,0},{0,0,1,0}}};
    pose.rgba=0x7f102030u;
    const auto submit=at1_geometry::world_actor_submit.load();
    assert(submit(ee,0,roster,camera,0,pose));
    pose.anchor[0]=14;
    pose.rgba=0x60112233u;
    assert(submit(ee,0,roster,camera,91,pose));
    drain_commands();
    const auto &recorded=gpu::actor_draws;
    assert(recorded.size()==4 && recorded[0].instance==21 && recorded[1].instance==22 &&
           recorded[2].instance==21 && recorded[3].instance==22);
    assert(recorded[0].frame==0 && recorded[2].frame==91 && recorded[3].source.camera.sample==sample.sample);
    assert(recorded[0].anchor[0]==5 && recorded[2].anchor[0]==14 &&
           recorded[0].billboard==pose.billboard);
    assert(recorded[0].tint==0x5f102030u && recorded[1].tint==0x3b102030u &&
           recorded[2].tint==0x48112233u && recorded[3].tint==0x2d112233u);
    assert(recorded[2].image_source==image_a && recorded[2].geometry==geometry &&
           first->anchor==scene_source::Vector{} && first->tint==0x80808080u);
    pose.anchor[0]=std::numeric_limits<float>::quiet_NaN();
    assert(!submit(ee,0,roster,camera,92,pose) && recorded.size()==4);
    assert(at1_geometry::world_placement_batch_submit.load()(ee,0,roster,camera,93));
    drain_commands();
    assert(gpu::drawn.tint==second->tint && gpu::drawn.anchor==second->anchor && recorded.size()==4);

    // Battle bodies use ordered parts, sometimes split by a material callback.
    // Their matrix camera can stay unchanged for many ticks. The actor moves
    // on EE time, while each part's already modulated tint belongs to its cel.
    const auto ordered=at1_geometry::world_ordered_part_submit.load();
    const auto finish=at1_geometry::finish_world_placements.load();
    gpu::observe_retained=true;
    part.source.kind=scene_source::actor_sprite;
    part.billboard=pose.billboard;
    part.actor_opacity=128;
    const auto body=[&](unsigned address,float x,std::uint64_t life,bool split=false) {
        part.anchor={x,0,0,1};
        part.lifetime=life;
        for(unsigned i=0;i<2;++i) {
            part.instance=part.resource=(std::uint64_t(0x42482000u+i)<<32)|address;
            part.actor_local_revision=fixture_frame*2+i;
            part.tint=i ? 0x40706050u : 0x80203040u;
            assert(ordered(ee,address,std::make_shared<const scene_source::WorldDraw>(part),camera,fixture_frame));
            if(split && !i)finish();
        }
        finish();
        return scene_source::source_time_ns(ps2::now(),kEeClock);
    };
    const auto a=body(100,10,1);
    body(200,40,2);
    ++fixture_frame;
    ++sample.sample; // another publication within the same camera generation
    camera=std::make_shared<const scene_source::Camera>(sample);
    const auto b=body(100,18,1,true);
    body(200,20,2);
    drain_commands();
    const auto &states=gpu::retained_cameras;
    assert(states.size()==8 && states[4]==states[5] && states[6]==states[7]);
    const auto position=[&](unsigned row,std::int64_t time) {
        auto draw=gpu::drawn;
        draw.placement_visual=states.at(row);
        draw.tint=0x40706050u;
        const auto sampled=visual_state::evaluate(draw,time);
        assert(sampled.tint==draw.tint);
        return sampled.anchor[0];
    };
    // The second publication is active. Sample the preceding source tick
    // at 120 Hz, then request the exact source endpoint without interpolation.
    host_presentation::VisualClock clock;
    const auto host=host_presentation::VisualClock::Clock::time_point(std::chrono::seconds(1));
    clock.publish(1,b,1'000'000'000,b-a);
    assert(position(4,clock.sample(host).time_ns)==10);
    const auto half=host+std::chrono::nanoseconds((b-a)/2);
    const auto mid=clock.sample(half).time_ns;
    assert(std::abs(position(5,mid)-14)<1e-5f && std::abs(position(6,mid)-30)<1e-5f);
    assert(position(4,clock.sample(half,false).time_ns)==18);
    ++fixture_frame;
    body(100,50,3);
    ++sample.generation;
    ++sample.sample;
    camera=std::make_shared<const scene_source::Camera>(sample);
    const auto c=body(200,70,2);
    drain_commands();
    assert(position(8,(b+c)/2)==50); // fresh occupant, no trajectory from the old allocation
    assert(position(10,c-1)==20 && position(10,c)==70); // cut with the matrix camera
}

void shared_placement_inputs() {
    auto &ring = start_emulation(4, true);
    auto [geometry, part] = placement_part();
    part.actor_opacity=96;
    auto first=std::make_shared<const scene_source::WorldDraw>(part);
    part.instance=22;part.actor_opacity=60;
    auto second=std::make_shared<const scene_source::WorldDraw>(part);
    auto roster=std::make_shared<const at1_geometry::WorldPlacementRoster>(
        at1_geometry::WorldPlacementRoster{first,second});
    std::weak_ptr<const at1_geometry::WorldPlacementRoster> roster_owner=roster;
    scene_source::Camera sample;
    sample.identity=2;sample.generation=3;sample.sample=4;
    auto camera=std::make_shared<const scene_source::Camera>(sample);
    scene_source::WorldActorPose pose;
    pose.anchor={5,6,7,1};
    pose.billboard={{{1,0,0,0},{0,1,0,0},{0,0,1,0}}};
    pose.rgba=0x7f102030u;
    gpu::observe_retained=true;
    constexpr unsigned count=600;
    // Each of these alone exceeds the old 512 per-run credit limit.
    // The renderer is stopped throughout publication. 600 immutable roster
    // versions share the same two parts and the same underlying mesh. Their
    // detached camera values do not require a separate EE history budget.
    for(unsigned i=0;i<count;++i) {
        sample.sample=4+i;
        sample.view[3][0]=float(i)*.25f;
        const auto view=std::make_shared<const scene_source::Camera>(sample);
        pose.anchor[0]=float(i);
        const auto wrapper=i ? std::make_shared<const at1_geometry::WorldPlacementRoster>(*roster) : roster;
        assert(at1_geometry::world_actor_submit.load()(ee,0,wrapper,view,i+100,pose));
        assert(at1_geometry::world_placement_batch_submit.load()(ee,0,wrapper,view,i+100));
        assert(at1_geometry::world_placement_submit.load()(ee,0,first,view,false));
    }
    roster.reset();
    assert(!roster_owner.expired() && gpu::retained_draws.empty());
    ring.flush();
    process_until_not_busy(1000);
    assert(ring.empty() && roster_owner.expired());
    assert(gpu::actor_draws.size()==count*2 && gpu::retained_draws.size()==count*5);
    for(unsigned i=0;i<count;++i) {
        const auto sample=4u+i;
        for(unsigned j=0;j<4;++j) {
            const std::array<std::uint64_t,3> expected{21u+j%2,sample,i+100u};
            assert(gpu::retained_draws[i*5+j]==expected);
        }
        const std::array<std::uint64_t,3> single{21,sample,sample};
        assert(gpu::retained_draws[i*5+4]==single);
        for(unsigned j=0;j<5;++j) {
            const auto &state=gpu::retained_cameras[i*5+j];
            assert(state && state->camera && !state->camera_updates &&
                   state->camera->end_sample()==sample &&
                   state->camera->endpoint().view[3][0]==float(i)*.25f);
        }
        for(unsigned j=0;j<2;++j) {
            const auto &draw=gpu::actor_draws[2*i+j];
            assert(draw.anchor[0]==float(i) && draw.frame==i+100 &&
                   draw.geometry==geometry && draw.source.camera.sample==sample);
        }
    }

    // A room range retains immutable geometry independently
    // of texture edits. 600 distinct binding tables must fit while the
    // renderer is stopped, and each draw must use exactly its own table.
    queue::role()=queue::Role::Emulation;
    using Roster=at1_geometry::WorldRoomRoster;
    std::vector<scene_source::RoomPlacement> placements(2);
    placements[0].instance=80;placements[1].instance=81;
    placements[1].binding=1;
    auto room=std::make_shared<Roster>();
    room->room=std::make_shared<const scene_source::RoomVisibility>(std::move(placements));
    room->bindings.push_back(Roster::Binding{10,{},{}});
    room->bindings.push_back(Roster::Binding{20,{},{}});
    std::weak_ptr<const Roster> room_owner=room;
    for(unsigned i=0;i<count;++i) {
        scene_source::WorldRoomView view{};
        auto table=i ? std::make_shared<Roster>(*room) : room;
        if(i)table->bindings[1]->tex0=20+i;
        view.visibility=table->room;view.fog=float(i);
        assert(at1_geometry::world_room_submit.load()(ee,table,camera,0,2,view));
    }
    const auto visibility=room->room;
    room.reset();
    assert(!room_owner.expired() && gpu::room_draws.empty());
    ring.flush();
    process_until_not_busy(1000);
    assert(ring.empty() && room_owner.expired() && gpu::room_draws.size()==2*count);
    for(unsigned i=0;i<count;++i)for(unsigned j=0;j<2;++j) {
        const auto &draw=gpu::room_draws[i*2+j];
        assert(draw.instance==80+j && draw.segment_member==j && draw.tex0==(j ? 20+i : 10) &&
               draw.camera==4 && draw.fog==float(i));
    }

    // Every placement author carries the complete initial matrix. Recycle
    // registrations while graphics is stopped, including one real successor
    // whose curve must remain readable after its slot has been reclaimed.
    queue::role()=queue::Role::Emulation;
    reset_source_timeline(fixture_frame);
    gpu::retained_draws.clear();
    gpu::retained_cameras.clear();
    gpu::room_draws.clear();
    roster=std::make_shared<const at1_geometry::WorldPlacementRoster>(
        at1_geometry::WorldPlacementRoster{first,second});
    room=std::make_shared<Roster>();
    room->room=visibility;
    room->bindings={Roster::Binding{10,{},{}},Roster::Binding{20,{},{}}};
    const auto submit_part=at1_geometry::world_placement_submit.load();
    const auto submit_run=at1_geometry::world_placement_batch_submit.load();
    const auto submit_actor=at1_geometry::world_actor_submit.load();
    const auto submit_room=at1_geometry::world_room_submit.load();
    std::vector<scene_source::Camera> originals;
    scene_source::Camera successor;
    scene_source::Matrix matrix{};
    for(unsigned i=0;i<540;++i) {
        ++fixture_frame;
        matrix[3][0]=float(i);
        const auto context=0x2000+unsigned(i%17);
        const auto key=*field_camera::hold_matrices(context,matrix,{});
        originals.push_back(key);
        const auto lease=std::make_shared<const scene_source::Camera>(key);
        scene_source::WorldRoomView aperture{};
        aperture.visibility=room->room;aperture.fog=float(i);
        assert(submit_actor(ee,0,roster,lease,fixture_frame,pose));
        assert(submit_run(ee,0,roster,lease,fixture_frame));
        assert(submit_part(ee,0,first,lease,false));
        assert(submit_part(ee,0,first,lease,true));
        assert(submit_part(ee,0,second,lease,true));
        assert(submit_room(ee,room,lease,0,2,aperture));
        if(!i) {
            ++fixture_frame;
            matrix[3][0]=42.f;
            successor=*field_camera::hold_matrices(context,matrix,{});
        }
    }
    assert(gpu::retained_cameras.empty());
    ring.flush();
    process_until_not_busy(0);
    constexpr std::array<std::uint64_t,9> order{21,22,21,22,21,21,22,80,81};
    assert(ring.empty() && gpu::retained_cameras.size()==originals.size()*order.size());
    assert(gpu::room_draws.size()==2*originals.size());
    for(unsigned i=0;i<originals.size();++i) {
        for(unsigned j=0;j<order.size();++j) {
            const auto idx=i*order.size()+j;
            const auto &state=gpu::retained_cameras[idx];
            const auto &expected=i ? originals[i] : successor;
            scene_source::Camera sampled;
            assert(gpu::retained_draws[idx][0]==order[j] && state && state->camera &&
                   state->camera->endpoint()==originals[i]);
            assert(visual_state::evaluate_camera(sampled,*state,expected.time.time_ns+1) && sampled==expected);
        }
        assert(gpu::room_draws[2*i].fog==float(i) && gpu::room_draws[2*i+1].tex0==20);
    }
    // A 600-mesh roster overlaps its successor in 598 meshes. Queue both
    // and a disjoint roster before consuming any rows.
    queue::role()=queue::Role::Emulation;
    gpu::retained_draws.clear();
    auto big=std::make_shared<at1_geometry::WorldPlacementRoster>();
    const auto new_mesh=[&](unsigned id) {
        auto row=std::make_shared<scene_source::WorldDraw>(*first);
        row->instance=id;
        row->geometry=std::make_shared<const scene_source::WorldGeometry>(*geometry);
        return std::shared_ptr<const scene_source::WorldDraw>(std::move(row));
    };
    for(unsigned i=0;i<600;++i)big->push_back(new_mesh(3000+i));
    auto overlapping=std::make_shared<at1_geometry::WorldPlacementRoster>(big->begin()+2,big->end());
    overlapping->push_back(new_mesh(3600));
    overlapping->push_back(new_mesh(3601));
    const auto extra=std::make_shared<const at1_geometry::WorldPlacementRoster>(
        at1_geometry::WorldPlacementRoster{new_mesh(3602)});
    assert(submit_run(ee,0,big,camera,2500));
    ring.flush();
    std::promise<void> issued;
    auto next=std::async(std::launch::async,[&] {
        queue::role()=queue::Role::Emulation;
        issued.set_value();
        assert(submit_actor(ee,0,overlapping,camera,2501,pose));
        assert(submit_run(ee,0,extra,camera,2502));
        ring.flush();
    });
    issued.get_future().wait();
    assert(next.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    next.get();
    process_until_not_busy(1000);
    assert(gpu::retained_draws.size()==1201 && ring.empty());
    for(unsigned i=0;i<600;++i) {
        assert(gpu::retained_draws[i][0]==3000+i && gpu::retained_draws[i][2]==2500);
        assert(gpu::retained_draws[600+i][0]==3002+i && gpu::retained_draws[600+i][2]==2501);
    }
    assert(gpu::retained_draws.back()[0]==3602 && gpu::retained_draws.back()[2]==2502);

    // A tail owning one more distinct mesh publishes before any prefix is drawn.
    queue::role()=queue::Role::Emulation;
    gpu::retained_draws.clear();
    for(unsigned i=0;i<256;++i) {
        const auto lease=std::make_shared<const at1_geometry::WorldPlacementRoster>(
            at1_geometry::WorldPlacementRoster{new_mesh(2*i+1000),new_mesh(2*i+1001)});
        assert(submit_run(ee,0,lease,camera,2000+i));
    }
    ring.flush();
    const auto tail=std::make_shared<const at1_geometry::WorldPlacementRoster>(
        at1_geometry::WorldPlacementRoster{new_mesh(1512)});
    std::promise<void> started;
    auto producer=std::async(std::launch::async,[&] {
        queue::role()=queue::Role::Emulation;
        started.set_value();
        const auto accepted=submit_run(ee,0,tail,camera,2256);
        ring.flush();
        return accepted;
    });
    started.get_future().wait();
    assert(producer.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    assert(producer.get());
    process_until_not_busy(1000);
    assert(ring.empty() && gpu::retained_draws.size()==513);
    for(unsigned i=0;i<513;++i) {
        const std::array<std::uint64_t,3> expected{1000u+i,4,2000u+i/2};
        assert(gpu::retained_draws[i]==expected);
    }

}

void shared_open_placement_runs() {
    auto &ring = start_emulation(4, true);
    auto [geometry, part] = placement_part();
    const auto first=std::make_shared<const scene_source::WorldDraw>(part);
    part.instance=22;
    auto fog=std::make_shared<scene_source::WorldMaterial>();
    fog->values.fields=scene_source::WorldMaterialValues::fog_color;
    fog->values.fog_color_value=0x9abcde;
    part.material=fog;
    const auto second=std::make_shared<const scene_source::WorldDraw>(part);
    part.material.reset();
    part.instance=23;
    const auto third=std::make_shared<const scene_source::WorldDraw>(part);
    part.instance=24;
    const auto alternate=std::make_shared<const scene_source::WorldDraw>(part);
    scene_source::Camera sample;
    sample.identity=2;sample.generation=3;sample.sample=4;
    const auto camera=std::make_shared<const scene_source::Camera>(sample);
    const auto submit=at1_geometry::world_ordered_part_submit.load();
    const auto finish=at1_geometry::finish_world_placements.load();
    gpu::observe_retained=true;
    constexpr unsigned count=600;
    const auto start=ring.producer_position();
    // Every run has the same immutable prefix, with occasional suffix edits.
    // The old opaque credit could admit only 512 runs without a consumer.
    ring.hold();
    for(unsigned i=0;i<count;++i) {
        scene_source::WorldMaterial prefix;
        prefix.values.fields=scene_source::WorldMaterialValues::fog_color;
        prefix.values.fog_color_value=i;
        if(!(i%2)) {
            auto &ctx=prefix.values.contexts[1];
            ctx.fields=scene_source::WorldMaterialContext::blend;
            ctx.blend_value=700+i;
        }
        publish(prefix);
        assert(submit(ee,7,first,camera,i+100));
        assert(submit(ee,7,second,camera,i+100));
        assert(submit(ee,7,i%13 ? third : alternate,camera,i+100));
        finish();
    }
    assert(ring.producer_position()-start==count && gpu::retained_draws.empty());
    ring.flush();
    // A resumed run must keep the second member's material for the third.
    process_until_not_busy(0);
    assert(ring.empty() && gpu::retained_draws.size()==count*3);
    for(unsigned i=0;i<count;++i) {
        const std::array<std::uint64_t,3> one{21,4,i+100};
        const std::array<std::uint64_t,3> two{22,4,i+100};
        const std::array<std::uint64_t,3> three{i%13 ? 23u : 24u,4,i+100};
        for(unsigned j=0;j<3;++j) {
            const auto [fog,blend]=gpu::retained_fog_and_blend[i*3+j];
            assert(fog==(j ? 0x9abcdeu : i) && blend==700+i-i%2);
        }
        assert(gpu::retained_draws[i*3]==one && gpu::retained_draws[i*3+1]==two &&
               gpu::retained_draws[i*3+2]==three);
    }

    // More than 512 distinct placements and materials share a single mesh.
    // The stopped renderer cannot retire credits before these all publish;
    // pruning the source index cannot discard a live material.
    queue::role()=queue::Role::Emulation;
    ring.hold();
    std::weak_ptr<const scene_source::WorldMaterial> first_material;
    for(unsigned i=0;i<count;++i) {
        part.instance=2000+i;
        auto material=std::make_shared<scene_source::WorldMaterial>();
        material->revision=3000+i;
        if(!i)first_material=material;
        part.material=std::move(material);
        assert(submit(ee,8,std::make_shared<const scene_source::WorldDraw>(part),camera,1600+i));
        finish();
    }
    part.material.reset();
    assert(gpu::retained_draws.size()==count*3 && !first_material.expired());
    ring.flush();
    process_until_not_busy(1000);
    assert(ring.empty() && gpu::retained_draws.size()==count*4 && first_material.expired());
    for(unsigned i=0;i<count;++i) {
        const std::array<std::uint64_t,3> expected{2000u+i,4,1600u+i};
        assert(gpu::retained_draws[count*3+i]==expected && gpu::retained_material_versions[count*3+i]==3000+i);
    }

    // Append two independent meshes to the same open tail after 511 other meshes.
    // Their source frame is shared, so the ordered tail remains a single marker.
    queue::role()=queue::Role::Emulation;
    ring.hold();
    for(unsigned i=0;i<512;++i) {
        part.instance=1000+i;
        part.geometry=std::make_shared<scene_source::WorldGeometry>(*geometry);
        auto input=std::make_shared<const scene_source::WorldDraw>(part);
        assert(submit(ee,8,input,camera,900+i));
        if(i!=511)finish();
    }
    part.instance=1512;
    part.geometry=std::make_shared<scene_source::WorldGeometry>(*geometry);
    auto extra_material=std::make_shared<scene_source::WorldMaterial>();
    extra_material->revision=4001;
    std::weak_ptr<const scene_source::WorldMaterial> last_material=extra_material;
    part.material=std::move(extra_material);
    auto extra=std::make_shared<const scene_source::WorldDraw>(part);
    part.material.reset();
    const auto before=ring.producer_position();
    std::promise<void> started;
    auto producer=std::async(std::launch::async,[&] {
        queue::role()=queue::Role::Emulation;
        started.set_value();
        const auto accepted=submit(ee,8,extra,camera,1411);
        extra.reset();
        finish();
        ring.flush();
        return accepted;
    });
    started.get_future().wait();
    assert(producer.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    assert(producer.get());
    assert(ring.producer_position()==before && !last_material.expired());
    process_until_not_busy(1000);
    assert(ring.empty() && gpu::retained_draws.size()==count*4+513);
    assert(gpu::retained_material_versions.back()==4001);
    gpu::drawn.material.reset(); // the test painter keeps its last draw for inspection
    assert(!last_material.expired()); // source-side cache owns the recent two-part schedule
    queue::role()=queue::Role::Emulation;
    at1_geometry::world_retire.load()(1,1);
    assert(last_material.expired());
    for(unsigned i=0;i<513;++i) {
        const std::array<std::uint64_t,3> expected{1000u+i,4,900u+std::min(i,511u)};
        assert(gpu::retained_draws[count*4+i]==expected);
    }
}

// Keep the queue producer on this thread. The state request blocks until
// the independent render consumer has taken the transfer in FIFO order.
void transfer_state(state::Stream &stream) {
    const auto expected_waits=gpu::idle_waits+unsigned(stream.loading());
    auto consumer=std::async(std::launch::async,[] {
        while(queue::render().empty())std::this_thread::yield();
        consume_queue();
    });
    ps2::renderer::state(stream);
    consumer.get();
    assert(gpu::idle_waits==expected_waits);
}
void saved_state() {
    display::Owner owner;
    owner.initialize(display_owner,scene_source::world_epoch.load(),spec,scanout);
    const auto turn=owner.turn(1,{true,0x80817263,0});
    publish(turn);
    auto material=texture(0,image_a,palette_a);
    const scene_source::ImageSource mip{at1_tim2_transfer::kNativeSourceBit|0x201ull,0,0};
    material.values.contexts[0].fields|=scene_source::WorldMaterialContext::first_mips;
    material.mip_sources[2]=mip;
    publish(material);
    g_state.fogcol=0x456789;
    const auto prior=display_picture();
    const auto publications=gpu::publications;
    const auto saved_registry=gpu::registry_state;
    state::Writer output;transfer_state(output);

    reset_source_surfaces();drain_commands();
    const auto before_restore=session_timing::session.snapshot(session_timing::Metric::image_publish_gap).samples;
    gpu::registry_state=99;
    gpu::restored_in_order.clear();
    ps2::renderer::advance_world_epoch();drain_commands();
    const auto restore_epoch=scene_source::world_epoch.load();
    state::Reader input(output.out.data(),output.out.size());transfer_state(input);
    using Restore=gpu::RestoreStep;
    assert((gpu::restored_in_order==std::vector{Restore::images,Restore::display,Restore::surfaces}));
    assert(gpu::publications==publications && gpu::restored && gpu::registry_state==saved_registry);
    assert(gpu::restored->resources->epoch==restore_epoch && gpu::restored->present_color()==turn.present_color());
    assert(display_picture().native_color==prior.native_color);
    const auto restored_image=session_timing::session.snapshot(session_timing::Metric::image_publish_gap);
    assert(restored_image.samples==before_restore+1);
    bool found_restored=false;
    for (const auto &entry:restored_image.worst)
        found_restored |= entry.image.lifetime==turn.resources->lifetime && entry.image.epoch==restore_epoch;
    assert(found_restored);
    draw(0);
    assert(gpu::raster.fogcol==0x456789 && gpu::raster.ctx[0].native_color==turn.draw_color().value);
    assert(gpu::drawn.image_source==image_a && gpu::drawn.palette_source==palette_a && gpu::drawn.mip_sources[2]==mip);

    reset_source_surfaces();drain_commands();assert(!display_picture());
    state::Writer inactive;transfer_state(inactive);
    owner.initialize(display_owner,restore_epoch,spec,scanout);
    publish(owner.turn(0,{true,0x80615243,0},true));
    state::Reader without_display(inactive.out.data(),inactive.out.size());transfer_state(without_display);
    assert(!display_picture() && !gpu::restored);
    assert(!source_texture(0).image && !source_texture_mips(0)[2]);
}
}
void check_screen_source();
void check_screen_aperture_observation();
void check_battle_number_materials();
void check_queued_battle_draws();
void check_shared_ui_ink();
void check_queued_screen_fan();
void check_inline_screen_and_numbers();
void check_inline_screen_atlas();
int main(int argc,char **argv) {
    assert(argc==2);
    ps2::init_graphics();
#ifdef AT1_RETAIL_EFFECT_LEAF
    if(std::string_view(argv[1])=="retail-effect") {retail_effect_batch();return 0;}
#endif
    if (std::string_view(argv[1])=="scene-every-tick") {scene_residency(1);return 0;}
    if (std::string_view(argv[1])=="scene-half-rate") {scene_residency(2);return 0;}
    if (std::string_view(argv[1])=="rectangle-parts-scene") {rectangle_parts_scene();return 0;}
    if (std::string_view(argv[1])=="writer-dependencies") {writer_dependencies();return 0;}
    if (std::string_view(argv[1])=="scene-residency") {scene_residency();return 0;}
    if (std::string_view(argv[1])=="latest-scene") {latest_scene(false);return 0;}
    if (std::string_view(argv[1])=="exact-scene") {latest_scene(true);return 0;}
    if (std::string_view(argv[1])=="matrix-cameras") {matrix_camera_residency();return 0;}
    if (std::string_view(argv[1])=="model-resources") {model_resource_accounting();return 0;}
    if (std::string_view(argv[1])=="model") {model_batch_contract();model_batch_motion();return 0;}
    if (std::string_view(argv[1])=="retained") {retained_versions(false);return 0;}
    if (std::string_view(argv[1])=="retained-edits") {retained_parameter_edits();return 0;}
    if (std::string_view(argv[1])=="retained-direct") {retained_with_pending_direct_block();return 0;}
    if (std::string_view(argv[1])=="retained-camera") {retained_versions(true);return 0;}
    if (std::string_view(argv[1])=="room") {room_ranges();return 0;}
    if (std::string_view(argv[1])=="placement-inputs") {shared_placement_inputs();return 0;}
    if (std::string_view(argv[1])=="placement-runs") {shared_open_placement_runs();return 0;}
    if (std::string_view(argv[1])=="ink") {check_shared_ui_ink();return 0;}
    if (std::string_view(argv[1])=="effects") {queued_effects();return 0;}
    if (std::string_view(argv[1])=="capture") {queued_capture();return 0;}
    if (std::string_view(argv[1])=="capture-epochs") {capture_across_world_epochs();return 0;}
    if (std::string_view(argv[1])=="capture-ram") {queued_capture_ram();return 0;}
    if (std::string_view(argv[1])=="masked") {start_emulation(64);masked_material(false);masked_material(true);return 0;}
    if (std::string_view(argv[1])=="images") {queued_images();return 0;}
    if (std::string_view(argv[1])=="world-journal") {owned_world_journal();return 0;}
    if (std::string_view(argv[1])=="dialogue-journal") {owned_dialogue_edges();return 0;}
    if (std::string_view(argv[1])=="inline") {check_inline_screen_and_numbers();return 0;}
    if (std::string_view(argv[1])=="atlas") {check_inline_screen_atlas();return 0;}
    if (std::string_view(argv[1])=="fan") {check_queued_screen_fan();return 0;}
    if (std::string_view(argv[1])=="queue") {check_queued_battle_draws();return 0;}
    if (std::string_view(argv[1])=="numbers") {check_battle_number_materials();return 0;}
    if (std::string_view(argv[1])=="screen-aperture") {check_screen_aperture_observation();return 0;}
    if (std::string_view(argv[1])=="screen") {check_screen_source();return 0;}
    if (std::string_view(argv[1])=="stalled-presentation") {stalled_presentation();return 0;}
    if (std::string_view(argv[1])=="edges") {saturated_source_edges();return 0;}
    if (std::string_view(argv[1])=="blank") {blank_sources();return 0;}
    if (std::string_view(argv[1])=="actors") {actor_placements();return 0;}
    start_emulation(64);step_commands=true;
    display_control();offscreen();materials();saved_state();source_frames(argv[1]);
    std::puts("native display: immutable scanout IDs, EE pacing, material inheritance, source-only selection and native resource restore passed");
}
