#include "at1_screen_source.hpp"
#include "at1_screen_rect_run.hpp"
#include "ps2/memory.hpp"
#include "at1_effect_depth.hpp"
#include "at1_effect_geometry.hpp"
#include "at1_ui_screen.hpp"
#include "at1_caption_image.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_surface_resources.hpp"
#include "at1_qmap_atlas.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_resource_identity.hpp"
#include "ps2/cpu.hpp"
#include "render/gpu/gpu.hpp"
#include "render/queue.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ps2::renderer::gpu::hw {struct CapturedSceneColor {};}
namespace ps2::renderer::gpu {
extern unsigned band_draws;
struct Rendered {
    State material;
    std::vector<Vertex> vertices;
    bool canvas{};
    scene_source::ImageSource image;
    std::uint32_t setup_generation{};
    bool temporal{};
    screen_source::Projection projection{};
    std::uint64_t sample_bounds{};
};
std::vector<Rendered> rendered;
extern scene_source::PaletteSource selected;
extern unsigned source_palettes;
extern std::vector<std::string> ui_draws;
extern unsigned cancelled_dialogues;
extern std::vector<std::uint64_t> retirements;
std::vector<std::uint32_t> canvas_pixels;
std::vector<screen_source::CaptionPaint> selected_captions;
std::vector<at1::hud_source::Pair> hud_draws;
std::vector<std::pair<int,unsigned>> outline_draws;
std::vector<std::uint32_t> one_pixel_draws;
std::vector<std::uint32_t> dense_rasters;
bool observe_dense_rasters=false;
bool allow_canvas=true;
bool fail_draw=false;
void (*observe_render_turn)(){};
std::vector<std::uint64_t> *effect_raster_order{};
void draw(const State &material,const Vertex *vertices,int count,const at1::hud_source::TextureSource &image,std::uint64_t sample_bounds,const ps2::screen_source::CaptionPaint *caption,ps2::screen_source::Projection projection,
          const std::shared_ptr<const ps2::screen_source::EffectGeometry> &effect,std::array<std::uint8_t,3>) {
    if(fail_draw)throw std::runtime_error("test refusal");
    if(caption)selected_captions.push_back(*caption);
    if(observe_render_turn)observe_render_turn();
    if(effect_raster_order)effect_raster_order->push_back(material.fogcol);
    if(at1::hud_source::window_pair())hud_draws.push_back(*at1::hud_source::window_pair());
    rendered.push_back({material,{vertices,vertices+count},false,image.image,g_setup_generation,bool(effect),projection,sample_bounds});
}
bool draw_native_ui(const at1::native_ui::CanvasTarget &,const at1::native_ui::Canvas &canvas,const char **reason) {
    if(!allow_canvas){if(reason)*reason="missing native target";return false;}
    ui_draws.emplace_back("canvas");
    if(observe_dense_rasters) {
        assert(!canvas.rgba.empty() && std::ranges::all_of(canvas.rgba,[&](auto pixel){return pixel==canvas.rgba.front();}));
        dense_rasters.push_back(canvas.rgba.front());
    } else canvas_pixels=canvas.rgba;
    if(canvas.rgba.size()==1)one_pixel_draws.push_back(canvas.rgba.front());
    if(canvas.ink)outline_draws.emplace_back(canvas.x,canvas.ink_opacity);
    rendered.push_back({{}, {},true,{}});return true;
}
}
namespace {
struct ApertureCapture final : ps2::DeviceRamBytes {
    mutable unsigned copies{};
    bool readable() const override {return true;}
    void copy(std::size_t extent,std::size_t offset,std::span<std::uint8_t> out) const override {
        assert(extent==8 && offset+out.size()<=extent);
        ++copies;
        auto &queue=ps2::renderer::queue::render();
        queue.flush();
        assert(ps2::renderer::render_pending(false,{},1000)==ps2::Rendered::idle);
        ps2::renderer::queue::role()=ps2::renderer::queue::Role::Emulation;
        constexpr std::array<std::uint8_t,8> signature{0xf4,0x63,0x11,0,0,0,0,0};
        std::ranges::copy(std::span(signature).subspan(offset,out.size()),out.begin());
    }
};
}

