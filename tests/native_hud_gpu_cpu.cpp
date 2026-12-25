// Exercise source-owned HUD materials without starting a graphics device. The
// adapter below uses production material selection and records accepted canvases.
// The Vulkan fixture exercises the real window compositor and reads its pixels.
#include "render/gpu/display/source.hpp"
#include "native_hud_sample.hpp"
#include "native_hd_fixture.hpp"
#include "at1_battle_materials.hpp"
#include "ui/window_packet_oracle.hpp"
#include <iostream>
// These releases belong to process-static renderer owners. A CPU-only replay
// must never acquire a Vulkan handle or wake the render queue.
extern "C" {
void at1VkBufferRelease(At1VkBuffer) {std::abort();}
void at1VkSurfaceRelease(At1VkSurface) {std::abort();}
void at1VkUploadStreamRelease(At1VkUploadStream) {std::abort();}
void at1VkUploadReceiptRelease(At1VkUploadReceipt) {std::abort();}
void at1VkDescriptorSetRelease(At1VkDescriptorSet) {std::abort();}
void at1VkDescriptorSetLayoutRelease(At1VkDescriptorSetLayout) {std::abort();}
void at1VkComputePipelineRelease(At1VkComputePipeline) {std::abort();}
void at1VkRenderPipelineRelease(At1VkRenderPipeline) {std::abort();}
}
namespace ps2::renderer::queue {void notify(std::atomic<unsigned>&) {std::abort();}}

// An attached surface is an opaque identity at the CPU HUD boundary.
struct At1VkSurfaceImpl {};
namespace boundary {
At1VkSurfaceImpl surface;
bool accepting=true;
at1::window_ui::Canvas accepted;
at1::window_ui::Packet encoded;
}
// Keep the real HUD admission and material consumers in separate TUs. Only
// queue retirement and the outgoing encoded packet are replaced by the link.
extern "C" void hud_flush_boundary() asm("__wrap__ZN3ps28renderer3gpu6detail9flush_allEv");
extern "C" void hud_flush_boundary() {}
extern "C" bool hud_packet_boundary(at1::window_ui::Packet)
    asm("__wrap__ZN3ps28renderer3gpu6detail19stage_window_packetEN3at19window_ui6PacketE");
extern "C" bool hud_packet_boundary(at1::window_ui::Packet packet) {
    if(!boundary::accepting || packet.space.display!=at1::window_ui::display())return false;
    boundary::accepted=window_packet_oracle::canvas(packet);
    boundary::encoded=std::move(packet);
    return true;
}
namespace ps2::renderer::replay {
using namespace gpu::detail;
using gpu::initialized;
}

