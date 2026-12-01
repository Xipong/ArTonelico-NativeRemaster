#define PS2_GPU 1
#include "at1_display_resources.hpp"
#include "at1_surface_source.hpp"
#include "at1_tim2_transfer.hpp"
#include "render/gpu/gpu.hpp"
#include "render/queue.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <vector>

namespace ps2 {
Options g_options{};
std::uint64_t frame_count(){return 1;}
namespace kernel {unsigned pictures{};void pace_picture(){++pictures;}}
namespace hw {unsigned selected_crt_mode=2;unsigned crt_mode(){return selected_crt_mode;}void intc_raise(unsigned){}}
namespace at1_scene_capture {void reset_battle_hse(){}}
}
namespace ps2::renderer {
State g_state{};
std::uint32_t g_setup_generation{};
std::uint64_t g_primitives{};
std::uint64_t g_render_frame{};
std::optional<::at1::display_resources::Turn> g_native_display_control,g_native_display_render;
::at1::surface_resources::Lease g_native_surface;
scene_source::Frame g_source_frame;
bool g_present_movie{};
::at1::camera::AspectRatio g_next_scene_aspect=::at1::camera::classic_aspect;
int present_aspect(){return -1;}
const char *g_gsseq{};
bool gpu_on(){return true;}
void soft_reset(){}
void flush_and_wait(){}
void vertex(unsigned,unsigned,unsigned,std::uint8_t,bool){std::abort();}
namespace trace {
std::uint64_t g_frame{},g_number{};
bool traced(std::uint64_t){return false;}
}
namespace queue {
bool active(){return false;}
void post_boundary(Type,std::uint32_t,std::uint32_t,const void*,std::uint32_t){std::abort();}
}
namespace gpu {
unsigned publications{},source_palettes{},retirements{};
bool allow_palette=true;
std::optional<::at1::display_resources::Turn> published,restored;
scene_source::WorldDraw drawn;
scene_source::PaletteSource selected;
DisplaySource scanned{};
scene_source::Frame presented_source;
std::vector<unsigned> state_order;
unsigned registry_state=57;
void publish_display(const ::at1::display_resources::Turn &turn){published=turn;++publications;}
std::optional<::at1::surface_resources::Turn> surface;
void publish_surface(const ::at1::surface_resources::Turn &turn){surface=turn;}
void restore_display(const ::at1::display_resources::Turn *turn) {
    state_order.push_back(3);if(turn)restored=*turn;else restored.reset();
}
void surface_state(state::Stream &stream){if(stream.loading())state_order.push_back(4);}
bool select_palette(const scene_source::PaletteSource &palette) {
    ++source_palettes;selected=palette;return allow_palette;
}
void retire_images(std::uint64_t){++retirements;}
void draw_world_geometry(const State&,const scene_source::WorldDraw &draw,const scene_source::Camera *){drawn=draw;}
bool display(const DisplaySource &source,std::vector<std::uint32_t>&,unsigned&,unsigned&) {
    scanned=source;return true;
}
bool has_surface(){return true;}
void advance_blank_source(::at1::camera::AspectRatio){std::abort();}
bool present(const DisplaySource &source,scene_source::Frame frame,int,std::optional<::at1::camera::AspectRatio>) {
    scanned=source;presented_source=frame;return true;
}
void image_state(state::Stream &stream) {
    if(stream.loading())state_order.push_back(2);
    stream.pod(registry_state);
}
}
#include "native_display_control.inc"
}