void check_screen_source() {
    using namespace ps2;
    using namespace ps2::renderer;
    using ContextValues=scene_source::WorldMaterialContext;
    Cpu cpu{};
    auto &ring=queue::render();
    const auto drain=[&](std::string_view refusal={}) {
        const auto end=ring.producer_work_end();
        ring.flush();
        assert(!ring.empty());
        try {
            assert(ps2::renderer::render_pending(false,{},1000)==Rendered::idle);
            assert(refusal.empty());
        } catch(const std::runtime_error &error) {
            if(refusal.empty() || !std::string_view(error.what()).starts_with(refusal))throw;
            // render_pending retires a marker only after successful delivery.
            // Discard just the deliberately refused draw before the next case.
            assert(!ring.empty() && ring.consumed_work()+1==end);
            ring.pop();
        }
        assert(ring.empty());
        queue::role()=queue::Role::Emulation;
    };
    const auto submit=[&](const screen_source::Draw &shape,std::string_view refusal={}) {
        const auto before=ring.producer_work_end();
        const auto draws=gpu::rendered.size();
        const bool accepted=screen_source::submit.load()(cpu,shape);
        assert(gpu::rendered.size()==draws && ring.producer_work_end()==before+accepted);
        if(accepted)drain(refusal);
        return accepted;
    };
    screen_source::Draw draw;
    draw.textured=true;draw.blend=true;draw.count=2;draw.context=1;
    draw.texture={0x91400000,{0x10000,0,0},{{0x10000,1,3},0,16}};
    draw.vertices[0]={1728*16,1824*16,41,0x80665544,8,24};
    draw.vertices[1]={1760*16,1840*16,41,0x80776655,520,280};
    auto &c=draw.material.contexts[1];
    c.fields=ContextValues::blend|ContextValues::test;
    c.blend_value=0x44;c.test_value=0x50001;
    g_state.ctx[1].native_color=77;g_state.ctx[1].native_depth=99;
    g_state.ctx[1].native_width=640;g_state.ctx[1].native_height=448;

    // Neither an inactive queue nor the render owner may bypass the FIFO.
    assert(!screen_source::submit.load()(cpu,draw));
    ring.start(64);
    queue::role()=queue::Role::Render;
    assert(!screen_source::submit.load()(cpu,draw));
    queue::role()=queue::Role::Emulation;
    assert(gpu::rendered.empty() && !ring.producer_work_end());
    assert(submit(draw));
    auto first=gpu::rendered.back();
    assert(first.material.ctx[1].native_color==77 && first.material.ctx[1].native_depth==99);
    assert(first.material.ctx[1].alpha==0x44 && first.material.ctx[1].test==0x50001);
    assert(first.material.prim==(6|16|64|256|512));
    assert(first.vertices.size()==2 && first.vertices[0].u==8 && first.vertices[1].v==280);
    assert(first.vertices[1].x==1760*16 && first.vertices[1].r==0x55 && first.vertices[1].a==128);
    assert(gpu::selected==draw.texture.palette);
    assert(source_texture(1).image==draw.texture.image);

    // Retained metadata alone must not disable endpoint GPU optimizations.
    // A first key's channel and a camera-only key can change at display time.
    for(unsigned mode=0;mode<3;++mode) {
        auto effect_draw=draw;
        effect_draw.frame=1;
        screen_source::EffectGeometry geometry;
        geometry.time={1,0};
        if(mode==1)geometry.owner=geometry.lifetime=1;
        if(mode==2)geometry.camera=std::make_shared<scene_source::VisualWorldState>();
        screen_source::publish_effect_geometry(effect_draw,std::move(geometry));
        const auto retained=effect_draw.effect_geometry;
        assert(retained && (!mode || retained->updates || retained->camera));
        assert(submit(effect_draw));
        const auto &observed=gpu::rendered.back();
        assert(effect_draw.effect_geometry==retained && observed.temporal==(mode!=0));
        assert(observed.material.prim==first.material.prim && observed.image==first.image);
        const auto &material=observed.material.ctx[1],&original=first.material.ctx[1];
        assert(material.alpha==original.alpha && material.test==original.test && material.tex0==original.tex0 &&
               material.native_color==original.native_color && material.native_depth==original.native_depth);
        assert(std::ranges::equal(observed.vertices,first.vertices,[](const auto &a,const auto &b) {
            return std::tie(a.x,a.y,a.z,a.r,a.g,a.b,a.a,a.q,a.s,a.t,a.u,a.v,a.f)==
                   std::tie(b.x,b.y,b.z,b.r,b.g,b.b,b.a,b.q,b.s,b.t,b.u,b.v,b.f);
        }));
        gpu::rendered.pop_back();
    }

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
    assert(submit(caption,"test refusal"));
    gpu::fail_draw=false;
    assert(source_texture(1).image==draw.texture.image && g_state.ctx[1].tex0==draw.texture.tex0);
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
    assert(submit(draw,"source screen canvas refused: missing native target"));
    gpu::allow_canvas=true;
    assert(gpu::rendered.size()==4);
    draw.canvas.reset();draw.texture={};assert(!submit(draw));
    draw.textured=false;draw.context=2;assert(!submit(draw));
    draw.context=0;draw.vertices[0].q=INFINITY;assert(!submit(draw));

    screen_source::Draw band;
    band.textured=true;band.count=2;
    auto &source=band.raster_band;
    source.raster=std::make_shared<const gpu::hw::CapturedSceneColor>();
    using Grid=::at1::display_resources::RasterGrid;
    for(auto grid:{Grid::physical,Grid::guest})for(auto width:{9u,10u,11u,12u}) {
        source.grid=grid;
        band.texture.tex0=(1ull<<20)|(std::uint64_t(width)<<26)|(5ull<<30);
        assert(submit(band)==(width==10 || (grid==Grid::guest && width==11)));
    }
    assert(gpu::band_draws==3);

    // A material-only update changes subsequent draws without producing vertices.
    scene_source::WorldMaterial update;
    update.values.contexts[0].fields=ContextValues::blend|ContextValues::test;
    update.values.contexts[0].blend_value=0x8000000044ull;
    update.values.contexts[0].test_value=0x7100b;
    assert(screen_source::submit_material.load()(cpu,update));
    drain();
    assert(g_state.ctx[0].alpha==0x8000000044ull && g_state.ctx[0].test==0x7100b);
    assert(gpu::rendered.size()==4);
    gpu::initialized=false;
    assert(!submit(corner) && !screen_source::submit_material.load()(cpu,update));
    gpu::initialized=true;
    ring.flush();
    assert(ring.empty() && gpu::rendered.size()==4);

    // Ordered rectangle parts share one receipt, not one material/position.
    // The consumer must still execute the original raster rows, even when
    // a source observation ends a prefix or the render budget expires.
    const auto *parts=screen_source::rectangle_parts.load();
    assert(parts && parts->part && parts->finish);
    screen_source::Draw glyph;
    glyph.textured=glyph.blend=true;glyph.count=2;glyph.context=1;
    glyph.material.second_context=true;
    glyph.texture=corner.texture;
    glyph.vertices[0]=corner.vertices[0];glyph.vertices[1]=corner.vertices[1];
    queue::role()=queue::Role::Render;
    assert(!parts->part(cpu,glyph,3));
    parts->finish();
    queue::role()=queue::Role::Emulation;
    auto glyph_at=[&](unsigned i) {
        auto row=glyph;
        row.vertices[0].x+=i*16;row.vertices[1].x+=i*16;
        row.vertices[0].u+=i*16;row.vertices[1].u+=i*16;
        row.vertices[0].rgba+=i;row.vertices[1].rgba+=i*17;
        if(i%2) {
            row.sample_u={std::uint16_t(i),std::uint16_t(i+24)};
            row.sample_v={std::uint16_t(24*i+1),std::uint16_t(24*i+25)};
        }
        return row;
    };
    constexpr unsigned glyph_count=7;
    // The last three glyph positions cross the authenticated result pane
    // aperture. The first four remain scene projected.
    cpu.r[29].w[0]=0x100000;
    cpu.r[31].w[0]=0x1324e0;
    st64(0x100000+4424,0x1163f4);st64(0x100000+4464,0x322e28);
    st32(0x322e20,0x0c0458ec);
    glyph.vertices[1].x=(1728u+640u)*16u-3u*16u;
    auto prefix=update;
    prefix.values.contexts[1].fields=ContextValues::blend;
    prefix.values.contexts[1].blend_value=0x9b;
    auto first_ordinal=gpu::rendered.size();
    assert(screen_source::submit_material.load()(cpu,prefix));
    const auto palettes_before=gpu::source_palettes;
    for(unsigned i=0;i<glyph_count;++i)assert(screen_source::submit.load()(cpu,glyph_at(i)));
    drain();
    const auto reference=std::vector(gpu::rendered.begin()+first_ordinal,gpu::rendered.end());
    assert(reference.size()==glyph_count);
    assert(reference.front().projection==screen_source::Projection::scene &&
           reference.back().projection==screen_source::Projection::source_right_edge);
    const auto palette_count=gpu::source_palettes-palettes_before;
    first_ordinal=gpu::rendered.size();
    const auto before=ring.producer_work_end();
    assert(screen_source::submit_material.load()(cpu,prefix));
    for(unsigned i=0;i<glyph_count;++i)assert(parts->part(cpu,glyph_at(i),glyph_count-i));
    parts->finish();
    assert(ring.producer_work_end()==before+1);
    // Consume on the real partial delivery boundary, one raster per call.
    ring.flush();
    for(unsigned i=0;i<glyph_count-1;++i) {
        assert(ps2::renderer::render_pending(false,{},0)==Rendered::busy);
        assert(gpu::rendered.size()==first_ordinal+i+1 && ring.consumed_work()==before);
    }
    assert(ps2::renderer::render_pending(false,{},1000)==Rendered::idle);
    assert(ring.empty() && ring.consumed_work()==before+1);
    assert(gpu::source_palettes-palettes_before==2*palette_count);
    for(unsigned i=0;i<glyph_count;++i) {
        const auto &a=reference[i],&b=gpu::rendered[first_ordinal+i];
        assert(a.sample_bounds==b.sample_bounds && bool(b.sample_bounds)==bool(i%2));
        assert(a.projection==b.projection && a.image==b.image && a.material.prim==b.material.prim);
        assert(a.material.ctx[1].alpha==b.material.ctx[1].alpha &&
               a.material.ctx[1].tex0==b.material.ctx[1].tex0 &&
               a.material.ctx[1].test==b.material.ctx[1].test);
        assert(std::ranges::equal(a.vertices,b.vertices,[](const auto &x,const auto &y) {
            return std::tie(x.x,x.y,x.z,x.r,x.g,x.b,x.a,x.q,x.s,x.t,x.u,x.v,x.f)==
                   std::tie(y.x,y.y,y.z,y.r,y.g,y.b,y.a,y.q,y.s,y.t,y.u,y.v,y.f);
        }));
        if(i)assert(a.setup_generation-reference[i-1].setup_generation==
                    b.setup_generation-gpu::rendered[first_ordinal+i-1].setup_generation);
    }
    queue::role()=queue::Role::Emulation;
    first_ordinal=gpu::rendered.size();
    auto work=ring.producer_work_end();
    assert(parts->part(cpu,glyph_at(0),4));
    assert(parts->part(cpu,glyph_at(1),3));
    ring.flush(); // exact observation, old prefix can no longer be extended
    assert(ps2::renderer::render_pending(false,{},1000)==Rendered::idle);
    assert(gpu::rendered.size()==first_ordinal+2 && ring.consumed_work()==work+1);
    queue::role()=queue::Role::Emulation;
    assert(parts->part(cpu,glyph_at(2),2));
    auto alternate=glyph_at(3);
    alternate.material.contexts[1].fields=ContextValues::blend;
    alternate.material.contexts[1].blend_value=0xa9;
    assert(parts->part(cpu,alternate,1)); // full material stays on its usual path
    parts->finish();
    drain();
    assert(ring.consumed_work()==work+3 && gpu::rendered.size()==first_ordinal+4);
    assert(gpu::rendered.back().material.ctx[1].alpha==0xa9);

    // A failed source continuation cannot erase its accepted prefix.
    work=ring.producer_work_end();
    assert(parts->part(cpu,glyph_at(0),3));
    auto invalid=glyph_at(1);invalid.vertices[0].q=INFINITY;
    assert(!parts->part(cpu,invalid,2));
    parts->finish();
    drain();
    assert(ring.consumed_work()==work+1 && gpu::rendered.size()==first_ordinal+5);

    // Per-row aperture authentication reads guest RAM. A deferred capture
    // resolving this read can publish/consume the old receipt *inside* the
    // next source call. The new row may never extend that retired operand.
    work=ring.producer_work_end();
    first_ordinal=gpu::rendered.size();
    assert(parts->part(cpu,glyph_at(0),3));
    const auto capture=std::make_shared<ApertureCapture>();
    publish_device_ram(0x100000+4424,8,capture);
    assert(parts->part(cpu,glyph_at(4),2));
    assert(capture->copies==1 && ring.consumed_work()==work+1 &&
           gpu::rendered.size()==first_ordinal+1);
    assert(parts->part(cpu,glyph_at(5),1));
    parts->finish();
    drain();
    assert(ring.consumed_work()==work+2 && gpu::rendered.size()==first_ordinal+3);
    assert(gpu::rendered[first_ordinal].projection==screen_source::Projection::scene &&
           gpu::rendered[first_ordinal+1].projection==screen_source::Projection::source_right_edge &&
           gpu::rendered[first_ordinal+2].projection==screen_source::Projection::source_right_edge);

    work=ring.producer_work_end();
    first_ordinal=gpu::rendered.size();
    assert(parts->part(cpu,glyph_at(0),2));
    const auto last_capture=std::make_shared<ApertureCapture>();
    publish_device_ram(0x100000+4424,8,last_capture);
    assert(parts->part(cpu,glyph_at(6),1));
    parts->finish();
    drain();
    assert(last_capture->copies==1 && ring.consumed_work()==work+2 &&
           gpu::rendered.size()==first_ordinal+2);
    assert(gpu::rendered[first_ordinal].projection==screen_source::Projection::scene &&
           gpu::rendered[first_ordinal+1].projection==screen_source::Projection::source_right_edge);

}

