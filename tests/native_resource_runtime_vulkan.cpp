// Actual source material owner, completed screen draws and native GPU pixels.
#include "render/gpu/gpu.cpp"
#include "rendering/resources/retail_screen_draw_wire.hpp"
#include <array>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string_view>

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
    const auto bits=ps2::at1_tim2_transfer::transfer_bits(format);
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
    native_scene_extent(width*g_scale,height*g_scale,width,height,false,{});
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
    flush();wait_idle();
    const auto read=hw::scene_read_color(surfaces->colors[bank].value);
    need(bool(read),"owned target unavailable");
    std::vector<U> result;
    need(read_native_surface_pixels(read.color,read.width,read.height,At1VkTextureAspect_All,result),"native color read failed");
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

void offscreen_surface() {
    reset();
    namespace target=at1::surface_resources;
    auto lease=target::create(0x179ba8,1,{32,16,resources::ColorFormat::rgba5551,
        resources::DepthFormat::unsigned32});
    const target::Turn turn{lease,3,{0,0,32,16},{true,0,0},true,false};
    ps2::renderer::render_surface(turn);
    need(ps2::renderer::g_state.ctx[0].native_color==lease->color.value,"offscreen source lost its target");
    ps2::screen_source::Draw fill;
    fill.count=2;fill.material.contexts[0].fields=source::WorldMaterialContext::test;
    fill.material.contexts[0].test_value=0x30000;
    constexpr U color=0x80785028u;
    for(auto &v:fill.vertices){v.rgba=color;v.q=1.f;}
    fill.vertices[0].x=(2048-16)*16;fill.vertices[0].y=(2048-8)*16;
    fill.vertices[1].x=(2048+16)*16;fill.vertices[1].y=(2048+8)*16;
    ps2::renderer::render_screen(fill);
    flush();wait_idle();
    auto read=hw::scene_read_color(lease->color.value);
    need(read && read.logical_w==32 && read.logical_h==16 && read.x_scale==1.f,"offscreen extent or camera chart changed");
    std::vector<U> before;
    need(read_native_surface_pixels(read.color,read.width,read.height,At1VkTextureAspect_All,before),"offscreen pixel read");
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
    constexpr U other_color=0x8038a0d8u;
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
            if(split)emit_all();
        }
    };
    const auto read_crossed_depth=[&] {
        const auto surface=hw::scene_read_surface(surfaces->colors[1].value);
        std::vector<U> depth;
        need(surface && read_native_surface_pixels(surface.depth,surface.color.width,surface.color.height,
             At1VkTextureAspect_DepthOnly,depth),"capture triangle depth unavailable");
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
    restore_display(nullptr);
    ps2::state::Reader input(saved.out.data(),saved.out.size());surface_state(input);
    flush();wait_idle();
    read=hw::scene_read_color(lease->color.value);
    std::vector<U> restored;
    need(read && read_native_surface_pixels(read.color,read.width,read.height,At1VkTextureAspect_All,restored),"restored offscreen pixels unavailable");
    need(restored==before,"offscreen state changed color samples");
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
    const auto before=pixels();MemoryState saved(true);image_state(saved);surface_state(saved);
    publish({object,0,0},PSMCT32,8,4,changed);image({object,0,0},PSMCT32,0);wait_idle();
    MemoryState restored(false);restored.data=saved.data;image_state(restored);surface_state(restored);
    need(restored.at==restored.data.size(),"native state framing mismatch");
    need(pixels()==before,"native checkpoint changed color surface");
    image({object,0,0},PSMCT32,16);const auto got=pixels();rectangle(got,original,16);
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
        need(argc>=2,"missing test case");need(init(Mode::primary),"headless native GPU initialization failed");
        const std::string_view name=argv[1];
        if(name=="offscreen")offscreen_surface();else if(name=="formats")formats();else if(name=="palettes")palettes();
        else if(name=="lifetime")lifetime();else if(name=="palette-lifetime")palette_lifetime();
        else if(name=="surfaces")surface_materials();
        else if(name=="pabe")pabe_material_pixels();
        else if(name=="checkpoint")checkpoint();else if(name=="required-owner")required_owner();
        else if(name=="retail-quads"){need(argc==3,"missing retail source file");source_quads(argv[2]);}
        else throw std::runtime_error("unknown native resource test");
        wait_idle();std::printf("PASS %s scale=%u\n",argv[1],g_scale);return 0;
    } catch(const std::exception &error){std::fprintf(stderr,"FAIL: %s\n",error.what());return 1;}
}
