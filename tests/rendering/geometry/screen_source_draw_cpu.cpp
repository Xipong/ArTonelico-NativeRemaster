#include "at1_screen_source.hpp"
#include "at1_battle_numbers.hpp"
#include "ps2/cpu.hpp"
#include "render/gpu/gpu.hpp"
#include "render/queue.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace ps2::renderer::gpu {
struct Rendered {
    State material;
    std::vector<Vertex> vertices;
    bool canvas{};
    scene_source::ImageSource image;
};
std::vector<Rendered> rendered;
extern scene_source::PaletteSource selected;
extern std::vector<std::string> ui_draws;
extern unsigned cancelled_dialogues;
std::vector<std::uint32_t> canvas_pixels;
bool allow_canvas=true;
bool fail_draw=false;
void draw(const State &material,const Vertex *vertices,int count,std::uint32_t) {
    if(fail_draw)throw std::runtime_error("test refusal");
    rendered.push_back({material,{vertices,vertices+count},false,source_texture((material.prim>>9)&1).image});
}
bool draw_native_ui(const State &material,const at1::native_ui::Canvas &canvas,const char **reason) {
    if(!allow_canvas){if(reason)*reason="missing native target";return false;}
    ui_draws.emplace_back("canvas");
    canvas_pixels=canvas.rgba;
    rendered.push_back({material,{},true,{}});return true;
}
}
void check_screen_source() {
    using namespace ps2;
    using namespace ps2::renderer;
    using Values=scene_source::WorldMaterialValues;
    using ContextValues=scene_source::WorldMaterialContext;
    Cpu cpu{};
    const auto submit=[&](const auto &shape){return screen_source::submit.load()(cpu,shape);};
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
    assert(submit(draw));
    auto first=gpu::rendered.back();
    assert(first.material.ctx[1].native_color==77 && first.material.ctx[1].native_depth==99);
    assert(first.material.ctx[1].alpha==0x44 && first.material.ctx[1].test==0x50001);
    assert(first.material.prim==(6|16|64|256|512));
    assert(first.vertices.size()==2 && first.vertices[0].u==8 && first.vertices[1].v==280);
    assert(first.vertices[1].x==1760*16 && first.vertices[1].r==0x55 && first.vertices[1].a==128);
    assert(gpu::selected==draw.texture.palette);
    assert(source_texture(1).image==draw.texture.image);

    // The corner samples an isolated 32x16 atlas rectangle at the drawable
    // centers, including the final texel rather than the next atlas row.
    auto corner=draw;
    corner.linear_cell=std::array<std::uint16_t,4>{0,1,31,16};
    g_state.ctx[1].tex1=0x200;
    g_state.ctx[1].clamp=0;
    assert(submit(corner));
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
    assert(submit(caption));
    auto image=gpu::rendered.back();
    assert(image.material.ctx[1].tex0==caption.paint->texture.tex0);
    assert(image.material.ctx[1].alpha==0x48 && image.material.ctx[1].test==first.material.ctx[1].test);
    assert(image.vertices[0].u==8 && image.vertices[0].v==8 &&
           image.vertices[1].u==1032 && image.vertices[1].v==520);
    assert(image.vertices[0].x==1728*16 && image.vertices[0].y==1824*16 &&
           image.vertices[1].x==1882*16 && image.vertices[1].y==1856*16 &&
           image.vertices[1].z==first.vertices[1].z && image.vertices[1].a==first.vertices[1].a);
    assert(image.image==caption.paint->texture.image && g_state.ctx[1].tex0==draw.texture.tex0);
    assert(source_texture(1).image==draw.texture.image);
    gpu::fail_draw=true;
    bool paint_refused=false;
    try {submit(caption);}catch(const std::runtime_error &){paint_refused=true;}
    gpu::fail_draw=false;
    assert(paint_refused && source_texture(1).image==draw.texture.image &&
           g_state.ctx[1].tex0==draw.texture.tex0);
    caption.paint->uv[2]=0x4000;
    assert(!submit(caption));
    gpu::rendered.pop_back();

    // Both triangles retain the author's corner order and independent UV/color.
    draw.topology=scene_source::WorldTopology::fan;draw.count=4;
    draw.vertices[2]=draw.vertices[1];draw.vertices[2].x+=16;draw.vertices[2].u=536;
    draw.vertices[3]=draw.vertices[2];draw.vertices[3].x+=16;draw.vertices[3].u=552;
    assert(submit(draw));
    assert(gpu::rendered.size()==3);
    const auto &a=gpu::rendered[1].vertices,&b=gpu::rendered[2].vertices;
    assert(a[0].u==8 && a[1].u==520 && a[2].u==536);
    assert(b[0].u==8 && b[1].u==536 && b[2].u==552);

    // Prepared replacement ink owns this draw; a refusal cannot replay sprites.
    draw.canvas=at1::native_ui::Canvas{0,0,1,1,{0x80ffffff}};
    assert(submit(draw));
    assert(gpu::rendered.size()==4 && gpu::rendered.back().canvas);
    gpu::allow_canvas=false;
    bool rejected=false;
    try {assert(submit(draw));}catch(const std::runtime_error &){rejected=true;}
    assert(rejected && gpu::rendered.size()==4);
    draw.canvas.reset();draw.texture={};assert(!submit(draw));
    draw.textured=false;draw.context=2;assert(!submit(draw));
    draw.context=0;draw.vertices[0].q=INFINITY;assert(!submit(draw));

    // A material-only update changes subsequent draws without producing vertices.
    scene_source::WorldMaterial update;
    update.values.contexts[0].fields=ContextValues::blend|ContextValues::test;
    update.values.contexts[0].blend_value=0x8000000044ull;
    update.values.contexts[0].test_value=0x7100b;
    assert(screen_source::submit_material.load()(cpu,update));
    assert(g_state.ctx[0].alpha==0x8000000044ull && g_state.ctx[0].test==0x7100b);
    assert(gpu::rendered.size()==4);
    gpu::g_current_mode=gpu::Mode::off;
    assert(!submit(corner) && !screen_source::submit_material.load()(cpu,update));
    assert(gpu::rendered.size()==4);
}