void check_screen_aperture_observation() {
    using namespace ps2;
    using namespace ps2::renderer;
    auto &ring=queue::render();
    ring.start(64);
    queue::role()=queue::Role::Emulation;
    Cpu cpu{};
    cpu.r[29].w[0]=0x100000;
    cpu.r[31].w[0]=0x1324e0;
    st64(0x100000+4424,0x1163f4);st64(0x100000+4464,0x322e28);
    st32(0x322e20,0x0c0458ec);
    screen_source::Draw glyph;
    glyph.textured=glyph.blend=true;glyph.count=2;glyph.context=1;
    glyph.material.second_context=true;
    glyph.texture={0x91400000,{0x10000,0,0},{{0x10000,1,3},0,16}};
    glyph.vertices[0]={2330u*16u,1824u*16u,41,0x80665544u,8,24};
    glyph.vertices[1]={2374u*16u,1840u*16u,41,0x80776655u,520,280};
    scene_source::WorldMaterial prefix;
    prefix.values.contexts[1].fields=scene_source::WorldMaterialContext::blend;
    prefix.values.contexts[1].blend_value=0x8e;
    // Once an observation publishes a scalar setter, the subsequent draw
    // must inherit its value rather than trying to retype a retired marker.
    assert(screen_source::submit_material.load()(cpu,prefix));
    const auto capture=std::make_shared<ApertureCapture>();
    publish_device_ram(0x100000+4424,8,capture);
    assert(screen_source::submit.load()(cpu,glyph));
    ring.flush();
    assert(ps2::renderer::render_pending(false,{},1000)==Rendered::idle);
    assert(capture->copies==1 && ring.empty() && gpu::rendered.size()==1);
    assert(gpu::rendered.back().projection==screen_source::Projection::source_right_edge &&
           gpu::rendered.back().material.ctx[1].alpha==0x8e);
}