namespace fixture {
using namespace ps2::renderer::gpu;
using namespace ps2::renderer::replay;
namespace battle=at1::battle_materials;
using ps2::renderer::replay::g_hud_builder;
using ps2::renderer::replay::initialized;
using ps2::renderer::replay::g_device;
using ps2::renderer::gpu::g_surface;
using ps2::renderer::replay::draw_original_hud;
// Assertions observe the same f32 geometry sent to the window shader.
void near_encoded(double actual,double expected,const char *message) {
    near(actual,double(float(expected)),message);
}

void reset() {
    g_hud_builder.reset();
    boundary::accepted={};boundary::encoded={};boundary::accepting=true;
    initialized=true;g_device=reinterpret_cast<At1VkDevice>(std::uintptr_t(1));g_surface=&boundary::surface;
    g_hd.configure("");g_hd.bind_sources(nullptr);g_hd.reset();
    reset_native_images();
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
    publish_image({{image_object,palette?1u:0u,0},palette?unsigned(pixels.size()):width,
                   palette?1u:unsigned(pixels.size()/width),psm,bytes});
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
bool draw(const State &s,const std::array<Vertex,2> &v,const Pair &p,provenance::TextureSource sample={},const ps2::screen_source::CaptionPaint *paint=nullptr) {
    if((s.prim&16u) && !sample && find_native_image({image_object,0,0})) {
        const auto format=unsigned(s.ctx[0].tex0>>20)&63;
        const bool indexed=format==PSMT8 || format==PSMT8H || format==PSMT4 || format==PSMT4HL || format==PSMT4HH;
        sample={s.ctx[0].tex0,{image_object,0,0},indexed?palette_source:ps2::scene_source::PaletteSource{}};
    }
    provenance::Scope owner(&p);
    return draw_original_hud(s,v.data(),int(v.size()),sample,paint);
}
bool caption(const State &s,const at1::native_ui::Canvas &canvas,const Pair &p,const char **reason=nullptr) {
    const char *local=nullptr;
    provenance::Scope owner(&p);
    const auto target=ps2::renderer::gpu::canvas_target(s.ctx[0]);
    if(const auto *why=target.refusal(canvas)){if(reason)*reason=why;return false;}
    return ps2::renderer::replay::draw_hud_caption(target,canvas,reason?reason:&local);
}
const ui::ImageQuad &last() {
    check(!boundary::accepted.images.empty(),"no submitted native image");
    return boundary::accepted.images.back();
}
void original_material() {
    begin("original uploaded RGBA without HD pack");reset();const auto p=pair();auto s=state();const auto v=vertices(p);
    upload_original();check(!g_hd.enabled(),"fixture unexpectedly enabled an HD replacement");
    check(draw(s,v,p),"valid source material refused");
    const auto &image=last();check(image.width==8 && image.height==4,"full source crop dimensions changed");
    const auto pixels=source_pixels();
    for(unsigned i=0;i<pixels.size();++i)
        check(image.pixels[i]==at1::hud_canvas::conventional_alpha(pixels[i]),"source RGBA/GS alpha changed");
    near_encoded(image.bounds.left,1605,"original pre-wide anchor ignored");near_encoded(image.bounds.right,1623,"source width changed");
    near_encoded(image.bounds.top,100*1080.0/448,"source Y changed");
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
void retained_material_compilation() {
    begin("native HUD consumes retained raster operands across source publication changes");
    reset();upload_original();
    const auto p=pair();auto s=state();const auto v=vertices(p);
    check(draw(s,v,p),"first HUD material admission failed");
    const auto retained=boundary::accepted;
    for(unsigned i=0;i<8;++i) {
        ++ps2::renderer::g_setup_generation;
        s.ctx[1].test=i;s.ctx[1].tex0=std::uint64_t(i)<<20;
        check(draw(s,v,p),"unrelated material context refused a valid HUD image");
        check(last().pixels==retained.images.back().pixels,"unrelated context changed the consumed HUD pixels");
    }
    upload_original(Pixels(32,0x80112233));
    ++ps2::renderer::g_setup_generation;
    check(draw(s,v,p) && last().pixels[0]==0xff112233,
          "retained compilation hid the newly published image revision");
    const auto original=source_pixels();
    for(unsigned i=0;i<original.size();++i)
        check(retained.images.back().pixels[i]==at1::hud_canvas::conventional_alpha(original[i]),
              "later source publication rewrote a previously encoded HUD packet");
}
void native_image_material() {
    begin("source-owned HUD images sharing the same TEX0");reset();
    const auto source=ps2::at1_tim2_transfer::kNativeSourceBit|17u;
    const auto other=ps2::at1_tim2_transfer::kNativeSourceBit|18u;
    const auto publish=[&](std::uint64_t object,const Pixels &pixels) {
        publish_image({{object,0,0},8,4,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(pixels.data()),pixels.size()*sizeof pixels[0]}});
    };
    auto p=pair();auto s=state();const auto v=vertices(p);const auto pixels=source_pixels();
    provenance::TextureSource sample{s.ctx[0].tex0,{source,0,0},{}};
    publish(source,pixels);publish(other,Pixels(32,0x80654321));
    check(draw(s,v,p,sample),"native HUD required a packed texture upload");
    for(unsigned i=0;i<pixels.size();++i)
        check(last().pixels[i]==at1::hud_canvas::conventional_alpha(pixels[i]),"native HUD changed source RGBA");
    const auto retained=boundary::accepted;
    sample.image.object=other;
    check(draw(s,v,p,sample) && last().pixels[0]==0xff654321u,"same TEX0 replaced explicit image identity");
    publish(source,Pixels(32,0x80223344));retire_images(other);
    sample.image.object=source;
    check(draw(s,v,p,sample) && last().pixels[0]==0xff223344u,"native HUD image revision did not update");
    check(retained.images[0].pixels[7]==at1::hud_canvas::conventional_alpha(pixels[7]),
          "retained HUD image changed after publication or retirement");

    begin("source-owned HUD palette revisions without CLUT shadow");reset();
    s.ctx[0].tex0=tex0(PSMT4);sample={s.ctx[0].tex0,{source,0,0},
        {{source,1,3},0,16,0,0,ps2::scene_source::PaletteSource::Order::linear}};
    Bytes indices(16);for(unsigned i=0;i<32;++i)indices[i/2]|=std::uint8_t((i%16)<<((i&1)*4));
    publish_image({sample.image,8,4,PSMT4,indices});
    Pixels palette(16);for(unsigned i=0;i<16;++i)palette[i]=0x80000000u|(i*0x010307u);
    const auto publish_palette=[&] {
        publish_image({sample.palette.image,16,1,PSMCT32,
            {reinterpret_cast<const std::uint8_t *>(palette.data()),palette.size()*sizeof palette[0]}});
    };
    publish_palette();check(draw(s,v,p,sample),"native indexed HUD required a physical CLUT");
    for(unsigned i=0;i<32;++i)
        check(last().pixels[i]==at1::hud_canvas::conventional_alpha(palette[i%16]),"native HUD palette selection changed");
    const auto indexed=boundary::accepted;const auto old=palette[5];palette[5]=0x80776655;
    publish_palette();check(draw(s,v,p,sample) && last().pixels[5]==0xff776655u,"native HUD palette revision did not update");
    check(indexed.images[0].pixels[5]==at1::hud_canvas::conventional_alpha(old),"retained HUD palette revision changed");

    const auto program=compiled_material(s,s.prim);
    const auto select=[&] {
        return bind_native_image(program.setup.data(),program.mip_top,sample.image,sample.palette);
    };
    const auto held=select();
    publish_palette();
    check(select()==held,"identical palette upload replaced its selected view");
    palette[5]=0x80224568;publish_palette();
    const auto revised=select();
    check(held!=revised && held->palette->entries[5]==0x80776655 && revised->palette->entries[5]==palette[5],
          "palette update changed an existing lease or was hidden by a cached selection");
    // Give the CLUT its own lifetime: retiring the palette must not retire the indices.
    sample.palette.image.object=other;
    publish_palette();
    const auto detached=select();
    retire_images(other);
    bool refused=false;
    try { (void)select(); } catch (const std::logic_error &) {refused=true;}
    check(refused && detached->palette->entries[5]==palette[5],"retired palette admitted a new draw");
    sample.palette.image.object=source;
    check(select()==revised,"palette retirement invalidated an unrelated view");

    begin("guest retirement preserves native revisions and retained leases");
    constexpr std::uint64_t guest=0x1000;
    publish(guest,pixels);
    const auto guest_image=find_native_image({guest,0,0});
    check(bool(guest_image),"guest publication missing");
    retire_images(std::uint64_t{0});
    check(!find_native_image({guest,0,0}) && select()==revised && guest_image->sample(7)==pixels[7],
          "guest retirement crossed ownership domains or damaged a retained image");

    begin("checkpoint restores resident images independently of transfer receipts");
    ps2::at1_tim2_transfer::Publications receipts;
    receipts.remember(sample.image,std::nullopt);
    ps2::state::Writer saved;
    image_state(saved,&receipts);
    const auto saved_color=palette[5];
    palette[5]=0x80112233;
    publish_palette();
    const auto newer=select();
    receipts.remember(sample.palette.image,std::nullopt);
    ps2::state::Reader input(saved.out.data(),saved.out.size());
    image_state(input,&receipts);
    input.require_end();
    check(receipts.contains(sample.image) && !receipts.contains(sample.palette.image),
          "checkpoint turned a resident palette into a transfer receipt");
    check(select()->palette->entries[5]==saved_color && newer->palette->entries[5]==palette[5],
          "checkpoint reused a stale view or rewrote a retained lease");
}
void atomicity() {
    begin("append refusal ordering and frame ownership");reset();upload_original();auto p=pair();const auto v=vertices(p);auto s=state();
    check(draw(s,v,p),"first material refused");const auto first=boundary::accepted.images.front().pixels;
    boundary::accepting=false;
    check(!draw(s,v,p),"rejected Canvas suppressed original draw");
    check(boundary::accepted.images.size()==1,"failed append mutated previous candidate");
    boundary::accepting=true;s.prim=0x46;auto bar=vertices(p,.5,.5,8.5,4.5,0x40123456);
    check(draw(s,bar,p),"solid bar needs texture/HD pack");
    check(last().pixels==Pixels{0x80123456} && last().width==1 && last().height==1,"solid RGBA conversion wrong");
    check(boundary::accepted.images.size()==2 && boundary::accepted.images[0].pixels==first,"source submission order changed");
    auto next=p;next.first.frame=next.second.frame=12;boundary::accepting=false;
    check(!draw(s,vertices(next),next) && boundary::accepted.frame==11,"failed next frame discarded accepted previous candidate");
    boundary::accepting=true;check(draw(s,vertices(next),next),"new frame refused");
    check(boundary::accepted.frame==12 && boundary::accepted.images.size()==1,"new frame inherited old HUD");
    check(!draw(s,bar,p),"late old frame replaced new HUD");
    ui::publish_display({1280,720,1920,1080,display.revision+1});
    check(!draw(s,vertices(next),next),"stale viewport layer admitted");
    check(boundary::accepted.frame==12 && boundary::accepted.images.size()==1,"stale display failure damaged prior layer");
    ui::publish_display(display);provenance::epoch=8;
    check(!draw(s,vertices(next),next),"stale session proof admitted");
    g_hud_builder.reset();check(g_hud_builder.pending().draws.empty(),"builder reset retained frame");
    check(boundary::accepted.images.size()==1,"builder reset wrongly owns compositor lifecycle");

    begin("source retirement refuses a new use while retaining earlier window images");reset();upload_original();
    check(draw(state(),v,p),"initial owned image refused");const auto retained=boundary::accepted;
    retire_images(image_object);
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
    check(boundary::accepted.images.empty(),
        "missing material did not cleanly fall back");
    upload_original();
    check(draw(s,v,p),"native encounter refused the available source");
    check(boundary::accepted.images.size()==1,
        "successful native draw also fell back");
    const auto accepted=last().pixels;

    boundary::accepting=false;
    check(!draw(s,v,p),"rejected window composition must leave original raster");
    check(boundary::accepted.images.size()==1 && last().pixels==accepted,
        "refusal lost previous admission or did not fall back");
}
void gate_refusals() {
    begin("production GS state and claim gates");reset();upload_original();const auto p=pair(),good=p;const auto v=vertices(p);const auto s=state();
    check(!draw_original_hud(s,v.data(),2,{}) && boundary::accepted.images.empty(),"unproven sprite became HUD");
    const auto refuses=[&](State changed,std::array<Vertex,2> changed_v,const Pair &proof,const char *what) {
        const auto count=boundary::accepted.images.size();
        check(!draw(changed,changed_v,proof),what);check(boundary::accepted.images.size()==count,"failed source gate submitted candidate");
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
    {provenance::Scope owner(&p);check(!draw_original_hud(s,v.data(),1,{}),"wrong vertex count admitted");
        check(!draw_original_hud(s,nullptr,2,{}),"null vertex span admitted");}
    for(unsigned unavailable=0;unavailable<3;++unavailable){
        if(unavailable==0)initialized=false;
        if(unavailable==1)g_device=nullptr;
        if(unavailable==2)g_surface=nullptr;
        refuses(s,v,p,"renderer availability gate ignored");initialized=true;g_device=reinterpret_cast<At1VkDevice>(std::uintptr_t(1));g_surface=&boundary::surface;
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
    near_encoded(image.bounds.left,480+(500.25+(457-455.1875)*8/6)*2.25,"scissor X treated as original X");
    near_encoded(image.bounds.right,480+(500.25+(460-455.1875)*8/6)*2.25,"inclusive GS scissor lost right edge");
    near_encoded(image.bounds.top,101*1080.0/448,"scissor top changed");near_encoded(image.bounds.bottom,103*1080.0/448,"scissor bottom changed");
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
            near_encoded(last().bounds.left,width-1440+500.25*2.25,"native right anchor changed with window aspect");
            near_encoded(last().bounds.right,width-1440+508.25*2.25,"fractional width changed with window aspect");
            near_encoded(last().bounds.top,100.125*1080.0/448,"vertical scale became aspect dependent");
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
        retire_images(image_object);const auto count=boundary::accepted.images.size();
        check(!draw(s,v,p) && boundary::accepted.images.size()==count,"retired atlas changed accepted layers");
    }
}

struct SourceSheet {std::shared_ptr<at1::resources::SourceCatalog> catalog;Pixels indices,palette;std::uint64_t texture;};
SourceSheet sheet(battle::Atlas atlas=battle::Atlas::names) {
    const auto &shape=battle::sheets[unsigned(atlas)];
    const auto width=1u<<shape.width_bits,height=1u<<shape.height_bits;
    const auto bpp=bits(shape.psm),count=1u<<bpp;
    SourceSheet result;result.texture=tex0(shape.psm,shape.width_bits,shape.height_bits);
    result.indices.resize(width*height);result.palette.resize(count);
    for(unsigned i=0;i<result.indices.size();++i)result.indices[i]=(i*17+i/width*7)%count;
    for(unsigned i=0;i<count;++i)result.palette[i]=0x80000000u|(i<<16)|((255-i)<<8)|i;
    Pixels storage(count);
    for(unsigned i=0;i<count;++i)storage[bpp==8 ? (i&~24u)|((i&8u)<<1)|((i&16u)>>1) : i]=result.palette[i];
    const unsigned image_bytes=width*height*bpp/8;
    Bytes tim2(64+image_bytes+count*4);
    const auto put=[&](unsigned at,std::uint64_t value,unsigned size){for(unsigned i=0;i<size;++i)tim2[at+i]=std::uint8_t(value>>(8*i));};
    std::memcpy(tim2.data(),"TIM2",4);tim2[4]=4;put(6,1,2);
    put(16,tim2.size()-16,4);put(20,count*4,4);put(24,image_bytes,4);put(28,48,2);put(30,count,2);
    tim2[33]=1;tim2[34]=3;tim2[35]=bpp==8?5:4;put(36,width,2);put(38,height,2);put(40,result.texture,8);
    for(unsigned i=0;i<result.indices.size();++i)
        if(bpp==8)tim2[64+i]=std::uint8_t(result.indices[i]);
        else tim2[64+i/2]|=std::uint8_t(result.indices[i]<<((i&1)*4));
    for(unsigned i=0;i<storage.size();++i)put(64+image_bytes+i*4,storage[i],4);
    result.catalog=std::make_shared<at1::resources::SourceCatalog>();
    at1::resources::SourceAsset asset;asset.asset_id="at1:fixture-battle-sheet";asset.container=battle::container;
    asset.original_name=std::string(shape.path)+".lzr";asset.tim2=std::move(tim2);
    result.catalog->assets.push_back(std::move(asset));
    return result;
}
void bind_sheet(const SourceSheet &source) {
    publish(unsigned(source.texture>>20)&63u,1u<<((source.texture>>26)&15u),source.indices);
    publish(PSMCT32,16,source.palette,true);
}
at1::native_ui::Canvas localized() {
    at1::native_ui::Canvas row;
    row.width=64;row.height=18;row.raster_scale=4;row.rgba=Pixels(256*72,0x40665544);
    row.rgba.front()=0x00112233;row.rgba.back()=0x80887766;
    return row;
}
ps2::screen_source::CaptionPaint selected_caption(unsigned slot,at1::native_ui::Canvas row,
        const std::shared_ptr<at1::resources::SourceCatalog> &catalog) {
    row.retain_caption(slot>=battle::names && slot<battle::headings ?
        at1::image::ArtProfile::painted2d : at1::image::ArtProfile::original_filter);
    for(const auto &asset:catalog->assets)if(battle::owns(slot,asset)) {
        const auto &r=battle::slots[slot];
        return {row.caption,{catalog,&asset},{r.x,r.y,r.width,r.height}};
    }
    return {};
}
void localized_material() {
    begin("source-selected translated battle material and latched CLUT");reset();const auto source=sheet();bind_sheet(source);
    auto s=state();s.ctx[0].tex0=source.texture;
    const auto p=pair(500,100,564,118,455,503);const auto v=vertices(p,54.5,22.5,118.5,40.5);
    const auto program=compiled_material(s,s.prim);
    const auto owned=bind_native_image(program.setup.data(),program.mip_top,{image_object,0,0},palette_source);
    const auto paint=selected_caption(battle::names,localized(),source.catalog);
    check(at1::hd::source_matches_native(hd_request(s,s.prim),*owned,*paint.original),
          "synthetic TIM2 has no exact production source match");
    check(draw(s,v,p,{},&paint),"verified translated source material refused");
    check(last().width==256 && last().height==72,"translated raster density flattened");
    check(last().pixels.front()==0x00112233 && last().pixels[1]==0x80665544 &&
          last().pixels.back()==0xff887766,"translated material pixels/alpha changed");
    check(last().source_uv==coordinates::RectD{0,0,256,72},"slot +halftexel right boundary misnormalized");
    const auto retained=last().pixels;
    auto invalid=localized();invalid.rgba[3]=0xff112233;
    const auto bad=selected_caption(battle::names,std::move(invalid),source.catalog);
    const auto before=boundary::accepted.images.size();
    check(!draw(s,v,p,{},&bad) && boundary::accepted.images.size()==before,
          "selected unrepresentable translation fell through to another wording");
    // Matching dimensions and UV never select a caption. Only its source draw
    // supplies that decision; a catalog remount cannot alter an admitted one.
    check(draw(s,v,p) && last().width==64,"graphics inferred a caption from TEX0/UV");
    battle::sources.publish(nullptr);battle::battle_resource_served=false;
    check(draw(s,v,p,{},&paint) && last().pixels==retained,"later resource publication changed queued artwork");
    auto changed=source.palette;changed[5]^=0x00010101;
    publish(PSMCT32,16,changed,true);
    check(draw(s,v,p,{},&paint) && last().width==64,"changed latched CLUT accepted old caption proof");
    publish(PSMCT32,16,source.palette,true);
    auto indices=source.indices;indices.back()^=1;publish(PSMT8,256,indices);
    check(draw(s,v,p,{},&paint) && last().width==64,"changed indexed image accepted old caption proof");
    bind_sheet(source);
    check(draw(s,v,p,{},&paint) && last().pixels==retained,"restored original revision retained a failed proof");
    // Extra catalog records no longer make an explicit source identity
    // ambiguous: this draw already names its exact expected package record.
    auto duplicate=sheet();duplicate.catalog->assets.push_back(duplicate.catalog->assets.front());
    const auto duplicate_paint=selected_caption(battle::names,localized(),duplicate.catalog);
    check(draw(s,v,p,{},&duplicate_paint) && last().pixels==retained,"unrelated catalog inventory affected selected artwork");
}
void caption_override_priority() {
    begin("source-selected caption precedes real file overrides in scene and HUD");
    reset();const auto source=sheet();bind_sheet(source);
    auto s=state();s.ctx[0].tex0=source.texture;
    const auto program=compiled_material(s,s.prim);
    const auto owned=bind_native_image(program.setup.data(),program.mip_top,{image_object,0,0},palette_source);
    const auto request=hd_request(s,s.prim);
    const auto root=std::filesystem::temp_directory_path()/
        ("at1-caption-priority-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    check(std::filesystem::create_directory(root),"cannot create isolated HD fixture directory");
    struct Remove {std::filesystem::path path;~Remove(){std::filesystem::remove_all(path);}} remove{root};
    hdtest::save(root/"1-00000000.dds",hdtest::dds(4,4));
    g_hd.configure(root.string());
    std::string key;g_hd.lookup_native(request,*owned,&key);
    check(!key.empty(),"actual original source produced no HD lookup key");
    hdtest::save(root/(key+".dds"),hdtest::dds(256,128));
    g_hd.configure(root.string());
    const auto override=g_hd.lookup_native(request,owned);
    check(bool(override),"HD precedence fixture never admitted its conflicting override");
    const auto paint=selected_caption(battle::names,localized(),source.catalog);
    g_batch={};g_batch.materials.resize(1);g_batch.request=request;
    g_batch.primitives.resize(4);g_batch.first_primitive=1;
    auto &material=g_batch.materials.front();material.raster.words[0]=2;material.image=owned;
    material.replacement=caption_replacement(request,owned,&paint);
    const auto lookups=g_hd.stats().lookup,draws=g_hd.stats().draw;
    g_batch.finish_material();
    check(material.replacement.image==paint.image && g_hd.stats().lookup==lookups && g_hd.stats().draw==draws,
          "scene replacement planning overrode source-selected caption or counted it as file art");
    material.replacement={};g_batch.finish_material();
    check(material.replacement.image==override && g_hd.stats().draw==draws+3,
          "ordinary scene material lost the actual file override or draw accounting");
    g_batch={};
    const auto p=pair(500,100,564,118,500,564);const auto v=vertices(p,54.5,22.5,118.5,40.5);
    check(draw(s,v,p,{},&paint) && last().width==256 && last().pixels[1]==0x80665544,
          "HUD file lookup replaced explicit caption artwork");
    check(draw(s,v,p) && last().width==64 && last().pixels[1]!=0x80665544,
          "ordinary HUD material did not retain its file override");
    g_hd.configure("");
}
void source_artwork_formats() {
    begin("source artwork exact indexed aliases, mip/crop refusal and shared scene/HUD material");
    for(auto atlas:{battle::Atlas::names,battle::Atlas::headings,battle::Atlas::commands}) {
        const auto source=sheet(atlas);
        const auto &shape=battle::sheets[unsigned(atlas)];
        const unsigned slot=atlas==battle::Atlas::names?battle::names : atlas==battle::Atlas::headings?battle::headings : battle::commands;
        const auto &rect=battle::slots[slot];
        for(unsigned psm:{0x13u,0x1bu,0x14u,0x24u,0x2cu}) {
            if(bits(psm)!=bits(shape.psm))continue;
            reset();publish(psm,1u<<shape.width_bits,source.indices);publish(PSMCT32,16,source.palette,true);
            auto s=state();s.ctx[0].tex0=tex0(psm,shape.width_bits,shape.height_bits);
            const auto program=compiled_material(s,s.prim);
            const auto texture=bind_native_image(program.setup.data(),program.mip_top,{image_object,0,0},palette_source);
            auto request=hd_request(s,s.prim);
            const auto &asset=source.catalog->assets.front();
            check(at1::hd::source_matches_native(request,*texture,asset),"indexed native alias lost exact asset proof");
            request.mipmapped=true;
            check(!at1::hd::source_matches_native(request,*texture,asset),"mipmapped source acquired level-zero-only proof");
            request.mipmapped=false;request.clamp=2u|(1ull<<4)|(7ull<<14);
            check(!at1::hd::source_matches_native(request,*texture,asset),"cropped source masqueraded as whole asset");
            at1::native_ui::Canvas row;row.width=rect.width;row.height=rect.height;row.raster_scale=4;
            row.rgba.assign(row.width*row.height*16,0x40665544);
            const auto paint=selected_caption(slot,std::move(row),source.catalog);
            // The real draw keeps its region CLAMP; only the full-image proof
            // removes it, preserving the original shader's sampling policy.
            const auto replacement=caption_replacement(request,texture,&paint);
            check(replacement && replacement.image==paint.image,"caption did not share its original immutable pixels");
            check(((replacement.descriptor[6]&at1::image::art_nearest_bit)!=0) == (atlas==battle::Atlas::names),
                  "caption family sampling policy changed");
            const auto p=pair(500,100,500+rect.width,100+rect.height,500,500+rect.width);
            const auto v=vertices(p,rect.x+.5,rect.y+.5,rect.x+rect.width+.5,rect.y+rect.height+.5);
            check(draw(s,v,p,{},&paint) && last().width==rect.width*4 && last().pixels[1]==0x80665544,
                  "indexed alias selected a different HUD material");
        }
    }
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
            publish(psm,width,indices);
            publish(PSMCT32,palette_count,palette,true);
            auto s=state();s.ctx[0].tex0=tex0(psm,sheet.width_bits,sheet.height_bits);
            for (unsigned i=0;i<battle::stats;++i) {
                const auto &slot=battle::slots[i];
                if (unsigned(slot.atlas)!=sheet_index) continue;
                const auto p=pair(500,100,500+slot.width,100+slot.height,455,455+slot.width);
                const auto v=vertices(p,slot.x+.5,slot.y+.5,slot.x+slot.width+.5,slot.y+slot.height+.5);
                at1::native_ui::Canvas row;
                row.width=slot.width;row.height=slot.height;row.raster_scale=4;
                row.rgba=Pixels(row.width*row.height*16,native_color);
                const auto paint=selected_caption(i,std::move(row),sources);
                check(draw(s,v,p,{},&paint),"authenticated retail caption draw refused");
                check(last().width==slot.width*4 && last().height==slot.height*4 &&
                      last().pixels.front()==presented_color,"retail caption did not select native text");
            }
        }
    }
}
void dense_caption() {
    begin("native dense translated caption production entry");reset();const auto p=pair(500,100,564,118,455,503);
    auto s=state();auto c=dense(p);check(at1::native_ui::valid(c),"dense fixture itself invalid");
    check(caption(s,c,p),"valid dense translation refused");
    check(last().width==192 && last().height==72 && last().sampling==ui::ImageSampling::area,"dense source resolution/sampling changed");
    near_encoded(last().bounds.left,1605,"dense source x did not undo GS affine");near_encoded(last().bounds.right,1749,"dense width did not use original owner");
    check(last().pixels[1]==0x80553311 && last().pixels[0]==0x00112233,"dense tint applied twice or zero-alpha RGB lost");
    s.ctx[0].scissor=scissor(460,104,479,109);
    check(caption(s,c,p),"clipped translated caption refused");
    near_encoded(last().bounds.left,1620,"caption uses global GS state instead of passed state");
    near_encoded(last().bounds.right,1680,"caption inclusive scissor end wrong");
    check(bool(last().source_uv),"caption crop omitted source UV");
    near_encoded(last().source_uv->left,20,"caption clip stretched dense source left");
    near_encoded(last().source_uv->top,16,"caption clip stretched dense source top");
    near_encoded(last().source_uv->right,100,"caption clip stretched dense source right");
    near_encoded(last().source_uv->bottom,40,"caption clip stretched dense source bottom");
    const auto count=boundary::accepted.images.size();const char *why=nullptr;
    c.source_paint->x0++;check(!caption(s,c,p,&why) && why,"caption paint did not bind exact original owner");c=dense(p);
    c.rgba[3]=0xff112233;check(!caption(s,c,p,&why),"dense GS alpha overflow admitted");c=dense(p);
    c.rgba.pop_back();check(!caption(s,c,p,&why),"short dense material admitted");c=dense(p);
    const auto reference=last().pixels;
    auto preceding=s;
    preceding.ctx[0].test=0x54001;
    preceding.ctx[0].alpha=0;
    preceding.ctx[0].zbuf=0;
    check(caption(preceding,c,p,&why) && last().pixels==reference,
          "preceding scene depth or blend changed native caption pixels");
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
    check(boundary::accepted.images.empty(),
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
            near_encoded(last().bounds.left,tx+1125,"artwork ignored generated X/anchor");
            near_encoded(last().bounds.top,ty+100*1080.0/448,"artwork ignored generated Y");
            check(last().hud_anchor==anchor,"artwork lost fitted anchor");
            auto label=pair(500,100,564,118,455,503);
            label.first.family=label.second.family=family;label.first.display=label.second.display=metrics;
            auto s=state();auto c=dense(label);
            check(caption(s,c,label),"edited native caption placement not admitted");
            near_encoded(last().bounds.left,tx+1125,"caption did not share artwork X/anchor");
            near_encoded(last().bounds.top,ty+100*1080.0/448,"caption did not share artwork Y");
            near_encoded(last().bounds.right,tx+1269,"caption changed width while moving");
            check(last().hud_anchor==anchor,"caption lost fitted anchor");
            s.ctx[0].scissor=scissor(460,104,479,109);
            check(caption(s,c,label),"edited caption source scissor not admitted");
            near_encoded(last().bounds.left,tx+1140,"caption clip did not move with its owner");
            near_encoded(last().bounds.right,tx+1200,"caption clip did not retain source extent");
            near_encoded(last().source_uv->left,20,"caption move changed dense source left");
            near_encoded(last().source_uv->right,100,"caption move changed dense source right");
            near_encoded(last().source_uv->top,16,"caption move changed dense source top");
            near_encoded(last().source_uv->bottom,40,"caption move changed dense source bottom");
            check(boundary::encoded.draws.size()==3,"edited artwork/caption lost an encoded draw");
            for(const auto &row:boundary::encoded.draws)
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
        const bool encounter=family==provenance::Family::encounter;
        // These placements come from the edited JSON fixture. aperture_clip
        // admits offscreen source quads but is not part of the GPU ABI. Check
        // the complete shipped geometry and layer instead of inventing that
        // source-only flag when decoding a retained packet.
        const double tx=encounter?2400:240,ty=encounter?0:1080;
        const auto anchor=encounter?at1::ui_layout::Anchor::right:at1::ui_layout::Anchor::center;
        const auto bounds=[&](double right,double bottom) {
            return coordinates::RectD{float(tx+1125),float(ty+100*1080.0/448),
                                      float(tx+right*2.25),float(ty+bottom*1080.0/448)};
        };
        auto p=pair(500,100,508,104,500,508);p.first.family=p.second.family=family;
        check(draw(state(),vertices(p),p),"fully offscreen artwork restored original raster");
        const auto &image=last();
        check(boundary::encoded.layer==ui::Layer::hud && boundary::encoded.draws.size()==1 &&
              image.bounds==bounds(508,104) && image.hud_anchor==anchor,
              "offscreen artwork did not preserve complete transformed quad");
        check(image.source_uv==coordinates::RectD{0,0,8,4},"offscreen placement discarded original material proof");
        auto label=pair(500,100,564,118,455,503);label.first.family=label.second.family=family;
        auto c=dense(label);const auto s=state();
        check(caption(s,c,label),"fully offscreen native caption restored original raster");
        check(last().bounds==bounds(564,118) && last().source_uv==coordinates::RectD{0,0,192,72} &&
              last().hud_anchor==anchor,
              "offscreen caption did not preserve complete transformed quad");
        check(boundary::encoded.layer==ui::Layer::hud && boundary::encoded.draws.size()==2 &&
              (boundary::encoded.draws[0].side&0xc0000000u)==0xc0000000u &&
              (boundary::encoded.draws[1].side&0xc0000000u)==0x80000000u,
              "offscreen layer lost an owned image or changed its sampler");
        const auto count=boundary::accepted.images.size();
        c.rgba[3]=0xff112233;check(!caption(s,c,label),"invisible caption bypassed source alpha validation");
        c=dense(label);c.source_paint->x0++;
        check(!caption(s,c,label),"invisible caption bypassed exact owner validation");
        upload_original(Pixels(32,0xff112233));
        check(!draw(s,vertices(p),p),"invisible artwork bypassed original texture alpha validation");
        upload_original();boundary::accepting=false;
        check(!draw(s,vertices(p),p),"rejected offscreen submission suppressed original artwork");
        check(boundary::accepted.images.size()==count,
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
        fixture::party_status_shared_owner();fixture::original_material();fixture::retained_material_compilation();fixture::native_image_material();fixture::atomicity();fixture::encounter_fallback();fixture::gate_refusals();fixture::clipping();fixture::modern_anchors();fixture::atlas_region();
        fixture::localized_material();fixture::caption_override_priority();fixture::source_artwork_formats();fixture::dense_caption();
        std::cout<<"NATIVE_HUD_GPU PASS checks="<<fixture::checks<<" scenarios="<<fixture::scenarios
            <<"\n";
        return 0;
    }catch(const std::exception &e){std::cerr<<"NATIVE_HUD_GPU FAIL "<<fixture::scenario<<": "<<e.what()<<'\n';return 1;}
}
