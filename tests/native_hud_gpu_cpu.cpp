// Execute the shipping HUD adapter, exact state gate and immutable material
// Consumer. Flush retirement and Canvas submission are controlled;
// this is not a Vulkan raster, presentation or live-game visual test.
#include "gpu.hpp"
#include "at1_hud_bridge.hpp"
#include "at1_hud_canvas.hpp"
#include "at1_battle_materials.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_hd_textures.hpp"
#include "at1_native_ui_bridge.hpp"
#include "at1_tim2_transfer.hpp"
#include "native_image_binding.hpp"
#include "native_raster_state.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace ps2::renderer {
State g_state{}; // Deliberately different from the State passed to each draw.
#include "hud_source_materials.inc"
}
namespace boundary {
bool accepting=true, invalidate_on_flush=false;
unsigned submits=0, flushes=0, fallbacks=0, source_captions=0;
at1::window_ui::Canvas accepted;
// Optional connected readback fixture installs the real window renderer here.
// The CPU replay leaves it null and controls only admission/failure results.
bool (*native_submit)(const at1::window_ui::Canvas &)=nullptr;
}
namespace ps2::renderer::gpu {
namespace {
at1::hd::Consumer g_hd,g_battle_probe;
namespace battle=at1::battle_materials;
namespace battle_numbers=at1::battle_numbers;
Mode g_mode=Mode::primary;
void *g_device=reinterpret_cast<void *>(1),*g_surface=reinterpret_cast<void *>(2);
bool g_pc_scene=true;

bool source_material_trace(){return false;}
bool battle_material_trace(){return false;}
std::uint64_t frame_count(){return 1;}
#include "hud_material_bindings.inc"
#include "hud_native_materials.inc"
void flush_all() {
    ++boundary::flushes;
    if(boundary::invalidate_on_flush) {
        g_native_images.release_object(ps2::at1_tim2_transfer::kNativeSourceBit|1u);
        boundary::invalidate_on_flush=false;
    }
}
}
bool draw_window_ui(const at1::window_ui::Canvas &canvas,const char **) {
    ++boundary::submits;
    if(!boundary::accepting || !at1::window_ui::valid(canvas) ||
       canvas.space.display!=at1::window_ui::display())return false;
    if(boundary::native_submit && !boundary::native_submit(canvas))return false;
    boundary::accepted=canvas;
    return true;
}
#include "at1_hud_gpu.inc"
#include "hud_caption_admission.inc"
}

