#include "ps2/generated.hpp"
#include "at1/effect_external_recipe.hpp"
#include "at1/effect_trig.hpp"
#include "at1_effect_graph_cut.hpp"
#include "at1_effect_recipe_binding.hpp"

#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

#ifdef AT1_EXTERNAL_VULKAN
void external_vulkan_check(const at1::effect_author::Group &,const std::string &,unsigned,bool);
void external_vulkan_finish();
#endif

#include "effect_external_memory.inc"

namespace fixture {
constexpr unsigned effect=0x18000,actor=0x13000,descriptor=0x10000,groups=0x10080,asset=0x200000;
constexpr unsigned points=0x300000,preset=0x8a8a68+48,object=effect+192;
constexpr unsigned queue=0xade9c0,slot=0xadeae0+320*4,sink=0x1800000,gp=0x40000,sp=0x1f00000;
constexpr unsigned outer=0x3800,inner=0x3000,scene_page=0x20,returned=0xdeadbeef;
constexpr std::uint64_t tex0=std::uint64_t(inner)|(4ull<<14)|(10ull<<20)|(8ull<<26)|(8ull<<30)|(1ull<<34);
}

namespace gen {
using namespace ps2;
using namespace fixture;
enum class Event { outer_allocate,outer_free,points_free,inner_free,environment,paint,fan,consumer };
struct State {
    std::uint64_t frame{},zbuf{},test{},scissor{},alpha{},texa{},clamp{};
    unsigned blend=1;
    bool linear{};
};
struct Packet { unsigned address; State state; bool rotated{}; };
struct Consumer {
    std::array<Reg128,2> diagonal;
    std::array<std::array<unsigned,2>,2> uv;
    std::array<unsigned,4> rgba;
    bool culled{};
    State state;
};
std::vector<Event> events;
std::vector<std::uint64_t> environments;
std::vector<Packet> fans,hse_packets;
std::vector<Consumer> consumers;
std::vector<std::array<std::uint8_t,160>> painted;
std::vector<std::array<unsigned,2>> releases;
unsigned flushes{},point_releases{};
State state;
bool fixture_staged{};
unsigned yield_at{};
bool pause(Cpu &c,unsigned pc) {
    if (yield_at!=pc) return false;
    yield_at=0; c.pc=pc|kUnwind; return true;
}

void unit_0003(Cpu&,unsigned,unsigned);
void unit_0003_source(Cpu&,unsigned,unsigned);
void unit_0004(Cpu&,unsigned,unsigned);
void unit_0009(Cpu&,unsigned,unsigned);
void unit_0015(Cpu&,unsigned,unsigned);
void unit_0016(Cpu&,unsigned,unsigned);
void unit_001E(Cpu&,unsigned,unsigned);
void unit_001F(Cpu&,unsigned,unsigned);
void unit_0020(Cpu&,unsigned,unsigned);
void unit_0081(Cpu&,unsigned,unsigned);
void unit_008F(Cpu&,unsigned,unsigned);
void unit_00B2(Cpu&,unsigned,unsigned);
void unit_00B3(Cpu&,unsigned,unsigned);

void ad(unsigned address,unsigned count) {
    for (unsigned i=0;i<count;++i) {
        const auto value=ld64(address+16*i),reg=ld64(address+16*i+8);
        if (reg==0x4c) state.frame=value;
        else if (reg==0x4e) state.zbuf=value;
        else if (reg==0x47) state.test=value;
        else if (reg==0x40) state.scissor=value;
        else if (reg==0x42) state.alpha=value;
        else if (reg==0x3b) state.texa=value;
        else if (reg==0x08) state.clamp=value;
        else if (reg==0x14) { assert(value==0 || value==0x60); state.linear=value!=0; }
        else assert(reg==0x18 || reg==0x1a || reg==0x46 || reg==0x45);
    }
}
void environment(unsigned address) {
    // This reads actual frame-builder and restore packets, including their
    // FRAME IDs. A mistaken nested-target model cannot pass this witness.
    ad(address,8);
    environments.push_back(state.frame);
    events.push_back(Event::environment);
}
void paint_actor(Cpu &c) {
    events.push_back(Event::paint);
    painted.emplace_back();
    std::memcpy(painted.back().data(),g_ram+c.r[4].w[0],160);
}
void hse_packet(Cpu &c,bool rotated) { hse_packets.push_back({c.r[13].w[0],state,rotated}); }
void fan_packet(Cpu &c) {
    events.push_back(Event::fan);
    fans.push_back({c.r[13].w[0],state});
}
void consumer(Cpu &c) {
    Consumer out;
    for (unsigned i=0;i<2;++i) {
        ld128(c.r[29].w[0]+16+16*i,out.diagonal[i]);
        out.uv[i]={ld32(c.r[17].w[0]+16+32*i),ld32(c.r[17].w[0]+20+32*i)};
    }
    for (unsigned i=0;i<4;++i) out.rgba[i]=ld32(c.r[17].w[0]+4*i);
    out.culled=c.r[2].w[0]!=0; out.state=state;
    consumers.push_back(out);
}
void screen_consumer(Cpu &c) {
    Consumer out{};
    const auto source=c.r[5].w[0];
    for (unsigned i=0;i<2;++i) {
        ld128(source+32+32*i,out.diagonal[i]);
        out.uv[i]={ld32(source+16+32*i),ld32(source+20+32*i)};
    }
    for (unsigned i=0;i<4;++i) out.rgba[i]=ld32(source+4*i);
    out.state=state; consumers.push_back(out);
}
void unit_0000(Cpu &c,unsigned entry,unsigned) {
    if (entry==124) {
        assert(c.r[4].w[0]==2 && c.r[5].w[0]==1024);
        events.push_back(Event::outer_allocate); set32(c.r[2],outer);
    } else if (entry==135) {
        releases.push_back({c.r[4].w[0],c.r[5].w[0]});
        if (c.r[4].w[0]==outer) events.push_back(Event::outer_free);
        else assert(c.r[4].w[0]==inner && c.r[5].w[0]==10);
    } else if (entry==73) {
        assert(c.r[4].w[0]==points); ++point_releases;
        events.push_back(Event::points_free);
    } else throw std::runtime_error("unexpected external resource service");
    c.pc=c.r[31].w[0];
}
void unit_0001(Cpu &c,unsigned entry,unsigned) {
    assert(entry==259 && c.r[4].w[0]==queue);
    ++flushes; st32(queue+48,0); // Preserve observable packets instead of submitting DMA.
    c.pc=c.r[31].w[0];
}
void unit_0003(Cpu &c,unsigned entry,unsigned depth) {
    if (entry==92 || entry==108 || entry==175 || entry==177 || entry==209) {
        if (entry==209) assert(c.r[5].w[0]==0);
        c.pc=c.r[31].w[0]; // Atlas residency/alpha-test selector zero are service boundaries.
        return;
    }
    assert(entry==203 || entry==225 || entry==227 || entry==229 || entry==231 || entry==233 || entry==235 || entry==247 || entry==249 || entry==251);
    unit_0003_source(c,entry,depth);
    if (entry==229) {
        ad(ld32(queue)-16,1);
        state.blend=ld32(0xc26520+44);
    } else if (entry==231) ad(ld32(queue)-32,2);
    else if (entry==203 || entry==225 || entry==227 || entry==233 || entry==235) ad(ld32(queue)-16,1);
}
#include "effect_external_retail.inc"
}