void check_queued_battle_draws() {
    using namespace ps2::renderer;
    namespace window=at1::window_ui;
    const auto drain=[] {
        assert(render_pending({},1000)==ps2::Rendered::idle);
        queue::role()=queue::Role::Emulation;
    };
    queue::render().start(4096);
    queue::render().hold();
    at1::battle_numbers::Draw numbers{};
    numbers.run_count=1;
    numbers.runs[0].count=1;
    numbers.runs[0].numeric=true;
    numbers.runs[0].tex0=1u<<20;
    assert(at1::battle_numbers::submitter.load()(numbers));
    numbers.runs[0].tex0=2u<<20;
    assert(at1::native_ui::submitter.load()({3,4,1,1,{0x80444444}}));
    window::publish_display({1280,720,1280,720,8});
    window::Canvas canvas;
    canvas.space=window::space();
    canvas.frame=42;canvas.owner_epoch=7;
    canvas.fills.push_back({{0,0,8,8}});
    assert(window::submit(canvas));
    assert(!primitives_drawn() && gpu::ui_draws.empty());
    queue::render().flush();
    drain();
    assert(primitives_drawn()==1 && gpu::rendered.size()==1 && gpu::rendered[0].canvas);
    assert(gpu::rendered[0].material.ctx[0].tex0==(1u<<20));
    assert(gpu::canvas_pixels==std::vector<std::uint32_t>{0x80444444});

    const std::vector<std::string> expected{"numbers","canvas","window"};
    assert(gpu::ui_draws==expected);

    // A resize after publication discards just the obsolete window canvas.
    assert(window::submit(canvas));
    window::publish_display({1280,720,1280,720,9});
    queue::render().flush();
    drain();
    assert(gpu::ui_draws==expected && gpu::cancelled_dialogues==0);

    assert(at1::battle_numbers::submitter.load()(numbers));
    ps2::scene_source::world_epoch.fetch_add(1);
    queue::render().flush();
    drain();
    assert(primitives_drawn()==1 && source_texture(0).tex0==(1u<<20));
    assert(gpu::ui_draws==expected && gpu::cancelled_dialogues==1);
}