namespace fixture {
using namespace ps2::renderer;
using namespace ps2::renderer::gpu;
namespace ui=at1::window_ui;
namespace coordinates=at1::ui_coordinates;
namespace provenance=at1::hud_source;
namespace battle=at1::battle_materials;
using Pair=provenance::Pair;
using Pixels=std::vector<std::uint32_t>;
using Bytes=std::vector<std::uint8_t>;
unsigned checks=0,scenarios=0;
std::string scenario;
void check(bool value,const char *message) {
    ++checks;
    if(!value)throw std::runtime_error(scenario+": "+message);
}
void near(double actual,double expected,const char *message) {
    check(std::abs(actual-expected)<1e-8,message);
}
void begin(const char *name) {scenario=name;++scenarios;}
const coordinates::DisplayMetrics display{1280,720,1920,1080,41};
std::uint64_t xyz(double x,double y,unsigned z=17) {
    return std::uint64_t(std::llround((1728+x)*16))|
        (std::uint64_t(std::llround((1824+y)*16))<<16)|(std::uint64_t(z)<<32);
}
Pair pair(double x0=500,double y0=100,double x1=508,double y1=104,
          double ax0=455,double ax1=461) {
    provenance::Vertex a,b;
    a.owner=b.owner=0x1db6c0;a.family=b.family=provenance::Family::encounter;
    a.frame=b.frame=11;a.epoch=b.epoch=7;a.display=b.display=display;
    a.original=xyz(x0,y0);b.original=xyz(x1,y1);
    a.actual=xyz(ax0,y0);b.actual=xyz(ax1,y1);
    return {a,b};
}
std::array<Vertex,2> vertices(const Pair &p,double u0=.5,double v0=.5,double u1=8.5,double v1=4.5,
                             std::uint32_t rgba=0x80808080) {
    std::array<Vertex,2> result{};
    const std::array points{p.first.actual,p.second.actual};
    const std::array us{u0,u1},vs{v0,v1};
    for(unsigned i=0;i<2;++i) {
        auto &v=result[i];v.x=unsigned(points[i])&65535;v.y=unsigned(points[i]>>16)&65535;v.z=unsigned(points[i]>>32);
        v.u=unsigned(std::llround(us[i]*16));v.v=unsigned(std::llround(vs[i]*16));
        v.r=std::uint8_t(rgba);v.g=std::uint8_t(rgba>>8);v.b=std::uint8_t(rgba>>16);v.a=std::uint8_t(rgba>>24);
    }
    return result;
}
std::uint64_t scissor(unsigned left=0,unsigned top=0,unsigned right=639,unsigned bottom=447) {
    return left|(std::uint64_t(right)<<16)|(std::uint64_t(top)<<32)|(std::uint64_t(bottom)<<48);
}
std::uint64_t tex0(unsigned psm=PSMCT32,unsigned tw=3,unsigned th=2,unsigned bp=256,unsigned cbp=1024) {
    return bp|(std::uint64_t(std::max(1u,(1u<<tw)/64))<<14)|(std::uint64_t(psm)<<20)|
        (std::uint64_t(tw)<<26)|(std::uint64_t(th)<<30)|(1ull<<34)|(std::uint64_t(cbp)<<37);
}
State state(bool textured=true) {
    State s{};s.prim=textured?0x156:0x46;s.colclamp=1;s.texa=0x8000000080ull;
    auto &c=s.ctx[0];c.tex0=tex0();c.xyoffset=1728*16ull|(1824*16ull<<32);
    c.frame=(10ull<<16)|(1ull<<24);c.alpha=0x44;c.zbuf=1ull<<32;c.scissor=scissor();
    c.native_color=1;c.native_depth=2;c.native_width=640;c.native_height=448;
    return s;
}
void reset() {
    g_hud_builder.reset();g_hud_accepted=g_hud_refused=0;
    boundary::accepted={};boundary::accepting=true;boundary::invalidate_on_flush=false;
    boundary::submits=boundary::flushes=boundary::fallbacks=boundary::source_captions=0;
    g_mode=Mode::primary;g_device=reinterpret_cast<void *>(1);g_surface=reinterpret_cast<void *>(2);g_pc_scene=true;
    battle::active=false;battle::battle_resource_served=false;
    std::atomic_store(&battle::materials,std::shared_ptr<const battle::Materials>{});
    std::atomic_store(&battle::sources,std::shared_ptr<const at1::resources::SourceCatalog>{});
    g_battle_probe.bind_sources(nullptr);g_battle_probe.reset();
    g_hd.configure("");g_hd.bind_sources(nullptr);g_hd.reset();
    g_native_images.clear();g_image_bindings.clear();
    g_palette_views.clear();
    provenance::enabled=true;provenance::epoch=7;ui::publish_display(display);
    ps2::renderer::g_state={};ps2::renderer::g_state.ctx[0].scissor=scissor(0,0,1,1);
}
unsigned bits(unsigned psm) {
    return psm==PSMT8 || psm==PSMT8H ? 8 :
        psm==PSMT4 || psm==PSMT4HL || psm==PSMT4HH ? 4 :
        psm==PSMCT24 ? 24 : psm==PSMCT16 ? 16 : 32;
}
constexpr auto image_object=ps2::at1_tim2_transfer::kNativeSourceBit|1u;
ps2::scene_source::PaletteSource palette_source;
void publish(unsigned psm,unsigned width,const Pixels &pixels,bool palette=false) {
    const unsigned bpp=bits(psm);
    Bytes bytes((pixels.size()*bpp+7)/8);
    for(std::size_t i=0;i<pixels.size();++i)for(unsigned bit=0;bit<bpp;++bit)
        bytes[(i*bpp+bit)/8]|=std::uint8_t(((pixels[i]>>bit)&1u)<<((i*bpp+bit)%8));
    check(bool(g_native_images.upload({image_object,palette?1u:0u,0},
        {palette?unsigned(pixels.size()):width,palette?1u:unsigned(pixels.size()/width),psm},bytes)),"source image publication failed");
    if(palette)palette_source={{image_object,1,0},0,unsigned(pixels.size()),0,0,
        ps2::scene_source::PaletteSource::Order::linear};
}
Pixels source_pixels() {
    Pixels pixels(32);
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<8;++x)
        pixels[y*8+x]=((x==0?0u:x==7?64u:128u)<<24)|(y<<16)|(x<<8)|(x+16*y);
    return pixels;
}
void upload_original(const Pixels &pixels=source_pixels()) {publish(PSMCT32,8,pixels);}
bool draw(const State &s,const std::array<Vertex,2> &v,const Pair &p) {
    auto owned=p;
    if((s.prim&16u) && !owned.first.texture && g_native_images.find({image_object,0,0})) {
        const auto format=unsigned(s.ctx[0].tex0>>20)&63;
        const bool indexed=format==PSMT8 || format==PSMT8H || format==PSMT4 || format==PSMT4HL || format==PSMT4HH;
        owned.first.texture=owned.second.texture={s.ctx[0].tex0,{image_object,0,0},indexed?palette_source:ps2::scene_source::PaletteSource{}};
    }
    provenance::Scope owner(&owned);
    const bool result=draw_original_hud(s,v.data(),int(v.size()));
    if(!result)++boundary::fallbacks;
    return result;
}
bool caption(const State &s,const at1::native_ui::Canvas &canvas,const Pair &p,const char **reason=nullptr) {
    const char *local=nullptr;
    provenance::Scope owner(&p);
    const bool result=fixture_native_ui(s,canvas,reason?reason:&local);
    if(!result)++boundary::fallbacks;
    return result;
}
const ui::ImageQuad &last() {
    check(!boundary::accepted.images.empty(),"no submitted native image");
    return boundary::accepted.images.back();
}
void original_material() {
    begin("original uploaded RGBA without HD pack");reset();const auto p=pair();auto s=state();const auto v=vertices(p);
    upload_original();check(!g_hd.enabled(),"fixture unexpectedly enabled an HD replacement");
    check(draw(s,v,p),"valid source material refused");
    check(boundary::flushes==1 && boundary::submits==1 && g_hud_accepted==1,"source admission did not retire then submit");
    const auto &image=last();check(image.width==8 && image.height==4,"full source crop dimensions changed");
    const auto pixels=source_pixels();
    for(unsigned i=0;i<pixels.size();++i)
        check(image.pixels[i]==at1::hud_canvas::conventional_alpha(pixels[i]),"source RGBA/GS alpha changed");
    near(image.bounds.left,1605,"original pre-wide anchor ignored");near(image.bounds.right,1623,"source width changed");
    near(image.bounds.top,100*1080.0/448,"source Y changed");
    check(image.source_uv==coordinates::RectD{0,0,8,4} && image.sampling==ui::ImageSampling::nearest,"GS halftexel normalization lost");
    check(boundary::accepted.layer==ui::Layer::hud && boundary::accepted.frame==11 &&
          boundary::accepted.owner_epoch==7 && boundary::accepted.space.display==display,"source frame/layer ownership lost");
    check(!ui::presented(11,display.revision,7,ui::Layer::hud),"submission manufactured a presentation receipt");
    const auto retained=boundary::accepted;
    upload_original(Pixels(32,0x80112233));g_hd.reset();
    check(retained.images[0].pixels==image.pixels,"accepted image aliases texture shadow");
    check(draw(s,v,p) && last().pixels[0]==0xff112233,"native publication/reset lost current image");
    check(retained.images.size()==1,"later publication changed retained layer count");

    begin("source TCC TFX material semantics");reset();upload_original(Pixels(32,0x40603020));
    auto tinted=vertices(p,.5,.5,8.5,4.5,0x40408040);
    check(draw(s,tinted,p),"modulated image refused");check(last().pixels[0]==0x40303010u,"modulation or GS alpha unity wrong");
    s.ctx[0].tex0|=1ull<<35;check(draw(s,tinted,p),"decal image refused");
    check(last().pixels[0]==0x80603020u,"decal TCC did not preserve texture RGBA");
    s.ctx[0].tex0&=~(1ull<<34);check(draw(s,tinted,p),"RGB decal refused");
    check(last().pixels[0]==0x80603020u,"decal without TCC changed vertex alpha");
}
void native_image_material() {
    begin("source-owned HUD images sharing the same TEX0");reset();
    const auto source=ps2::at1_tim2_transfer::kNativeSourceBit|17u;
    const auto other=ps2::at1_tim2_transfer::kNativeSourceBit|18u;
    const auto publish=[&](std::uint64_t object,const Pixels &pixels) {
        check(bool(g_native_images.upload({object,0,0},{8,4,PSMCT32},
            {reinterpret_cast<const std::uint8_t *>(pixels.data()),pixels.size()*sizeof pixels[0]})),
            "native HUD publication refused");
    };
    auto p=pair();auto s=state();const auto v=vertices(p);const auto pixels=source_pixels();
    p.first.texture=p.second.texture={s.ctx[0].tex0,{source,0,0},{}};
    publish(source,pixels);publish(other,Pixels(32,0x80654321));
    check(draw(s,v,p),"native HUD required a packed texture upload");
    for(unsigned i=0;i<pixels.size();++i)
        check(last().pixels[i]==at1::hud_canvas::conventional_alpha(pixels[i]),"native HUD changed source RGBA");
    const auto retained=boundary::accepted;
    p.first.texture.image.object=p.second.texture.image.object=other;
    check(draw(s,v,p) && last().pixels[0]==0xff654321u,"same TEX0 replaced explicit image identity");
    publish(source,Pixels(32,0x80223344));g_native_images.release_object(other);
    p.first.texture.image.object=p.second.texture.image.object=source;
    check(draw(s,v,p) && last().pixels[0]==0xff223344u,"native HUD image revision did not update");
    check(retained.images[0].pixels[7]==at1::hud_canvas::conventional_alpha(pixels[7]),
          "retained HUD image changed after publication or retirement");

    begin("source-owned HUD palette revisions without CLUT shadow");reset();
    s.ctx[0].tex0=tex0(PSMT4);p.first.texture=p.second.texture={s.ctx[0].tex0,{source,0,0},
        {{source,1,3},0,16,0,0,ps2::scene_source::PaletteSource::Order::linear}};
    Bytes indices(16);for(unsigned i=0;i<32;++i)indices[i/2]|=std::uint8_t((i%16)<<((i&1)*4));
    check(bool(g_native_images.upload({source,0,0},{8,4,PSMT4},indices)),"native indexed HUD publication refused");
    Pixels palette(16);for(unsigned i=0;i<16;++i)palette[i]=0x80000000u|(i*0x010307u);
    const auto publish_palette=[&] {
        check(bool(g_native_images.upload({source,1,3},{16,1,PSMCT32},
            {reinterpret_cast<const std::uint8_t *>(palette.data()),palette.size()*sizeof palette[0]})),
            "native HUD palette publication refused");
    };
    publish_palette();check(draw(s,v,p),"native indexed HUD required a physical CLUT");
    for(unsigned i=0;i<32;++i)
        check(last().pixels[i]==at1::hud_canvas::conventional_alpha(palette[i%16]),"native HUD palette selection changed");
    const auto indexed=boundary::accepted;const auto old=palette[5];palette[5]=0x80776655;
    publish_palette();check(draw(s,v,p) && last().pixels[5]==0xff776655u,"native HUD palette revision did not update");
    check(indexed.images[0].pixels[5]==at1::hud_canvas::conventional_alpha(old),"retained HUD palette revision changed");

    std::uint32_t setup[kSetupWords]{},mip[kMipWords]{};
    make_setup(s,s.prim,setup);make_mip(s,s.prim,mip);
    const auto select=[&] {
        return bind_native_image(setup,mip,p.first.texture.image,p.first.texture.palette);
    };
    const auto held=select();
    publish_palette();
    check(select()==held,"identical palette upload replaced its selected view");
    palette[5]=0x80224568;publish_palette();
    const auto revised=select();
    check(held!=revised && held->palette->entries[5]==0x80776655 && revised->palette->entries[5]==palette[5],
          "palette update changed an existing lease or was hidden by a cached selection");
    g_native_images.release({source,1,3});
    bool refused=false;
    try { (void)select(); } catch (const std::logic_error &) {refused=true;}
    check(refused && revised->palette->entries[5]==palette[5],"retired palette admitted a new draw");
}
void atomicity() {
    begin("append refusal ordering and frame ownership");reset();upload_original();auto p=pair();const auto v=vertices(p);auto s=state();
    check(draw(s,v,p),"first material refused");const auto first=boundary::accepted.images.front().pixels;
    boundary::accepting=false;
    check(!draw(s,v,p),"rejected Canvas suppressed original draw");
    check(boundary::accepted.images.size()==1 && g_hud_builder.pending().images.size()==1,"failed append mutated previous candidate");
    boundary::accepting=true;s.prim=0x46;auto bar=vertices(p,.5,.5,8.5,4.5,0x40123456);
    check(draw(s,bar,p),"solid bar needs texture/HD pack");
    check(last().pixels==Pixels{0x80123456} && last().width==1 && last().height==1,"solid RGBA conversion wrong");
    check(boundary::accepted.images.size()==2 && boundary::accepted.images[0].pixels==first,"source submission order changed");
    auto next=p;next.first.frame=next.second.frame=12;boundary::accepting=false;
    check(!draw(s,vertices(next),next) && g_hud_builder.pending().frame==11,"failed next frame discarded accepted previous candidate");
    boundary::accepting=true;check(draw(s,vertices(next),next),"new frame refused");
    check(boundary::accepted.frame==12 && boundary::accepted.images.size()==1,"new frame inherited old HUD");
    check(!draw(s,bar,p),"late old frame replaced new HUD");
    ui::publish_display({1280,720,1920,1080,display.revision+1});
    check(!draw(s,vertices(next),next),"stale viewport layer admitted");
    check(boundary::accepted.frame==12 && boundary::accepted.images.size()==1,"stale display failure damaged prior layer");
    ui::publish_display(display);provenance::epoch=8;
    check(!draw(s,vertices(next),next),"stale session proof admitted");
    g_hud_builder.reset();check(g_hud_builder.pending().images.empty(),"builder reset retained frame");
    check(boundary::accepted.images.size()==1,"builder reset wrongly owns compositor lifecycle");

    begin("source retirement refuses a new use while retaining earlier window images");reset();upload_original();
    check(draw(state(),v,p),"initial owned image refused");const auto retained=boundary::accepted;
    g_native_images.release_object(image_object);
    check(!draw(state(),v,p),"retired source provided a new material");
    check(boundary::accepted.images.size()==retained.images.size() && last().pixels==retained.images.back().pixels,"retirement changed an already accepted layer");
}
void encounter_fallback() {
    begin("encounter preserves original raster on refusal");reset();
    auto p=pair(500,100,508,104,500,508);
    p.first.family=p.second.family=provenance::Family::encounter;
    const auto v=vertices(p);
    const auto s=state();
    check(!draw(s,v,p),"missing material must leave original raster");
    check(g_hud_refused==1 && g_hud_accepted==0 && boundary::fallbacks==1 && boundary::submits==0,
        "missing material did not cleanly fall back");
    upload_original();
    check(draw(s,v,p),"native encounter refused the available source");
    check(g_hud_accepted==1 && boundary::fallbacks==1 && boundary::submits==1,
        "successful native draw also fell back");
    const auto accepted=last().pixels;

    boundary::accepting=false;
    check(!draw(s,v,p),"rejected window composition must leave original raster");
    check(g_hud_refused==2 && g_hud_accepted==1 && boundary::fallbacks==2 &&
          boundary::accepted.images.size()==1 && last().pixels==accepted,
        "refusal lost previous admission or did not fall back");
}
void gate_refusals() {
    begin("production GS state and claim gates");reset();upload_original();const auto p=pair(),good=p;const auto v=vertices(p);const auto s=state();
    check(!draw_original_hud(s,v.data(),2) && boundary::submits==0,"unproven sprite became HUD");
    const auto refuses=[&](State changed,std::array<Vertex,2> changed_v,const Pair &proof,const char *what) {
        const auto count=boundary::submits;
        check(!draw(changed,changed_v,proof),what);check(boundary::submits==count,"failed source gate submitted candidate");
    };
    for(unsigned mode:{0u,0x46u|0x10u|0x100u|0x8u,0x156u|0x20u,0x156u|0x80u,0x156u|0x200u}) {
        auto changed=s;changed.prim=mode;refuses(changed,v,p,"unsupported primitive state admitted");
    }
    const std::vector<std::function<void(State &)>> changes={
[](State &a){a.scanmsk=1;},[](State &a){a.pabe=1;},
        [](State &a){a.colclamp=0;},[](State &a){a.ctx[0].alpha=0;},[](State &a){a.ctx[0].fba=1;},
        [](State &a){a.ctx[0].test=0x4000;},[](State &a){a.ctx[0].test=1;},
        [](State &a){a.ctx[0].test=1|(2u<<1);},[](State &a){a.ctx[0].test=1u<<16;},
        [](State &a){a.ctx[0].test=(1u<<16)|(2u<<17);},[](State &a){a.ctx[0].zbuf=0;},
        [](State &a){a.ctx[0].frame|=1ull<<32;},[](State &a){a.ctx[0].frame=10ull<<16|2ull<<24;},
        [](State &a){a.ctx[0].native_color=0;},[](State &a){a.ctx[0].native_width=0;},
        [](State &a){a.ctx[0].xyoffset^=1;},[](State &a){a.ctx[0].scissor=scissor(12,20,3,40);},
        [](State &a){a.ctx[0].scissor=scissor(0,0,10,10);},
        [](State &a){a.ctx[0].tex0|=2ull<<35;},[](State &a){a.ctx[0].tex1=4u|(2u<<6);},
        [](State &a){a.ctx[0].tex1=1u<<5;},[](State &a){a.ctx[0].tex1=1u<<6;},
        [](State &a){a.ctx[0].clamp=3;},[](State &a){a.ctx[0].clamp=3u<<2;},
        [](State &a){a.ctx[0].clamp=2|(1u<<4)|(6u<<14);},
    };
    for(const auto &change:changes){auto changed=s;change(changed);refuses(changed,v,p,"unsupported GS state admitted");}
    for(unsigned which=0;which<7;++which) {
        auto changed=v;
        if(which==0)changed[0].x++;
        if(which==1)changed[1].y++;
        if(which==2)changed[1].z++;
        if(which==3)changed[0].u=0x4000;
        if(which==4)changed[1].v=0x4000;
        if(which==5)changed[1].a=129;
        if(which==6)changed[1].u=changed[0].u;
        refuses(s,changed,p,"invalid vertex/UV admitted");
    }
    for(unsigned which=0;which<5;++which) {
        auto changed=good;
        if(which==0)changed.second.owner++;
        if(which==1)changed.second.display.revision++;
        if(which==2)changed.second.epoch++;
        if(which==3)changed.first.frame=changed.second.frame=0;
        if(which==4)changed.first.family=changed.second.family=provenance::Family(100);
        refuses(s,v,changed,"invalid ownership metadata admitted");
    }
    {provenance::Scope owner(&p);check(!draw_original_hud(s,v.data(),1),"wrong vertex count admitted");
        check(!draw_original_hud(s,nullptr,2),"null vertex span admitted");}
    for(unsigned unavailable=0;unavailable<3;++unavailable){
        if(unavailable==0)g_mode=Mode::off;
        if(unavailable==1)g_device=nullptr;
        if(unavailable==2)g_surface=nullptr;
        refuses(s,v,p,"renderer availability gate ignored");g_mode=Mode::primary;g_device=reinterpret_cast<void *>(1);g_surface=reinterpret_cast<void *>(2);
    }
    auto always=s;always.ctx[0].test=3|(1u<<16)|(1u<<17);
    check(draw(always,v,p),"ALWAYS alpha/depth test changed source-over semantics");
    auto region=s;region.ctx[0].clamp=2|(7ull<<14)|(2ull<<2)|(3ull<<34);
    check(draw(region,v,p),"exact region clamp refused");
}
void clipping() {
    begin("actual scissor maps back to original fractional geometry");reset();upload_original();auto p=pair(500.25,100.125,508.25,104.125,455.1875,461.1875);
    auto s=state();s.ctx[0].scissor=scissor(457,101,459,102);
    check(draw(s,vertices(p),p),"fractional clipped material refused");
    const auto &image=last();
    near(image.bounds.left,480+(500.25+(457-455.1875)*8/6)*2.25,"scissor X treated as original X");
    near(image.bounds.right,480+(500.25+(460-455.1875)*8/6)*2.25,"inclusive GS scissor lost right edge");
    near(image.bounds.top,101*1080.0/448,"scissor top changed");near(image.bounds.bottom,103*1080.0/448,"scissor bottom changed");
    check(image.width==5 && image.height==3,"minimal outward crop lost fractional endpoint");

    begin("mirrored UV signed source slope");reset();upload_original();p=pair();
    check(draw(state(),vertices(p,7.5,3.5,-.5,-.5),p)==false,"negative fixed UV unexpectedly encoded");
    // A mirror inside a larger owned image stays within legal GS unsigned UV.
    Pixels larger(64,0x80123456);publish(PSMCT32,16,larger);s=state();s.ctx[0].tex0=tex0(PSMCT32,4,2);
    check(draw(s,vertices(p,11.5,.5,3.5,4.5),p),"legal mirrored source refused");
    check(last().source_uv==coordinates::RectD{8,0,0,4},"mirrored endpoints lost orientation");
}
void modern_anchors() {
    for(auto family:{provenance::Family::encounter,provenance::Family::dialogue_advance})
        for(int width:{1440,1920,2580}) for(bool source_affine:{false,true}) {
            begin("production HUD families retain right anchor across window aspects");reset();
            const coordinates::DisplayMetrics metric{width,1080,width,1080,42};ui::publish_display(metric);
            auto p=pair(500.25,100.125,508.25,104.125,455.1875,461.1875);
            if(!source_affine){p.first.actual=p.first.original;p.second.actual=p.second.original;}
            p.first.display=p.second.display=metric;p.first.family=p.second.family=family;
            const auto v=vertices(p,.5,.5,8.5,4.5,0x80123456);
            check(draw(state(false),v,p),"valid named family/window aspect refused");
            near(last().bounds.left,width-1440+500.25*2.25,"native right anchor changed with window aspect");
            near(last().bounds.right,width-1440+508.25*2.25,"fractional width changed with window aspect");
            near(last().bounds.top,100.125*1080.0/448,"vertical scale became aspect dependent");
            check(boundary::accepted.space.width==width && boundary::accepted.space.height==1080,"source buffer became native canvas");
        }
}
void atlas_region() {
    for(unsigned psm:{unsigned(PSMCT32),unsigned(PSMT8)}) {
        begin("immutable atlas subregion retains its source origin");reset();
        const auto p=pair(500,100,564,118,455,503);const auto v=vertices(p,54.5,22.5,118.5,40.5);
        auto s=state();s.ctx[0].tex0=tex0(psm,8,7);
        Pixels values(256*128,0x80123456);
        if(psm==PSMT8) {
            for(unsigned y=0;y<128;++y)for(unsigned x=0;x<256;++x)values[y*256+x]=x&1;
            Pixels palette(256,0);palette[0]=0x80123456;palette[1]=0x40112233;
            publish(PSMCT32,16,palette,true);
        }
        publish(psm,256,values);check(draw(s,v,p),"complete native atlas refused");
        check(last().width==64 && last().height==18 && last().pixels[0]==0xff123456,
              "regional material lost source origin or texel");
        if(psm==PSMT8)check(last().pixels[1]==0x80112233,"indexed region changed palette");
        const auto retained=boundary::accepted;
        values[23*256+55]=psm==PSMT8?0:0x80778899;publish(psm,256,values);
        check(draw(s,v,p),"new atlas revision refused");
        check(retained.images[0].pixels[65]!=(last().pixels[65]),"atlas revision failed to update only the new consumer");
        g_native_images.release_object(image_object);const auto count=boundary::accepted.images.size();
        check(!draw(s,v,p) && boundary::accepted.images.size()==count,"retired atlas changed accepted layers");
    }
}