namespace {
using namespace ps2;
using namespace fixture;
namespace recipe=at1::effect_recipe;
namespace model=at1::effect_author;
namespace hse=at1::hse_source;
namespace geometry=at1::hse_geometry;
using Matrix=at1::effect_projection::Matrix;

std::span<const std::uint8_t> bytes(unsigned address,unsigned size) { return {g_ram+address,size}; }
std::array<std::uint8_t,48> original_preset;
struct Resources {
    hse::Pose pose;
    std::shared_ptr<hse::IndexedImage> image=std::make_shared<hse::IndexedImage>();
    Resources() {
        image->indices.resize(65536);
        pose={1,0,1,3,-5,{{28,0,0,17,7,11,91,73,0,67,91,4096,4096},
                         {56,0,0,17,32,96,64,48,327,105,81,4096,3072}}};
    }
    static auto get_pose(void *p,const recipe::Actor &) -> std::optional<hse::Pose> {
        return static_cast<Resources *>(p)->pose;
    }
    static auto get_image(void *p,std::uint16_t) -> std::shared_ptr<const hse::IndexedImage> {
        return static_cast<Resources *>(p)->image;
    }
};

void install(const recipe::ExternalInput &input,const hse::Pose &pose,bool linear=false,unsigned scene_format=2) {
    const auto &a=input.actor;
    std::memset(g_ram+effect,0,264); std::memset(g_ram+actor,0,160);
    st32(effect+8,actor); st32(effect+20,36); st64(effect+256,input.flags);
    st32(actor+8,descriptor); st32(descriptor+4,asset+12);
    st32(descriptor+12,asset+24); st32(descriptor+16,groups); st32(groups,asset+28);
    st16(asset+12,0); st16(asset+18,pose.x); st16(asset+20,pose.y); st8(asset+24,pose.parts.size());
    for (unsigned i=0;i<32;++i) st16(actor+52+2*i,a.image_slots[i]);
    st16(actor+12,a.x); st16(actor+14,a.y); st32(actor+16,a.z);
    for (unsigned i=0;i<4;++i) st8(actor+116+i,a.material.rgba[i]);
    st16(actor+124,a.animation); st16(actor+126,a.cel);
    st8(actor+130,a.material.alpha_test); st8(actor+131,a.material.blend); st8(actor+122,a.color_mask);
    st16(actor+132,a.rotation); st16(actor+134,a.pivot_x); st16(actor+136,a.pivot_y);
    st32(actor+140,std::bit_cast<std::uint32_t>(a.sx));
    st32(actor+144,std::bit_cast<std::uint32_t>(a.sy)); st32(actor+148,a.flags);
    for (unsigned i=0;i<pose.parts.size();++i) {
        const auto &p=pose.parts[i]; const unsigned at=asset+28+28*i;
        st16(at,p.u); st16(at+2,p.v); st16(at+4,p.x); st16(at+6,p.y); st32(at+8,p.size_flags);
        st16(at+12,p.width); st16(at+14,p.height); st16(at+16,p.rotation); st32(at+20,p.flags);
        st16(at+24,p.x_scale); st16(at+26,p.y_scale);
        const unsigned slot_at=0xadeae0+320*p.image;
        st32(slot_at,0xffffffff); st16(slot_at+16,0); st64(slot_at+32,0x2000000400200000ull);
    }
    std::copy(original_preset.begin(),original_preset.end(),g_ram+preset);
    const auto &s=input.settings;
    st32(preset,s.count); st32(preset+4,s.base_radius); st32(preset+8,s.texture);
    st32(preset+16,s.blend); st32(preset+20,s.source_kind);
    st32(preset+28,s.alpha_delta); st32(preset+44,s.step_delta);
    st32(object,1); st32(object+4,actor); st16(object+8,input.state.x); st16(object+10,input.state.y);
    st32(object+12,input.state.life); st32(object+16,input.state.step); st32(object+20,input.state.alpha);
    st32(object+24,4); st32(object+28,10); st32(object+32,256); st32(object+36,256);
    st32(object+40,queue); st16(object+44,input.state.present ? inner : 0); st64(object+48,tex0);
    st32(object+56,input.state.present ? points : 0);
    for (unsigned i=0;i<input.state.points.size();++i) {
        const auto &p=input.state.points[i]; const unsigned at=points+24*i;
        st64(at,p.uv); st32(at+8,p.radius);
        st32(at+12,std::bit_cast<std::uint32_t>(p.cosine)); st32(at+16,std::bit_cast<std::uint32_t>(p.sine));
    }
    st32(slot,0xffffffff); st16(slot+16,0); st64(slot+32,tex0);
    st32(queue,sink); st32(queue+32,0); st32(queue+48,0); st32(0xd01850,queue);
    st16(gp-26614,256); st16(gp-26612,256); st8(gp-26615,(input.flags>>9)&1);
    st8(gp-26610,8); st8(gp-26609,8); st16(gp-26608,0); st8(gp-26616,0);
    st32(gp-32084,0); st32(gp-32080,0);
    st32(gp-32076,0); st32(gp-32072,0); st32(gp-32068,639); st32(gp-32064,447);
    st64(0xade9b0,1ull<<32); st64(0xade9a8,0);
    gen::events.clear(); gen::environments.clear(); gen::fans.clear(); gen::hse_packets.clear();
    gen::consumers.clear(); gen::painted.clear(); gen::releases.clear();
    gen::flushes=gen::point_releases=0; gen::state={};
    // Seed the real shared draw-environment builder as the game's scene owner
    // would. It writes no ALPHA register. Both nested restore helpers read it.
    Cpu c{}; set32(c.r[29],sp); set32(c.r[31],returned); c.budget=100000;
    set32(c.r[4],0xade670+464); set32(c.r[5],scene_format); set32(c.r[6],640); set32(c.r[7],448);
    set32(c.r[8],2); set32(c.r[9],0); gen::unit_008F(c,115,0);
    assert(c.pc==returned && c.r[29].w[0]==sp);
    st64(0xade670+464,(ld64(0xade670+464)&~511ull)|scene_page);
    gen::ad(0xade670+464,8);
    st16(queue+60,scene_format);
    set32(c.r[4],queue);set32(c.r[5],128);set32(c.r[6],128);set32(c.r[7],1);set32(c.r[31],returned);
    gen::unit_0003(c,203,0);
    set32(c.r[4],queue);for (unsigned r=5;r<=11;++r) set32(c.r[r],0);set32(c.r[31],returned);
    gen::unit_0003(c,225,0);
    set32(c.r[4],queue);set32(c.r[5],0);set32(c.r[6],1);set32(c.r[7],128);set32(c.r[31],returned);
    gen::unit_0003(c,229,0);
    set32(c.r[4],queue); set32(c.r[5],linear); set32(c.r[31],returned);
    gen::unit_0003(c,247,0);
    assert(c.pc==returned && c.r[29].w[0]==sp);
}

recipe::ExternalInput input(unsigned count=200) {
    recipe::ExternalInput in;
    auto &a=in.actor;
    a.animation_table=descriptor; a.animation=0; a.cel=0;
    a.x=20; a.y=30; a.z=5000; a.sx=a.sy=1; a.flags=32;
    a.image_slots.fill(17); a.material={{103,128,149,128},1,0};
    in.flags=1u<<8; in.settings={int(count),128,4,3,1,-2,0};
    in.state.present=true; in.state.life=30; in.state.step=10; in.state.alpha=74;
    in.state.x=317; in.state.y=213;
    for (unsigned i=0;i<count;++i) {
        const auto angle=float(i)*6.28318530718f/count;
        const float cs=std::cos(angle),sn=std::sin(angle);
        const unsigned u=6144+int(2048*cs),v=6144+int(2048*sn);
        in.state.points.push_back({std::uint64_t(u)|(std::uint64_t(v)<<16),int(i%31)-15,cs,sn});
    }
    return in;
}

unsigned compare(recipe::ExternalInput in,Resources &resources,Matrix matrix,bool expect_compile=true,bool linear=false) {
    install(in,resources.pose,linear);
    const auto decoded=recipe::read_external(bytes(effect,264),bytes(actor,160),bytes(preset,48),
        bytes(points,in.state.present ? in.state.points.size()*24 : 0));
    assert(decoded);
    recipe::Source source{{1728*16,1824*16,640,448},true,{},matrix,&resources,
        Resources::get_pose,Resources::get_image};
    source.linear=linear;
    const auto plan=recipe::plan_external(*decoded,source);
    assert(plan);
    const auto native=recipe::compile_external(*decoded,source);
    assert(bool(native)==expect_compile);
    std::array<std::uint8_t,160> actor_before{};
    std::memcpy(actor_before.data(),g_ram+actor,160);
    Cpu c{}; c.vu0.vf[0].w[3]=0x3f800000;
    for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row)
        c.vu0.vf[20+col].w[row]=std::bit_cast<std::uint32_t>(matrix[col][row]);
    set32(c.r[4],effect); set32(c.r[28],gp); set32(c.r[29],sp); set32(c.r[31],returned);
    c.budget=10000000; gen::unit_001F(c,183,0);
    assert(c.pc==returned && c.r[29].w[0]==sp);
    assert(std::memcmp(actor_before.data(),g_ram+actor,160)==0);
    for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row)
        assert(c.vu0.vf[20+col].w[row]==std::bit_cast<std::uint32_t>(matrix[col][row]));
    assert(std::bit_cast<std::int32_t>(ld32(object+12))==plan->after.life);
    assert(std::bit_cast<std::int32_t>(ld32(object+16))==plan->after.step);
    assert(std::bit_cast<std::int32_t>(ld32(object+20))==plan->after.alpha);
    assert(bool(ld32(object+56))==plan->after.present);
    for (unsigned i=0;i<plan->after.points.size();++i) {
        const auto &p=plan->after.points[i]; const unsigned at=points+24*i;
        assert(std::bit_cast<std::int32_t>(ld32(at+8))==p.radius);
        assert(ld64(at)==p.uv && ld32(at+12)==std::bit_cast<std::uint32_t>(p.cosine) &&
               ld32(at+16)==std::bit_cast<std::uint32_t>(p.sine));
    }
    const bool expired=in.state.present && !plan->after.present;
    assert(gen::point_releases==unsigned(expired));
    if (expired) assert(!ld32(object+4) && !ld16(object+44) && ld32(slot)==0xffffffff);
    assert(gen::releases.size()==1+unsigned(expired));
    assert((gen::releases.back()==std::array<unsigned,2>{outer,2}));
    assert(gen::events.front()==gen::Event::outer_allocate && gen::events.back()==gen::Event::outer_free);
    assert(gen::state.blend==1 && gen::flushes>0);
    const bool effective_linear=linear || bool(in.flags&(1u<<14));
    assert(gen::state.linear==(in.flags&(1u<<14) ? false : linear));
    assert(gen::environments.size()==(plan->paint ? 4u : 2u));
    assert((gen::environments.front()&511)==outer/32);
    assert((gen::environments.back()&511)==scene_page);
    assert(gen::fans.size()==plan->fans.size());
    assert(gen::painted.size()==unsigned(bool(plan->paint)));
    if (plan->paint) {
        assert((gen::environments[1]&511)==inner/32 && (gen::environments[2]&511)==scene_page);
        assert(geometry::origin_2d(320,352).y16==2176*16);
        auto expected_actor=actor_before;
        expected_actor[12]=64; expected_actor[13]=1; expected_actor[14]=96; expected_actor[15]=1;
        assert(gen::painted.front()==expected_actor);
    }
    unsigned vertices=0;
    for (unsigned i=0;i<gen::fans.size();++i) {
        const auto &[packet,observed,_]=gen::fans[i]; const auto &fan=plan->fans[i];
        assert((observed.frame&511)==scene_page && observed.blend==unsigned(in.settings.blend));
        assert(observed.linear==effective_linear);
        assert((observed.test&0x3ffff)==0x30000 && ((observed.zbuf>>32)&1));
        assert(ld64(packet+16)==341 && ld64(packet+24)==tex0 && ld64(packet+56)==0x53);
        assert(ld32(packet+32)==(0x00808080u|(unsigned(plan->alpha)<<24)));
        assert((ld64(packet+48)&0x7fffu)==fan.vertices.size());
        for (unsigned j=0;j<fan.vertices.size();++j) {
            const auto &v=fan.vertices[j]; const auto uv=ld64(packet+64+16*j),xyz=ld64(packet+72+16*j);
            if (v.x16!=int(xyz&65535) || v.y16!=int((xyz>>16)&65535) || v.z!=int(xyz>>32)) {
                std::cerr<<"fan mismatch count="<<in.settings.count<<" alpha="<<in.state.alpha
                         <<" life="<<in.state.life<<" chunk="<<i<<" vertex="<<j<<" native="
                         <<v.x16<<','<<v.y16<<','<<v.z<<" source="<<(xyz&65535)<<','
                         <<((xyz>>16)&65535)<<','<<(xyz>>32)<<'\n'; std::abort();
            }
            assert(v.u16==int(uv&16383) && v.v16==int((uv>>16)&16383));
        }
        vertices+=fan.vertices.size();
    }
    if (!native) return vertices;
    assert(native->surfaces.size()==(plan->paint ? 3u : 2u));
    assert(native->surfaces[1].encoding==model::Surface::Encoding::rgb5a1);
    assert(std::get<model::Clear>(native->passes[0]).target==1);
    if (plan->paint) {
        assert(native->surfaces[2].encoding==model::Surface::Encoding::rgb5a1);
        assert(std::get<model::Clear>(native->passes[1]).target==2);
        const auto &paint=std::get<model::HseDraw>(native->passes[2]);
        assert(paint.target==2 && paint.pose.parts.size()==gen::hse_packets.size());
        assert(paint.material.blend==(in.actor.material.blend==3 ?
            model::Material::Blend::additive_replace_alpha : model::Material::Blend::source_over_replace_alpha));
        assert(paint.material.depth_compare==model::Material::DepthCompare::always);
        std::vector<geometry::Quad> quads(paint.pose.parts.size());
        assert(geometry::build(paint.pose,paint.transform,quads,at1::effect_trig::source));
        for (unsigned i=0;i<quads.size();++i) {
            const auto &[packet,observed,rotated]=gen::hse_packets[i];
            assert((observed.frame&511)==inner/32 && observed.blend==in.actor.material.blend);
            assert(observed.linear==effective_linear);
            for (unsigned j=0;j<4;++j) {
                const unsigned x=rotated ? j : j%2,y=rotated ? j : j/2;
                const auto &v=quads[i].vertices[j];
                assert(v.x16==int(ld32(packet+64+32*x)) && v.y16==int(ld32(packet+68+32*y)));
                assert(v.u16==ld32(packet+48+32*x) && v.v16==ld32(packet+52+32*y));
            }
        }
        assert(native->images.size()==1 && native->images[0].precision==model::Image::Precision::rgb5);
        assert(native->images[0].sampling==model::Image::Sampling::straight_coverage &&
               native->images[0].linear==effective_linear);
        for (unsigned i=0;i<plan->fans.size();++i) {
            const auto &draw=std::get<model::SurfaceMesh>(native->passes[3+i]);
            assert(draw.target==0 && draw.source==2 && draw.address==model::Image::Address::repeat);
            assert(draw.linear==effective_linear && draw.material.depth_compare==model::Material::DepthCompare::always);
            assert(draw.material.coverage==model::Material::Coverage::nonzero_color_or_alpha);
            const auto &mesh=*draw.geometry; const auto &fan=plan->fans[i];
            assert(mesh.vertices.size()==fan.vertices.size() && draw.count==(fan.vertices.size()-2)*3);
            for (unsigned j=0;j<mesh.vertices.size();++j) {
                const auto &v=mesh.vertices[j]; const auto &p=fan.vertices[j];
                assert(std::abs((v.clip[0]+1)*320+1728-p.x16/16.f)<0.0003f);
                assert(std::abs((1-v.clip[1])*224+1824-p.y16/16.f)<0.0003f);
                assert(v.uv[0]==p.u16/4096.f && v.uv[1]==p.v16/4096.f && v.clip[3]==1);
            }
            for (unsigned j=0;j<draw.count/3;++j)
                assert(mesh.indices[3*j]==0 && mesh.indices[3*j+1]==j+1 && mesh.indices[3*j+2]==j+2);
        }
    }
    const auto &outer_draw=std::get<model::SurfaceDraw>(native->passes.back());
    assert(outer_draw.target==0 && outer_draw.source==1 && outer_draw.sprites.size()==1);
    assert(gen::consumers.size()==1);
    const auto &original=gen::consumers.front(); const auto &sprite=outer_draw.sprites.front();
    assert(sprite.culled==original.culled && (original.state.frame&511)==scene_page);
    assert(original.state.blend==unsigned(plan->paint ? in.settings.blend : 1));
    assert(original.state.linear==effective_linear && outer_draw.linear==effective_linear);
    assert(original.state.test==0x50000 && outer_draw.address==model::Image::Address::repeat);
    for (unsigned i=0;i<2;++i) {
        const auto &v=sprite.vertices[i];
        assert(v.x16==int(original.diagonal[i].w[0]) && v.y16==int(original.diagonal[i].w[1]) &&
               v.z==int(original.diagonal[i].w[2]) && v.u16==int(original.uv[i][0]) && v.v16==int(original.uv[i][1]));
    }
    for (unsigned i=0;i<4;++i) assert(outer_draw.material.tint[i]==original.rgba[i]/128.f);
    assert(outer_draw.material.blend==(original.state.blend==3 ?
        model::Material::Blend::additive_replace_alpha : model::Material::Blend::source_over_replace_alpha));
    // The group owns both geometry and its resource reference after guest
    // storage changes. Deferred submission never reads freed external points.
    if (plan->paint) {
        const auto geometry=std::get<model::SurfaceMesh>(native->passes[3]).geometry;
        const auto before=geometry->vertices.front().clip;
        std::memset(g_ram+points,0xa5,in.state.points.size()*24);
        assert(geometry->vertices.front().clip==before);
        assert(std::get<model::Image::Indexed>(native->images[0].pixels).get()==resources.image.get());
    }
    return vertices;
}
#include "effect_external_continuation.inc"
#include "effect_external_pixels_cpu.inc"
#include "effect_external_binding.inc"
}

