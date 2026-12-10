#pragma once
#include "at1_source_witness.hpp"

#include "at1_surface_source.hpp"
#include "at1_texture_manager.hpp"
#include "ps2/cpu.hpp"
#include "ps2/fpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/vu.hpp"
#include <algorithm>
#include <bit>

namespace ps2::at1_capture_source {
namespace detail {
namespace resources=::at1::surface_resources;
namespace display=::at1::display_resources;
using Context=scene_source::WorldMaterialContext;
using Values=scene_source::WorldMaterialValues;
inline void require(bool valid,const char *why) {if(!valid)throw std::runtime_error(why);}
inline bool span(unsigned address,unsigned size) {return address>=0x100000 && size<=kRamSize && address<=kRamSize-size;}
inline void authenticate() {
    if (!source_witness::matches<source_witness::Proof::capture_surface>())
        throw std::runtime_error("Native capture source changed");
}
inline unsigned address(unsigned at) {
    require(!(at&3u) && span(at,68),"Native capture object exceeds RAM");return at;
}
inline display::SurfaceSpec spec(unsigned at) {
    address(at);
    require(ld32(at)==4 && ld32(at+4)==10,"Native capture source format changed");
    const auto width=ld32(at+8),height=ld32(at+12);
    require((width==256 || width==512) && height==256,"Native capture source extent changed");
    return {width,height,display::ColorFormat::rgba5551,display::DepthFormat::unsigned32};
}
inline std::uint64_t object(unsigned at) {return (std::uint64_t{0x182cb8}<<32)|address(at);}
inline resources::Lease existing(unsigned at) {
    const auto found=resources::owners.find(object(at));
    require(found!=resources::owners.end() &&
        found->second->epoch==scene_source::world_epoch.load(std::memory_order_acquire) &&
        found->second->spec==spec(at),"Native capture has no matching source allocation");
    return found->second;
}
inline void turn(const resources::Turn &value) {
    const auto consume=resources::consumer.load(std::memory_order_acquire);
    require(resources::valid(value) && consume && consume(value),"Native capture target publication failed");
}
inline void material(Cpu &c,const scene_source::WorldMaterial &value) {
    const auto consume=screen_source::submit_material.load(std::memory_order_acquire);
    require(consume && consume(c,value),"Native capture material publication failed");
}
inline scene_source::WorldMaterial target_material(display::SurfaceSpec shape,bool offscreen) {
    scene_source::WorldMaterial value;auto &out=value.values.contexts[0];
    value.values.fields=Values::color_clamp|Values::dither;
    value.values.color_clamp_value=1;value.values.dither_value=offscreen;
    out.fields=Context::origin|Context::scissor|Context::color_policy|Context::depth_policy|Context::test;
    out.origin_value=((2048ull-shape.height/2)*16<<32)|((2048ull-shape.width/2)*16);
    out.scissor_value=(std::uint64_t(shape.width-1)<<16)|(std::uint64_t(shape.height-1)<<48);
    out.color_value=std::uint64_t(offscreen?10u:1u)<<24;
    out.depth_value=offscreen?(1ull<<32):(10ull<<24);
    out.test_value=offscreen?0x30000:0x50000;
    return value;
}
inline void begin(Cpu &c,unsigned at) {
    const auto lease=existing(at);const auto &shape=lease->spec;
    // Allocation only assigns the identity. This full authored clear may
    // materialize its attachments; an existing depth plane is preserved.
    turn({lease,1,{0,0,shape.width,shape.height},{true,0,0},true,false});
    material(c,target_material(shape,true));
}
inline void restore(Cpu &c,unsigned at) {
    const auto &display=at1_display_source::owner.current();
    require(display && display->epoch==scene_source::world_epoch.load(std::memory_order_acquire) &&
        display->object==ld32(at+16) &&
        display->spec==detail::display::SurfaceSpec{640,448,detail::display::ColorFormat::rgb8,
            detail::display::DepthFormat::unsigned16},"Native capture restore has no matching display");
    at1_surface_source::select_texture(existing(at));
    turn({{},1,{}, {},false,true});material(c,target_material(display->spec,false));
}
inline void submit(Cpu &c,screen_source::Draw &draw) {
    draw.frame=::at1::hud_source::source_frame();
    const auto consume=screen_source::submit.load(std::memory_order_acquire);
    require(consume && consume(c,draw),"Native capture draw publication failed");
}
}

inline bool allocated(unsigned at) {
    detail::authenticate();
    const auto found=detail::resources::owners.find(detail::object(at));
    return found!=detail::resources::owners.end() &&
        found->second->epoch==scene_source::world_epoch.load(std::memory_order_acquire);
}
inline void select(unsigned at) {
    detail::authenticate();at1_surface_source::select_texture(detail::existing(at));
}

// The source object retains its dimensions, format and display owner. Its
// former video-memory handle and packed sampler fields have no consumer.
inline void initialize(Cpu &c) {
    using namespace detail;authenticate();const auto at=address(c.r[4].w[0]);
    resources::retire(object(at));
    st32(at,4);st32(at+4,10);st32(at+8,512);st32(at+12,256);st32(at+16,c.r[5].w[0]);
    c.budget-=12;c.pc=c.r[31].w[0];
}
inline void allocate(Cpu &c) {
    using namespace detail;authenticate();const auto at=address(c.r[4].w[0]);
    const auto shape=spec(at);resources::retire(object(at));
    (void)resources::create(object(at),scene_source::world_epoch.load(std::memory_order_acquire),shape);
    c.r[2].d[0]=0;c.budget-=49;c.pc=c.r[31].w[0];
}
inline void retire(Cpu &c) {
    using namespace detail;authenticate();const auto key=object(c.r[4].w[0]);
    if(at1_surface_source::selected.offscreen && at1_surface_source::selected.offscreen->object==key)
        at1_surface_source::clear();
    const bool live=resources::owners.contains(key);resources::retire(key);
    c.budget-=live?22:10;c.pc=c.r[31].w[0];
}
inline void begin(Cpu &c) {
    detail::authenticate();detail::begin(c,c.r[4].w[0]);c.budget-=298;c.pc=c.r[31].w[0];
}
inline void restore(Cpu &c) {
    detail::authenticate();const auto at=c.r[4].w[0];detail::restore(c,at);
    c.budget-=80+(ld32(ld32(at+16)+32)&1u);c.pc=c.r[31].w[0];
}

// 183100 samples the counter-selected completed display bank into the
// captured color surface, then restores the latest queued display target.
inline void capture(Cpu &c) {
    using namespace detail;authenticate();const auto at=address(c.r[4].w[0]);
    const auto lease=existing(at);const auto &source=at1_display_source::owner.current();
    require(source && source->epoch==scene_source::world_epoch.load(std::memory_order_acquire) &&
        source->object==ld32(at+16),"Native capture display texture has no source owner");
    const auto bank=ld32(unsigned(source->object)+32)&1u;
    detail::begin(c,at);
    screen_source::Draw draw;draw.textured=true;draw.blend=true;draw.count=2;
    at1_surface_source::select_texture(source->colors[bank].value,source);
    at1_surface_source::texture(draw,0x28128000ull|ld64(0xa78418));
    const auto &shape=lease->spec;
    const unsigned x=(2048-shape.width/2)*16,y=(2048-shape.height/2)*16;
    draw.vertices[0]={x,y,0,0x80808080u,8,8};
    draw.vertices[1]={x+shape.width*16,y+shape.height*16,0,0x80808080u,10248,7176};
    submit(c,draw);detail::restore(c,at);c.budget-=512+3*bank;c.pc=c.r[31].w[0];
}

// Slot 4 belongs to the source capture author. Its caller selects a concrete
// offscreen lease before entering the shared quad writer; guest addresses and
// descriptor residency never participate in resource selection.
inline std::uint64_t texture_policy() {
    const auto &selected=at1_surface_source::selection();
    const auto &lease=selected.offscreen;
    if(!lease || lease->color.value!=selected.surface)
        throw std::runtime_error("Captured texture has no explicit offscreen owner");
    const auto &spec=lease->spec;
    if(!std::has_single_bit(spec.width) || !std::has_single_bit(spec.height))
        throw std::runtime_error("Captured source texture extent is not a power of two");
    using Format=::at1::display_resources::ColorFormat;
    // The capture author's 16-bit layout is encoded as format 10 in its
    // original record. This is a source sampler field, never an address.
    const unsigned format=spec.color==Format::rgba8?0u:spec.color==Format::rgb8?1u:10u;
    return (std::uint64_t(format)<<20) |
        (std::uint64_t(std::countr_zero(spec.width))<<26) |
        (std::uint64_t(std::countr_zero(spec.height))<<30) | (1ull<<34);
}
inline void texture(screen_source::Draw &draw) {
    at1_surface_source::texture(draw,texture_policy());
}
inline std::shared_ptr<const scene_source::WorldMaterial> world_texture_material(unsigned index,unsigned context) {
    std::uint64_t surface,policy;
    std::shared_ptr<const void> lease;
    if(index==4) {
        policy=texture_policy();const auto &source=at1_surface_source::selection();
        surface=source.surface;lease=source.lease;
    } else if(index==2 || index==3) {
        policy=at1_display_source::texture_policy();
        surface=at1_display_source::texture_descriptor(index).value;lease=at1_display_source::owner.current();
        if(!surface)throw std::runtime_error("Display world texture has no explicit source selection");
    } else throw std::invalid_argument("World surface source index");
    static std::array<std::array<std::shared_ptr<const scene_source::WorldMaterial>,2>,3> materials;
    if(context>=materials[0].size())throw std::invalid_argument("World surface texture context");
    auto &material=materials[index-2][context];
    if(!material || material->surface_source!=surface || material->surface_lease!=lease) {
        auto value=std::make_shared<scene_source::WorldMaterial>();
        auto &target=value->values.contexts[context];
        target.fields=scene_source::WorldMaterialContext::texture;
        target.texture_mask=scene_source::material_texture_fields;
        target.texture_value=policy&target.texture_mask;target.replaces_image=true;
        value->surface_source=surface;value->surface_lease=std::move(lease);material=std::move(value);
    }
    return material;
}
inline void texture(scene_source::WorldDraw &draw,unsigned index,unsigned context) {
    // The immutable material owns the surface binding. A separate TEX0/image
    // write would replace it in the renderer; no guest descriptor participates.
    draw.material=world_texture_material(index,context);
    draw.tex0.reset();draw.image_source={};draw.palette_source={};draw.mip_sources={};
}

namespace detail {
inline screen_source::Vertex vertex(std::uint64_t xy,std::uint64_t uv,unsigned rgba) {
    screen_source::Vertex value{unsigned(xy&65535u),unsigned(xy>>16&65535u),unsigned(xy>>32),
        rgba,unsigned(uv&16383u),unsigned(uv>>16&16383u)};
    value.q=0;return value;
}
inline std::uint64_t signed32(unsigned value) {return std::uint64_t(std::int64_t(std::int32_t(value)));}
inline std::uint64_t position(unsigned x,unsigned y,unsigned z=0) {
    // The source combines signed 32-bit intermediates before selecting its
    // 16-bit screen coordinates. Preserve that overflow behavior explicitly.
    return signed32(x)|(signed32(y)<<16)|(signed32(z)<<32);
}
inline std::uint64_t project(Cpu &c) {
    vu::mulabc4<0>(c.vu0,15,20,c.vu0.vf[4].w[0]);
    vu::maddabc4<0>(c.vu0,15,21,c.vu0.vf[4].w[1]);
    vu::maddabc4<0>(c.vu0,15,22,c.vu0.vf[4].w[2]);
    vu::maddbc4<0>(c.vu0,15,5,23,c.vu0.vf[4].w[3]);
    vu::div(c.vu0,c.vu0.vf[0].w[3],c.vu0.vf[5].w[3]);
    vu::mulbc4<1>(c.vu0,14,5,5,c.vu0.q);
    vu::ftoi4(c.vu0,15,6,5,4);vu::ftoi4(c.vu0,3,6,5,0);
    st128(c.r[29].w[0],c.vu0.vf[6]);
    return position(c.vu0.vf[6].w[0],c.vu0.vf[6].w[1],c.vu0.vf[6].w[2]);
}
inline screen_source::Vertex curve_point(Cpu &c,unsigned record,unsigned settings,unsigned owner,
                                         bool projected,unsigned rgba) {
    const auto offset=ld32(settings+4);
    const auto radius=projected?unsigned(std::int32_t(ld32(record+8))>>4)+offset:
        ld32(record+8)+(offset<<4);
    const auto source=fp::cvt_s_w(radius);
    const auto x=fp::cvt_w_s(fp::ee::mul(c.fcr31,source,ld32(record+12)));
    const auto y=fp::cvt_w_s(fp::ee::mul(c.fcr31,source,ld32(record+16)));
    std::uint64_t xy;
    if(projected) {
        const auto point=c.r[29].w[0]+16;
        auto &input=c.vu0.vf[4];
        input.w[0]=fp::cvt_s_w(x);input.w[1]=fp::cvt_s_w(y-128);
        input.w[2]=0;
        constexpr unsigned project_w=0xa79a08;
        // A guest frame that aliases the constant would have overwritten
        // that word with zero before the original load.
        input.w[3]=point+8==project_w ? 0u : ld32(project_w);
        // Keep the guest-visible scratch value across yield without reading
        // it back just to obtain the vector already owned by the projector.
        st128(point,input);
        xy=project(c);
    } else {
        const unsigned cx=(unsigned(std::int16_t(ld16(owner+8)))+1728u)*16;
        const unsigned cy=(unsigned(std::int16_t(ld16(owner+10)))+1824u)*16;
        xy=position(cx+x,cy+y);
    }
    return vertex(xy,ld64(record),rgba);
}
inline void image(screen_source::Draw &draw,unsigned index,unsigned owner) {
    if(index==4) {select(owner+24);texture(draw);return;}
    constexpr auto first=at1_texture_manager::descriptors,stride=at1_texture_manager::stride;
    require(index<=(kRamSize-first-stride)/stride,"Native capture fan descriptor exceeds RAM");
    const auto descriptor=first+index*stride;const auto policy=ld64(descriptor+32);
    draw.texture.tex0=policy&scene_source::material_texture_fields;
    if(index==2 || index==3) {
        const auto &display=at1_display_source::owner.current();
        draw.texture.surface=at1_display_source::texture_descriptor(index).value;draw.surface_lease=display;
    } else {
        draw.texture.image=at1_texture_manager::image_source(descriptor);
        draw.texture.palette=at1_texture_manager::palette_source(descriptor,policy);
    }
    require(::at1::hud_source::valid(draw.texture),"Native capture fan texture has no source owner");
}
}

// 306630's two geometry legs use the same authored curve records. Each
// bounded source group becomes fan(0,i-1,i) triangles. No partial native
// primitive, packet storage or host ledger survives a source safe point.
inline bool fan(Cpu &c,bool projected) {
    using namespace detail;authenticate();
    const auto frame=c.r[29].w[0],owner=c.r[21].w[0],settings=c.r[22].w[0];
    require(!(frame&15u) && span(frame,144) && span(owner,60) && span(settings,48),
        "Native capture fan source frame exceeds RAM");
    const auto first=c.r[18].w[0],end=c.r[20].w[0],count=ld32(settings),data=ld32(owner+56);
    require(first<=end && end<=count && end-first<=screen_source::TriangleRun::max_triangles && count<(kRamSize/24)-1 &&
        span(data,(count+1)*24),"Native capture fan source range is invalid");
    const auto group=ld32(frame+40),last=ld32(frame+52);
    require(group<=last && group*360==first,"Native capture fan source grouping changed");
    const int alpha=std::int32_t(ld32(owner+20));
    const unsigned rgba=0x808080u|(alpha<0?0u:std::min(unsigned(alpha),128u)<<24);
    screen_source::TriangleRun fan;
    auto &draw=fan.draw;
    draw.topology=scene_source::WorldTopology::triangles;
    draw.textured=true;draw.blend=true;draw.count=3;
    draw.frame=::at1::hud_source::source_frame();
    image(draw,c.r[19].w[0],owner);
    const auto center_uv=signed32(ld32(frame+44))|(signed32(ld32(frame+48))<<16);
    std::uint64_t center_xy;
    if(projected) {
        ld128(frame+16,c.vu0.vf[4]);
        center_xy=project(c);
    } else {
        center_xy=position((unsigned(std::int16_t(ld16(owner+8)))+1728u)*16,
                           (unsigned(std::int16_t(ld16(owner+10)))+1824u)*16);
    }
    fan.vertices.reserve(end-first+2);
    fan.vertices.push_back(vertex(center_xy,center_uv,rgba));
    for(unsigned i=first;i<end;++i)
        fan.vertices.push_back(curve_point(c,data+i*24,settings,owner,projected,rgba));
    const unsigned closing=projected || group==last?0:end;
    fan.vertices.push_back(curve_point(c,data+closing*24,settings,owner,projected,rgba));
    const auto consume=screen_source::submit_run.load(std::memory_order_acquire);
    require(consume && consume(c,std::move(fan)),"Native capture fan publication failed");
    // Keep source arithmetic cost and the original group safe point. All
    // command lifetimes have transferred before the caller may yield.
    const unsigned n=end-first,color_cost=alpha<0?2u:7u;
    c.budget-=projected?127+color_cost+(n?6:0)+56*n:
        94+color_cost+(n?1:0)+30*n+(group==last?2:3);
    st32(frame+40,group+1);set32(c.r[10],end);set32(c.r[15],360);
    if(projected && group<last)c.budget-=2;
    return group<last;
}
inline bool curve_capture_live(unsigned curve) {
    return allocated(curve+24);
}

// The offscreen surface has no guest page or descriptor residency to prepare.
inline bool prepare_capture_bank(Cpu &c) {
    if(c.r[19].w[0]!=4u)return false;
    c.budget-=8; // Remaining source budget after the already-executed prefix.
    return true;
}

inline unsigned fan_continuation(Cpu &c,bool projected,unsigned next,unsigned done) {
    if(!fan(c,projected))return done;
    if(projected)set32(c.r[13],ld32(c.r[29].w[0]+40u));
    return next;
}
} // namespace ps2::at1_capture_source