struct SourceSheet {std::shared_ptr<at1::resources::SourceCatalog> catalog;Pixels indices,palette;std::uint64_t texture;};
SourceSheet sheet() {
    SourceSheet result;result.texture=tex0(PSMT8,8,7);
    result.indices.resize(256*128);result.palette.resize(256);
    for(unsigned i=0;i<result.indices.size();++i)result.indices[i]=(i*17+i/256*7)%256;
    for(unsigned i=0;i<256;++i)result.palette[i]=0x80000000u|(i<<16)|((255-i)<<8)|i;
    Pixels storage(256);for(unsigned i=0;i<256;++i)storage[(i&~24u)|((i&8u)<<1)|((i&16u)>>1)]=result.palette[i];
    Bytes tim2(64+result.indices.size()+1024);
    const auto put=[&](unsigned at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)tim2[at+i]=std::uint8_t(value>>(8*i));};
    std::memcpy(tim2.data(),"TIM2",4);tim2[4]=4;put(6,1,2);
    put(16,tim2.size()-16,4);put(20,1024,4);put(24,result.indices.size(),4);put(28,48,2);put(30,256,2);
    tim2[33]=1;tim2[34]=3;tim2[35]=5;put(36,256,2);put(38,128,2);put(40,result.texture,8);
    for(unsigned i=0;i<result.indices.size();++i)tim2[64+i]=std::uint8_t(result.indices[i]);
    for(unsigned i=0;i<storage.size();++i)put(64+unsigned(result.indices.size())+i*4,storage[i],4);
    result.catalog=std::make_shared<at1::resources::SourceCatalog>();
    at1::resources::SourceAsset asset;asset.asset_id="at1:fixture-battle-sheet";asset.container="fpack/battle.fp";
    asset.original_name="res/TIM/battle/AT_BATTLE.tm2.lzr";asset.tim2=std::move(tim2);
    result.catalog->assets.push_back(std::move(asset));
    return result;
}
void bind_sheet(const SourceSheet &source) {
    battle::active=true;battle::battle_resource_served=true;
    std::atomic_store(&battle::sources,std::shared_ptr<const at1::resources::SourceCatalog>(source.catalog));
    hd_bind_sources();
    publish(PSMT8,256,source.indices);publish(PSMCT32,16,source.palette,true);
}
std::shared_ptr<battle::Materials> localized() {
    auto material=std::make_shared<battle::Materials>();auto &row=material->rows[battle::names];
    row.width=64;row.height=18;row.raster_scale=4;row.rgba=Pixels(256*72,0x40665544);
    row.rgba.front()=0x00112233;row.rgba.back()=0x80887766;
    return material;
}
void localized_material() {
    begin("authenticated translated battle material and latched CLUT");reset();const auto source=sheet();bind_sheet(source);
    auto s=state();s.ctx[0].tex0=source.texture;
    const auto p=pair(500,100,564,118,455,503);const auto v=vertices(p,54.5,22.5,118.5,40.5);
    std::uint32_t proof_setup[kSetupWords]{},proof_mip[kMipWords]{};make_setup(s,s.prim,proof_setup);make_mip(s,s.prim,proof_mip);
    const auto owned=bind_native_image(proof_setup,proof_mip,{image_object,0,0},palette_source);
    const auto proof=g_battle_probe.source_match_native(hd_request(s,s.prim),*owned);
    check(proof.status==at1::hd::SourceMatch::Status::unique_package_content && proof.asset &&
          battle::owns(battle::names,*proof.asset),"synthetic TIM2 has no exact production source match");
    const auto rows=localized();std::atomic_store(&battle::materials,std::shared_ptr<const battle::Materials>(rows));
    check(draw(s,v,p),"verified translated source material refused");
    check(last().width==256 && last().height==72,"translated raster density flattened");
    check(last().pixels.front()==0x00112233 && last().pixels[1]==0x80665544 &&
          last().pixels.back()==0xff887766,"translated material pixels/alpha changed");
    check(last().source_uv==coordinates::RectD{0,0,256,72},"slot +halftexel right boundary misnormalized");
    auto bad=localized();bad->rows[battle::names].rgba[3]=0xff112233;
    std::atomic_store(&battle::materials,std::shared_ptr<const battle::Materials>(bad));
    const auto before=boundary::accepted.images.size();
    check(!draw(s,v,p) && boundary::accepted.images.size()==before,"selected unrepresentable translation fell through to another wording");
    std::atomic_store(&battle::materials,std::shared_ptr<const battle::Materials>(rows));
    // Source ownership is a package+sheet proof, not a dimensions/UV guess.
    auto unrelated=sheet();unrelated.catalog->assets[0].original_name="res/TIM/unrelated.tm2.lzr";
    bind_sheet(unrelated);check(draw(s,v,p),"unrelated source lost original fallback");
    check(last().width==64 && last().height==18 && last().pixels[1]!=0x80665544,"same-size unowned source selected Russian caption");
    auto ambiguous=sheet();ambiguous.catalog->assets.push_back(ambiguous.catalog->assets.front());
    ambiguous.catalog->assets.back().asset_id="at1:duplicate";bind_sheet(ambiguous);
    std::uint32_t setup[kSetupWords]{},mip[kMipWords]{};make_setup(s,s.prim,setup);make_mip(s,s.prim,mip);
    const auto texture=bind_native_image(setup,mip,{image_object,0,0},palette_source);
    check(g_battle_probe.source_match_native(hd_request(s,s.prim),*texture).status==at1::hd::SourceMatch::Status::ambiguous,
          "duplicate package retained unique proof");
    check(draw(s,v,p) && last().width==64,"ambiguous source selected localized slot");
}
void retail_battle_formats(const std::filesystem::path &loose) {
    begin("original battle atlases across live indexed formats");
    const auto sources=std::make_shared<at1::resources::SourceCatalog>();
    for (const auto &sheet:battle::sheets) {
        std::ifstream source(loose/battle::container/sheet.path,std::ios::binary);
        check(bool(source),"missing exported retail battle TIM2");
        Bytes bytes((std::istreambuf_iterator<char>(source)),{});
        check(bytes.size()>=64 && std::memcmp(bytes.data(),"TIM2",4)==0 && !bytes[5] &&
              bytes[28]==48 && !bytes[29],"unrecognized retail battle TIM2 envelope");
        at1::resources::SourceAsset asset;
        asset.asset_id="at1:"+std::string(sheet.path);
        asset.container=battle::container;
        asset.original_name=std::string(sheet.path)+".lzr";
        asset.tim2=std::move(bytes);
        sources->assets.push_back(std::move(asset));
    }

    constexpr std::uint32_t native_color=0x40b15238;
    constexpr std::uint32_t presented_color=0x80b15238;
    for (unsigned sheet_index=0;sheet_index<battle::sheets.size();++sheet_index) {
        const auto &sheet=battle::sheets[sheet_index];
        const auto &bytes=sources->assets[sheet_index].tim2;
        const unsigned width=1u<<sheet.width_bits, height=1u<<sheet.height_bits;
        const unsigned bpp=bits(sheet.psm), palette_count=1u<<bpp;
        const unsigned image_bytes=width*height*bpp/8;
        check(bytes.size()==64+image_bytes+palette_count*4,"retail battle image/palette extent");
        Pixels indices(width*height),palette(palette_count);
        for (unsigned i=0;i<indices.size();++i)
            indices[i]=bpp==8 ? bytes[64+i] : (bytes[64+i/2]>>((i&1)*4))&15u;
        for (unsigned i=0;i<palette.size();++i) {
            const auto stored=bpp==8 ? (i&~24u)|((i&8u)<<1)|((i&16u)>>1) : i;
            const auto p=64+image_bytes+stored*4;
            for (unsigned c=0;c<4;++c) palette[i]|=std::uint32_t(bytes[p+c])<<(8*c);
        }
        for (const auto psm: {unsigned(PSMT4),unsigned(PSMT4HL),unsigned(PSMT4HH),
                              unsigned(PSMT8),unsigned(PSMT8H)}) {
            if (bits(psm)!=bpp) continue;
            reset();
            battle::active=true;
            battle::battle_resource_served=true;
            std::atomic_store(&battle::sources,std::shared_ptr<const at1::resources::SourceCatalog>(sources));
            const auto materials=std::make_shared<battle::Materials>();
            for (unsigned i=0;i<battle::stats;++i) {
                const auto &slot=battle::slots[i];
                if (unsigned(slot.atlas)!=sheet_index) continue;
                auto &row=materials->rows[i];
                row.width=slot.width;row.height=slot.height;row.raster_scale=4;
                row.rgba=Pixels(row.width*row.height*16,native_color);
            }
            std::atomic_store(&battle::materials,std::shared_ptr<const battle::Materials>(materials));
            publish(psm,width,indices);
            publish(PSMCT32,palette_count,palette,true);
            auto s=state();s.ctx[0].tex0=tex0(psm,sheet.width_bits,sheet.height_bits);
            for (unsigned i=0;i<battle::stats;++i) {
                const auto &slot=battle::slots[i];
                if (unsigned(slot.atlas)!=sheet_index) continue;
                const auto p=pair(500,100,500+slot.width,100+slot.height,455,455+slot.width);
                const auto v=vertices(p,slot.x+.5,slot.y+.5,slot.x+slot.width+.5,slot.y+slot.height+.5);
                check(draw(s,v,p),"authenticated retail caption draw refused");
                check(last().width==slot.width*4 && last().height==slot.height*4 &&
                      last().pixels.front()==presented_color,"retail caption did not select native text");
            }
        }
    }
}
at1::native_ui::Canvas dense(const Pair &p) {
    at1::native_ui::Canvas c;c.x=455;c.y=100;c.width=48;c.height=18;c.raster_scale=4;
    c.rgba=Pixels(c.width*c.height*16,0x40553311);c.rgba.front()=0x00112233;
    const auto xy=[](std::uint64_t value) {
        return std::array{int(value&65535u)-1728*16,int((value>>16)&65535u)-1824*16};
    };
    const auto from=xy(p.first.actual),to=xy(p.second.actual);
    c.source_paint=at1::native_ui::SourcePaint{from[0],from[1],to[0],to[1],unsigned(p.first.actual>>32),64};
    return c;
}
void dense_caption() {
    begin("native dense translated caption production entry");reset();const auto p=pair(500,100,564,118,455,503);
    auto s=state();auto c=dense(p);check(at1::native_ui::valid(c),"dense fixture itself invalid");
    check(caption(s,c,p),"valid dense translation refused");
    check(last().width==192 && last().height==72 && last().sampling==ui::ImageSampling::area,"dense source resolution/sampling changed");
    near(last().bounds.left,1605,"dense source x did not undo GS affine");near(last().bounds.right,1749,"dense width did not use original owner");
    check(last().pixels[1]==0x80553311 && last().pixels[0]==0x00112233,"dense tint applied twice or zero-alpha RGB lost");
    s.ctx[0].scissor=scissor(460,104,479,109);
    check(caption(s,c,p),"clipped translated caption refused");
    near(last().bounds.left,1620,"caption uses global GS state instead of passed state");
    near(last().bounds.right,1680,"caption inclusive scissor end wrong");
    check(bool(last().source_uv),"caption crop omitted source UV");
    near(last().source_uv->left,20,"caption clip stretched dense source left");
    near(last().source_uv->top,16,"caption clip stretched dense source top");
    near(last().source_uv->right,100,"caption clip stretched dense source right");
    near(last().source_uv->bottom,40,"caption clip stretched dense source bottom");
    const auto count=boundary::accepted.images.size();const char *why=nullptr;
    c.source_paint->x0++;check(!caption(s,c,p,&why) && why,"caption paint did not bind exact original owner");c=dense(p);
    c.rgba[3]=0xff112233;check(!caption(s,c,p,&why),"dense GS alpha overflow admitted");c=dense(p);
    c.rgba.pop_back();check(!caption(s,c,p,&why),"short dense material admitted");c=dense(p);
    auto coverage=std::make_shared<at1::native_ui::Ink>();
    coverage->width=c.width;coverage->height=c.height;
    coverage->samples.resize(std::size_t(c.width)*c.height*16,15);
    c.rgba.clear();c.ink_layers.push_back({coverage,c.x,c.y,0x80112233});
    check(at1::native_ui::valid(c),"coverage refusal control is not a valid native canvas");
    check(!caption(s,c,p,&why) && std::string_view(why)=="window-hud-caption-representation",
          "window image bridge recomposed native immutable coverage");c=dense(p);
    auto depth=s;depth.ctx[0].test=(1u<<16)|(2u<<17);check(!caption(depth,c,p,&why),"depth-sensitive caption suppressed source");
    auto wrong=s;wrong.ctx[0].alpha=0;check(!caption(wrong,c,p,&why),"non-source-over caption admitted");
    wrong=s;wrong.ctx[0].test=0x4000;check(!caption(wrong,c,p,&why),"DATE-dependent caption admitted");
    check(boundary::accepted.images.size()==count,"refused caption damaged accepted source layer");
    auto always=state();always.ctx[0].test=3|(1u<<16)|(1u<<17);
    check(caption(always,c,p,&why),"ALWAYS source tests refused dense caption while original HUD accepts them");
    boundary::accepting=false;check(!caption(s,c,p),"failed dense Canvas submission suppressed original");
    check(boundary::accepted.images.size()==count+1,"failed caption append changed pending layer");
    ui::publish_display({1280,720,1920,1080,display.revision+1});boundary::accepting=true;
    check(!caption(s,c,p),"stale dense caption display admitted");
}
void party_status_shared_owner() {
    begin("party chrome, captions and additive HP/MP strips share the original target");
    reset();upload_original();
    // The retained retail GS trace has source-over sprites (0x156/0x44)
    // and additive type-42 HP/MP fills (0x46/0x8000000048) in the same card.
    auto p=pair(500,100,508,104,500,508);
    p.first.family=p.second.family=provenance::Family::party;
    const auto opaque=state();
    auto additive=state(false);additive.ctx[0].alpha=0x8000000048ull;
    const auto v=vertices(p);
    const bool chrome_suppressed=draw(opaque,v,p);
    const bool fill_suppressed=draw(additive,vertices(p,.5,.5,8.5,4.5,0x80ff9932),p);
    check(!chrome_suppressed && !fill_suppressed,"party chrome and additive fill chose different render targets");
    auto label=pair(500,125,564,143,500,564);
    label.first.family=label.second.family=provenance::Family::party;
    auto canvas=dense(label);canvas.x=500;canvas.y=125;canvas.width=64;
    canvas.rgba.resize(256*72,0x40553311);
    check(caption(opaque,canvas,label) && boundary::source_captions==1,
          "translated party caption bypassed its original-target consumer");
    check(boundary::submits==0 && boundary::accepted.images.empty() && g_hud_accepted==0,
          "original party composition also emitted a full-window duplicate");
    p.first.family=p.second.family=provenance::Family::dialogue_advance;
    check(draw(opaque,v,p) && boundary::accepted.images.size()==1,
          "party ownership change disabled a different HUD family");
}
void edited_layout_consumers() {
    begin("edited owner placements reach artwork, dense captions and encoded anchors");
    using Anchor=at1::ui_layout::Anchor;
    for(const auto metrics:{coordinates::DisplayMetrics{1440,1080,1440,1080,31},
                            coordinates::DisplayMetrics{1280,800,2560,1600,32},
                            coordinates::DisplayMetrics{1280,720,2560,1440,33}}) {
        const auto space=coordinates::make_canvas(metrics);
        for(const auto family:{provenance::Family::encounter,provenance::Family::dialogue_advance}) {
            reset();ui::publish_display(metrics);upload_original();
            const bool encounter=family==provenance::Family::encounter;
            // Expectations come from the independently edited JSON fixture,
            // not the generated header or the new coordinate helper.
            const double tx=encounter?-18:(space.width-1440)*.5+27;
            const double ty=encounter?-12:-6;
            const Anchor anchor=encounter?Anchor::left:Anchor::center;
            auto p=pair(500,100,508,104,500,508);
            p.first.family=p.second.family=family;p.first.display=p.second.display=metrics;
            check(draw(state(),vertices(p),p),"edited artwork placement not admitted");
            near(last().bounds.left,tx+1125,"artwork ignored generated X/anchor");
            near(last().bounds.top,ty+100*1080.0/448,"artwork ignored generated Y");
            check(last().hud_anchor==anchor,"artwork lost fitted anchor");
            auto label=pair(500,100,564,118,455,503);
            label.first.family=label.second.family=family;label.first.display=label.second.display=metrics;
            auto s=state();auto c=dense(label);
            check(caption(s,c,label),"edited native caption placement not admitted");
            near(last().bounds.left,tx+1125,"caption did not share artwork X/anchor");
            near(last().bounds.top,ty+100*1080.0/448,"caption did not share artwork Y");
            near(last().bounds.right,tx+1269,"caption changed width while moving");
            check(last().hud_anchor==anchor,"caption lost fitted anchor");
            s.ctx[0].scissor=scissor(460,104,479,109);
            check(caption(s,c,label),"edited caption source scissor not admitted");
            near(last().bounds.left,tx+1140,"caption clip did not move with its owner");
            near(last().bounds.right,tx+1200,"caption clip did not retain source extent");
            near(last().source_uv->left,20,"caption move changed dense source left");
            near(last().source_uv->right,100,"caption move changed dense source right");
            near(last().source_uv->top,16,"caption move changed dense source top");
            near(last().source_uv->bottom,40,"caption move changed dense source bottom");
            ui::Packet encoded;
            check(ui::encode(boundary::accepted,encoded),"edited artwork/caption not encodable");
            for(const auto &row:encoded.draws)
                check(((row.side>>28u)&3u)==(encounter?2u:1u),"mixed artwork/caption anchors in shipping draw ABI");
            auto resized=metrics;++resized.revision;ui::publish_display(resized);
            check(!caption(s,c,label),"edited caption reused a stale resize/DPI snapshot");
        }
    }
}
void offscreen_layout_consumers() {
    begin("fully offscreen profile retires valid source only after complete admission");
    for(const auto family:{provenance::Family::encounter,provenance::Family::dialogue_advance}) {
        reset();upload_original();
        auto p=pair(500,100,508,104,500,508);p.first.family=p.second.family=family;
        check(draw(state(),vertices(p),p),"fully offscreen artwork restored original raster");
        const auto &image=last();
        check(image.aperture_clip && (image.bounds.left>=1920 || image.bounds.top>=1080),
              "offscreen artwork did not preserve complete transformed quad");
        check(image.source_uv==coordinates::RectD{0,0,8,4},"offscreen placement discarded original material proof");
        auto label=pair(500,100,564,118,455,503);label.first.family=label.second.family=family;
        auto c=dense(label);const auto s=state();
        check(caption(s,c,label),"fully offscreen native caption restored original raster");
        check(last().aperture_clip && (last().bounds.left>=1920 || last().bounds.top>=1080),
              "offscreen caption did not preserve complete transformed quad");
        ui::Packet packet;check(ui::encode(boundary::accepted,packet) && packet.draws.size()==2,
              "offscreen owned rows could not be encoded as a normal nonempty layer");
        const auto count=boundary::accepted.images.size();
        c.rgba[3]=0xff112233;check(!caption(s,c,label),"invisible caption bypassed source alpha validation");
        c=dense(label);c.source_paint->x0++;
        check(!caption(s,c,label),"invisible caption bypassed exact owner validation");
        upload_original(Pixels(32,0xff112233));
        check(!draw(s,vertices(p),p),"invisible artwork bypassed original texture alpha validation");
        upload_original();boundary::accepting=false;
        check(!draw(s,vertices(p),p),"rejected offscreen submission suppressed original artwork");
        check(boundary::accepted.images.size()==count && g_hud_builder.pending().images.size()==count,
              "rejected offscreen source modified the prior accepted layer");
    }
}
}
int main(int argc,char **argv) {
    try {
        if(argc==3 && std::string_view(argv[1])=="retail-battle-formats") {
            fixture::retail_battle_formats(argv[2]);
            std::cout<<"NATIVE_HUD_RETAIL_BATTLE PASS checks="<<fixture::checks<<"\n";
            return 0;
        }
        if(argc==2 && std::string_view(argv[1])=="edited-layout") {
            fixture::edited_layout_consumers();
            std::cout<<"NATIVE_HUD_EDITED_LAYOUT PASS checks="<<fixture::checks
                <<" actual_artwork_and_caption_consumers=1 gpu_raster=NOT_TESTED\n";
            return 0;
        }
        if(argc==2 && std::string_view(argv[1])=="offscreen-layout") {
            fixture::offscreen_layout_consumers();
            std::cout<<"NATIVE_HUD_OFFSCREEN_LAYOUT PASS checks="<<fixture::checks
                <<" actual_artwork_and_caption_consumers=1 gpu_raster=NOT_TESTED\n";
            return 0;
        }
        if(argc!=1)throw std::runtime_error("unknown native HUD fixture mode");
        fixture::party_status_shared_owner();fixture::original_material();fixture::native_image_material();fixture::atomicity();fixture::encounter_fallback();fixture::gate_refusals();fixture::clipping();fixture::modern_anchors();fixture::atlas_region();
        fixture::localized_material();fixture::dense_caption();
        std::cout<<"NATIVE_HUD_GPU PASS checks="<<fixture::checks<<" scenarios="<<fixture::scenarios
            <<" actual_adapter=1 real_consumer=1 immutable_source=1 controlled_flush=1 controlled_canvas_submit=1"
            <<" gpu_raster=NOT_TESTED live_game=NOT_OBSERVED\n";
        return 0;
    }catch(const std::exception &e){std::cerr<<"NATIVE_HUD_GPU FAIL "<<fixture::scenario<<": "<<e.what()<<'\n';return 1;}
}