void check_queued_screen_fan() {
    using namespace ps2;
    using namespace ps2::renderer;
    using C=scene_source::WorldMaterialContext;
    Cpu cpu{};
    queue::render().start(64);
    queue::role()=queue::Role::Emulation;
    queue::render().hold();
    const auto submit=screen_source::submit_run.load();
    scene_source::WorldMaterial prefix;
    prefix.values.contexts[1].fields=C::blend;
    prefix.values.contexts[1].blend_value=0x44;
    assert(screen_source::submit_material.load()(cpu,prefix));

    screen_source::TriangleRun fan;
    fan.draw.topology=scene_source::WorldTopology::triangles;
    fan.draw.context=1;
    fan.draw.count=3;
    fan.draw.textured=true;
    fan.draw.blend=true;
    fan.draw.texture={0x91400000,{0x10000,0,0},{{0x10000,1,3},0,16}};
    constexpr auto count=screen_source::TriangleRun::max_triangles;
    for(unsigned i=0;i<count+2;++i)fan.vertices.push_back({i+30,i+70,41,0x80665544,i+8,i+24});
    assert(submit(cpu,fan));
    for(auto &vertex:fan.vertices)vertex.x+=500;
    assert(submit(cpu,fan));
    fan.vertices.resize(2);
    fan.draw.material.contexts[1].fields=C::blend;
    fan.draw.material.contexts[1].blend_value=0x88;
    assert(submit(cpu,std::move(fan)));
    assert(gpu::rendered.empty() && gpu::source_palettes==0);

    queue::render().flush();
    assert(ps2::renderer::render_pending(false,{},0)==Rendered::busy);
    assert(gpu::rendered.size()==1 && gpu::source_palettes==1 && g_state.ctx[1].alpha==0x44);
    assert(ps2::renderer::render_pending(false,{},0)==Rendered::busy);
    assert(gpu::rendered.size()==2 && gpu::source_palettes==1 && g_state.ctx[1].alpha==0x44);
    assert(ps2::renderer::render_pending(false,{},1000)==Rendered::idle);
    assert(queue::render().empty() && gpu::rendered.size()==2*count && gpu::source_palettes==3);
    for(unsigned i=0;i<2*count;++i) {
        const auto &triangle=gpu::rendered[i];
        const auto x=30+(i/count)*500;
        assert(triangle.material.ctx[1].alpha==0x44 && triangle.material.prim==(3|16|64|256|512));
        assert(triangle.vertices.size()==3 && triangle.vertices[0].x==x &&
               triangle.vertices[1].x==x+i%count+1 && triangle.vertices[2].x==x+i%count+2);
    }
    assert(g_state.ctx[1].alpha==0x88);

    queue::role()=queue::Role::Emulation;
    queue::render().hold();
    screen_source::TriangleRun strip;
    strip.topology=screen_source::TriangleRun::Topology::strip;
    strip.draw.topology=scene_source::WorldTopology::triangles;
    strip.draw.count=3;strip.draw.context=1;
    for(unsigned i=0;i<9;++i)strip.vertices.push_back({i,i*2,42,0x80776655});
    strip.suppressed.set(0);strip.suppressed.set(1);strip.suppressed.set(4);
    strip.vertices[0].q=INFINITY; // ADC excludes every use of this point.
    strip.vertices[4].q=INFINITY;
    assert(!submit(cpu,strip)); // this point also belongs to visible triangles
    strip.vertices[4].q=1;
    // Even a grid with no drawable cells authors its texture at the row boundary.
    auto material=strip.draw;material.topology=scene_source::WorldTopology::strip;
    material.material_only=true;material.count=0;
    material.textured=true;material.texture={0x91400000,{0x20000,0,0},{},0};
    assert(screen_source::submit.load()(cpu,material));
    gpu::rendered.clear();
    assert(submit(cpu,strip));
    queue::render().flush();
    for(unsigned i=0;i<8;++i)ps2::renderer::render_pending(false,{},0);
    assert(queue::render().empty() && source_texture(1).image==material.texture.image);
    const std::array<std::array<unsigned,3>,4> expected{{{2,3,4},{4,3,5},{6,5,7},{6,7,8}}};
    assert(gpu::rendered.size()==expected.size());
    for(unsigned i=0;i<expected.size();++i)for(unsigned j=0;j<3;++j)
        assert(gpu::rendered[i].vertices[j].x==expected[i][j]);

    queue::role()=queue::Role::Emulation;
    queue::render().hold();
    gpu::rendered.clear();
    screen_source::TriangleRun indexed;
    indexed.topology=screen_source::TriangleRun::Topology::indexed;
    indexed.draw=strip.draw;
    indexed.draw.smooth=true;indexed.draw.blend=true;indexed.draw.fixed_uv=false;
    indexed.vertices={{11,0,1,0x80776655},{22,0,2,0x40332211},{33,0,3,0x20442211}};
    indexed.indices={{2,0,1},{1,0,1},{0,2,2}};
    auto invalid=indexed;
    invalid.indices.back()[2]=3;
    assert(!submit(cpu,invalid));
    assert(submit(cpu,indexed));
    indexed.vertices[0].x=99;
    assert(screen_source::submit.load()(cpu,material));
    queue::render().flush();
    const std::array<std::array<unsigned,3>,3> points{{{33,11,22},{22,11,22},{11,33,33}}};
    for(unsigned i=0;i<points.size();++i) {
        assert(ps2::renderer::render_pending(false,{},0)==Rendered::busy);
        assert(gpu::rendered.size()==i+1);
        for(unsigned j=0;j<3;++j)assert(gpu::rendered[i].vertices[j].x==points[i][j]);
    }
    assert(ps2::renderer::render_pending(false,{},1000)==Rendered::idle && queue::render().empty());
    queue::role()=queue::Role::Emulation;
    queue::render().hold();
    gpu::rendered.clear();
    using Mesh=screen_source::DepthMesh;
    Mesh::Vertices vertices{};
    Mesh::Faces faces{};
    for(unsigned p=0;p<vertices.size();++p)vertices[p].x=500+p;
    for(unsigned f=0;f<faces.size();++f)faces[f]={{std::uint8_t(f%81),0,0},std::uint16_t(f%2)};
    screen_source::TriangleRun range;
    range.draw=indexed.draw;
    range.topology=screen_source::TriangleRun::Topology::depth;
    range.depth_mesh=std::make_shared<const Mesh>(vertices,faces);
    range.first_face=76;range.face_count=4;
    assert(submit(cpu,range));
    range.face_count=156;
    assert(!submit(cpu,range));
    range.depth_mesh.reset();
    queue::render().flush();
    // Last two zero-depth faces (2, 0), then the first two tied at depth 1.
    const std::array<unsigned,4> order{2,0,155,153};
    for(unsigned i=0;i<order.size();++i) {
        ps2::renderer::render_pending(false,{},0);
        assert(gpu::rendered.size()==i+1 && gpu::rendered[i].vertices[0].x==500+order[i]%81);
    }
    assert(queue::render().empty());


}

