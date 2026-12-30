#include "ps2/vertex_channels.hpp"
#include "../../fixtures/retail_ee_image.hpp"
#include "../../fixtures/ee_ram_only.hpp"
#include "../../fixtures/unrelated_vu0.hpp"
#include "at1_ribbon_source.hpp"
#include "at1_screen_record_source.hpp"
#include "../../native_image_source_fixture.hpp"
#include <array>
#include <cstdio>
#include <string>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned object=0x1c00000,source=0x1c01000,context=0x1b00000;
constexpr unsigned display=0xade9c0,output=0x1800000,stack=0x1f00000,returned=0x12345678;
constexpr unsigned image_index=12,descriptor=0xadeae0+320*image_index,recipe=0x4387c8;
struct Call {unsigned pc;std::array<unsigned,8> args{};std::array<unsigned,40> cap{};bool operator==(const Call&)const=default;};
std::vector<Call> calls;
std::vector<screen_source::Draw> draws;
std::vector<screen_source::Draw> caps;
unsigned suspend_at{},random_state{},checks{},cases{},yield_count{};
bool native_mode{},accept=true,yield_all{};
bool execute_caps{},publishing_caps{};
std::uint64_t clock_cycles{},source_frame{};
void check(bool value,const char *why) {++checks;if(!value)throw std::runtime_error(why);}
bool publish(Cpu&,const screen_source::Draw &draw) {if(!accept)return false;(publishing_caps?caps:draws).push_back(draw);return true;}
void callee(Cpu&,unsigned,unsigned,unsigned);
}
namespace ps2 {
std::uint64_t now() {return clock_cycles;}
bool preempt(Cpu&) {if(yield_all){++yield_count;return true;}return false;}
void breakpoint(Cpu&,unsigned pc) {std::fprintf(stderr,"breakpoint %x\n",pc);throw std::runtime_error("ribbon source breakpoint");}
std::uint32_t cfc2(Cpu &c,std::uint32_t reg) {check(reg==22,"unexpected VU control register");return c.vu0.q;}
}
namespace {
#include "ribbon_oracle.inc"
void native(Cpu &c,unsigned pc,unsigned depth=0) {
    if(pc==0x2f2944)native_image_fixture::seed(descriptor);
    const auto vector_state=c.vu0;
    native_aot(c,pc,depth);
    check(vu0_fixture::unchanged(vector_state,c.vu0),"native ribbon modified unrelated VU0 state");
}
void callee(Cpu &c,unsigned unit,unsigned entry,unsigned depth) {
    if(unit==0x90 && entry==165) {
        check(!native_mode,"native ribbon retained VU identity execution");identity_helper(c,0x341f68,depth);return;
    }
    if(unit==0x7c) {
        const auto pc=entry==238?0x2f26dcu:entry==243?0x2f2784u:0u;
        check(pc!=0,"unexpected ribbon lifecycle helper");(native_mode?native_aot:raw)(c,pc,depth);return;
    }
    unsigned pc{};
    if(unit==3)switch(entry){case 225:pc=0x10e490;break;case 229:pc=0x10e6b8;break;
        case 227:pc=0x10e5ec;break;case 175:pc=0x10d954;break;case 92:pc=0x10cbd4;break;
        case 108:pc=0x10cd80;break;case 86:pc=0x10cb58;break;case 209:pc=0x10e194;break;}
    else if(unit==0xb5 && entry==181)pc=0x3d5f00;
    else if(unit==0x20 && entry==207)pc=0x182c10;
    else if(unit==0x0e && entry==19)pc=0x138374;
    else if(unit==0x0e && entry==18)pc=0x138348;
    else if(unit==4 && entry==131)pc=0x111b00;
    else if(unit==1 && entry==259) {
        check(!native_mode,"native ribbon retained source drain");c.pc=c.r[31].w[0];return;
    }
    check(pc!=0,"unexpected source ribbon callback");
    Call call;call.pc=pc;
    unsigned nargs=pc==0x10e490?8:pc==0x10e6b8?4:pc==0x10e5ec?3:
        pc==0x3d5f00?0:pc==0x182c10 || pc==0x10d954 || pc==0x10cbd4 || pc==0x10cd80 || pc==0x111b00 || pc==0x10e194?2:1;
    for(unsigned i=0;i<nargs;++i)call.args[i]=c.r[4+i].w[0];
    if(pc==0x111b00) {
        for(unsigned i=0;i<40;++i)call.cap[i]=ld32(c.r[5].w[0]+4*i);
        call.args[1]=0; // the enlarged native stack preserves the same record values
    }
    calls.push_back(call);
    if(pc==0x111b00 && execute_caps) {
        const auto cursor=ld32(display),count=ld32(display+48);constexpr unsigned cap_output=output+0x10000;
        if(!native_mode)st32(display,cap_output);
        publishing_caps=true;(native_mode?native_cap:raw_cap)(c,0x111b00,depth);publishing_caps=false;
        if(!native_mode) {
            screen_source::Draw draw;const auto primitive=unsigned(ld64(cap_output)>>47)&2047u;
            draw.count=4;draw.topology=scene_source::WorldTopology(primitive&7u);draw.smooth=primitive&8u;
            draw.textured=primitive&16u;draw.fog=primitive&32u;draw.blend=primitive&64u;
            draw.antialias=primitive&128u;draw.fixed_uv=primitive&256u;draw.context=primitive>>9&1u;
            draw.texture.tex0=ld64(cap_output+32)&scene_source::material_texture_fields;
            for(unsigned i=0;i<4;++i) {
                auto &v=draw.vertices[i];const auto at=cap_output+64+32*i;
                v.rgba=mesh::read_rgba8(cap_output+16,ld32);v.u=ld32(at-16)&16383u;v.v=ld32(at-12)&16383u;
                v.x=ld32(at)&65535u;v.y=ld32(at+4)&65535u;v.z=ld32(at+8);
            }
            caps.push_back(draw);st32(display,cursor);st32(display+48,count);
        }
        return;
    }
    if(pc==0x3d5f00){random_state=random_state*1664525u+1013904223u;set32(c.r[2],random_state&0x7fffffffu);}
    if(pc==0x138374)st64(object+1968,ld64(object+1968)^0x80u);
    if(pc==0x10e194)st32(0xc26534,c.r[5].w[0]);
    if(native_mode)native_image_fixture::complete(pc,descriptor);
    else if(pc==0x10cbd4)st32(descriptor,0x2000);
    else if(pc==0x10cd80)st32(descriptor+4,0x2800);
    if(pc==0x10cd80)st16(descriptor+306,ld16(descriptor+304));
    c.pc=suspend_at==calls.size()?pc:c.r[31].w[0];
}
void putf(unsigned at,float value){st32(at,std::bit_cast<unsigned>(value));}
void identity(unsigned at) {for(unsigned i=0;i<16;++i)putf(at+4*i,i%5==0?1.f:0.f);}
Cpu seed(unsigned variation,bool native_execution,unsigned resource=0,bool alternate_vu0=false) {
    ++scene_source::visual_epoch;clock_cycles=kEeClock/60;source_frame=1;
    at1::hud_source::frame_provider.store(+[]()->std::uint64_t{return source_frame;});
    calls.clear();draws.clear();caps.clear();execute_caps=publishing_caps=false;accept=true;suspend_at=0;random_state=0x12345678;yield_all=false;
    native_mode=native_execution;
    std::memset(PS2_RAM+object,0,8192);std::memset(PS2_RAM+context,0,2048);
    std::memset(PS2_RAM+output,0xa5,0x20000);std::memset(PS2_RAM+stack-4096,0x6a,4096);
    std::memset(PS2_SPR,0xb7,kScratchpadSize);
    st32(context,display);identity(context+16);identity(context+80);identity(context+144);
    putf(context+144+48,2000.f);putf(context+144+52,1800.f);
    putf(context+144+56,variation&1?float(0x1000000+300):300.f);
    putf(context+144,variation&2?-1.25f:.75f);putf(context+144+20,variation&4?-.5f:1.5f);
    st32(display,output);st32(display+4,output);st32(display+48,variation%2?500:0);
    st32(object,source);st16(source,3000);st32(object+2080,variation+7);
    for(unsigned i=0;i<4;++i)st32(source+16+4*i,(53+variation*13+i*67)&511);
    st8(source+32,0);st8(source+33,variation%5==0?0:255);st8(source+34,variation%3);
    const unsigned counts[]{0,1,2,3,7,31,59,127,255};
    st8(source+35,1+variation%9);st8(source+36,variation%7==0?0:1+variation%3);
    st8(source+37,counts[variation%9]);st8(source+38,variation%3);
    st8(source+39,1+variation%8);st8(source+40,variation%4?0:3);
    st8(source+41,variation%3);st8(source+42,variation%2?2:0);st8(source+43,0);
    st16(object+32,variation%3==0?0:variation%3==1?59:27);st8(object+34,1);
    for(unsigned i=0;i<60;++i) {
        putf(object+48+16*i,float(int(i)-30)*.75f);putf(object+52+16*i,float((i*i+17)%71)-35.f);
        putf(object+56+16*i,float(i%7));putf(object+60+16*i,1.f);
        putf(object+1008+16*i,float(i%3)-1.f);putf(object+1012+16*i,float(i%5)-2.f);
        putf(object+1016+16*i,0.f);putf(object+1020+16*i,1.f);
    }
    putf(object+1984,11.f);putf(object+1988,23.f);putf(object+1992,2.f);putf(object+1996,1.f);
    putf(object+16,-.25f);putf(object+20,.125f);putf(object+24,.75f);putf(object+28,.875f);
    st16(recipe,image_index);st16(recipe+2,0);st16(recipe+4,0);st16(recipe+6,64);st16(recipe+8,64);st16(recipe+12,64);
    for(unsigned base:{0x438830u,0x438844u}) {
        st16(base,image_index);st16(base+2,0);st16(base+4,0);st16(base+6,64);st16(base+8,64);
        st16(base+10,32);st16(base+16,16);st16(base+18,16);
    }
    st32(descriptor,resource&1?0xffffffffu:0x2000);st32(descriptor+4,resource&2?0xffffffffu:0x2800);
    st16(descriptor+16,resource&4?4:0);st16(descriptor+26,7);
    st64(descriptor+32,0x2000u|(2ull<<14)|((resource&4?0x13ull:0ull)<<20)|(6ull<<26)|(6ull<<30)|(1ull<<34));
    st16(descriptor+304,3);st16(descriptor+306,resource&8?2:3);
    Cpu c{};for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234000000000000ull+i;c.r[i].d[1]=0x5678000000000000ull+i;}
    if(native_execution)c.vu0=vu0_fixture::unrelated(alternate_vu0);
    else c.vu0.vf[0].w[3]=std::bit_cast<unsigned>(1.f);
    c.r[4].d[0]=context;c.r[5].d[0]=object;c.r[29].d[0]=stack;c.r[31].d[0]=returned;c.budget=100000000;
    screen_source::submit.store(publish);
    return c;
}
std::vector<screen_source::Draw> emitted() {
    std::vector<screen_source::Draw> result;
    for(unsigned at=output;at<ld32(display);) {
        const auto count=unsigned(ld64(at+32)&32767);
        check(count>=2 && !(count&1),"retail ribbon vertex count");
        check(((ld64(at)>>47)&2047)==0x7c && ld64(at+40)==0x412,"retail ribbon primitive policy");
        for(unsigned pair=1;pair<count/2;++pair) {
            screen_source::Draw draw;draw.count=4;draw.topology=scene_source::WorldTopology::strip;
            draw.smooth=draw.textured=draw.fog=draw.blend=true;draw.fixed_uv=false;
            draw.texture.tex0=ld64(at+16)&scene_source::material_texture_fields;
            for(unsigned i=0;i<4;++i) {
                const auto p=at+48+(2*(pair-1)+i)*48;auto &v=draw.vertices[i];
                v.s=std::bit_cast<float>(ld32(p));v.t=std::bit_cast<float>(ld32(p+4));v.q=std::bit_cast<float>(ld32(p+8));
                v.rgba=mesh::read_rgba8(p+16,ld32);v.x=ld32(p+32)&65535;v.y=ld32(p+36)&65535;
                v.z=ld32(p+40)&0xffffff;v.fog=(ld32(p+44)>>4)&255;
            }
            result.push_back(draw);
        }
        at+=48+48*count;
    }
    return result;
}
void same(const std::vector<screen_source::Draw> &expected,bool captured=false) {
    check(expected.size()==draws.size(),"ribbon segment count changed");
    for(unsigned d=0;d<draws.size();++d) {
        const auto &a=expected[d],&b=draws[d];
        check(a.count==b.count && a.topology==b.topology && !b.context,"ribbon topology changed");
        check(a.texture.tex0==b.texture.tex0,"ribbon texture sampling changed");
        if(!captured)check(b.texture.image.object==descriptor,"ribbon image ownership changed");
        check(b.smooth && b.textured && b.fog && b.blend && !b.fixed_uv && !b.antialias,"ribbon artistic policy changed");
        for(unsigned i=0;i<4;++i) {
            const auto &v=a.vertices[i],&w=b.vertices[i];
            check(v.x==w.x && v.y==w.y && v.z==w.z && v.rgba==w.rgba && v.fog==w.fog,"ribbon projected vertex changed");
            check(std::bit_cast<unsigned>(v.s)==std::bit_cast<unsigned>(w.s) &&
                  std::bit_cast<unsigned>(v.t)==std::bit_cast<unsigned>(w.t) &&
                  std::bit_cast<unsigned>(v.q)==std::bit_cast<unsigned>(w.q),"ribbon STQ changed");
        }
    }
}
void unchanged_output(unsigned variation) {
    check(ld32(display)==output && ld32(display+48)==(variation%2?500u:0u),"native ribbon retained output cursor state");
    for(unsigned i=0;i<0x20000;++i)check(PS2_RAM[output+i]==0xa5,"native ribbon touched old packet storage");
    for(unsigned i=0;i<kScratchpadSize;++i)check(PS2_SPR[i]==0xb7,"native ribbon touched scratchpad");
}
void compare(unsigned variation,unsigned resource=0) {
    ++cases;auto a=seed(variation,false,resource);raw(a,0x2f2944);
    const auto expected=emitted();const auto expected_calls=native_image_fixture::source_calls(calls);
    std::array<unsigned char,2084> saved_object;std::memcpy(saved_object.data(),PS2_RAM+object,saved_object.size());
    const auto expected_random=random_state;
    // The same retail endpoints must survive unrelated guest VU state.
    for(const bool alternate:{false,true}) {
        auto b=seed(variation,true,resource,alternate);native(b,0x2f2944);
        check(a.pc==returned && b.pc==returned && a.r[29].d[0]==b.r[29].d[0],"ribbon return ABI changed");
        for(unsigned i=16;i<24;++i)check(a.r[i].d[0]==b.r[i].d[0],"ribbon callee-saved register changed");
        check(a.r[30].d[0]==b.r[30].d[0] && a.r[31].d[0]==b.r[31].d[0],"ribbon saved return registers changed");
        check(a.fcr31==b.fcr31 && std::memcmp(a.f,b.f,sizeof a.f)==0,"ribbon FPU side effects changed");
        check(expected_random==random_state && expected_calls==calls,"ribbon CPU callbacks changed");
        check(std::memcmp(saved_object.data(),PS2_RAM+object,saved_object.size())==0,"ribbon animation state changed");
        same(expected);unchanged_output(variation);
    }
}
void geometry_case(){for(unsigned i=0;i<54;++i)compare(i);}
void lifetime_case() {
    for(unsigned pc:{0x2f2754u,0x2f2784u}) {
        auto a=seed(13,false);set32(a.r[4],object);raw(a,pc);
        std::array<unsigned char,2084> expected;std::memcpy(expected.data(),PS2_RAM+object,expected.size());
        const auto expected_calls=calls;
        auto b=seed(13,true);set32(b.r[4],object);
        const auto old_lifetime=screen_source::effect_lifetime::current(ribbon_source::owner(object));
        native(b,pc);
        check(b.pc==returned && b.budget==a.budget && b.r[29].w[0]==stack,"ribbon lifecycle timing/ABI changed");
        check(calls==expected_calls && !std::memcmp(expected.data(),PS2_RAM+object,expected.size()),"ribbon lifecycle changed game state");
        check(a.fcr31==b.fcr31 && !std::memcmp(a.f,b.f,sizeof a.f),"ribbon lifecycle changed FPU state");
        const auto &objects=screen_source::effect_lifetime::registry().objects;
        if(pc==0x2f2754)check(!objects.contains(ribbon_source::owner(object)),"ribbon reset retained its old lifetime");
        else check(objects.at(ribbon_source::owner(object))!=old_lifetime,"ribbon rebind reused its previous lifetime");
    }
}
void temporal_case() {
    auto c=seed(13,true);ribbon_source::born(object);native(c,0x2f2944);
    check(!draws.empty() && draws[0].effect_geometry,"ribbon did not retain source geometry");
    const auto first=draws;const auto first_time=draws[0].effect_geometry->time.time_ns;
    const auto advance=[&] {
        draws.clear();calls.clear();clock_cycles+=kEeClock/60;++source_frame;
        for(unsigned i=0;i<60;++i)putf(object+48+16*i,std::bit_cast<float>(ld32(object+48+16*i))+32.f);
        putf(object+1984,std::bit_cast<float>(ld32(object+1984))+32.f);
        set32(c.r[4],context);set32(c.r[5],object);set32(c.r[29],stack);set32(c.r[31],returned);
        c.budget=100000000;native(c,0x2f2944);
    };
    advance();check(draws.size()==first.size(),"ribbon continuity fixture changed topology");
    const auto second_time=draws[0].effect_geometry->time.time_ns;
    const auto before=c;const auto random_before=random_state;const auto calls_before=calls;
    std::array<unsigned char,2084> animation;std::memcpy(animation.data(),PS2_RAM+object,animation.size());
    bool moved{};
    for(unsigned d=0;d<draws.size();++d) {
        const auto &a=first[d],&b=draws[d];check(b.effect_geometry && b.effect_geometry->camera,"ribbon lost explicit camera binding");
        const auto start=screen_source::sample_effect(*a.effect_geometry,first_time);
        const auto end=screen_source::sample_effect(*a.effect_geometry,second_time);
        const auto middle=screen_source::sample_effect(*a.effect_geometry,(first_time+second_time)/2);
        check(start.vertices==a.vertices && end.vertices==b.vertices,"ribbon sampler changed authored endpoints");
        for(unsigned i=0;i<4;++i) {
            const auto ideal=(double(a.vertices[i].x)+b.vertices[i].x)*.5;
            check(std::abs(double(middle.vertices[i].x)-ideal)<=2,"ribbon did not sample source motion between ticks");
            moved|=middle.vertices[i].x!=a.vertices[i].x && middle.vertices[i].x!=b.vertices[i].x;
        }
    }
    check(moved && !std::memcmp(animation.data(),PS2_RAM+object,animation.size()) &&
          !std::memcmp(&before,&c,sizeof c) && random_state==random_before && calls==calls_before,
          "ribbon presentation changed game simulation");
    const auto second_endpoint=draws[0].vertices;
    ribbon_source::born(object);advance();
    const auto &fresh=*draws[0].effect_geometry;
    check(screen_source::sample_effect(fresh,second_time+1).vertices==draws[0].vertices,"reused ribbon blended into prior lifetime");
    check(screen_source::sample_effect(*first[0].effect_geometry,second_time).vertices==second_endpoint,
          "retired ribbon lost its immutable publication");
}
void caps_case() {
    auto c=seed(15,false);execute_caps=true;raw(c,0x2f2944);
    const auto expected=caps;const auto expected_calls=native_image_fixture::source_calls(calls);
    check(expected.size()==2,"retail ribbon cap fixture did not create both endpoints");
    c=seed(15,true);execute_caps=true;ribbon_source::born(object);native(c,0x2f2944);
    check(caps.size()==2 && calls==expected_calls,"native cap changed resource callback order");
    for(unsigned i=0;i<2;++i) {
        const auto &a=expected[i],&b=caps[i];
        check(a.vertices==b.vertices && a.topology==b.topology && a.texture.tex0==b.texture.tex0 &&
              a.fixed_uv==b.fixed_uv && a.smooth==b.smooth && a.fog==b.fog && a.blend==b.blend,
              "native cap changed the real record writer's output");
        check(b.effect_geometry && b.effect_geometry->camera,"cap record lost its authored ribbon geometry");
    }
    const auto first=caps;const auto t0=first[0].effect_geometry->time.time_ns;
    const auto advance=[&] {
        caps.clear();draws.clear();calls.clear();clock_cycles+=kEeClock/60;++source_frame;
        for(unsigned i=0;i<60;++i)putf(object+48+16*i,std::bit_cast<float>(ld32(object+48+16*i))+32.f);
        putf(object+1984,std::bit_cast<float>(ld32(object+1984))+32.f);
        set32(c.r[4],context);set32(c.r[5],object);set32(c.r[29],stack);set32(c.r[31],returned);c.budget=100000000;
        native(c,0x2f2944);check(caps.size()==2,"cap continuity fixture changed topology");
    };
    advance();const auto second=caps;const auto t1=second[0].effect_geometry->time.time_ns;
    bool moved{};
    for(unsigned i=0;i<2;++i) {
        const auto start=screen_source::sample_effect(*first[i].effect_geometry,t0);
        const auto end=screen_source::sample_effect(*first[i].effect_geometry,t1);
        const auto middle=screen_source::sample_effect(*first[i].effect_geometry,(t0+t1)/2);
        check(start.vertices==first[i].vertices && end.vertices==second[i].vertices,"cap sampling changed authored endpoints");
        for(unsigned j=0;j<4;++j) {
            check(std::abs(double(middle.vertices[j].x)-(double(first[i].vertices[j].x)+second[i].vertices[j].x)*.5)<=2,
                  "ribbon cap remained pinned to source ticks");
            moved|=middle.vertices[j].x!=first[i].vertices[j].x && middle.vertices[j].x!=second[i].vertices[j].x;
        }
    }
    check(moved,"ribbon cap did not sample intermediate motion");ribbon_source::born(object);advance();
    for(unsigned i=0;i<2;++i) {
        check(screen_source::sample_effect(*caps[i].effect_geometry,t1+1).vertices==caps[i].vertices,"rebound ribbon cap blended into its previous lifetime");
        check(screen_source::sample_effect(*first[i].effect_geometry,t1).vertices==second[i].vertices,"retired cap lost immutable source geometry");
    }
    unchanged_output(15);
}
void camera_cache_case() {
    auto c=seed(13,true);native(c,0x2f2944);
    const auto frame=stack-ribbon_source::frame_bytes;
    check(ld64(frame+664)==0x6a6a6a6a6a6a6a6aull,"host camera identity escaped into the guest stack");
    // Populate a restored binding, then execute a new invocation at the same
    // stack address with a different camera.
    source_memory_revision::replace_ram(PS2_RAM);
    check(ribbon_source::camera_binding(frame).binding.has_value(),"restored ribbon camera was not bound");
    const auto before=ribbon_source::camera_binding(frame).binding->source.projection;
    putf(context+144+48,std::bit_cast<float>(ld32(context+144+48))+256.f);
    draws.clear();calls.clear();clock_cycles+=kEeClock/60;++source_frame;
    set32(c.r[4],context);set32(c.r[5],object);set32(c.r[29],stack);set32(c.r[31],returned);native(c,0x2f2944);
    const auto expected=std::bit_cast<scene_source::Matrix>(strip_math::matrix(context+144));
    check(!draws.empty() && draws[0].effect_geometry && draws[0].effect_geometry->source_camera.projection==expected && before!=expected,
          "new ribbon invocation reused the previous camera");

    // Interleaved frames have distinct source contexts.
    constexpr unsigned other_context=context+4096;
    const auto other_frame=frame-4096;
    copy_to_ram(other_frame,ram_access_range(frame,ribbon_source::frame_bytes),ribbon_source::frame_bytes);
    copy_to_ram(other_context,ram_access_range(context,1160),1160);
    st32(other_frame+544,other_context);putf(other_context+144+48,2700.f);
    strip_math::store(other_frame+ribbon_source::projector_at,vu_math::multiply(vu_math::multiply(
        strip_math::matrix(other_context+144),strip_math::matrix(other_context+80)),strip_math::matrix(other_context+16)));
    const auto &other=ribbon_source::camera_binding(other_frame);
    check(other.binding && other.binding->source.identity==(std::uint64_t(other_context)<<32),
          "distinct ribbon frames shared a camera binding");
    const auto &original=ribbon_source::camera_binding(frame);
    check(original.binding && original.binding->source.identity==(std::uint64_t(context)<<32),
          "interleaved ribbon frame lost its camera binding");
    copy_to_ram(frame,ram_access_range(other_frame,ribbon_source::frame_bytes),ribbon_source::frame_bytes);
    source_memory_revision::replace_ram(PS2_RAM);
    const auto &restored=ribbon_source::camera_binding(frame);
    check(restored.binding && restored.binding->source.identity==(std::uint64_t(other_context)<<32),
          "restored ribbon frame reused a camera from the replaced RAM image");
}
void resources_case(){
    for(unsigned i=0;i<16;++i)compare(13,i);
    for(unsigned alias:{2u,3u,4u}) {
    const unsigned capture=at1_texture_manager::descriptors+alias*320;
    auto c=seed(13,false);st16(recipe,alias);std::memcpy(PS2_RAM+capture,PS2_RAM+descriptor,320);
    raw(c,0x2f2944);const auto expected=emitted();const auto old_calls=calls;
    c=seed(13,true);st16(recipe,alias);
    const auto surface=native_image_fixture::surface(alias,object,64,64);native(c,0x2f2944);same(expected,true);
    check(!draws.empty(),"captured ribbon produced no geometry");
    std::vector<Call> expected_calls;
    for(const auto &call:old_calls)if(call.pc!=0x10d954 && call.pc!=0x10cbd4 && call.pc!=0x10cd80)expected_calls.push_back(call);
    check(calls==expected_calls,"captured ribbon retained residency/upload callbacks");
    for(const auto &draw:draws)check(draw.texture.surface==surface.id && draw.surface_lease && !draw.texture.image,
                                  "captured ribbon lost explicit surface ownership");
    native_image_fixture::retire_surface(object);unchanged_output(13);
    }
}
void round_trip(Cpu &c) {
    auto saved=c;std::vector<unsigned char> ram(PS2_RAM,PS2_RAM+kRamSize);
    std::memset(PS2_RAM,0,kRamSize);c={};std::memcpy(PS2_RAM,ram.data(),ram.size());c=saved;
    source_memory_revision::replace_ram(PS2_RAM);
}
void suspend_case() {
    constexpr unsigned variation=12;
    auto a=seed(variation,true,13);native(a,0x2f2944);
    const auto expected=draws;const auto expected_calls=native_image_fixture::source_calls(calls);const auto expected_random=random_state;
    for(unsigned n=1;n<=expected_calls.size();++n) {
        auto b=seed(variation,true,13);suspend_at=n;native(b,0x2f2944);
        check(b.pc!=returned && calls.size()==n,"ribbon callback did not suspend");round_trip(b);
        suspend_at=0;native(b,b.r[31].w[0]);
        check(b.pc==returned && calls==expected_calls && random_state==expected_random,"ribbon resource/RNG resume changed");
        same(expected);unchanged_output(variation);++cases;
    }
    auto b=seed(variation,true,13);yield_all=true;b.budget=-1;native(b,0x2f2944);
    while(b.pc!=returned) {
        check(b.pc&kUnwind,"ribbon loop yielded at an unexpected boundary");
        check(yield_count<300,"ribbon resume loop failed to progress");
        round_trip(b);native(b,b.pc&~kUnwind);
    }
    check(yield_count>3 && calls==expected_calls && random_state==expected_random,"ribbon loop checkpoint lost CPU state");
    same(expected);unchanged_output(variation);++cases;
}
template<class F> void rejects(F call) {bool rejected{};try{call();}catch(const std::runtime_error&){rejected=true;}check(rejected,"ribbon accepted invalid input");}
void guards_case() {
    auto c=seed(13,true);accept=false;rejects([&]{native(c,0x2f2944);});
    c=seed(13,true);st8(0x2f2944,ld8(0x2f2944)^1);rejects([&]{native(c,0x2f2944);});
    st8(0x2f2944,ld8(0x2f2944)^1);c=seed(13,true);native(c,0x2f2944);
    for(auto pc:{0x2f2efcu,0x2f2f04u,0x2f2e78u})rejects([&]{native(c,pc);});
    for(auto sp:{0u,816u,kRamSize+16,stack+4}){c=seed(13,true);c.r[29].w[0]=sp;rejects([&]{native(c,0x2f2944);});}
    c=seed(13,true);st16(recipe,0xffff);rejects([&]{native(c,0x2f2944);});
    // The genuine source's null and expired animation paths remain silent.
    for(bool expired:{false,true}) {
        c=seed(13,true);if(expired)st32(object+2080,3000);else st32(object,0);
        native(c,0x2f2944);check(c.pc==returned && draws.empty() && calls.empty(),"ribbon empty/expired source changed");
    }
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"requires retail ELF and case");ee_fixture::load_retail_payload(argv[1], PS2_RAM);
        source_memory_revision::replace_ram(PS2_RAM);const std::string test=argv[2];
        if(test=="geometry")geometry_case();else if(test=="caps")caps_case();else if(test=="camera-cache")camera_cache_case();else if(test=="lifetime")lifetime_case();else if(test=="temporal")temporal_case();else if(test=="resources")resources_case();
        else if(test=="suspend")suspend_case();else if(test=="guards")guards_case();else throw std::runtime_error("unknown case");
        std::printf("PASS %s: %u scenarios, %u checks, %u loop checkpoints\n",test.c_str(),cases,checks,yield_count);return 0;
    }catch(const std::exception &error){std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}
}
