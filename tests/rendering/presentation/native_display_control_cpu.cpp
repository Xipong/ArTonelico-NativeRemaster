#define PS2_GPU 1
#include "at1_display_resources.hpp"
#include "at1_tim2_transfer.hpp"
#include "gs/gpu/gpu.hpp"
#include "gs/clut_comparators.hpp"
#include "gs/queue.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <vector>

namespace ps2 {
Options g_options{};
std::uint64_t frame_count(){return 1;}
namespace kernel {unsigned pictures{};void pace_picture(){++pictures;}}
namespace hw {unsigned crt_mode(){return 2;}void intc_raise(unsigned){}}
namespace at1_scene_capture {void reset_battle_hse(){}}
namespace q38_source {void invalidate(){}}
}
namespace ps2::gs {
State g_state{};
std::uint32_t g_setup_generation{};
std::uint64_t g_pmode{},g_smode1{},g_smode2{},g_srfsh{},g_synch1{},g_synch2{},g_syncv{};
std::uint64_t g_dispfb[2]{},g_display[2]{},g_extbuf{},g_extdata{},g_extwrite{},g_bgcolor{};
std::uint64_t g_csr{},g_imr{},g_busdir{},g_siglblid{},g_primitives{},g_writes[128]{};
std::uint32_t g_finish_pending{},g_finish_queued{};
std::optional<::at1::display_resources::Turn> g_native_display_control;
scene_source::Frame g_source_frame;
bool g_present_movie{};
::at1::camera::AspectRatio g_next_scene_aspect=::at1::camera::classic_aspect;
int present_aspect(){return -1;}
ClutComparators g_clut_comparators;
std::uint8_t g_memory[kMemorySize]{},g_carry[4]{};
std::size_t g_carried{};
bool g_odd_field{},g_transfer_stale{};
std::optional<int> g_native_capture_tile;
std::mutex g_cache_mutex;
std::vector<unsigned> g_download_cache,g_seen_ranges;
const char *g_gsseq{};
bool gpu_on(){return true;}
bool trace_display(){return false;}
bool trace_finish(){return false;}
void raise(unsigned){}
void soft_reset(){}
void flush_and_wait(){}
void vertex(unsigned,unsigned,unsigned,std::uint8_t,bool){std::abort();}
namespace trace {
std::uint64_t g_frame{},g_number{};
bool traced(std::uint64_t){return false;}
}
namespace queue {
bool active(){return false;}
void post(Type,std::uint32_t,std::uint32_t,const void*,std::uint32_t){std::abort();}
}
namespace gpu {
unsigned publications{},raw_palettes{},source_palettes{},retirements{};
bool allow_palette=true;
std::optional<::at1::display_resources::Turn> published,restored;
scene_source::WorldDraw drawn;
scene_source::PaletteSource selected;
DisplaySource scanned{};
scene_source::Frame presented_source{};
std::vector<unsigned> state_order;
unsigned registry_state=57;
void publish_display(const ::at1::display_resources::Turn &turn){published=turn;++publications;}
void restore_display(const ::at1::display_resources::Turn *turn) {
    state_order.push_back(3);if(turn)restored=*turn;else restored.reset();
}
void surface_state(state::Stream &stream){if(stream.loading())state_order.push_back(4);}
bool select_palette(const scene_source::PaletteSource &palette) {
    ++source_palettes;selected=palette;return allow_palette;
}
void retire_images(std::uint64_t){++retirements;}
void load_clut(std::uint64_t,std::uint64_t){++raw_palettes;}
void texflush(){}
void draw_world_geometry(const State&,const scene_source::WorldDraw &draw){drawn=draw;}
bool display(const DisplaySource &source,std::vector<std::uint32_t>&,unsigned&,unsigned&) {
    scanned=source;return true;
}
bool has_surface(){return true;}
void advance_blank_source(::at1::camera::AspectRatio){std::abort();}
bool present(const DisplaySource &source,scene_source::Frame frame,int,std::optional<::at1::camera::AspectRatio>) {
    scanned=source;presented_source=frame;return true;
}
void reset_downloads(bool){}
void download(std::uint8_t*,unsigned,unsigned){}
void read_state(std::vector<unsigned> &memory,unsigned &scale,std::vector<unsigned> &clut) {
    memory={11,12,13,14};scale=2;clut.assign(512,0x80607080);
}
void write_state(const std::vector<unsigned> &memory,unsigned scale,const std::vector<unsigned> &clut) {
    assert((memory==std::vector<unsigned>{11,12,13,14}) && scale==2 && clut.size()==512);
    state_order.push_back(1);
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
using namespace ps2::gs;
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
    g_dispfb[0]=0x12345678;g_display[0]=0x98765432;
    g_state.ctx[0].tex0=37;g_state.ctx[1].alpha=43;g_state.fogcol=53;
    update_native_display_control(first);
    const auto picture=display_regs();
    assert(picture.native_color==first.present_color().value && kernel::pictures==1);
    assert(picture.dispfb[0]==0x12345678 && picture.display[0]==0x98765432);
    update_native_display_control(first);assert(kernel::pictures==1);
    apply_native_display(first);
    assert(gpu::publications==1 && gpu::published->resources==first.resources);
    assert(g_state.ctx[0].frame==(140ull|(10ull<<16)|(1ull<<24)));
    assert(g_state.ctx[1].frame==g_state.ctx[0].frame && g_state.ctx[1].zbuf==(280ull|(10ull<<24)));
    assert(g_state.ctx[0].xyoffset==0x0000720000006c00ull && g_state.ctx[1].xyoffset==g_state.ctx[0].xyoffset);
    assert(g_state.ctx[0].test==0x30000 && g_state.ctx[1].test==0x50000);
    assert(g_state.ctx[0].tex0==37 && g_state.ctx[1].alpha==43 && g_state.fogcol==53);
    assert(g_state.rgbaq==((0x3f800000ull<<32)|0x80112233) && g_state.q==1.f);
    assert(display_regs().native_color==picture.native_color && kernel::pictures==1);
    const auto second=owner.turn(1,{false,0,0});
    update_native_display_control(second);apply_native_display(second);
    assert(kernel::pictures==2 && second.clear.rgba==first.clear.rgba);
    std::vector<unsigned> pixels;unsigned width{},height{};
    assert(ps2::gs::display(picture,pixels,width,height));
    assert(gpu::scanned.native_color==first.present_color().value && width==640 && height==448);
    // A queued source can outlive a later bank selection. Its displayed
    // color ID and EE time must reach presentation independently.
    g_source_frame={43,7,1234567};
    assert(ps2::gs::present(picture));
    assert(gpu::scanned.native_color==first.present_color().value);
    assert(gpu::presented_source.token==43 && gpu::presented_source.epoch==7 &&
           gpu::presented_source.time_ns==1234567);
    owner.initialize(0xade9c0,1,spec,scanout);
    const auto replacement=owner.turn(1,{true,0x80445566,0},true);
    update_native_display_control(replacement);
    assert(kernel::pictures==2 && display_regs().native_color!=second.present_color().value);
    assert(picture.native_color==first.present_color().value);
    write_privileged(0x12000090,g_dispfb[1]);
    assert(!display_regs().native_color && kernel::pictures==2);
    auto invalid=first;invalid.present_bank=invalid.draw_bank;assert(!valid_native_display(invalid));
}

void materials() {
    g_world_material_bindings={};gpu::raw_palettes=gpu::source_palettes=0;g_clut_comparators={};
    scene_source::MaterialTail tail;
    tail.mask=scene_source::material_prim|scene_source::material_tex0;
    tail.prim=0x156;tail.tex0=tex0;tail.image_source=image_a;tail.palette_source=palette_a;
    apply_world_tail(tail);
    assert(gpu::source_palettes==1 && !gpu::raw_palettes && g_clut_comparators.cbp[0]==0x220);
    scene_source::WorldDraw draw;draw.prim=0x156;draw_world(draw,true);
    assert(gpu::drawn.image_source==image_a && gpu::drawn.palette_source==palette_a);
    scene_source::WorldMaterial material;
    material.registers={{7,tex0}};material.image_source=image_b;material.palette_source=palette_b;
    apply_world_material(material);
    draw_world(draw,true);assert(gpu::drawn.image_source==image_a);
    draw.prim|=0x200;draw_world(draw,true);
    assert(gpu::drawn.image_source==image_b && gpu::drawn.palette_source==palette_b);
    write(0x17,tex0^(0x10ull<<37));draw_world(draw,true);
    assert(gpu::drawn.image_source==image_b && !gpu::drawn.palette_source && gpu::raw_palettes==1);
    write(0x17,(tex0&~(63ull<<20))|(0x13ull<<20));draw_world(draw,true);
    assert(!gpu::drawn.image_source && !gpu::drawn.palette_source);
    apply_world_material(material);retire_image_binding(image_b.object);
    assert(!g_world_material_bindings[1].image && g_world_material_bindings[0].image==image_a);
    gpu::allow_palette=false;const auto raw=gpu::raw_palettes;bool rejected=false;
    try {apply_world_tail(tail);}catch(const std::logic_error&){rejected=true;}
    assert(rejected && gpu::raw_palettes==raw);gpu::allow_palette=true;
    retire_image_binding(0);assert(!g_world_material_bindings[0].image && !g_world_material_bindings[1].image);

    // Native source resources survive a reset of the independent descriptor
    // manager. Explicit retirement still revokes their future selections.
    const scene_source::ImageSource native{0xc800000000000101ull,0,0};
    std::array<scene_source::ImageSource,6> mips{};
    for(unsigned i=0;i<6;++i)mips[i]={native.object+i+1,0,0};
    material.image_source=native;material.mip_sources=mips;
    apply_world_material(material);retire_image_binding(0);draw_world(draw,true);
    assert(gpu::drawn.image_source==native && gpu::drawn.mip_sources==mips);
    scene_source::WorldMaterial mip_write;mip_write.registers={{0x35,0}};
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
    g_world_material_bindings[0]={image_a,palette_a};g_state.ctx[0].tex0=tex0;
    const scene_source::ImageSource mip{0xc800000000000201ull,0,0};
    g_world_material_bindings[0].mips[2]=mip;
    g_memory[712]=203;gpu::registry_state=57;
    const auto prior=display_regs();const auto raster=g_state;const auto publications=gpu::publications;
    state::Writer output;render_state(output);
    g_native_display_control.reset();g_world_material_bindings={};g_state={};g_memory[712]=0;
    gpu::registry_state=99;gpu::state_order.clear();scene_source::world_epoch.store(42);
    state::Reader input(output.out.data(),output.out.size());render_state(input);
    assert((gpu::state_order==std::vector<unsigned>{1,2,3,4}));
    assert(gpu::publications==publications && gpu::restored && gpu::registry_state==57);
    assert(gpu::restored->resources->epoch==42 && gpu::restored->present_color()==turn.present_color());
    assert(display_regs().native_color==prior.native_color && g_memory[712]==203);
    assert(!std::memcmp(&g_state,&raster,sizeof raster));
    assert(g_world_material_bindings[0].image==image_a && g_world_material_bindings[0].palette==palette_a);
    assert(g_world_material_bindings[0].mips[2]==mip);
    write_privileged(0x12000000,g_pmode);assert(!g_native_display_control);
    state::Writer inactive;render_state(inactive);
    update_native_display_control(turn);gpu::state_order.clear();
    state::Reader legacy(inactive.out.data(),inactive.out.size());render_state(legacy);
    assert(!g_native_display_control && !gpu::restored);
}
}
int main() {
    display_control();materials();saved_state();
    std::puts("native display: immutable scanout IDs, EE pacing, material inheritance, legacy invalidation and no-clear restore passed");
}