void check_queued_battle_draws() {
    using namespace ps2::renderer;
    namespace window=at1::window_ui;
    const auto drain=[] {
        assert(render_pending(false,{},1000)==ps2::Rendered::idle);
        queue::role()=queue::Role::Emulation;
    };
    queue::render().start(4096);
    queue::render().hold();
    at1::battle_numbers::Draw numbers{};
    numbers.texture.tex0=1u<<20;
    assert(at1::battle_numbers::submitter.load()(numbers));
    numbers.texture.tex0=2u<<20;
    assert(at1::native_ui::submitter.load()({3,4,1,1,{0x80444444}}));
    window::publish_display({1280,720,1280,720,8});
    window::Canvas canvas;
    canvas.space=window::space();
    canvas.frame=42;canvas.owner_epoch=7;
    canvas.fills.push_back({{0,0,8,8}});
    assert(window::submit(canvas));
    assert(!ps2::primitives_drawn() && gpu::ui_draws.empty());
    queue::render().flush();
    drain();
    assert(ps2::primitives_drawn()==1 && gpu::rendered.size()==1 && gpu::rendered[0].canvas);
    assert(source_texture(0).tex0==(1u<<20));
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
    ps2::renderer::advance_world_epoch();
    queue::render().flush();
    drain();
    assert(ps2::primitives_drawn()==1 && source_texture(0).tex0==(1u<<20));
    assert(gpu::ui_draws==expected && gpu::cancelled_dialogues==1);

    // Register immutable source meshes while graphics is parked. A later UI
    // draw has no mesh dependency and can complete on its first FIFO turn.
    for(unsigned i=0;i<32;++i) {
        const auto geometry=ps2::at1_qmap_atlas::world_geometry<1>(0x10000+64*i);
        assert(geometry && geometry->count==4 && geometry->vertices[0].local[3]==1);
    }
    assert(at1::native_ui::submitter.load()({3,4,1,1,{0x80666666}}));
    queue::render().flush();
    (void)render_pending(false,{},0);
    queue::role()=queue::Role::Emulation;
    assert(gpu::canvas_pixels==std::vector<std::uint32_t>{0x80666666});

    // The render owner is paused for a full descriptor teardown and a large
    // burst of authored state changes. Each observer sees its ordered state.
    ps2::Cpu cpu{};
    ps2::scene_source::WorldMaterial settings;
    using C=ps2::scene_source::WorldMaterialContext;
    settings.values.contexts[1].fields=C::scissor;
    ps2::screen_source::Draw draw;
    draw.count=2;draw.context=1;
    draw.material.contexts[1].fields=C::blend;
    draw.material.contexts[1].blend_value=0x44;
    for (unsigned image=1;image<=1800;++image) {
        ps2::at1_tim2_transfer::retire.load()(cpu,image*320);
    }
    for (unsigned change=1;change<=2400;++change) {
        settings.values.contexts[1].scissor_value=change;
        assert(ps2::screen_source::submit_material.load()(cpu,settings));
        if (change%8==0) assert(ps2::screen_source::submit.load()(cpu,draw));
    }
    queue::render().flush();
    const auto previous=gpu::rendered.size();
    drain();
    assert(gpu::retirements.size()==1800);
    for (unsigned i=0;i<1800;++i) assert(gpu::retirements[i]==(i+1)*320);
    assert(gpu::rendered.size()==previous+300);
    for (unsigned i=0;i<300;++i) {
        const auto &state=gpu::rendered[previous+i].material;
        assert(state.ctx[1].scissor==(i+1)*8 && state.ctx[1].alpha==0x44);
    }
    // A context-only restore sees the preceding display owner. The other
    // context continues to target its offscreen surface.
    namespace display=at1::display_resources;
    namespace surface=at1::surface_resources;
    const auto epoch=ps2::scene_source::world_epoch.load();
    display::Owner display_owner;
    display_owner.initialize(32,epoch,{640,448,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},
                             {640,448,true,false});
    const auto display_turn=display_owner.turn(0,{true,0,0},true);
    assert(display::consumer.load()(display_turn));
    const auto offscreen=surface::create(64,epoch,{256,256,display::ColorFormat::rgba5551,display::DepthFormat::unsigned32});
    assert(surface::consumer.load()({offscreen,3,{0,0,256,256},{true,0,0},true,false}));
    assert(surface::consumer.load()({{},2,{},{},false,true}));
    assert(ps2::screen_source::submit.load()(cpu,draw));
    queue::render().flush();
    drain();
    const auto &restored=gpu::rendered.back().material;
    assert(restored.ctx[0].native_color==offscreen->color.value);
    assert(restored.ctx[1].native_color==display_turn.resources->colors[display_turn.draw_bank].value);

    // An actual FIFO publication or changed epoch terminates an open prefix.
    settings.values.contexts[1].scissor_value=987;
    assert(ps2::screen_source::submit_material.load()(cpu,settings));
    queue::render().flush();
    drain();
    assert(g_state.ctx[1].scissor==987);
    settings.values.contexts[1].scissor_value=654;
    assert(ps2::screen_source::submit_material.load()(cpu,settings));
    ps2::renderer::advance_world_epoch();
    assert(ps2::screen_source::submit.load()(cpu,draw));
    queue::render().flush();
    drain();
    assert(gpu::rendered.back().material.ctx[1].scissor==987);

}

