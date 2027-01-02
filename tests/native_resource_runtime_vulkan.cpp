// Actual source material owner, completed screen draws and native GPU pixels.
#include "native_display_fixture.hpp"
#include "render/queue.hpp"
#include "ps2/memory.hpp"
#include "ps2/gs_image_transfer.hpp"
#include "at1_effect_depth.hpp"
#include "rendering/resources/retail_screen_draw_wire.hpp"
#include <array>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string_view>

// The queue consumer can read guest RAM while sealing a retail scene.
#include "fixtures/ee_ram_only.hpp"

static std::atomic<unsigned> render_passes{};
extern "C" At1VkRenderPass __real_at1VkEncoderBeginRenderPass(At1VkEncoder,const At1VkRenderPassDescriptor *);
extern "C" At1VkRenderPass __wrap_at1VkEncoderBeginRenderPass(At1VkEncoder encoder,const At1VkRenderPassDescriptor *desc) {
    ++render_passes;
    return __real_at1VkEncoderBeginRenderPass(encoder,desc);
}

namespace {
using namespace ps2::renderer;
using namespace ps2::renderer::gpu;
using U=std::uint32_t;
namespace source=ps2::scene_source;
namespace resources=at1::display_resources;
constexpr U width=640,height=448,sentinel=0x80342516u;
constexpr std::uint64_t object=0xadeae0;
resources::Owner owner;
resources::Lease surfaces;
State material;

void need(bool value,const char *why) { if(!value)throw std::runtime_error(why); }
void equal(U got,U expected,const char *why) {
    if(got!=expected){std::fprintf(stderr,"%s got=%08x expected=%08x\n",why,got,expected);throw std::runtime_error(why);}
}
std::vector<std::uint8_t> payload(std::span<const U> samples,U format) {
    const auto bits=ps2::gs::transfer_bits(format);
    need(bits!=0,"fixture format unsupported");
    std::vector<std::uint8_t> result((samples.size()*bits+7)/8);
    for(std::size_t i=0;i<samples.size();++i)for(U bit=0;bit<bits;++bit)
        if(samples[i]>>bit&1u)result[(i*bits+bit)/8]|=std::uint8_t(1u<<((i*bits+bit)&7u));
    return result;
}
void publish(source::ImageSource id,U format,U w,U h,std::span<const U> samples) {
    need(samples.size()==std::size_t(w)*h,"fixture source extent mismatch");
    auto bytes=payload(samples,format);
    publish_image({{id.object,id.part,id.bank},w,h,format,bytes});
    // The publication owns its pixels before the source reuses its buffer.
    std::fill(bytes.begin(),bytes.end(),0x5a);
}
void vertices(U color,U x,U y,U w,U h,bool textured,U z=0,const at1::hud_source::TextureSource &sample={}) {
    std::array<Vertex,2> v{};
    for(auto &p:v){p.r=color;p.g=color>>8;p.b=color>>16;p.a=color>>24;p.q=1.f;p.z=z;}
    v[0].x=x*16;v[0].y=y*16;
    v[1].x=(x+w)*16;v[1].y=(y+h)*16;v[1].u=w*16;v[1].v=h*16;
    material.prim=textured?0x116u:0x106u;
    ++g_setup_generation;
    draw(material,v.data(),2,sample);
}
void reset() {
    wait_idle();retire_images(object);retire_images(object+320);
    restore_display(nullptr);
    native_scene_extent(width*g_scale,height*g_scale,width,height,false);
    surfaces=owner.initialize(0xade9c0,1,
        {width,height,resources::ColorFormat::rgb8,resources::DepthFormat::unsigned16},
        {width,height,true,false});
    publish_display(owner.turn(0,{true,sentinel,0},true));
    publish_display(owner.turn(1,{true,sentinel,0},true));
    material={};material.colclamp=1;material.texa=0x8000000080ull;
    for(auto &c:material.ctx) {
        c.native_color=surfaces->colors[1].value;c.native_depth=surfaces->depth.value;
        c.native_width=width;c.native_height=height;
        c.frame=0;c.zbuf=(10ull<<24)|(1ull<<32);
        c.scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
        c.clamp=1u|(1u<<2);
    }
    ps2::renderer::g_state=material;
    vertices(sentinel,0,0,width,height,false);
}
std::uint64_t tex0(U format,U tw=3,U th=2,U csa=0,U cpsm=0) {
    // Identical irrelevant address bits for every owner and every draw.
    return 17u|(1ull<<14)|(std::uint64_t(format)<<20)|(std::uint64_t(tw)<<26)|
        (std::uint64_t(th)<<30)|(1ull<<34)|(1ull<<35)|(31ull<<37)|
        (std::uint64_t(cpsm)<<51)|(std::uint64_t(csa)<<56);
}
void image(source::ImageSource id,U format,U x,U y=0,std::uint64_t alpha=0x8000000080ull,
           source::PaletteSource palette={},U csa=0,U cpsm=0) {
    material.ctx[0].tex0=tex0(format,3,2,csa,cpsm);material.texa=alpha;
    if(palette && palette.order==source::PaletteSource::Order::linear)material.ctx[0].tex0|=1ull<<55;
    if (palette) need(select_palette(palette),"select sprite palette");
    vertices(0x80808080u,x,y,8,4,true,0,{material.ctx[0].tex0,id,palette});
}
std::vector<U> pixels(unsigned bank=1) {
    flush_until(PresentationClock::time_point::max());wait_idle();
    const auto read=hw::scene_read_color(surfaces->colors[bank].value);
    need(bool(read),"owned target unavailable");
    std::vector<U> result;
    need(read_native_surface_pixels(read.color,read.width,read.height,At1VkImageAspect_Auto,result),"native color read failed");
    std::vector<U> logical(width*height);
    for(U y=0;y<height;++y)for(U x=0;x<width;++x)
        logical[y*width+x]=result[std::size_t(y*g_scale)*read.width+x*g_scale];
    return logical;
}
std::vector<U> colors(U count,U seed) {
    std::vector<U> result(count);for(U i=0;i<count;++i)result[i]=seed+i*0x0105070bu;return result;
}
U expanded(U raw,U format,std::uint64_t texa) {
    if(format==PSMCT32)return raw;
    const U ta0=U(texa)&255,ta1=U(texa>>32)&255;const bool aem=texa&0x8000;
    if(format==PSMCT24)return (raw&0xffffffu)|((aem && !(raw&0xffffffu)?0u:ta0)<<24);
    return ((raw&31)<<3)|(((raw>>5)&31)<<11)|(((raw>>10)&31)<<19)|
        ((raw&0x8000u?ta1:aem && !(raw&0x7fffu)?0u:ta0)<<24);
}
void rectangle(std::span<const U> actual,std::span<const U> expected,U x,U y=0,U w=8,U h=4) {
    for(U row=0;row<h;++row)for(U col=0;col<w;++col)
        equal(actual[std::size_t(y+row)*width+x+col],expected[std::size_t(row)*w+col],"owned image pixel");
}
#include "rendering/materials/native_pabe_pixels.inc"

std::vector<U> effect_target_rgba() {
    flush_until(PresentationClock::time_point::max());wait_idle();
    const auto read=hw::scene_read_color(surfaces->colors[1].value);
    std::vector<U> rgba;
    need(read && read_native_surface_pixels(read.color,read.width,read.height,At1VkImageAspect_Auto,rgba),
         "effect target read failed");
    return rgba;
}

void queued_ui_sampling() {
    namespace screen=ps2::screen_source;
    constexpr auto replacement=ps2::at1_tim2_transfer::kNativeSourceBit | 7;
    const auto begin=[&] {
        reset();
        publish({object,0,0},PSMCT32,32,32,colors(1024,0x80445911));
        publish({replacement,0,0},PSMCT32,16,16,colors(256,0x80341355));
    };
    screen::Draw plain;
    plain.count=2;plain.textured=true;plain.texture={tex0(PSMCT32,5,5),{object,0,0},{},0};
    plain.vertices[0]={8*16,8*16,0,0x80808080,8,8};
    plain.vertices[1]={40*16,40*16,0,0x80808080,17*16+8,17*16+8};
    auto cell=plain,second=plain,caption=plain;
    cell.linear_cell=std::array<std::uint16_t,4>{0,1,6,8};
    second.linear_cell=std::array<std::uint16_t,4>{2,3,12,14};
    caption.paint=screen::ImagePaint{{tex0(PSMCT32,4,4),{replacement,0,0},{},0},{8,8,120,120}};
    std::array draws{plain,plain,cell,second,plain,caption,plain,cell,plain};
    for(unsigned i=0;i<draws.size();++i)
        for(auto &v:std::span(draws[i].vertices).first(2))v.x+=i*40*16;

    begin();
    for(const auto &draw:draws)ps2::renderer::render_screen(draw);
    const auto reference=effect_target_rgba();
    begin();
    auto &fifo=ps2::renderer::queue::render();
    fifo.start(16);
    ps2::Cpu cpu{};
    const auto submit=screen::submit.load();
    for(const auto &draw:draws)need(submit(cpu,draw),"queued UI draw refused");
    while(!fifo.empty())ps2::renderer::render_pending(false,{},10);
    const auto actual=effect_target_rgba();
    const auto changed=std::count_if(actual.begin(),actual.end(),[](U p){return p!=sentinel;});
    need(changed>=9*32*32 && actual==reference,"queued atlas/caption sampling changed source pixels");
}

void effect_grid_pixels() {
    namespace screen=ps2::screen_source;
    screen::TriangleRun run;
    run.topology=screen::TriangleRun::Topology::strip;
    run.draw.topology=source::WorldTopology::triangles;run.draw.count=3;
    run.draw.smooth=true;run.draw.blend=true;run.draw.fog=true;run.draw.fixed_uv=false;run.draw.textured=true;
    run.draw.texture={tex0(PSMCT32),{object,0,0},{}};
    for(unsigned i=0;i<18;++i) {
        screen::Vertex v;
        v.x=(20+40*(i/2)-3*(i%2))*16;v.y=(40+100*(i%2)+4*(i/2))*16;
        v.z=100+i;v.q=1.f+.05f*i;v.s=(i/2)*.1f*v.q;v.t=(i%2)*v.q;
        v.rgba=0x70443330u+i*0x020303u;v.fog=100+6*i;
        run.vertices.push_back(v);
    }
    for(const auto i:{0,4,9,12})run.suppressed.set(i);
    const auto begin=[&] {
        reset();publish({object,0,0},PSMCT32,8,4,colors(32,0x80234566));
        auto material=run.draw;material.material_only=true;material.count=0;
        material.material.fields=source::WorldMaterialValues::fog_color;
        material.material.fog_color_value=0x364421;
        ps2::renderer::render_screen(material);
        need(ps2::renderer::source_texture(0).image==run.draw.texture.image,"grid prefix lost image");
    };
    const auto expanded=[&] {
        begin();
        for(unsigned i=0;i+2<run.vertices.size();++i)if(!run.suppressed[i]) {
            auto triangle=run.draw;
            triangle.vertices[0]=run.vertices[i+(i%2)];
            triangle.vertices[1]=run.vertices[i+1-(i%2)];
            triangle.vertices[2]=run.vertices[i+2];
            ps2::renderer::render_screen(triangle);
        }
        return effect_target_rgba();
    };
    const auto reference=expanded();
    begin();
    need(ps2::renderer::render_screen(run),"grid strip was rejected");
    const auto pixels=effect_target_rgba();
    const auto changed=std::count_if(pixels.begin(),pixels.end(),[](U p){return p!=sentinel;});
    need(changed>8000 && pixels==reference,"grid strip changed retail triangle coverage or material");

    // Source grid records carry one tint and the original position/control
    // lanes. Compare their render against independently expanded triangles.
    screen::TriangleRun grid;
    grid.topology=run.topology;grid.draw=run.draw;grid.grid_tint=0x70553340;
    for(unsigned i=0;i<run.vertices.size();++i) {
        auto &v=run.vertices[i];
        v.rgba=grid.grid_tint;
        const unsigned adc=i>=2 && run.suppressed[i-2] ? 0x8000u : 0u;
        grid.grid.push_back({v.x|0x10000u,v.y|0x20000u,v.z|0xff000000u,
                             (unsigned(v.fog)<<4)|adc,v.s,v.t,v.q});
    }
    const auto grid_reference=expanded();
    begin();
    need(ps2::renderer::render_screen(grid),"authored grid records were rejected");
    need(effect_target_rgba()==grid_reference,"authored grid changed ADC, fog or color");
}
void sorted_effect_pixels() {
    namespace screen=ps2::screen_source;
    screen::TriangleRun run;
    run.topology=screen::TriangleRun::Topology::indexed;
    run.draw.topology=source::WorldTopology::triangles;
    run.draw.count=3;run.draw.smooth=true;run.draw.blend=true;run.draw.fixed_uv=false;
    run.vertices={
        {.x=100*16,.y=220*16,.z=0x100,.rgba=0x581030e0},
        {.x= 32*16,.y= 82*16,.z=0x270,.rgba=0x4400e020},
        {.x=260*16,.y= 68*16,.z=0x180,.rgba=0x384000f0},
        {.x=252*16,.y=180*16,.z=0x220,.rgba=0x64d03030},
        {.x= 48*16,.y= 40*16,.z=0x120,.rgba=0x50e04800},
        {.x=148*16,.y= 28*16,.z=0x240,.rgba=0x40b0e060},
        {.x=156*16,.y=244*16,.z=0x200,.rgba=0x682050e0}
    };
    run.indices={{4,2,0},{6,1,3},{0,5,3},{2,6,4}};
    const auto planes=[] {
        flush_until(PresentationClock::time_point::max());wait_idle();
        const auto surface=hw::scene_read_surface(surfaces->colors[1].value);
        need(bool(surface),"sorted effect lost its depth plane");
        const auto w=surface.color.width,h=surface.color.height;
        std::array<SurfacePlaneReadback,3> reads{};
        reads[0].texture=surface.color.color;
        reads[1].texture=surface.integer;
        reads[2].texture=surface.depth;
        for(auto &read:reads){read.width=w;read.height=h;read.aspect=At1VkImageAspect_Auto;}
        reads[2].aspect=At1VkImageAspect_Depth;
        need(read_surface_planes(reads,[&](At1VkEncoder encoder){surface.export_depth(encoder);}),
             "sorted effect plane read failed");
        std::array<std::vector<U>,3> result;
        for(unsigned i=0;i<reads.size();++i)result[i].assign(reads[i].pixels.begin(),reads[i].pixels.end());
        return result;
    };
    const auto begin=[] {
        reset();
        // The sorted effect inherits source-alpha blending from its caller.
        ps2::renderer::g_state.ctx[0].alpha=0x44;
        ps2::renderer::g_state.ctx[0].test=0x30000; // always write the original triangle depth
        ps2::renderer::g_state.ctx[0].zbuf&=~(1ull<<32);
        ++g_setup_generation;
    };
    const auto draw_triangle=[&](const auto &indices) {
        auto triangle=run.draw;
        for(unsigned i=0;i<3;++i)triangle.vertices[i]=run.vertices[indices[i]];
        ps2::renderer::render_screen(triangle);
    };
    begin();
    for(const auto &triangle:run.indices)draw_triangle(triangle);
    const auto reference=planes();
    begin();
    for(auto it=run.indices.rbegin();it!=run.indices.rend();++it)draw_triangle(*it);
    const auto reversed=planes();
    need(std::ranges::count_if(reference[0],[](U p){return p!=sentinel;})>8000 &&
         reference[0]!=reversed[0] && reference[1]!=reversed[1] && reference[2]!=reversed[2],
         "sorted effect fixture must distinguish blending and both depth planes");
    begin();
    need(ps2::renderer::render_screen(run),"sorted triangle list rejected");
    need(planes()==reference,"sorted effect changed retail triangle order, colors or depth");

    using Mesh=screen::DepthMesh;
    Mesh::Vertices vertices{};
    Mesh::Faces faces{};
    for(unsigned i=0;i<run.vertices.size();++i) {
        const auto &v=run.vertices[i];
        vertices[i]={v.x,v.y,v.z,v.rgba};
    }
    for(auto &face:faces)face.bucket=1023;
    // Tie at depth 0: authored face 130 must precede authored face 42.
    faces[130]={run.indices[0],0};faces[42]={run.indices[1],0};
    faces[2]={run.indices[2],8};faces[150]={run.indices[3],34};
    screen::TriangleRun slice;
    slice.draw=run.draw;
    slice.topology=screen::TriangleRun::Topology::depth;
    slice.depth_mesh=std::make_shared<const Mesh>(vertices,faces);
    begin();
    for(unsigned i=0;i<4;++i) {
        slice.first_face=i;slice.face_count=1;
        need(ps2::renderer::render_screen(slice),"authored depth interval rejected");
    }
    need(planes()==reference,"render-owned depth order changed RGBA, raw Z or Vulkan depth");
}
void offscreen_surface(bool full_rgb=false) {
    reset();
    namespace target=at1::surface_resources;
    auto lease=target::create(0x179ba8,1,{32,16,full_rgb ? resources::ColorFormat::rgb8_alpha1 : resources::ColorFormat::rgba5551,
        resources::DepthFormat::unsigned32});
    const target::Turn turn{lease,3,{0,0,32,16},{true,0,0},true,false};
    ps2::renderer::render_surface(turn);
    need(ps2::renderer::g_state.ctx[0].native_color==lease->color.value,"offscreen source lost its target");
    ps2::screen_source::Draw fill;
    fill.count=2;fill.material.contexts[0].fields=source::WorldMaterialContext::test;
    fill.material.contexts[0].test_value=0x30000;
    const U color=full_rgb ? 0x807b552fu : 0x80785028u;
    for(auto &v:fill.vertices){v.rgba=color;v.q=1.f;}
    fill.vertices[0].x=(2048-16)*16;fill.vertices[0].y=(2048-8)*16;
    fill.vertices[1].x=(2048+16)*16;fill.vertices[1].y=(2048+8)*16;
    ps2::renderer::render_screen(fill);
    flush_until(PresentationClock::time_point::max());wait_idle();
    auto read=hw::scene_read_color(lease->color.value);
    need(read && read.logical_w==32 && read.logical_h==16 && read.x_scale==1.f,"offscreen extent or camera chart changed");
    std::vector<U> before;
    need(read_native_surface_pixels(read.color,read.width,read.height,At1VkImageAspect_Auto,before),"offscreen pixel read");
    for(auto pixel:before)equal(pixel,color,"offscreen RGB5551 source raster");
    // The following shape samples the explicit offscreen ID into the display.
    ps2::renderer::g_state=material;
    ps2::screen_source::Draw composite;
    composite.count=2;composite.textured=true;composite.surface_lease=lease;
    composite.texture={tex0(PSMCT16,5,4),{},{},lease->color.value};
    for(auto &v:composite.vertices){v.rgba=0x80808080u;v.q=1.f;}
    composite.vertices[0].x=16*16;composite.vertices[0].y=24*16;
    composite.vertices[1].x=48*16;composite.vertices[1].y=40*16;
    composite.vertices[1].u=32*16;composite.vertices[1].v=16*16;
    ps2::renderer::render_screen(composite);
    // A Screen image in context 1 can be drawn between selection of the
    // transition capture and its next inherited use in context 0.
    const auto ink=colors(32,0x80342567u);
    publish({object,0,0},PSMCT32,8,4,ink);
    auto overlay=composite;
    overlay.context=1;
    overlay.surface_lease.reset();
    overlay.texture={tex0(PSMCT32),{object,0,0},{}};
    overlay.vertices[0].x=64*16;
    overlay.vertices[1].x=72*16;
    overlay.vertices[1].y=28*16;
    overlay.vertices[1].u=8*16;
    overlay.vertices[1].v=4*16;
    ps2::renderer::render_screen(overlay);
    composite.texture=ps2::renderer::source_texture(0);
    need(composite.texture.surface==lease->color.value,"overlay replaced the other context's capture");
    composite.vertices[0].y=48*16;
    composite.vertices[1].y=64*16;
    ps2::renderer::render_screen(composite);
    auto got=pixels();
    rectangle(got,std::vector<U>(32*16,color),16,24,32,16);
    rectangle(got,ink,64,24);
    rectangle(got,std::vector<U>(32*16,color),16,48,32,16);
    equal(got[23*width+16],sentinel,"offscreen composition touched an unrelated display pixel");
    // A full group in the battle swirl samples one external RGB5551 capture.
    // Its 360 wedges share the target and read no previous destination pixels.
    auto triangle=composite;
    triangle.count=3;triangle.blend=true;triangle.topology=source::WorldTopology::triangles;
    triangle.vertices[2]=triangle.vertices[1];
    for(auto &v:triangle.vertices){v.u=v.v=8;}
    constexpr U side=180,x=160,y=100;
    triangle.vertices[0].x=(x+side/2)*16;triangle.vertices[0].y=(y+side/2)*16;
    const auto edge=[&](auto &vertex,U i) {
        const auto offset=(i%90)*side/90;
        const U xs[]{offset,side,side-offset,0},ys[]{0,offset,side,side-offset};
        vertex.x=(x+xs[(i/90)%4])*16;vertex.y=(y+ys[(i/90)%4])*16;
    };
    const auto initial_passes=render_passes.load();
    for(U i=0;i<360;++i) {
        edge(triangle.vertices[1],i);edge(triangle.vertices[2],i+1);
        ps2::renderer::render_screen(triangle);
    }
    got=pixels();
    const auto passes=render_passes.load()-initial_passes;
    rectangle(got,std::vector<U>(side*side,color),x,y,side,side);
    equal(got[(y-1)*width+x],sentinel,"capture fan wrote beyond its edge");
    std::printf("capture fan: 360 triangles in %u render passes\n",passes);
    need(passes>0 && passes<8,"independent capture triangles fragmented the render pass");
    // Identical sampler bits do not make different capture generations
    // interchangeable. Overlap the three layers without flushing the target:
    // reordering A/B/A or extending either binding through its neighbor
    // changes the resulting rings.
    auto other=target::create(0x179ba9,1,lease->spec);
    ps2::renderer::render_surface({other,3,turn.viewport,turn.clear,true,false});
    const U other_color=full_rgb ? 0x803da3dfu : 0x8038a0d8u;
    for(auto &v:fill.vertices)v.rgba=other_color;
    ps2::renderer::render_screen(fill);
    ps2::renderer::g_state=material;
    const auto square=[&](const target::Lease &capture,U inset) {
        triangle.surface_lease=capture;
        triangle.texture.surface=capture->color.value;
        const U l=352+inset,t=96+inset,r=400-inset,b=144-inset;
        const U xs[]{l,r,r,l},ys[]{t,t,b,b};
        for(auto indices:{std::array{0,1,2},std::array{0,2,3}}) {
            for(unsigned n=0;n<3;++n) {
                triangle.vertices[n].x=16*xs[indices[n]];
                triangle.vertices[n].y=16*ys[indices[n]];
            }
            ps2::renderer::render_screen(triangle);
        }
    };
    square(lease,0); square(other,8);
    auto &ctx=triangle.material.contexts[0];
    ctx.fields|=source::WorldMaterialContext::scissor;
    ctx.scissor_value=(std::uint64_t(355)<<16)|(std::uint64_t(height-1)<<48);
    square(other,0); // Same capture, new clip: only its left strip is replaced.
    ctx.scissor_value=material.ctx[0].scissor;
    square(lease,16);
    got=pixels();
    for(U py=0;py<48;++py)for(U px=0;px<48;++px) {
        const auto inset=std::min({px,py,47-px,47-py});
        equal(got[(96+py)*width+352+px],px<4 || (inset>=8 && inset<16) ? other_color : color,
              "overlapping capture draws lost their ordered surface");
    }
    // Keep the triangle's leading raw Z, material and capture unchanged,
    // but cross the other two depth slopes and vary every vertex tint.
    // Compare the joined region with the same commands across a forced
    // batch cut. Both triangles must win somewhere in the overlap.
    triangle.blend=false;
    triangle.smooth=true;
    triangle.texture.tex0&=~(1ull<<35); // modulate instead of decal
    ctx.fields|=source::WorldMaterialContext::test|source::WorldMaterialContext::depth_policy;
    ctx.test_value=0x50000; // GEQUAL with depth writes
    ctx.depth_value=10ull<<24; // Z16, unmasked
    const auto crossed=[&](U x,bool split) {
        const U ys[]{168,168,216};
        const U xs[]{x,x+48,x};
        const U depths[2][3]{{512,4096,128},{512,128,4096}};
        const U tints[2][3]{{0x80000080u,0x80000060u,0x80000020u},
                           {0x80008000u,0x80002000u,0x80006000u}};
        for(unsigned draw=0;draw<2;++draw) {
            for(unsigned i=0;i<3;++i) {
                auto &v=triangle.vertices[i];
                v.x=16*xs[i];v.y=16*ys[i];v.z=depths[draw][i];v.rgba=tints[draw][i];
            }
            ps2::renderer::render_screen(triangle);
            if(split)flush_all();
        }
    };
    const auto read_crossed_depth=[&] {
        const auto surface=hw::scene_read_surface(surfaces->colors[1].value);
        std::vector<U> depth;
        need(surface && read_native_surface_pixels(surface.depth,surface.color.width,surface.color.height,
             At1VkImageAspect_Depth,depth),"capture triangle depth unavailable");
        return depth;
    };
    crossed(416,false);
    got=pixels();
    const auto joined_depth=read_crossed_depth();
    const auto sample=[&](U x,U y) { return got[(168+y)*width+416+x]; };
    need((sample(24,4)&0xffffu)>0 && (sample(24,4)&0xff00u)==0 &&
         (sample(4,24)&0xff00u)>0 && (sample(4,24)&255u)==0 &&
         sample(24,4)!=sample(16,4),"capture triangles did not interpolate two visible tints");
    // Run the serial oracle at exactly the same coordinates. Translating a
    // sloped triangle can change raster interpolation rounding at 2x.
    const auto prior=material;
    material.ctx[0].test=0x30000; // unconditional zero Z and sentinel RGB
    material.ctx[0].zbuf=10ull<<24;
    vertices(sentinel,416,168,48,48,false);
    material=prior;
    ps2::renderer::g_state=material;
    crossed(416,true);
    const auto serial=pixels();
    need(got==serial,"capture triangles changed color with batch frontier");
    need(joined_depth==read_crossed_depth(),"capture triangles changed native depth with batch frontier");
    ps2::state::Writer saved;surface_state(saved);
    // Cold-load the live guest owners without the higher-numbered binding
    // retained by that GPU checkpoint. There is no parked strip yet.
    target::retire(other->object);
    restore_display(nullptr);
    resources::detail::next_surface.store(lease->depth.value+1);
    ps2::state::Reader input(saved.out.data(),saved.out.size());surface_state(input);
    const auto fresh=target::create(other->object,2,other->spec);
    need(fresh->color.value>other->depth.value,"new surface aliases a restored renderer-only binding");
    target::retire(fresh->object);
    flush_until(PresentationClock::time_point::max());wait_idle();
    read=hw::scene_read_color(lease->color.value);
    std::vector<U> restored;
    need(read && read_native_surface_pixels(read.color,read.width,read.height,At1VkImageAspect_Auto,restored),"restored offscreen pixels unavailable");
    need(restored==before,"offscreen state changed color samples");
    // A strip latched this exact surface at 156C94. An interrupt can
    // repaint its bank and retire the guest object before the last vertex.
    namespace strip=ps2::projected_strip;
    strip::Progress partial{};
    partial.stack=0x4000;partial.record=0x6000;partial.count=1;
    partial.texture=composite.texture;partial.lease=lease;
    strip::save(7,std::move(partial));
    ps2::renderer::render_surface(turn);
    const U second=full_rgb ? 0x8035bf6du : 0x8030b868u;
    for(auto &v:fill.vertices)v.rgba=second;
    ps2::renderer::render_screen(fill);
    target::retire(lease->object);
    ps2::state::Writer parked;
    strip::state(parked);surface_state(parked);
    // A new PLAYER has only restored the live CPU display/owner tables.
    // Any higher numbered orphan in the GPU checkpoint must reserve its IDs.
    strip::parked.clear();
    const auto display_turn=owner.turn(0,{});
    restore_display(&display_turn);
    resources::detail::next_surface.store(surfaces->depth.value+1);
    ps2::state::Reader loading(parked.out.data(),parked.out.size());
    strip::state(loading);surface_state(loading);
    auto resumed=strip::take(7,0x4000,0x6000,1);
    need(resumed.lease && resumed.lease!=lease && resumed.texture.surface==lease->color.value,
         "parked strip lost its retired surface on cold restore");
    const auto replacement=target::create(lease->object,2,lease->spec);
    need(replacement->color.value>lease->depth.value,"new surface aliases a parked GPU binding");
    ps2::renderer::render_surface({replacement,3,turn.viewport,{true,0,0},true,false});
    ps2::renderer::g_state=material;
    composite.texture=resumed.texture;composite.surface_lease=std::move(resumed.lease);
    constexpr U resume_x=80,resume_y=72;
    composite.vertices[0].x=resume_x*16;composite.vertices[0].y=resume_y*16;
    composite.vertices[1].x=(resume_x+32)*16;composite.vertices[1].y=(resume_y+16)*16;
    ps2::renderer::render_screen(composite);
    rectangle(pixels(),std::vector<U>(32*16,second),resume_x,resume_y,32,16);
}

// Real render-owner regression, not a byte-array substitute for rasterization.
// Exercise the same physical chart at the default and fractional density.
void offscreen_full_rgb_gradient() {
    namespace target=at1::surface_resources;
    using C=source::WorldMaterialContext;
    constexpr U sw=256,sh=16;
    for(U percent:{100u,125u}) {
        reset();
        flush_until(PresentationClock::time_point::max());wait_idle();
        native_scene_extent(width*percent/100,height*percent/100,width,height,false);
        const auto lease=target::create(0x179ba800ull+percent,1,
            {sw,sh,resources::ColorFormat::rgb8_alpha1,resources::DepthFormat::unsigned32});
        ps2::renderer::render_surface({lease,3,{0,0,sw,sh},{true,0,0},true,false});
        ps2::screen_source::Draw fill;
        fill.count=2;fill.material.contexts[0].fields=C::test;
        fill.material.contexts[0].test_value=0x30000;
        const auto rect=[&](U x,U y,U w,U h,U rgba) {
            for(auto &v:fill.vertices){v.rgba=rgba;v.q=1.f;}
            fill.vertices[0].x=(2048-sw/2+x)*16;
            fill.vertices[1].x=(2048-sw/2+x+w)*16;
            fill.vertices[0].y=(2048-sh/2+y)*16;
            fill.vertices[1].y=(2048-sh/2+y+h)*16;
            ps2::renderer::render_screen(fill);
        };
        for(U x=0;x<sw;++x)rect(x,0,1,sh,0x80000000u|x*0x010101u);
        fill.blend=true;
        auto &ctx=fill.material.contexts[0];
        ctx.fields|=C::blend;
        constexpr U equations[]{0x44u,0x48u,0x42u};
        for(U i=0;i<3;++i) {
            ctx.blend_value=equations[i]; // source-over, additive, reverse subtract
            rect(0,(i+1)*4,sw,4,0x40030303u);
        }
        const auto value=[](U x,U band) -> U {
            switch(band) {
            case 0:return x;
            case 1:return (x+3)/2;
            case 2:return std::min(255u,x+1);
            default:return x>=2 ? x-2 : 0u;
            }
        };
        const auto get=[&](std::uint64_t id,U w,U h) {
            flush_until(PresentationClock::time_point::max());wait_idle();
            const auto view=hw::scene_read_color(id);
            std::vector<U> rgba;
            need(view && view.width==w && view.height==h &&
                 read_native_surface_pixels(view.color,w,h,At1VkImageAspect_Auto,rgba),
                 "fractional native RGB surface unavailable");
            return rgba;
        };
        const U pw=sw*percent/100,ph=sh*percent/100;
        const auto native=get(lease->color.value,pw,ph);
        const auto center=[&](U n){return (2*n+1)*percent/200;};
        for(U band=0;band<4;++band)for(U x=0;x<sw;++x)
            equal(native[std::size_t(center(band*4+1))*pw+center(x)],
                  (band==0 ? 0x80000000u : 0u)|value(x,band)*0x010101u,
                  "native RGB write/blend or one-bit alpha changed");
        // Distinct TA0/TA1 and AEM make it observable if the native surface
        // accidentally bypasses the author's packed-alpha sampler policy.
        ps2::renderer::g_state=material;
        ps2::renderer::g_state.texa=0xbe00008031ull;
        ps2::screen_source::Draw composite;
        composite.count=2;composite.textured=true;composite.surface_lease=lease;
        for(auto &v:composite.vertices){v.rgba=0x80808080u;v.q=1.f;}
        composite.vertices[0].x=32*16;composite.vertices[1].x=(32+sw)*16;
        composite.vertices[1].u=sw*16;composite.vertices[1].v=sh*16;
        for(U i=0;i<2;++i) {
            composite.texture={tex0(i ? PSMCT16S : PSMCT16,8,4),{},{},lease->color.value};
            const U y=32+24*i;
            composite.vertices[0].y=y*16;composite.vertices[1].y=(y+sh)*16;
            ps2::renderer::render_screen(composite);
        }
        const U dw=width*percent/100,dh=height*percent/100;
        const auto got=get(surfaces->colors[1].value,dw,dh);
        for(U i=0;i<2;++i)for(U band=0;band<4;++band)for(U x=0;x<sw;++x) {
            const U v=value(x,band),a=band==0 ? 0xbeu : (v&248u) ? 0x31u : 0u;
            equal(got[std::size_t(center(32+24*i+band*4+1))*dw+center(32+x)],
                  (a<<24)|v*0x010101u,"native CT16/16S sample lost RGB or TEXA/AEM");
        }
        std::printf("PASS full native RGB gradient, blends, TEXA and CT16/16S at %u%%\n",percent);
    }
}

void formats() {
    for(U format:{PSMCT32,PSMCT24,PSMCT16,PSMCT16S})for(bool aem:{false,true}) {
        reset();const auto alpha=0xbe00000031ull|(aem?0x8000u:0u);
        auto raw=colors(32,0x01352617u);raw[0]=0;raw[1]=0x8000;raw[2]=0x7fff;raw[3]=0xffff;raw[4]=0xff000000;
        std::vector<U> expected;for(auto v:raw)expected.push_back(expanded(v,format,alpha));
        publish({object,0,0},format,8,4,raw);image({object,0,0},format,0,0,alpha);
        auto got=pixels();rectangle(got,expected,0);equal(got[width*10+10],sentinel,"untouched color");
    }
}
void palettes() {
    for(U format:{PSMT8,PSMT8H,PSMT4,PSMT4HL,PSMT4HH}) {
        reset();const bool four=format==PSMT4 || format==PSMT4HL || format==PSMT4HH;
        const U count=four?16:256;
        auto indices=colors(32,0);for(U i=0;i<32;++i)indices[i]=(i*7)%count;
        const auto first=colors(count,0x80325416u),second=colors(count,0x80231587u);
        publish({object,0,0},format,8,4,indices);
        publish({object,1,0},PSMCT32,four?8:16,four?2:16,first);
        source::PaletteSource palette{{object,1,0},0,count,0,0,
            four?source::PaletteSource::Order::index4:source::PaletteSource::Order::index8};
        image({object,0,0},format,0,0,0x8000000080ull,palette);
        publish({object,1,0},PSMCT32,four?8:16,four?2:16,second);
        image({object,0,0},format,8,0,0x8000000080ull,palette);
        // A different bank is an explicit palette resource. Four-bit draws
        // select their exact sixteen-entry window; eight-bit draws need 256.
        const auto third=colors(count,0x80412657u);
        publish({object,1,1},PSMCT32,four?8:16,four?2:16,third);
        palette={{object,1,1},four?48u:0u,count,0,0,
            four?source::PaletteSource::Order::index4:source::PaletteSource::Order::index8};
        image({object,0,0},format,16,0,0x8000000080ull,palette,four?3:0);

        // A CSM2 owner supplies a full row, independently of the destination
        // window. The upper CSA and wrap do not change the selected colors.
        const auto linear=colors(count*2,0x4a97u);
        const U csa=four?19u:31u;
        publish({object,1,2},PSMCT16,count,2,linear);
        palette={{object,1,2},csa*16,count,1,0,source::PaletteSource::Order::linear};
        constexpr auto alpha=0x730000002dull;
        image({object,0,0},format,24,0,alpha,palette,csa,PSMCT16);
        // Missing explicit palette selection cannot inherit another draw's bank.
        bool rejected=false;try{image({object,0,0},format,32);}catch(const std::logic_error &){rejected=true;}
        need(rejected,"indexed draw inherited an unrelated palette");
        const auto got=pixels();
        for(U trial=0;trial<3;++trial){std::vector<U> expected;
            for(U index:indices){const auto stored=four?index:(index&~24u)|((index&8u)<<1)|((index&16u)>>1);
                expected.push_back(trial==0?first[stored]:trial==1?second[stored]:third[stored]);}
            rectangle(got,expected,trial*8);
        }
        std::vector<U> expected;
        for(U index:indices)expected.push_back(expanded(linear[count+index],PSMCT16,alpha));
        rectangle(got,expected,24);
    }
}
void lifetime() {
    reset();const auto a=colors(32,0x80315273u),b=colors(32,0x807b29d1u);
    publish({object,0,0},PSMCT32,8,4,a);image({object,0,0},PSMCT32,0);
    // Repeated publication and a different source can occur between draws
    // without forcing the prior immutable material onto the GPU yet.
    publish({object,0,0},PSMCT32,8,4,a);
    publish({object+320,0,0},PSMCT32,8,4,a);
    publish({object,0,0},PSMCT32,8,4,b);image({object,0,0},PSMCT32,8);
    image({object+320,0,0},PSMCT32,16);
    retire_images(object);retire_images(object+320);
    // Reusing the same source identity must not rewrite either retained
    // version. No explicit raster flush separates these lifetimes.
    publish({object,0,0},PSMCT32,8,4,a);image({object,0,0},PSMCT32,24);
    retire_images(object);
    const auto got=pixels();rectangle(got,a,0);rectangle(got,b,8);rectangle(got,a,16);rectangle(got,a,24);
}
void palette_lifetime() {
    reset();const auto first=colors(16,0x80315273u),second=colors(16,0x807b29d1u);
    std::vector<U> indices(32);for(U i=0;i<32;++i)indices[i]=i%16;
    const source::PaletteSource palette{{object,1,0},0,16,0,0,source::PaletteSource::Order::index4};
    publish({object,0,0},PSMT4,8,4,indices);
    publish(palette.image,PSMCT32,8,2,first);
    // Preparing a palette before its first draw and repeating that selection
    // after unrelated publications must preserve the same source contents.
    for(unsigned i=0;i<80;++i) {
        need(select_palette(palette),"prepared palette unavailable");
        publish({object+320,0,0},PSMCT32,8,4,colors(32,0x80325416u+i));
    }
    image({object,0,0},PSMT4,0,0,0x8000000080ull,palette);
    publish(palette.image,PSMCT32,8,2,first);
    image({object,0,0},PSMT4,8,0,0x8000000080ull,palette);
    publish(palette.image,PSMCT32,8,2,second);
    image({object,0,0},PSMT4,16,0,0x8000000080ull,palette);
    retire_images(object);
    publish({object,0,0},PSMT4,8,4,indices);
    publish(palette.image,PSMCT32,8,2,first);
    image({object,0,0},PSMT4,24,0,0x8000000080ull,palette);
    retire_images(object);
    const auto got=pixels();
    for(U trial=0;trial<4;++trial) {
        std::vector<U> expected;for(const auto index:indices)expected.push_back((trial==2?second:first)[index]);
        rectangle(got,expected,trial*8);
    }
}
void surface_materials() {
    reset();constexpr std::array<U,3> inks{0x80315273,0x807b29d1,0x8029a4d3};
    publish_display(owner.turn(0,{true,inks[0],0},false));
    publish_display(owner.turn(1,{true,inks[1],0},false));
    material.ctx[0].tex0=tex0(PSMCT24,10,9);material.ctx[0].clamp=1u|(1u<<2);
    const auto issue=[&](unsigned bank,unsigned x){
        vertices(0x80808080u,x,0,16,16,true,0,{material.ctx[0].tex0,{},{},surfaces->colors[bank].value});
    };
    issue(0,32);issue(1,64);issue(0,96);
    publish_display(owner.turn(0,{true,inks[2],0},false));issue(0,128);
    const auto got=pixels();
    for(U n=1;n<=4;++n)for(U y=0;y<16;++y)for(U x=0;x<16;++x)
        equal(got[y*width+n*32+x]&0xffffffu,inks[n==2?1:n==4?2:0]&0xffffffu,"surface feedback identity or lifetime");
    const auto tiles=capture_span({surfaces,surfaces->colors[1],128/16,1});
    const auto capture=tiles.rgb();
    need(capture.size()==768,"native source capture unavailable");
    for(U i=0;i<256;++i)for(U c=0;c<3;++c)equal(capture[i*3+c],(inks[2]>>(c*8))&255,"captured RGB");
}
struct MemoryState:ps2::state::Stream {
    std::vector<std::uint8_t> data;std::size_t at{};
    explicit MemoryState(bool save):Stream(save){}
    void bytes(void *p,std::size_t n) override {
        if(saving()){const auto *b=static_cast<std::uint8_t*>(p);data.insert(data.end(),b,b+n);}
        else{need(at+n<=data.size(),"truncated native state");std::memcpy(p,data.data()+at,n);at+=n;}
    }
};
void checkpoint() {
    reset();const auto original=colors(32,0x80315273u),changed=colors(32,0x807b29d1u);
    publish({object,0,0},PSMCT32,8,4,original);image({object,0,0},PSMCT32,0);
    // One bank is revoked by the producer while the renderer still owns the
    // preceding version. Other banks of the same object retain admission.
    using namespace ps2::at1_tim2_transfer;
    const ps2::scene_source::ImageSource main_image{object,0,0},revoked{object+320,0,0},bank{object+320,1,3};
    publish({revoked.object,0,0},PSMCT32,8,4,changed);
    publish({bank.object,1,3},PSMCT32,8,4,original);
    Publications receipts;
    const auto bytes=payload(original,PSMCT32);
    receipts.remember({main_image,8,4,PSMCT32,bytes});
    receipts.remember({revoked,8,4,PSMCT32,bytes});
    receipts.remember({bank,8,4,PSMCT32,bytes});
    receipts.objects.at(revoked.object).invalidate(0);
    const auto before=pixels();MemoryState saved(true);image_state(saved,&receipts);surface_state(saved);
    publish({object,0,0},PSMCT32,8,4,changed);image({object,0,0},PSMCT32,0);wait_idle();
    receipts={};
    receipts.remember({revoked,8,4,PSMCT32,bytes});
    MemoryState restored(false);restored.data=saved.data;image_state(restored,&receipts);surface_state(restored);
    need(receipts.contains(main_image) && !receipts.contains(revoked) && receipts.contains(bank),
         "checkpoint conflated a resident revision and an admitted source");
    need(restored.at==restored.data.size(),"native state framing mismatch");
    need(pixels()==before,"native checkpoint changed color surface");
    image({object,0,0},PSMCT32,16);const auto got=pixels();rectangle(got,original,16);
    image({revoked.object,0,0},PSMCT32,32);rectangle(pixels(),changed,32);
    // The native registry round-trip has no physical placement to reconstruct.
    MemoryState again(true);image_state(again);need(again.data.size()<4096,"small native image checkpoint grew a memory arena");
}
void required_owner() {
    reset();publish({object+320,0,0},PSMCT32,8,4,colors(32,0x80315273u));
    bool refused=false;try{image({object,0,0},PSMCT32,0);}catch(const std::logic_error &){refused=true;}
    need(refused,"missing owner used another image");
    for(bool wrong_format:{false,true}){
        publish({object,0,0},wrong_format?PSMCT24:PSMCT32,wrong_format?8:4,4,
            colors(wrong_format?32:16,0x80315273u));
        refused=false;try{image({object,0,0},PSMCT32,0);}catch(const std::logic_error &){refused=true;}
        need(refused,"incomplete owner silently used another image");
    }
    const auto got=pixels();for(auto v:got)equal(v,sentinel,"refused draw changed pixels");
}

struct QuadPoint {double x{},y{};};
struct PlacedQuad {std::array<QuadPoint,4> points;U color{};};
std::uint64_t place_quad(const ps2::screen_source::Draw &quad,U x,U y,PlacedQuad &placed) {
    need(quad.count==4,"retail quad corner count changed");
    U min_x=65535,min_y=65535;
    for(U i=0;i<4;++i) {
        const U xy[]{quad.vertices[i].x,quad.vertices[i].y};
        min_x=std::min(min_x,xy[0]);min_y=std::min(min_y,xy[1]);
        placed.points[i]={double(xy[0]),double(xy[1])};
    }
    const U ox=(min_x/16-x)*16,oy=(min_y/16-y)*16;
    for(auto &p:placed.points){p.x-=ox;p.y-=oy;}
    return ox|(std::uint64_t(oy)<<32);
}
void check_quad_halves(std::span<const U> actual,const PlacedQuad &quad) {
    for(const auto triangle:{std::array{0u,1u,2u},std::array{1u,2u,3u}}) {
        unsigned checked=0;
        for(U y=0;y<32;++y)for(U x=0;x<64;++x) {
            const QuadPoint center{16*x+8.,16*y+8.};
            bool positive=true,negative=true;
            for(U edge=0;edge<3;++edge) {
                const auto a=quad.points[triangle[edge]],b=quad.points[triangle[(edge+1)%3]];
                const auto dx=b.x-a.x,dy=b.y-a.y;
                const auto cross=dx*(center.y-a.y)-dy*(center.x-a.x);
                // A full-pixel margin excludes coverage/top-left tie rules;
                // both complete images are compared separately below.
                const auto margin=16.*std::sqrt(dx*dx+dy*dy);
                positive &= cross>margin;negative &= cross< -margin;
            }
            if(positive || negative) {
                equal(actual[y*width+x],quad.color,"one authored quad triangle lost its retained source material");
                ++checked;
            }
        }
        need(checked>0,"retail quad has no independently checked triangle interior");
    }
}
void source_quads(const char *path) {
    std::ifstream input(path,std::ios::binary);retail_screen_wire::FileHeader header{};
    input.read(reinterpret_cast<char*>(&header),sizeof header);
    need(header.version==1 && header.count==8,"expected eight native source quads");
    std::vector<ps2::screen_source::Draw> quads;
    for(U i=0;i<header.count;++i) {
        retail_screen_wire::Record record{};
        input.read(reinterpret_cast<char*>(&record),sizeof record);
        need(input.good(),"truncated retail source fixture");
        quads.push_back(retail_screen_wire::decode(record));
    }
    constexpr std::array inks{0x80672b19u,0x8017a63du,0x80ca53b8u,0x80319ac7u};
    for(U group=0;group<4;++group){
        reset();ps2::renderer::g_state=material;
        ps2::renderer::g_state.colclamp=1;ps2::renderer::g_state.ctx[0].clamp=5;
        const auto &a=quads[group*2].texture,&b=quads[group*2+1].texture;
        need(a.tex0==b.tex0 && a.image!=b.image,"retail source owners did not share sampler bits");
        const U format=U(a.tex0>>20)&63;const bool indexed=format==PSMT8;
        const auto update=[&](const at1::hud_source::TextureSource &src,U version){
            publish(src.image,format,32,32,std::vector<U>(1024,indexed?version+1:inks[version]));
            if(indexed){std::vector<U> palette(256,0x80e103f7u);palette[version+1]=inks[version];
                publish(src.palette.image,PSMCT32,16,16,palette);}
        };
        std::array<PlacedQuad,3> placed;
        for(U draw=0;draw<3;++draw){const auto &quad=quads[group*2+(draw==1)];
            update(quad.texture,draw);
            placed[draw].color=inks[draw];ps2::renderer::g_state.ctx[0].xyoffset=place_quad(quad,2+18*draw,2,placed[draw]);
            ++g_setup_generation;ps2::renderer::render_screen(quad);
        }
        update(a,3);const auto got=pixels();for(const auto &quad:placed)check_quad_halves(got,quad);
    }
}
}
int main(int argc,char **argv) {
    // The host closes its GPU owner before process teardown. Vulkan layers
    // may initialize later globals whose destructors precede atexit handlers.
    struct RendererLifetime {
        ~RendererLifetime() { shutdown(); }
    } renderer_lifetime;
    try {
        need(argc>=2,"missing test case");
        const std::string_view name=argv[1];
        if(name=="queued-ui")ps2::init_graphics();
        else need(init(nullptr),"headless native GPU initialization failed");
        if(name=="queued-ui")queued_ui_sampling();
        else if(name=="sorted-effect")sorted_effect_pixels();
        else if(name=="effect-grid")effect_grid_pixels();else if(name=="offscreen"){offscreen_surface();offscreen_surface(true);offscreen_full_rgb_gradient();}else if(name=="formats")formats();else if(name=="palettes")palettes();
        else if(name=="lifetime")lifetime();else if(name=="palette-lifetime")palette_lifetime();
        else if(name=="surfaces")surface_materials();
        else if(name=="pabe")pabe_material_pixels();
        else if(name=="checkpoint")checkpoint();else if(name=="required-owner")required_owner();
        else if(name=="retail-quads"){need(argc==3,"missing retail source file");source_quads(argv[2]);}
        else throw std::runtime_error("unknown native resource test");
        wait_idle();std::printf("PASS %s scale=%u\n",argv[1],g_scale);return 0;
    } catch(const std::exception &error){std::fprintf(stderr,"FAIL: %s\n",error.what());return 1;}
}
