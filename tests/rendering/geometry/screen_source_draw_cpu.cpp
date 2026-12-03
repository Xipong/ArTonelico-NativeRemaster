#include "at1_screen_source.hpp"
#include "ps2/cpu.hpp"
#include "render/gpu/gpu.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace ps2::renderer {
State g_state{};
std::uint32_t g_setup_generation{};
std::uint64_t g_primitives{};
bool enabled=true;
bool gpu_on(){return enabled;}
namespace queue {bool enabled{};bool active(){return enabled;}}
struct WorldWork {scene_source::WorldMaterial material;};
std::vector<WorldWork> g_world_draws;
bool submit_world_work(std::vector<WorldWork> &out,unsigned kind,WorldWork &&value) {
    assert(kind==0);out.push_back(std::move(value));return true;
}
void load_world_palette(std::uint64_t,const scene_source::PaletteSource &) {}
scene_source::ImageSource current_image(unsigned context);
namespace gpu {
struct Rendered {
    State material;
    std::vector<Vertex> vertices;
    bool canvas{};
    scene_source::ImageSource image;
};
std::vector<Rendered> rendered;
scene_source::PaletteSource palette;
bool allow_canvas=true;
bool fail_draw=false;
bool select_palette(const scene_source::PaletteSource &source){palette=source;return true;}
void draw_raster_band(const State &,const Vertex *,const ::at1::display_resources::RasterBand &) {
    std::abort();
}
void draw(const State &material,const Vertex *vertices,int count,std::uint32_t) {
    if(fail_draw)throw std::runtime_error("test refusal");
    rendered.push_back({material,{vertices,vertices+count},false,current_image((material.prim>>9)&1)});
}
bool draw_native_ui(const State &material,const at1::native_ui::Canvas &,const char **reason) {
    if(!allow_canvas){if(reason)*reason="missing native target";return false;}
    rendered.push_back({material,{},true,{}});return true;
}
}
#include "screen_source_draw.inc"
scene_source::ImageSource current_image(unsigned context) {
    return g_world_material_bindings[context].image;
}
}