void check_inline_screen_and_numbers() {
    using namespace ps2;
    using namespace ps2::renderer;
    Cpu cpu{};
    auto &ring=queue::render();
    ring.start(2048);
    screen_source::Draw draw;
    draw.count=2;draw.textured=true;draw.context=1;
    draw.texture={0x91400000,{0x10000,0,0},{{0x10000,1,3},0,16}};
    const auto submit=screen_source::submit.load();
    at1::battle_numbers::Draw numbers;
    numbers.texture.tex0=1u<<20;
    // No consumer runs during this burst. A singleton is immediately visible,
    // and the immutable geometry and number values outlive source mutations.
    for(unsigned i=0;i<900;++i) {
        draw.vertices[0].x=i;
        if(i==600) draw.texture.image.object=0x20000;
        assert(submit(cpu,draw));
        if(!i) assert(!ring.empty());
    }
    for(unsigned i=0;i<180;++i) assert(at1::battle_numbers::submitter.load()(numbers));
    draw.material.contexts[1].fields=scene_source::WorldMaterialContext::blend;
    draw.material.contexts[1].blend_value=0x6a;
    assert(submit(cpu,draw));
    assert(gpu::rendered.empty() && gpu::ui_draws.empty());
    assert(ps2::renderer::render_pending(false,{},0)==ps2::Rendered::busy);
    assert(gpu::rendered.size()==1 && gpu::source_palettes==1);
    gpu::observe_render_turn=+[] {
        if(gpu::rendered.size()!=10)return;
        assert(ps2::primitives_drawn()==10);
        std::thread ee_log([] {
            queue::role()=queue::Role::Emulation;
            assert(ps2::primitives_drawn()==1); // first budgeted turn
        });
        ee_log.join();
        gpu::observe_render_turn=nullptr;
    };
    assert(ps2::renderer::render_pending(false,{},1000)==ps2::Rendered::idle);
    assert(!gpu::observe_render_turn);
    assert(gpu::rendered.size()==901 && gpu::ui_draws.size()==180 && gpu::source_palettes==3);
    for(unsigned i=0;i<900;++i) {
        const auto &result=gpu::rendered[i];
        assert(result.vertices[0].x==i && result.image.object==(i<600 ? 0x10000u : 0x20000u));
    }
    assert(gpu::rendered.back().material.ctx[1].alpha==0x6a);
    assert(ring.empty());
    queue::role()=queue::Role::Emulation;
    assert(submit(cpu,draw));
    assert(at1::battle_numbers::submitter.load()(numbers));
    ps2::renderer::advance_world_epoch();
    assert(ps2::renderer::render_pending(false,{},1000)==ps2::Rendered::idle);
    assert(gpu::rendered.size()==901 && gpu::ui_draws.size()==180 && gpu::cancelled_dialogues==1);
    // Each draw consumes a distinct scalar value. No resource lifetime is
    // created by the setter, including when its marker reaches a batch edge.
    queue::role()=queue::Role::Emulation;
    scene_source::WorldMaterial alpha;
    alpha.values.contexts[1].fields=scene_source::WorldMaterialContext::blend;
    draw.material={};
    const auto start=gpu::rendered.size();
    for(unsigned i=0;i<900;++i) {
        alpha.values.contexts[1].blend_value=0x44u+(std::uint64_t(i)<<32);
        assert(screen_source::submit_material.load()(cpu,alpha));
        assert(submit(cpu,draw));
    }
    assert(gpu::rendered.size()==start);
    assert(ps2::renderer::render_pending(false,{},1000)==ps2::Rendered::idle);
    for(unsigned i=0;i<900;++i)
        assert(gpu::rendered[start+i].material.ctx[1].alpha==0x44u+(std::uint64_t(i)<<32));
    // Independent HUD sprite endpoints and atlas bounds are scalar state
    // even when the world resource consumer is paused for the whole burst.
    queue::role()=queue::Role::Emulation;
    namespace hud=at1::hud_source;
    hud::enabled=true;
    draw.vertices[0].u=8;draw.vertices[0].v=184*16+8;
    draw.vertices[1].u=23*16+8;draw.vertices[1].v=207*16+8;
    hud::Vertex first{};
    first.owner=3;first.family=hud::Family::encounter;first.frame=1;
    first.epoch=hud::epoch.load();first.display={640,448,1280,896,42};
    for(unsigned i=0;i<900;++i) {
        first.original=0x200000000ull+i;
        first.actual=0x300000000ull+i;
        first.frame=i+1;
        auto second=first;
        second.original+=0x200;
        second.actual+=0x400;
        draw.hud=hud::Pair{first,second};
        if(i%2)draw.linear_cell=std::array<std::uint16_t,4>{0,184,23,207};
        else draw.linear_cell.reset();
        assert(submit(cpu,draw));
    }
    assert(gpu::hud_draws.empty());
    assert(ps2::renderer::render_pending(false,{},1000)==ps2::Rendered::idle);
    assert(gpu::hud_draws.size()==900);
    for(unsigned i=0;i<900;++i) {
        const auto &pair=gpu::hud_draws[i];
        assert(hud::same_sprite(pair.first,pair.second) && pair.first.frame==i+1 &&
               pair.first.owner==3 && pair.first.display==first.display &&
               pair.first.original==0x200000000ull+i && pair.first.actual==0x300000000ull+i &&
               pair.second.original==0x200000200ull+i && pair.second.actual==0x300000400ull+i);
        if(i%2)assert(gpu::rendered[start+900+i].material.ctx[1].tex1==0x60);
    }
    draw.hud.reset();
    draw.linear_cell.reset();
    const auto wrap_start=gpu::rendered.size();
    // The actual FIFO remains bounded. Let the producer reach its full
    // capacity before the consumer resumes, then cross several wraps.
    constexpr unsigned wraps=5000;
    std::atomic<unsigned> accepted{};
    std::thread producer([&] {
        for(unsigned i=0;i<wraps;++i) {
            draw.vertices[0].x=i;
            assert(submit(cpu,draw));
            accepted.store(i+1,std::memory_order_release);
        }
    });
    while(accepted.load(std::memory_order_acquire)<ring.capacity())std::this_thread::yield();
    assert(accepted.load()==ring.capacity());
    while(accepted.load(std::memory_order_acquire)!=wraps || !ring.empty())
        ps2::renderer::render_pending(false,{},10);
    producer.join();
    assert(gpu::rendered.size()==wrap_start+wraps && ring.empty());
    for(unsigned i=0;i<wraps;++i)assert(gpu::rendered[wrap_start+i].vertices[0].x==i);
}