int main(int argc,char **argv) {
    assert(argc==3 || argc==4); std::ifstream file(argv[1],std::ios::binary);
    std::vector<unsigned char> elf{std::istreambuf_iterator<char>(file),{}};
    assert(elf.size()>=0x1000+9938616); std::copy_n(elf.begin()+0x1000,9938616,ps2::g_ram+0x100000);
    std::copy_n(ps2::g_ram+fixture::preset,48,original_preset.begin());
    assert(ps2::ld32(fixture::preset)==200 && ps2::ld32(fixture::preset+4)==128 &&
           ps2::ld32(fixture::preset+16)==3 && ps2::ld32(fixture::preset+20)==1);
    Resources resources;
    Matrix base{{{.75f,0,0,0},{0,.875f,0,0},{0,0,1,0},{2048,2048,0,1}}};
#ifdef AT1_EXTERNAL_VULKAN
    external_pixel_sources(base,argv[2],argc==4);return 0;
#endif
    unsigned cases=0,vertices=0;
    for (unsigned count:{1u,200u,360u,361u,720u})
    for (int alpha:{0,2,74,128,129,255}) for (int life:{0,1,30}) {
        auto in=input(count); in.state.alpha=alpha; in.state.life=life;
        vertices+=compare(std::move(in),resources,base); ++cases;
    }
    for (unsigned flips=0;flips<4;++flips) for (unsigned blend:{1u,3u})
    for (bool half:{false,true}) for (int rotation:{0,4095,327,-213}) {
        auto in=input(); in.actor.flags=32|2*flips; in.actor.material.blend=blend;
        in.actor.rotation=rotation; in.actor.sx=.625f; in.actor.sy=1.25f;
        in.actor.material.rgba[3]=72; if (half) in.flags|=1u<<9;
        resources.pose.parts[0].flags=8; resources.pose.parts[1].flags=511;
        vertices+=compare(std::move(in),resources,base); ++cases;
    }
    auto inactive=input(); inactive.state.present=false; inactive.state.points.clear();
    vertices+=compare(inactive,resources,base); ++cases;
    auto wrapped=input(); wrapped.state.life=std::numeric_limits<int>::min();
    wrapped.state.alpha=std::numeric_limits<int>::min();
    vertices+=compare(wrapped,resources,base); ++cases;
    // Perspective is evaluated by the same VU divide, without sprite's
    // coarse rejection. Zero Z keeps the outer sprite's constant depth valid.
    auto perspective=base; perspective[0][3]=1.f/8192; perspective[1][3]=-1.f/16384;
    perspective[2][2]=0;
    vertices+=compare(input(),resources,perspective); ++cases;
    for (bool linear:{false,true}) for (bool bracket:{false,true}) {
        auto filtered=input(); if (bracket) filtered.flags|=1u<<14;
        vertices+=compare(filtered,resources,base,true,linear); ++cases;
    }
    auto flat=input();flat.actor.flags=0;
    vertices+=compare(flat,resources,base);++cases;
    auto expired_add=input();expired_add.actor.material.blend=3;expired_add.state.life=0;
    vertices+=compare(expired_add,resources,base);++cases;
    external_continuation(resources,base,argv[2]);
    special_binding(resources,base);
    // Guard malformed or unowned inputs atomically before publishing a graph.
    auto valid=input(); install(valid,resources.pose);
    const auto decode=[&] { return recipe::read_external(bytes(effect,264),bytes(actor,160),bytes(preset,48),bytes(points,4800)); };
    assert(decode()); st32(object+4,actor+160); assert(!decode()); st32(object+4,actor);
    st32(object+28,2); assert(!decode()); st32(object+28,10);
    st16(object+44,0); assert(!decode()); st16(object+44,inner);
    st32(preset+20,0); assert(!decode()); st32(preset+20,1);
    st32(preset,4097); assert(!decode());
    std::cout<<"external mode36 retail: "<<cases<<" source calls, "<<vertices
             <<" matching fan UV/XYZ vertices; real HSE and outer consumer, scene restore, materials, expiry and releases\n";
}