namespace {
using namespace ps2;
using namespace ps2::renderer;
namespace display=::at1::display_resources;
constexpr display::SurfaceSpec spec{640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16};
constexpr display::Scanout scanout{640,448,true,false};
constexpr scene_source::ImageSource image_a{0xadeae0+320*7,0,0},image_b{0xadeae0+320*9,0,0};
constexpr scene_source::PaletteSource palette_a{{image_a.object,1,3},32,16,2,0,
    scene_source::PaletteSource::Order::linear};
constexpr scene_source::PaletteSource palette_b{{image_b.object,1,1},0,256,0,0,
    scene_source::PaletteSource::Order::index8};
constexpr std::uint64_t tex0=(0x14ull<<20)|(0x220ull<<37)|(2ull<<61);

void display_control() {
    g_options.pal=false;
    display::Owner owner;owner.initialize(0xade9c0,1,spec,scanout);
    const auto first=owner.turn(0,{true,0x80112233,0},true);
    assert(valid_native_display(first));
    g_state.ctx[0].tex0=37;g_state.ctx[1].alpha=43;g_state.fogcol=53;
    update_native_display_control(first);
    const auto picture=display_picture();
    assert(picture.native_color==first.present_color().value && kernel::pictures==1);
    assert(picture.width==640 && picture.height==448);
    update_native_display_control(first);assert(kernel::pictures==1);
    apply_native_display(first);
    assert(gpu::publications==1 && gpu::published->resources==first.resources);
    assert(g_state.ctx[0].tex0==37 && g_state.ctx[1].alpha==43 && g_state.fogcol==53);
    assert(gpu::published->clear.rgba==0x80112233);
    assert(display_picture().native_color==picture.native_color && kernel::pictures==1);
    const auto second=owner.turn(1,{false,0,0});
    update_native_display_control(second);apply_native_display(second);
    assert(kernel::pictures==2 && second.clear.rgba==first.clear.rgba);
    std::vector<unsigned> pixels;unsigned width{},height{};
    assert(ps2::renderer::display(picture,pixels,width,height));
    assert(gpu::scanned.native_color==first.present_color().value && width==640 && height==448);
    // The queued picture and its EE publication retain their own values
    // after a later bank has become the source owner's current picture.
    g_source_frame={43,7,1234567};
    assert(ps2::renderer::present(picture));
    assert(gpu::scanned.native_color==first.present_color().value);
    assert(gpu::presented_source.token==43 && gpu::presented_source.epoch==7 &&
           gpu::presented_source.time_ns==1234567);
    owner.initialize(0xade9c0,1,spec,scanout);
    const auto replacement=owner.turn(1,{true,0x80445566,0},true);
    update_native_display_control(replacement);
    assert(kernel::pictures==2 && display_picture().native_color!=second.present_color().value);
    assert(picture.native_color==first.present_color().value);
    const DisplayPicture absent{};
    assert(!ps2::renderer::display(absent,pixels,width,height) && pixels.empty() && !width && !height);
    auto invalid=first;invalid.present_bank=invalid.draw_bank;assert(!valid_native_display(invalid));
}

void offscreen() {
    namespace surface=::at1::surface_resources;
    auto lease=surface::create(0x173820,scene_source::world_epoch.load(),
        {128,64,display::ColorFormat::rgba5551,display::DepthFormat::unsigned32});
    const surface::Turn turn{lease,3,{0,0,128,64},{true,0,0},true,false};
    const auto pictures=kernel::pictures,publications=gpu::publications;
    apply_native_surface(turn);
    assert(g_state.ctx[0].native_color==lease->color.value && g_state.ctx[1].native_width==128);
    assert(g_state.ctx[0].native_height==64 && g_state.ctx[0].frame==(2ull<<24));
    assert(g_state.ctx[0].zbuf==(1ull<<32) && gpu::surface->resources==lease);
    assert(kernel::pictures==pictures && gpu::publications==publications);
    at1_surface_source::select_texture(lease);
    scene_source::WorldMaterial material;
    at1_surface_source::material(material,(2ull<<20)|(7ull<<26)|(6ull<<30));
    apply_world_material(material);
    assert(g_world_material_bindings[0].surface==lease->color.value &&
        g_world_material_bindings[0].surface_lease==lease && !g_world_material_bindings[0].image);
    surface::Turn restore;restore.restore_display=true;
    apply_native_surface(restore);
    assert(g_state.ctx[0].native_color==g_native_display_render->draw_color().value &&
        g_state.ctx[0].native_width==640 && g_state.ctx[0].native_height==448);
    assert(kernel::pictures==pictures && gpu::publications==publications);
    at1_surface_source::clear();
}

void materials() {
    g_world_material_bindings={};gpu::source_palettes=0;
    scene_source::WorldMaterial tail;
    auto &source=tail.values.contexts[0];
    source.fields=scene_source::WorldMaterialContext::texture;
    source.texture_value=tex0&scene_source::material_texture_fields;
    source.texture_mask=scene_source::material_texture_fields;source.replaces_image=true;
    tail.image_source=image_a;tail.palette_source=palette_a;
    apply_world_material(tail);
    assert(gpu::source_palettes==1);
    scene_source::WorldDraw draw;draw.prim=0x156;draw_world(draw,true);
    assert(gpu::drawn.image_source==image_a && gpu::drawn.palette_source==palette_a);
    scene_source::WorldMaterial material;
    material.values.contexts[1].fields=scene_source::WorldMaterialContext::texture;
    material.values.contexts[1].texture_value=tex0&scene_source::material_texture_fields;
    material.values.contexts[1].texture_mask=scene_source::material_texture_fields;
    material.values.contexts[1].replaces_image=true;material.image_source=image_b;material.palette_source=palette_b;
    apply_world_material(material);
    draw_world(draw,true);assert(gpu::drawn.image_source==image_a);
    draw.prim|=0x200;draw_world(draw,true);
    assert(gpu::drawn.image_source==image_b && gpu::drawn.palette_source==palette_b);
    const auto publications=gpu::source_palettes;
    scene_source::WorldMaterial change;
    auto &changed=change.values.contexts[1];
    changed.fields=scene_source::WorldMaterialContext::texture;changed.texture_mask=scene_source::material_texture_fields;
    changed.texture_value=tex0^(0x10ull<<37);
    apply_world_material(change);draw_world(draw,true);
    assert(gpu::drawn.image_source==image_b && !gpu::drawn.palette_source);
    assert(gpu::source_palettes==publications);
    changed.texture_value=(tex0&~(63ull<<20))|(0x13ull<<20);
    apply_world_material(change);draw_world(draw,true);
    assert(!gpu::drawn.image_source && !gpu::drawn.palette_source);
    apply_world_material(material);retire_image_binding(image_b.object);
    assert(!g_world_material_bindings[1].image && g_world_material_bindings[0].image==image_a);
    gpu::allow_palette=false;bool rejected=false;
    try {apply_world_material(tail);}catch(const std::logic_error&){rejected=true;}
    assert(rejected);gpu::allow_palette=true;
    retire_image_binding(0);assert(!g_world_material_bindings[0].image && !g_world_material_bindings[1].image);

    // Native source resources survive a reset of the independent descriptor
    // manager. Explicit retirement still revokes their future selections.
    const scene_source::ImageSource native{0xc800000000000101ull,0,0};
    std::array<scene_source::ImageSource,6> mips{};
    for(unsigned i=0;i<6;++i)mips[i]={native.object+i+1,0,0};
    material.image_source=native;material.mip_sources=mips;
    apply_world_material(material);retire_image_binding(0);draw_world(draw,true);
    assert(gpu::drawn.image_source==native && gpu::drawn.mip_sources==mips);
    scene_source::WorldMaterial mip_write;mip_write.values.contexts[1].fields=scene_source::WorldMaterialContext::first_mips;
    apply_world_material(mip_write);draw_world(draw,true);
    for(unsigned i=0;i<3;++i)assert(!gpu::drawn.mip_sources[i]);
    for(unsigned i=3;i<6;++i)assert(gpu::drawn.mip_sources[i]==mips[i]);
    apply_world_material(material);retire_image_binding(mips[4].object);draw_world(draw,true);
    assert(!gpu::drawn.mip_sources[4] && gpu::drawn.mip_sources[3]==mips[3]);
}

void saved_state() {
    display::Owner owner;owner.initialize(0xade9c0,41,spec,scanout);
    auto turn=owner.turn(1,{true,0x80817263,0});
    update_native_display_control(turn);apply_native_display(turn);
    g_world_material_bindings[0]={image_a,palette_a,{},{},{}};g_state.ctx[0].tex0=tex0;
    const scene_source::ImageSource mip{0xc800000000000201ull,0,0};
    g_world_material_bindings[0].mips[2]=mip;
    gpu::registry_state=57;
    const auto prior=display_picture();const auto raster=g_state;const auto publications=gpu::publications;
    g_render_frame=17;
    state::Writer output;render_state(output);
    assert(g_render_frame==17);
    g_native_display_control.reset();g_world_material_bindings={};g_state={};
    gpu::registry_state=99;gpu::state_order.clear();scene_source::world_epoch.store(42);
    state::Reader input(output.out.data(),output.out.size());render_state(input);
    assert(g_render_frame==frame_count());
    assert((gpu::state_order==std::vector<unsigned>{2,3,4}));
    assert(gpu::publications==publications && gpu::restored && gpu::registry_state==57);
    assert(gpu::restored->resources->epoch==42 && gpu::restored->present_color()==turn.present_color());
    assert(display_picture().native_color==prior.native_color);
    assert(!std::memcmp(&g_state,&raster,sizeof raster));
    assert(g_world_material_bindings[0].image==image_a && g_world_material_bindings[0].palette==palette_a);
    assert(g_world_material_bindings[0].mips[2]==mip);
    reset_source_surfaces();assert(!g_native_display_control);
    state::Writer inactive;render_state(inactive);
    update_native_display_control(turn);gpu::state_order.clear();
    state::Reader without_display(inactive.out.data(),inactive.out.size());render_state(without_display);
    assert(!g_native_display_control && !gpu::restored);
}
}
int main() {
    display_control();offscreen();materials();saved_state();
    std::puts("native display: immutable scanout IDs, EE pacing, material inheritance, source-only selection and native resource restore passed");
}