int main() {
    using namespace ps2;
    using namespace ps2::renderer;
    using Values=scene_source::WorldMaterialValues;
    using ContextValues=scene_source::WorldMaterialContext;
    screen_source::Draw draw;
    draw.textured=true;draw.blend=true;draw.count=2;draw.context=1;
    draw.texture={0x91400000,{0x10000,0,0},{{0x10000,1,3},0,16}};
    draw.vertices[0]={1728*16,1824*16,41,0x80665544,8,24};
    draw.vertices[1]={1760*16,1840*16,41,0x80776655,520,280};
    draw.material.fields=Values::color|Values::uv;
    draw.material.color_value=0x3f80000080776655ull;
    draw.material.uv_value=520ull|(280ull<<16);
    auto &c=draw.material.contexts[1];
    c.fields=ContextValues::blend|ContextValues::test;
    c.blend_value=0x44;c.test_value=0x50001;
    g_state.ctx[1].native_color=77;g_state.ctx[1].native_depth=99;
    g_state.ctx[1].native_width=640;g_state.ctx[1].native_height=448;
    assert(valid_screen(draw));
    draw_screen(draw,true);
    auto first=gpu::rendered.back();
    assert(first.material.ctx[1].native_color==77 && first.material.ctx[1].native_depth==99);
    assert(first.material.ctx[1].alpha==0x44 && first.material.ctx[1].test==0x50001);
    assert(first.material.prim==(6|16|64|256|512));
    assert(first.vertices.size()==2 && first.vertices[0].u==8 && first.vertices[1].v==280);
    assert(first.vertices[1].x==1760*16 && first.vertices[1].r==0x55 && first.vertices[1].a==128);
    assert(gpu::palette==draw.texture.palette);
    assert(g_world_material_bindings[1].image==draw.texture.image);

    // The corner samples an isolated 32x16 atlas rectangle at the drawable
    // centers, including the final texel rather than the next atlas row.
    auto corner=draw;
    corner.linear_cell=std::array<std::uint16_t,4>{0,1,31,16};
    g_state.ctx[1].tex1=0x200;
    g_state.ctx[1].clamp=0;
    assert(valid_screen(corner));
    draw_screen(corner,true);
    const auto &filtered=gpu::rendered.back();
    assert(filtered.vertices[0].u==0 && filtered.vertices[0].v==16 &&
           filtered.vertices[1].u==512 && filtered.vertices[1].v==272 &&
           filtered.vertices[1].x==first.vertices[1].x && filtered.vertices[1].z==first.vertices[1].z);
    const auto &filter=filtered.material.ctx[1];
    assert(filter.tex1==0x60 && filter.clamp==(0xaull|31ull<<14|1ull<<24|16ull<<34));
    assert(g_state.ctx[1].tex1==0x200 && !g_state.ctx[1].clamp);
    gpu::rendered.pop_back();

    // A translated heading has expanded ink but must still use the authored
    // blend, alpha/depth test, tint and persistent material.
    auto caption=draw;
    caption.material.contexts[1].blend_value=0x48;
    caption.paint=screen_source::ImagePaint{{0x110000000ull,{0xca00000000000001ull,0,0},{},0},
        {8,8,1032,520},std::array<unsigned,4>{1728*16,1824*16,1882*16,1856*16}};
    assert(valid_screen(caption));
    draw_screen(caption,true);
    auto image=gpu::rendered.back();
    assert(image.material.ctx[1].tex0==caption.paint->texture.tex0);
    assert(image.material.ctx[1].alpha==0x48 && image.material.ctx[1].test==first.material.ctx[1].test);
    assert(image.vertices[0].u==8 && image.vertices[0].v==8 &&
           image.vertices[1].u==1032 && image.vertices[1].v==520);
    assert(image.vertices[0].x==1728*16 && image.vertices[0].y==1824*16 &&
           image.vertices[1].x==1882*16 && image.vertices[1].y==1856*16 &&
           image.vertices[1].z==first.vertices[1].z && image.vertices[1].a==first.vertices[1].a);
    assert(image.image==caption.paint->texture.image && g_state.ctx[1].tex0==draw.texture.tex0);
    assert(g_world_material_bindings[1].image==draw.texture.image);
    gpu::fail_draw=true;
    bool paint_refused=false;
    try {draw_screen(caption,true);}catch(const std::runtime_error &){paint_refused=true;}
    gpu::fail_draw=false;
    assert(paint_refused && g_world_material_bindings[1].image==draw.texture.image &&
           g_state.ctx[1].tex0==draw.texture.tex0);
    caption.paint->uv[2]=0x4000;
    assert(!valid_screen(caption));
    gpu::rendered.pop_back();

    // Both triangles retain the author's corner order and independent UV/color.
    draw.topology=scene_source::WorldTopology::fan;draw.count=4;
    draw.vertices[2]=draw.vertices[1];draw.vertices[2].x+=16;draw.vertices[2].u=536;
    draw.vertices[3]=draw.vertices[2];draw.vertices[3].x+=16;draw.vertices[3].u=552;
    draw_screen(draw,true);
    assert(gpu::rendered.size()==3);
    const auto &a=gpu::rendered[1].vertices,&b=gpu::rendered[2].vertices;
    assert(a[0].u==8 && a[1].u==520 && a[2].u==536);
    assert(b[0].u==8 && b[1].u==536 && b[2].u==552);

    // A revoked raster target still consumes the ordered material selection.
    draw.texture.image.object=0x20000;draw.texture.palette={};
    draw.material.color_value=0x3f80000080123456ull;
    draw_screen(draw,false);
    assert(gpu::rendered.size()==3 && g_world_material_bindings[1].image.object==0x20000);

    // Prepared replacement ink owns this draw; a refusal cannot replay sprites.
    draw.canvas=at1::native_ui::Canvas{0,0,1,1,{0x80ffffff}};
    assert(valid_screen(draw));draw_screen(draw,true);
    assert(gpu::rendered.size()==4 && gpu::rendered.back().canvas);
    gpu::allow_canvas=false;
    bool rejected=false;
    try {draw_screen(draw,true);}catch(const std::runtime_error &){rejected=true;}
    assert(rejected && gpu::rendered.size()==4);
    draw.canvas.reset();draw.texture={};assert(!valid_screen(draw));
    draw.textured=false;draw.context=2;assert(!valid_screen(draw));
    draw.context=0;draw.vertices[0].q=INFINITY;assert(!valid_screen(draw));

    // Material-only calls use the same source draw ordering and take an owned
    // snapshot. They update artistic state without assembling any geometry.
    scene_source::WorldMaterial update;
    update.values.contexts[0].fields=ContextValues::blend|ContextValues::test;
    update.values.contexts[0].blend_value=0x8000000044ull;
    update.values.contexts[0].test_value=0x7100b;
    Cpu cpu;
    assert(submit_screen_material(cpu,update));
    assert(g_state.ctx[0].alpha==0x8000000044ull && g_state.ctx[0].test==0x7100b);
    assert(gpu::rendered.size()==4);
    queue::enabled=true;update.values.contexts[0].blend_value=0x4000000048ull;
    assert(submit_screen_material(cpu,update));
    update.values.contexts[0].blend_value=0;
    assert(g_world_draws.size()==1 && g_state.ctx[0].alpha==0x8000000044ull);
    apply_world_material(g_world_draws[0].material);
    assert(g_state.ctx[0].alpha==0x4000000048ull && gpu::rendered.size()==4);
    enabled=false;assert(!submit_screen_material(cpu,update));
}