void check_inline_screen_atlas() {
    using namespace ps2;
    using namespace ps2::renderer;
    Cpu cpu{};
    queue::render().start(2048);
    screen_source::Draw source;
    source.count=2;source.textured=true;source.context=1;
    source.texture={0x91400000,{0xadeae0+43*320,0,0},{},0};
    source.vertices[0]={0,0,17,0x80808080,8,184*16+8};
    source.vertices[1]={24*16,24*16,17,0x80808080,23*16+24,207*16+24};
    g_state.ctx[1].tex1=0x200;g_state.ctx[1].clamp=0x15;
    auto corner=source;
    constexpr unsigned sprite=0x410dd0;
    store_ram(sprite,std::uint16_t{43});
    at1_ui_screen::dialogue_frame_corner(sprite,corner);
    assert(corner.linear_cell);
    auto caption=source;
    const at1_caption_image::Image image{16,16,1,std::vector<std::uint8_t>(16*16*4,0x80)};
    assert(at1_caption_image::paint(cpu,image,{at1_tim2_transfer::kNativeSourceBit|3,0,0},{8,8,136,136},caption));
    const auto replacement=caption.paint->texture;
    const auto submit=screen_source::submit.load();
    for(unsigned i=0;i<900;++i) {
        auto &draw=i%2 ? caption : corner;
        draw.vertices[0].x=i;
        assert(submit(cpu,draw));
        if(i%2) assert(submit(cpu,source));
    }
    assert(gpu::rendered.empty());
    while(!queue::render().empty())ps2::renderer::render_pending(false,{},10);
    assert(gpu::rendered.size()==1350);
    for(unsigned i=0;i<450;++i) {
        const auto &cell=gpu::rendered[3*i];
        const auto &paint=gpu::rendered[3*i+1];
        const auto &plain=gpu::rendered[3*i+2];
        assert(cell.vertices[0].x==2*i && cell.vertices[0].u==0 && cell.vertices[0].v==184*16);
        assert(cell.vertices[1].u==24*16 && cell.vertices[1].v==208*16);
        assert(cell.material.ctx[1].tex1==0x60 && cell.material.ctx[1].clamp==
               (0xaull | (23ull<<14) | (184ull<<24) | (207ull<<34)));
        assert(cell.image==source.texture.image && paint.vertices[0].x==2*i+1);
        assert(paint.vertices[0].v==8 && paint.vertices[1].v==136 && paint.image==replacement.image &&
               paint.material.ctx[1].tex0==replacement.tex0 && paint.material.ctx[1].clamp==5);
        assert(plain.image==source.texture.image && plain.vertices[0].v==source.vertices[0].v);
        assert(plain.material.ctx[1].tex1==0x200 && plain.material.ctx[1].clamp==0x15 &&
               plain.material.ctx[1].tex0==source.texture.tex0);
        assert(cell.setup_generation!=paint.setup_generation && paint.setup_generation!=plain.setup_generation);
        if(i) assert(gpu::rendered[3*i-1].setup_generation!=cell.setup_generation);
    }
    assert(source_texture(1)==source.texture);

    // Both source choices outlive their producer and cross the real FIFO.
    // This would fail if compact primitive admission dropped caption leases
    // or if the consumer consulted a newer catalog/language publication.
    queue::role()=queue::Role::Emulation;
    std::array<std::weak_ptr<const at1::image::Data>,2> artwork;
    std::array<std::weak_ptr<const at1::resources::SourceAsset>,2> originals;
    for(unsigned version=0;version<2;++version) {
        auto authored=source;
        at1::native_ui::Canvas row;
        row.width=row.height=24;row.raster_scale=4;
        row.rgba.assign(96*96,0x80403020u+version);
        row.retain_caption(at1::image::ArtProfile::painted2d);
        auto original=std::make_shared<at1::resources::SourceAsset>();
        original->asset_id="source-version-"+std::to_string(version);
        authored.caption=screen_source::CaptionPaint{row.caption,original,{0,184,24,24}};
        artwork[version]=row.caption;originals[version]=original;
        assert(submit(cpu,authored));
    }
    assert(gpu::selected_captions.empty() && !artwork[0].expired() && !originals[0].expired());
    while(!queue::render().empty())ps2::renderer::render_pending(false,{},10);
    assert(gpu::selected_captions.size()==2);
    for(unsigned version=0;version<2;++version) {
        const auto &paint=gpu::selected_captions[version];
        assert(paint.image==artwork[version].lock() && paint.original==originals[version].lock());
        assert(paint.image->blocks.front()==0x80403020u+version &&
               paint.original->asset_id=="source-version-"+std::to_string(version));
        assert(paint.image->art_profile==at1::image::ArtProfile::painted2d);
    }
    gpu::selected_captions.clear();
    assert(artwork[0].expired() && artwork[1].expired() && originals[0].expired() && originals[1].expired());

    // A stretched fill stops at an edge, not the next texel center. Both
    // triangles of the rotated mirror must still name one complete tile.
    queue::role()=queue::Role::Emulation;
    const auto first_cell=gpu::rendered.size();
    auto fill=source;
    fill.texture.tex0=(1ull<<14)|(8ull<<26)|(8ull<<30)|(1ull<<34);
    fill.vertices[0]={0,0,17,0x80808080,24*16+8,208*16+8};
    fill.vertices[1]={96*16,48*16,17,0x80808080,48*16,232*16};
    assert(screen_source::bound_sprite_cell(fill,24,208,47,231));
    assert(submit(cpu,fill));
    auto quad=source;
    quad.texture=fill.texture;
    quad.count=4;quad.topology=scene_source::WorldTopology::strip;
    quad.vertices[0]={32*16,0,17,0x80808080,303*16+8,208*16+8};
    quad.vertices[1]={64*16,32*16,17,0x80808080,280*16-8,208*16+8};
    quad.vertices[2]={0,32*16,17,0x80808080,303*16+8,232*16+8};
    quad.vertices[3]={32*16,64*16,17,0x80808080,280*16-8,232*16+7};
    assert(!screen_source::bound_sprite_cell(quad,24,208,47,231));
    ++quad.vertices[3].v;
    assert(screen_source::bound_sprite_cell(quad,24,208,47,231));
    assert(submit(cpu,quad));
    while(!queue::render().empty())ps2::renderer::render_pending(false,{},10);
    assert(gpu::rendered.size()==first_cell+3);
    for(unsigned i=0;i<3;++i) {
        const auto &cell=gpu::rendered[first_cell+i];
        const auto period=i ? 256ull : 0ull;
        assert(cell.sample_bounds==((period+24)|((period+48)<<16)|(208ull<<32)|(232ull<<48)));
        assert(cell.vertices.size()==(i ? 3 : 2) && cell.material.ctx[1].tex1==0x200);
        assert(cell.vertices[0].u==(i ? quad.vertices[i-1].u : fill.vertices[0].u));
    }

    // A scaled CT32 movie keeps one continuous chart across a queue
    // boundary. A regular draw with that same resource inherits no override.
    queue::role()=queue::Role::Emulation;
    auto frame=source;
    frame.texture={1ull<<14 | 9ull<<26 | 8ull<<30 | 1ull<<34 | 1ull<<61,
                   {at1_fmv::image_descriptor,0,0},{},0};
    cpu.r[31].w[0]=0x14d554;cpu.r[22].w[0]=320;cpu.r[29].w[0]=0x10000;
    const auto start=gpu::rendered.size();
    for(unsigned col=0;col<20;++col) {
        store_ram(0x10000+24,col);
        frame.vertices[0]={col*512,0,17,0x80808080,col*256+4,4};
        frame.vertices[1]={(col+1)*512,448*16,17,0x80808080,(col+1)*256+4,224*16+4};
        assert(submit(cpu,frame));
        if(!col)queue::render().flush();
    }
    cpu.r[31].w[0]=0;
    assert(submit(cpu,frame));
    queue::render().flush();
    while(!queue::render().empty())ps2::renderer::render_pending(false,{},10);
    assert(gpu::rendered.size()==start+3);
    for(unsigned i=0;i<2;++i) {
        const auto &out=gpu::rendered[start+i];
        assert(out.material.ctx[1].tex1==0x60 && out.material.ctx[1].clamp==
               (0xaull | (319ull<<14) | (223ull<<34)));
        assert(out.vertices[0].u==(i?256u:0u) && out.vertices[1].u==(i?320u*16u:256u));
        assert(out.vertices[0].v==0 && out.vertices[1].v==224*16);
    }
    const auto &plain=gpu::rendered.back();
    assert(plain.material.ctx[1].tex1==0x200 && plain.material.ctx[1].clamp==0x15);
    assert(plain.vertices[0].u==frame.vertices[0].u && plain.vertices[1].v==frame.vertices[1].v);
}

void check_shared_ui_ink() {
    using namespace ps2::renderer;
    namespace ui=at1::native_ui;
    auto &ring=queue::render();
    ring.start(2048);
    std::array<std::shared_ptr<const ui::InkGeometry>,256> sources;
    auto tile=std::make_shared<ui::HighGlyph>();
    auto other_tile=std::make_shared<ui::HighGlyph>();
    const auto make_outline=[&]() {
        auto geometry=std::make_shared<ui::InkGeometry>();
        geometry->glyphs.push_back({tile,0,0,384,384,0,0,1,1,0x80123456});
        return geometry;
    };
    for(auto &source:sources)source=make_outline();
    // Two resident outlines share tiles, including repeated uses of a
    // single glyph and a distinct tile near the end. Neither may keep the
    // other's geometry or the shared glyph data alive after retirement.
    for(unsigned i=0;i<2;++i) {
        auto body=std::make_shared<ui::InkGeometry>();
        body->glyphs.resize(539,{tile,0,0,384,384,0,0,1,1,0x80123456});
        body->glyphs.push_back({other_tile,0,0,384,384,0,0,1,1,0x80010203});
        sources[i]=std::move(body);
    }
    const std::weak_ptr<const ui::HighGlyph> late_tile=other_tile;
    other_tile.reset();
    const std::weak_ptr<const ui::InkGeometry> first=sources.front();
    for(unsigned i=0;i<900;++i) {
        ui::Canvas canvas;
        canvas.ink=sources[i%sources.size()];
        canvas.width=canvas.height=8;
        canvas.raster_scale=4;
        canvas.x=i%700;
        canvas.ink_opacity=i%129;
        assert(ui::submitter.load()(std::move(canvas)));
    }
    sources={};
    assert(!first.expired());
    ring.flush();
    assert(ps2::renderer::render_pending(false,{},1000)==ps2::Rendered::idle);
    assert(first.expired() && gpu::outline_draws.size()==900);
    assert(late_tile.expired());
    for(unsigned i=0;i<900;++i)
        assert((gpu::outline_draws[i]==std::pair{int(i%700),i%129}));

    // One draw for each distinct RGBA allocation; a paused renderer holds
    // their exact bytes without charging a complete version for every pixel.
    queue::role()=queue::Role::Emulation;
    for(unsigned i=0;i<900;++i) {
        ui::Canvas canvas;
        canvas.width=canvas.height=1;
        canvas.rgba.push_back(0x80000000u+i);
        assert(ui::submitter.load()(std::move(canvas)));
    }
    ring.flush();
    assert(ps2::renderer::render_pending(false,{},1000)==ps2::Rendered::idle);
    assert(gpu::one_pixel_draws.size()==900);
    for(unsigned i=0;i<900;++i)assert(gpu::one_pixel_draws[i]==0x80000000u+i);

    // More than the old 128 version ceiling: the outlines only own one
    // glyph each and share the same high-resolution tile. No renderer may
    // consume this held batch before the producer finishes it. Preserve
    // allocation capacity accounting for the over-reserved dense canvas.
    queue::role()=queue::Role::Emulation;
    ring.hold();
    constexpr unsigned distinct=160;
    std::weak_ptr<const ui::InkGeometry> last;
    for(unsigned i=0;i<distinct;++i) {
        ui::Canvas canvas;
        canvas.width=canvas.height=8;
        canvas.ink=make_outline();
        last=canvas.ink;
        canvas.raster_scale=4;
        canvas.x=i;
        canvas.ink_opacity=i%129;
        assert(ui::submitter.load()(std::move(canvas)));
    }
    ui::Canvas reserved;
    reserved.width=reserved.height=1;
    reserved.rgba.reserve(std::size_t(ui::max_canvas_width)*ui::max_canvas_height*16);
    reserved.rgba.push_back(0x80000001u);
    assert(ui::submitter.load()(std::move(reserved)));
    ui::Canvas pixel;
    pixel.width=pixel.height=1;
    pixel.rgba.push_back(0x80000002u);
    assert(ui::submitter.load()(std::move(pixel)));
    assert(ring.empty() && !last.expired());
    ring.flush();
    assert(ps2::renderer::render_pending(false,{},1000)==ps2::Rendered::idle);
    assert(last.expired() && gpu::outline_draws.size()==900+distinct);
    for(unsigned i=0;i<distinct;++i)
        assert((gpu::outline_draws[900+i]==std::pair{int(i),i%129}));
    assert(gpu::one_pixel_draws.size()==902 && gpu::one_pixel_draws[900]==0x80000001u &&
           gpu::one_pixel_draws[901]==0x80000002u);
    // Direct UI and source-material screen commands share one raster working set.
    // Stop graphics, cross both the resident budget and a spool segment boundary,
    // then check every restored pixel and the exact mixed command order.
    queue::role()=queue::Role::Emulation;
    gpu::observe_dense_rasters=true;
    ps2::Cpu cpu{};
    for(unsigned i=0;i<8;++i) {
        ui::Canvas canvas;
        canvas.width=ui::max_canvas_width;
        canvas.height=ui::max_canvas_height;
        canvas.raster_scale=4;
        canvas.rgba.assign(std::size_t(canvas.width)*canvas.height*16,0x80000000u+i);
        if(i%2) {
            ps2::screen_source::Draw draw;
            draw.count=2;
            draw.canvas=std::move(canvas);
            assert(ps2::screen_source::submit.load()(cpu,draw));
        } else assert(ui::submitter.load()(std::move(canvas)));
    }
    assert(gpu::dense_rasters.empty());
    ring.flush();
    while(ps2::renderer::render_pending(false,{},1000)==ps2::Rendered::busy) {}
    assert(gpu::dense_rasters.size()==8);
    for(unsigned i=0;i<8;++i)assert(gpu::dense_rasters[i]==0x80000000u+i);

}
