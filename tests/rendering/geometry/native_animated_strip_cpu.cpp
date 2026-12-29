#include "../../fixtures/ram_probe.hpp"
#include "../../fixtures/retail_ee_image.hpp"
#include "../../fixtures/ee_ram_only.hpp"
#include "../../fixtures/unrelated_vu0.hpp"
#include "at1_animated_strip_source.hpp"
#include "../../native_image_source_fixture.hpp"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned state=0x1600000,pointers=0x1620000,objects=0x1640000,instance=0x1680000,
    settings=0x1690000,texture_record=0x16a0000,order=0x16b0000,env=0x16c0000,
    output=0x1800000,stack=0x1f00000,returned=0x12345678,paused=0xffff0000;
constexpr unsigned descriptor=at1_texture_manager::descriptors+12*320,object_bytes=384;
struct Call {unsigned pc,a,b,n;bool operator==(const Call&)const=default;};
std::vector<Call> calls;
std::vector<screen_source::Draw> draws,retail_draws;
bool native_mode{},accept=true,yield_all{};unsigned pause_at{},yield_count{},flushes{},active_count{};
unsigned active_variation{},active_kind{};
std::uint64_t clock_cycles{},source_frame{};
void check(bool value,const char *why) {if(!value)throw std::runtime_error(why);}
bool publish(Cpu&,const screen_source::Draw &draw) {if(!accept)return false;draws.push_back(draw);return true;}
void callee(Cpu&,unsigned,unsigned,unsigned);
void parse_direct();
}
namespace ps2 {
std::uint64_t now() {return clock_cycles;}
bool preempt(Cpu&) {if(yield_all){++yield_count;return true;}return false;}
void breakpoint(Cpu&,unsigned pc) {std::fprintf(stderr,"breakpoint %x\n",pc);throw std::runtime_error("strip source breakpoint");}
}
#include "../../fixtures/ee_cop2.hpp"
namespace {
#include "animated_strip_oracle.inc"
void callee(Cpu &c,unsigned unit,unsigned entry,unsigned depth) {
    if(unit==0x1a) {
        unsigned pc{};switch(entry){case 110:pc=0x168e94;break;case 137:pc=0x169470;break;
            case 184:pc=0x16b9f4;break;case 185:pc=0x16badc;break;case 186:pc=0x16bc38;break;}
        check(pc!=0,"unexpected animated lifecycle helper");(native_mode?native:raw)(c,pc,depth);return;
    }
    if(unit==0xb) {
        unsigned pc{};switch(entry){case 41:pc=0x12cb38;break;case 135:pc=0x12dfec;break;
            case 140:pc=0x12e070;break;case 205:pc=0x12ec9c;break;}
        check(pc!=0,"unexpected source math helper");
        check(!native_mode || (pc!=0x12cb38 && pc!=0x12dfec),"native strip re-entered VU matrix helper");
        helpers(c,pc,depth);return;
    }
    if(unit==0x90) {
        unsigned pc{};switch(entry){case 165:pc=0x341f68;break;case 166:pc=0x341f90;break;case 167:pc=0x342008;break;
            case 170:pc=0x3420b0;break;case 173:pc=0x342158;break;}
        check(pc!=0,"unexpected rotation helper");
        check(!native_mode,"native strip re-entered VU rotation helper");rotations(c,pc,depth);return;
    }
    if(unit==1 && entry==259) {
        check(!native_mode,"native strip retained a drain");parse_direct();++flushes;
        st32(env,output);st32(env+48,0);set32(c.r[2],0);c.pc=c.r[31].w[0];return;
    }
    check(unit==3,"unexpected strip callback unit");unsigned pc{};
    switch(entry){case 86:pc=0x10cb58;break;case 249:pc=0x10ecdc;break;case 175:pc=0x10d954;break;case 92:pc=0x10cbd4;break;case 108:pc=0x10cd80;break;}
    check(pc!=0,"unexpected strip resource callback");
    calls.push_back({pc,c.r[4].w[0],pc==0x10cb58?0:c.r[5].w[0],pc==0x10ecdc?c.r[6].w[0]:0});
    if(native_mode)native_image_fixture::complete(pc,descriptor);
    if(pc==0x10ecdc){st32(0xc2654c,c.r[5].w[0]);st32(0xc26550,c.r[6].w[0]);}
    if(pc==0x10cd80)st16(descriptor+306,ld16(descriptor+304));
    c.pc=pause_at==calls.size()?paused:c.r[31].w[0];
}
void putf(unsigned at,float value) {st32(at,std::bit_cast<unsigned>(value));}
void identity(unsigned at) {for(unsigned i=0;i<16;++i)putf(at+4*i,i%5==0?1.f:0.f);}
Cpu seed(unsigned count,unsigned variation,unsigned retained_mode,bool native_execution,unsigned resource=0,bool alternate_vu0=false) {
    ++scene_source::visual_epoch;clock_cycles=kEeClock/60;source_frame=1;
    at1::hud_source::frame_provider.store(+[]()->std::uint64_t{return source_frame;});
    native_mode=native_execution;calls.clear();draws.clear();retail_draws.clear();
    accept=true;pause_at=yield_count=flushes=0;yield_all=false;active_count=count;active_variation=variation;active_kind=retained_mode;
    std::memset(PS2_RAM+state,0,0x10000);std::memset(PS2_RAM+objects,0,384*96);
    std::memset(PS2_RAM+instance,0,512);std::memset(PS2_RAM+settings,0,512);
    std::memset(PS2_RAM+env,0,128);std::memset(PS2_RAM+output,0xa5,0x20000);
    std::memset(PS2_RAM+stack-8192,0x6a,8192);
    st32(env,output);st32(env+4,output);st32(env+48,0);
    st32(0xc2654c,~0u);st32(0xc26550,0);
    for(unsigned i=0;i<=900;++i)putf(state+57372+4*i,float(std::sin(double(i)*3.141592653589793/1800)));
    // The final trigonometric sample overlaps the owner pointer; install ownership after the table.
    st32(state+60972,pointers);st32(state+60976,count);st32(state+60980,instance);st32(state+60984,~0u);
    st32(instance,settings);putf(instance+112,1);putf(instance+116,1);putf(instance+120,1);putf(instance+204,93);
    st32(settings+376,variation&1?3:0);st32(settings+388,variation&4?1:0);
    st32(settings+428,variation&2?1:0);st32(settings+436,5);st32(settings+440,variation&8?1:0);
    st16(texture_record,12);
    for(unsigned i=0;i<4096;++i)st32(order+8*i,retained_mode==2?order+8*i+8:0);
    identity(0xc26870);identity(0xc268b0);identity(0xc26930);
    putf(0xc26870+48,1700);putf(0xc26870+52,1800);putf(0xc26870+56,30);putf(0xc26870+60,4);
    for(unsigned i=0;i<count;++i) {
        const auto at=objects+object_bytes*i;st32(pointers+4*i,at);
        st32(at+16,i+1<count?at+object_bytes:0);st32(at+20,variation&32?i+1<count:1);
        st16(at+24,variation&4?std::min(6u,(count-i)*2):std::min(count*2,65535u));st8(at+28,5);st8(at+29,retained_mode);
        putf(at+128,variation&16?float(i%3)*20000:float(i)*7);putf(at+132,float(i)*3);putf(at+136,float(i)*2);
        putf(at+140,1);if(variation&64){putf(at+144,.1f);putf(at+148,.2f);putf(at+152,.3f);}
        putf(at+160,20.f+i);putf(at+164,30.f+i);putf(at+168,40.f+i);
        for(unsigned j=0;j<4;++j)putf(at+192+j*4,float(31+i*3+j*17)+.25f);
        for(unsigned side=0;side<2;++side){putf(at+208+side*16,float(i)*.07f);putf(at+212+side*16,.25f+side*.5f);putf(at+216+side*16,.5f+float(i%3));}
        identity(at+256);st16(at+330,variation&128?50:0);st16(at+332,(i*137+variation*41)%3600);
        st16(at+334,variation&128?100:0);st32(at+336,texture_record);putf(at+340,.125f);putf(at+348,.0625f);
    }
    st32(descriptor,resource&1?~0u:0x2000u);st32(descriptor+4,resource&2?~0u:0x2800u);st16(descriptor+26,29);
    st16(descriptor+16,resource&4?2:0);st16(descriptor+304,3);st16(descriptor+306,resource&2?1:3);
    st64(descriptor+32,0x2000u|(2ull<<14)|((resource&4?19ull:0ull)<<20)|(5ull<<26)|(5ull<<30)|(1ull<<34));
    screen_source::submit.store(publish);
    Cpu c{};for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234000000000000ull+i;c.r[i].d[1]=0x5678000000000000ull+i;}
    set32(c.r[4],env);set32(c.r[5],order);set32(c.r[6],state);set32(c.r[29],stack);set32(c.r[31],returned);
    if(native_execution)c.vu0=vu0_fixture::unrelated(alternate_vu0);
    else c.vu0.vf[0].w[3]=0x3f800000u;
    c.budget=10000000;
    return c;
}
void invoke(Cpu &c,unsigned pc) {
    pc&=~kUnwind;
    if(native_mode && (pc==0x169470 || pc==0x16bd04))native_image_fixture::seed(descriptor);
    if(pc>=0x168de8 && pc<0x16bf54) {
        if(native_mode) {
            const auto vector_state=c.vu0;
            native(c,pc,0);
            check(vu0_fixture::unchanged(vector_state,c.vu0),"native animated strip modified unrelated VU0 state");
        } else raw(c,pc,0);
    }
    else if(pc>=0x341f90 && pc<0x342200)rotations(c,pc,0);
    else helpers(c,pc,0);
}
void finish(Cpu &c,unsigned pc) {
    c.pc=pc;for(unsigned n=0;c.pc!=returned && c.pc!=paused && n<10000;++n)invoke(c,c.pc);
    check(c.pc==returned || c.pc==paused,"animated strip did not finish");
}
screen_source::Vertex raw_vertex(unsigned at) {
    screen_source::Vertex out;out.s=std::bit_cast<float>(ld32(at));out.t=std::bit_cast<float>(ld32(at+4));out.q=std::bit_cast<float>(ld32(at+8));
    for(unsigned i=0;i<4;++i)out.rgba|=(ld32(at+16+4*i)&255u)<<(8*i);
    out.x=ld32(at+32)&65535u;out.y=ld32(at+36)&65535u;out.z=(ld32(at+40)>>4)&0xffffffu;out.fog=std::uint8_t(ld32(at+44)>>4);return out;
}
void append_strip(unsigned first,unsigned count,unsigned primitive,std::uint64_t policy) {
    check(primitive==0x5c,"unexpected retail strip artistic policy");
    for(unsigned i=2;i<count;++i)if(!(ld32(first+48*i+44)&32768u)) {
        screen_source::Draw draw;draw.topology=scene_source::WorldTopology::triangles;draw.count=3;
        draw.smooth=draw.textured=draw.blend=true;draw.fixed_uv=false;
        draw.texture.tex0=policy&scene_source::material_texture_fields;
        draw.vertices[0]=raw_vertex(first+48*(i-2+(i&1)));draw.vertices[1]=raw_vertex(first+48*(i-1-(i&1)));
        draw.vertices[2]=raw_vertex(first+48*i);retail_draws.push_back(draw);
    }
}
void parse_direct() {
    for(unsigned at=output,end=ld32(env);at<end;) {
        const auto count=unsigned(ld64(at+32)&32767u);
        check(at+48+48*count<=end,"retail strip output boundary");
        append_strip(at+48,count,unsigned(ld64(at)>>47)&2047u,ld64(at+16));at+=48+48*count;
    }
}
void same(const screen_source::Draw &a,const screen_source::Draw &b) {
    check(a.count==b.count && a.topology==b.topology && a.context==b.context,"animated strip topology changed");
    check(a.smooth==b.smooth && a.textured==b.textured && a.fog==b.fog && a.blend==b.blend &&
          a.antialias==b.antialias && a.fixed_uv==b.fixed_uv,"animated strip artistic policy changed");
    check(a.texture.tex0==b.texture.tex0,"animated strip sampling changed");
    for(unsigned i=0;i<3;++i) {
        const auto &v=a.vertices[i],&w=b.vertices[i];
        check(v.x==w.x && v.y==w.y && v.z==w.z && v.rgba==w.rgba && v.fog==w.fog &&
              std::bit_cast<unsigned>(v.s)==std::bit_cast<unsigned>(w.s) &&
              std::bit_cast<unsigned>(v.t)==std::bit_cast<unsigned>(w.t) &&
              std::bit_cast<unsigned>(v.q)==std::bit_cast<unsigned>(w.q),"animated strip vertex changed");
    }
}
void compare(unsigned count,unsigned variation,unsigned kind,unsigned resource=0) {
    auto old=seed(count,variation,kind,false,resource);finish(old,0x169470);parse_direct();
    const auto expected=retail_draws;const auto expected_calls=native_image_fixture::source_calls(calls);
    if(count==5 && variation==0 && !kind)check(expected.size()==8,"visible source strip fixture was clipped away");
    std::vector<std::uint8_t> records(PS2_RAM+objects,PS2_RAM+objects+count*object_bytes);
    std::vector<std::uint8_t> ordering(PS2_RAM+order,PS2_RAM+order+32768);
    const auto matrix=std::vector<std::uint8_t>(PS2_RAM+0xc26930,PS2_RAM+0xc26970);
    // Run each source input against two different unowned register states.
    for(const bool alternate:{false,true}) {
        auto next=seed(count,variation,kind,true,resource,alternate);finish(next,0x169470);
        check(next.pc==returned && next.r[29].w[0]==stack,"animated strip source ABI changed");
        for(unsigned offset=1;offset<=48;++offset)
            check(ld8(stack-offset)==0x6a,"host strip identities escaped into the guest stack");
        check(calls==expected_calls,"animated strip resource/material order changed");
        check(draws.size()==expected.size(),"animated strip draw count changed");
        for(unsigned i=0;i<draws.size();++i)same(expected[i],draws[i]);
        check(!std::memcmp(records.data(),PS2_RAM+objects,records.size()),"source projected records/depth keys changed");
        check(!std::memcmp(ordering.data(),PS2_RAM+order,ordering.size()),"source depth sort changed");
        check(!std::memcmp(matrix.data(),PS2_RAM+0xc26930,64),"source projection restore changed");
        for(unsigned i=16;i<24;++i)check(old.r[i].d[0]==next.r[i].d[0],"animated callee register changed");
        check(!flushes && ld32(env)==output && !ld32(env+48),"native animated strip advanced retired cursor");
    }
}
void rotations_case() {
    constexpr unsigned source_matrix=0x16d0000,destination=source_matrix+64;
    for(unsigned axis=0;axis<3;++axis)for(int sample=-128;sample<=128;++sample) {
        auto c=seed(2,0,0,false);
        for(unsigned i=0;i<16;++i)putf(source_matrix+4*i,float(int(i)-7)*.1275f);
        set32(c.r[4],destination);set32(c.r[5],source_matrix);
        c.f[12]=std::bit_cast<unsigned>(float(sample)*.02453125f);
        const auto initial_budget=c.budget;
        rotations(c,axis==0?0x3420b0u:axis==1?0x342158u:0x342008u,0);
        const auto expected_budget=c.budget;
        const auto expected=strip_math::matrix(destination);
        set32(c.r[4],destination);set32(c.r[5],source_matrix);
        c.f[12]=std::bit_cast<unsigned>(float(sample)*.02453125f);
        c.budget=initial_budget;
        const auto vector_state=c.vu0;
        animated_strip_source::rotate(c,axis);
        check(strip_math::matrix(destination)==expected,"native authored rotation changed");
        check(c.budget==expected_budget,"native authored rotation changed source timing");
        check(!std::memcmp(&vector_state,&c.vu0,sizeof vector_state),"native rotation touched VU0");
    }
}
void update_case() {
    constexpr std::array<unsigned,12> edge{0u,0x80000000u,1u,0x80000001u,0x7fffffffu,0xffffffffu,
        0x00800000u,0x80800000u,0x3f800001u,0xbf800001u,0x7f800000u,0xff800000u};
    constexpr std::array<unsigned,6> angles{0u,1u,3599u,3600u,32767u,32768u};
    constexpr std::array<unsigned,4> durations{0u,1u,2u,65535u};
    for(unsigned variation=0;variation<512;++variation) {
        auto c=seed(1,variation,0,false);set32(c.r[4],objects);c.budget=1000;
        st32(objects+356,settings);st16(objects+26,durations[variation%4]);st16(settings+80,7);
        st16(objects+332,angles[variation%angles.size()]);st16(settings+4,std::uint16_t(int(variation%11)*701-3500));
        for(unsigned base:{128u,160u,176u,192u,240u})for(unsigned i=0;i<4;++i)
            st32(objects+base+4*i,variation<128?edge[(variation+base/16+i)%edge.size()]:std::bit_cast<unsigned>(float(int(variation+i*137)-300)*.75f));
        for(unsigned base:{16u,48u,112u,144u})for(unsigned i=0;i<4;++i)
            st32(settings+base+4*i,variation<128?edge[(variation+base/16+i*3)%edge.size()]:std::bit_cast<unsigned>(float(int(variation+i*7)-300)*.125f));
        putf(settings+76,float(int(variation%17)-8)*.25f);
        const auto initial=c;std::array<unsigned char,368> source,expected;
        std::memcpy(source.data(),PS2_RAM+objects,source.size());raw(c,0x16badc,0);
        std::memcpy(expected.data(),PS2_RAM+objects,expected.size());const auto original=c;
        c=initial;std::memcpy(PS2_RAM+objects,source.data(),source.size());native(c,0x16badc,0);
        check(!std::memcmp(expected.data(),PS2_RAM+objects,expected.size()),"native particle update changed source state");
        check(c.pc==returned && c.budget==original.budget,"native particle update changed timing or return");
        check(c.fcr31==original.fcr31 && !std::memcmp(c.f,original.f,sizeof c.f),"native particle update changed FPU state");
        check(!std::memcmp(&c.vu0,&initial.vu0,sizeof c.vu0),"native particle update touched VU0");
        for(unsigned i=16;i<24;++i)check(c.r[i].d[0]==initial.r[i].d[0],"particle update changed preserved registers");
    }
}
Cpu seed_spawn(unsigned variation,bool native_execution) {
    auto c=seed(0,0,0,native_execution);constexpr unsigned emitter=state+16;
    set32(c.r[4],emitter);finish(c,0x168de8);
    st32(state,8);st32(state+57360,objects);st32(state+57368,0);
    st32(emitter,settings);st32(emitter+4,0xffffffffu);st16(emitter+8,100);st32(emitter+12,0);
    st16(emitter+40,variation*137%3600);st16(emitter+42,variation&4?100:0);
    for(unsigned base:{48u,64u,80u,96u,192u}) {
        for(unsigned i=0;i<4;++i)putf(emitter+base+4*i,i==3?1.f:base==192?float(47+i*17):float(variation%7+i)*.1f);
    }
    for(unsigned i=0;i<3;++i)putf(emitter+112+4*i,.75f+float(i)*.125f);
    st16(settings,12);st16(settings+4,17);putf(settings+76,.9375f);
    st16(settings+372,variation&8?600:137);st16(settings+374,variation&4?100:0);
    st32(settings+376,variation%4);st32(settings+388,variation&1?10:0);st32(settings+396,20);
    putf(settings+420,2.f);putf(settings+424,.25f);st32(settings+428,variation&2?1:0);
    st32(settings+432,0);st32(settings+436,5);st32(settings+440,0);
    for(unsigned base:{16u,32u,48u,64u,240u,256u,320u,336u})for(unsigned i=0;i<4;++i)
        putf(settings+base+4*i,i==3?base==256?1.f:0.f:float(int(base/16+i)%7-3)*.125f);
    for(unsigned record:{0x438310u,0x438530u}) {
        st16(record,12);st16(record+2,0);st16(record+4,0);st16(record+10,32);st16(record+12,32);
    }
    st16(descriptor+22,64);st16(descriptor+24,64);
    for(unsigned i=0;i<8;++i) {
        set32(c.r[4],objects+368*i);set32(c.r[31],returned);finish(c,0x168e94);
    }
    set32(c.r[4],0);set32(c.r[5],state);set32(c.r[31],returned);c.budget=10000000;
    return c;
}
void spawn_case() {
    for(unsigned variation=0;variation<32;++variation) {
        const auto run=[&](Cpu &cpu) {
            for(unsigned tick=0;tick<(variation&16?4u:1u);++tick) {
                if(tick==1)st16(objects+8,1);
                set32(cpu.r[4],0);set32(cpu.r[5],state);set32(cpu.r[31],returned);finish(cpu,0x16a658);
            }
        };
        auto c=seed_spawn(variation,false);run(c);
        const auto expected_calls=calls;const auto expected_cpu=c;
        std::vector<std::uint8_t> expected_state(PS2_RAM+state,PS2_RAM+state+60988);
        std::vector<std::uint8_t> expected_points(PS2_RAM+objects,PS2_RAM+objects+8*368);
        const auto expected_pointers=std::vector<std::uint8_t>(PS2_RAM+pointers,PS2_RAM+pointers+32);
        check(ld16(state+16+24)>=2,"animated spawn fixture created no particles");
        c=seed_spawn(variation,true);const auto vector_state=c.vu0;run(c);
        check(calls==expected_calls,"native emitter reordered resource callbacks");
        check(!std::memcmp(expected_state.data(),PS2_RAM+state,expected_state.size()),"native emitter changed source counters/links");
        check(!std::memcmp(expected_points.data(),PS2_RAM+objects,expected_points.size()),"native emitter changed particle construction/update");
        check(!std::memcmp(expected_pointers.data(),PS2_RAM+pointers,expected_pointers.size()),"native emitter changed particle traversal order");
        check(!std::memcmp(&vector_state,&c.vu0,sizeof c.vu0),"native emitter re-entered VU0");
        check(c.pc==returned && c.r[29].w[0]==stack,"native emitter changed return ABI");
        check(c.budget==expected_cpu.budget,"native emitter changed source scheduling cost");
        for(unsigned i=16;i<24;++i)check(c.r[i].d[0]==expected_cpu.r[i].d[0],"native emitter changed preserved register");
        check(c.fcr31==expected_cpu.fcr31 && !std::memcmp(c.f,expected_cpu.f,sizeof c.f),"native emitter changed FPU operations");
    }
    auto c=seed_spawn(31,true);finish(c,0x16a658);const auto expected_calls=calls;
    const auto expected_state=std::vector<std::uint8_t>(PS2_RAM+state,PS2_RAM+state+60988);
    const auto expected_points=std::vector<std::uint8_t>(PS2_RAM+objects,PS2_RAM+objects+8*368);
    for(unsigned pause=1;pause<=expected_calls.size();++pause) {
        c=seed_spawn(31,true);pause_at=pause;finish(c,0x16a658);check(c.pc==paused,"emitter resource callback did not suspend");
        const auto saved=c;std::vector<std::uint8_t> ram(PS2_RAM,PS2_RAM+kRamSize);
        std::memset(PS2_RAM,0,kRamSize);std::memcpy(PS2_RAM,ram.data(),ram.size());source_memory_revision::replace_ram(PS2_RAM);c=saved;
        pause_at=0;finish(c,c.r[31].w[0]);
        check(calls==expected_calls && !std::memcmp(expected_state.data(),PS2_RAM+state,expected_state.size()) &&
              !std::memcmp(expected_points.data(),PS2_RAM+objects,expected_points.size()),"emitter callback checkpoint changed particle state/order");
    }
    c=seed_spawn(31,true);yield_all=true;c.budget=-1;invoke(c,0x16a658);
    check(c.pc&kUnwind,"emitter authored loop did not yield");const auto saved=c;const auto prefix=calls;
    std::vector<std::uint8_t> ram(PS2_RAM,PS2_RAM+kRamSize);yield_all=false;finish(c,c.pc);
    const auto budget=c.budget;
    std::memcpy(PS2_RAM,ram.data(),ram.size());source_memory_revision::replace_ram(PS2_RAM);c=saved;calls=prefix;
    finish(c,c.pc);
    check(c.budget==budget && calls==expected_calls && !std::memcmp(expected_state.data(),PS2_RAM+state,expected_state.size()) &&
          !std::memcmp(expected_points.data(),PS2_RAM+objects,expected_points.size()),"emitter loop checkpoint changed particle state/order");
}
void geometry_case() {
    for(unsigned count:{1u,2u,5u,84u,85u,90u})for(unsigned variation:{0u,1u,2u,4u,8u,16u,32u,64u,128u})compare(count,variation,0);
}
void temporal_case() {
    for(unsigned retained_mode:{0u,1u}) {
        auto c=seed(5,0,retained_mode,true);
        for(unsigned i=0;i<5;++i)animated_strip_source::born(objects+object_bytes*i);
        const auto author=[&] {
            set32(c.r[4],env);set32(c.r[5],order);set32(c.r[6],state);set32(c.r[31],returned);
            c.budget=10000000;fill_ram(order,0,32768);finish(c,0x169470);
            if(retained_mode)for(unsigned i=0;i<4;++i) {
                set32(c.r[4],env);set32(c.r[5],objects+object_bytes*i);set32(c.r[31],returned);finish(c,0x16bd04);
            }
        };
        author();check(draws.size()==8,"animated temporal fixture lost visible triangles");
        const auto first=draws;check(first[0].effect_geometry!=nullptr,"animated source points were not retained");
        const auto t0=first[0].effect_geometry->time.time_ns;
        const auto advance=[&] {
            draws.clear();calls.clear();clock_cycles+=kEeClock/60;++source_frame;
            for(unsigned i=0;i<5;++i)putf(objects+object_bytes*i+128,std::bit_cast<float>(ld32(objects+object_bytes*i+128))+32.f);
            author();
        };
        advance();check(draws.size()==first.size(),"animated temporal topology changed");
        const auto second=draws;const auto t1=second[0].effect_geometry->time.time_ns;
        const auto before=c;const auto calls_before=calls;
        std::vector<std::uint8_t> animation(PS2_RAM+objects,PS2_RAM+objects+5*object_bytes);
        bool moved{};
        for(unsigned d=0;d<draws.size();++d) {
            const auto &a=first[d],&b=second[d];check(b.effect_geometry && b.effect_geometry->camera,"animated source lost explicit camera");
            const auto start=screen_source::sample_effect(*a.effect_geometry,t0);
            const auto end=screen_source::sample_effect(*a.effect_geometry,t1);
            const auto middle=screen_source::sample_effect(*a.effect_geometry,(t0+t1)/2);
            check(start.vertices==a.vertices && end.vertices==b.vertices,"animated sampling changed authored endpoints");
            for(unsigned i=0;i<3;++i) {
                check(std::abs(double(middle.vertices[i].x)-(double(a.vertices[i].x)+b.vertices[i].x)*.5)<=2,
                      "animated object motion remained pinned to source ticks");
                moved|=middle.vertices[i].x!=a.vertices[i].x && middle.vertices[i].x!=b.vertices[i].x;
            }
        }
        check(moved && !std::memcmp(animation.data(),PS2_RAM+objects,animation.size()) &&
              !std::memcmp(&before,&c,sizeof c) && calls==calls_before,"animated presentation advanced simulation");
        // The current triangle can outlive a neighboring pool slot. Its
        // signature includes every contributing particle's birth generation.
        animated_strip_source::born(objects+object_bytes);advance();
        check(draws[0].effect_geometry && screen_source::sample_effect(*draws[0].effect_geometry,t1+1).vertices==draws[0].vertices,
              "animated triangle blended across a neighboring slot reuse");
        check(screen_source::sample_effect(*first[0].effect_geometry,t1).vertices==second[0].vertices,
              "retired animated publication lost its immutable geometry");
        if(retained_mode) {
            draws.clear();st32(objects+32+32,ld32(objects+32+32)+1);
            set32(c.r[4],env);set32(c.r[5],objects);set32(c.r[31],returned);finish(c,0x16bd04);
            check(!draws[0].effect_geometry,"sorted strip accepted metadata after an endpoint record changed");
            draws.clear();source_memory_revision::replace_ram(PS2_RAM);
            set32(c.r[4],env);set32(c.r[5],objects);set32(c.r[31],returned);finish(c,0x16bd04);
            for(const auto &draw:draws)check(!draw.effect_geometry,"restored strip used presentation metadata from the old RAM image");
        }
    }
}
void camera_owner_case() {
    namespace camera=ps2::field_camera;
    constexpr auto context=scene_camera::model_context;
    for(unsigned retained_mode:{0u,1u}) {
        auto c=seed(5,0,retained_mode,true);
        for(unsigned i=0;i<5;++i)animated_strip_source::born(objects+object_bytes*i);
        const auto author=[&] {
            set32(c.r[4],env);set32(c.r[5],order);set32(c.r[6],state);set32(c.r[31],returned);
            c.budget=10000000;fill_ram(order,0,32768);finish(c,0x169470);
            if(retained_mode)for(unsigned i=0;i<4;++i) {
                set32(c.r[4],env);set32(c.r[5],objects+object_bytes*i);
                set32(c.r[31],returned);finish(c,0x16bd04);
            }
        };
        const auto publish_camera=[&](float x) {
            scene_source::Camera value;
            value.axes={scene_source::Vector{1,0,0,0},scene_source::Vector{0,1,0,0},scene_source::Vector{0,0,1,0}};
            value.eye={x,0,0,1};value.bias_zoom={0,0,1,0};
            value.view=scene_camera::view_from_pose(value.axes,value.eye,value.bias_zoom);
            value.projection=std::bit_cast<scene_source::Matrix>(strip_math::matrix(context));
            copy_to_ram(context+64,value.view.data(),sizeof(value.view));
            check(camera::current_epoch(),"fixture camera epoch was rejected");
            // A foreign same-matrix record appears before the live owner.
            auto foreign=value;
            check(camera::publish_camera(0xd01850,0x865000,foreign,camera::CameraWrite::endpoint),
                  "fixture foreign camera was rejected");
            const auto *own=camera::publish_camera(context,scene_camera::look_at_source,value,camera::CameraWrite::endpoint);
            check(own,"fixture model camera was rejected");
            return value;
        };
        const auto a=publish_camera(0);
        const auto channel=camera::visual_updates(a);
        check(bool(channel),"fixture canonical camera has no live history");
        author();check(draws.size()==8,"camera fixture lost authored triangles");
        const auto first=draws;
        for(const auto &draw:first) {
            check(draw.effect_geometry && draw.effect_geometry->camera && draw.effect_geometry->source_camera==a &&
                  draw.effect_geometry->camera->camera_updates==channel,
                  "animated strip replaced its live camera with a matrix-only or foreign record");
            check(camera::visual_updates(a)==channel,"strip draw revoked the model camera's live history");
        }
        draws.clear();calls.clear();clock_cycles+=kEeClock/60;++source_frame;
        const auto b=publish_camera(12);
        check(a.generation==b.generation && camera::visual_updates(b)==channel,
              "animated strip split the canonical camera across consecutive shots");
        author();check(draws.size()==first.size(),"camera movement changed admitted topology");
        for(unsigned i=0;i<draws.size();++i) {
            const auto &old=*first[i].effect_geometry;
            const auto &next=draws[i].effect_geometry;
            check(next && next->camera && next->source_camera==b && next->camera->camera_updates==channel,
                  "animated strip lost the canonical camera after motion");
            const auto time=(old.time.time_ns+next->time.time_ns)/2;
            std::optional<scene_source::Camera> observed;
            const auto mid=screen_source::sample_effect(old,time,false,&observed);
            check(observed && std::abs(observed->eye[0]-6)<.01f && observed->identity==a.identity &&
                  mid.vertices!=old.endpoint && mid.vertices!=next->endpoint &&
                  std::abs(int(mid.vertices[0].x)-int((old.endpoint[0].x+next->endpoint[0].x)/2))<=1,
                  "strip did not sample the canonical moving camera at the same time");
            check(screen_source::sample_effect(old,time,true).vertices==old.endpoint &&
                  screen_source::sample_effect(*next,time,true).vertices==next->endpoint,
                  "camera sampling changed a physical endpoint");
        }
        const auto second=draws;
        draws.clear();calls.clear();clock_cycles+=kEeClock/60;++source_frame;
        putf(context+48,1740); // off-diagonal projection shift is a shot cut
        const auto cut=publish_camera(12);
        check(cut.generation==b.generation && !scene_camera::compatible(b,cut),
              "fixture lost the same-owner projection cut");
        author();check(draws.size()==second.size(),"projection cut changed admitted topology");
        for(unsigned i=0;i<draws.size();++i) {
            const auto &old=*second[i].effect_geometry;
            const auto &next=draws[i].effect_geometry;
            check(next && next->source_camera==cut && !next->curve,
                  "animated strip paired across a discrete projection change");
            const auto time=(old.time.time_ns+next->time.time_ns)/2;
            check(screen_source::sample_effect(old,time).vertices==old.endpoint &&
                  screen_source::sample_effect(*next,next->time.time_ns).vertices==next->endpoint &&
                  next->endpoint!=old.endpoint,"projection cut did not retain both exact endpoints");
        }
        // A draw-only view differs from the canonical cut. Offer an exact
        // foreign lookalike to ensure this path does not borrow by bytes alone.
        draws.clear();calls.clear();clock_cycles+=kEeClock/60;++source_frame;
        auto foreign=cut;
        foreign.eye[0]=36;
        foreign.view=scene_camera::view_from_pose(foreign.axes,foreign.eye,foreign.bias_zoom);
        copy_to_ram(context+64,foreign.view.data(),sizeof(foreign.view));
        check(camera::publish_camera(0xd01850,0x865000,foreign,camera::CameraWrite::endpoint),
              "fixture foreign camera was rejected during fallback");
        author();check(draws.size()==second.size(),"temporary view changed admitted topology");
        for(const auto &draw:draws) {
            check(draw.effect_geometry && draw.effect_geometry->camera &&
                  draw.effect_geometry->source_camera.identity==(std::uint64_t(context)<<32) &&
                  draw.effect_geometry->source_camera.view==foreign.view &&
                  !draw.effect_geometry->camera->camera_updates,
                  "unmatched draw did not retain an isolated, exact matrix endpoint");
            check(camera::visual_updates(cut)==channel,
                  "a temporary matrix evicted the canonical pose publisher");
        }
    }
}
void retained_case() {
    for(unsigned kind:{1u,2u})for(unsigned variation:{0u,1u,2u,4u,16u,64u,128u})compare(5,variation,kind);
    for(const bool alternate:{false,true})for(unsigned mask=0;mask<16;++mask) {
        const auto prepare=[&](bool native_execution) {
            auto c=seed(2,0,1,native_execution,0,alternate);set32(c.r[5],objects);st16(objects+10,12);
            for(unsigned i=0;i<4;++i) {
                const auto at=objects+(i/2)*object_bytes+32+(i%2)*48;
                for(unsigned j=0;j<3;++j)putf(at+j*4,.125f*(i+j+1));
                for(unsigned j=0;j<4;++j)st32(at+16+j*4,31+i*7+j*13);
                st32(at+32,32000+i*117);st32(at+36,30000+i*47);st32(at+40,(1234+i*43)<<4);
                st32(at+44,mask&(1u<<i)?32768:0);
            }
            return c;
        };
        auto c=prepare(false);finish(c,0x16bd04);append_strip(output+32,4,unsigned(ld64(output)>>47)&2047,ld64(output+16));
        const auto expected=retail_draws;const auto expected_calls=native_image_fixture::source_calls(calls);c=prepare(true);
        std::array<bool,4> observed{};
        const bool first=!(mask&4),second=!(mask&8);
        const std::array required{first,first||second,first||second,second};
        for(unsigned i=0;i<4;++i) {
            const auto at=objects+(i/2)*object_bytes+32+(i%2)*48;
            const auto word=ld32(at);
            publish_ram_probe(at,4,[&,i,word](std::uint8_t *out){observed[i]=true;std::memcpy(out,&word,4);});
        }
        finish(c,0x16bd04);
        check(observed==required,"clipped strip joined unused vertex input");
        for(unsigned i=0;i<4;++i)(void)ld32(objects+(i/2)*object_bytes+32+(i%2)*48);
        check(draws.size()==expected.size() && calls==expected_calls,"sorted strip admission changed");
        for(unsigned i=0;i<draws.size();++i)same(expected[i],draws[i]);
    }
}
void resources_case() {
    for(unsigned resource=0;resource<8;++resource)compare(5,1,0,resource);
    for(unsigned kind:{0u,1u})for(unsigned alias:{2u,3u,4u}) {
        auto c=seed(5,0,kind,true);st16(texture_record,alias);
        const auto surface=native_image_fixture::surface(alias,objects,64,32);finish(c,0x169470);
        if(kind) {set32(c.r[4],env);set32(c.r[5],objects);finish(c,0x16bd04);}
        check(!draws.empty(),"captured animated source produced no geometry");
        for(const auto &call:calls)check(call.pc==0x10ecdc,"capture strip retained residency/upload callbacks");
        for(const auto &draw:draws)check(draw.texture.surface==surface.id && draw.surface_lease && !draw.texture.image,
                                      "capture strip lost its explicit native lease");
        native_image_fixture::retire_surface(objects);
    }
}
void shift_vertex_history() {
    namespace strip=animated_strip_source;
    struct Values final : DeviceRamBytes {
        mutable unsigned reads{};
        bool readable() const override {return true;}
        void copy(std::size_t size,std::size_t offset,std::span<std::uint8_t> out) const override {
            check(size==80 && offset+out.size()<=size,"strip projection exceeded the original vertex pair");
            ++reads;
            for(auto &value:out)value=std::uint8_t(1+offset++);
        }
    };
    Cpu c{};set32(c.r[29],stack-strip::frame_bytes);
    const auto first=strip::slot(c,0);
    for(unsigned count:{0u,1u}) {
        fill_ram(first,0,120);st32(strip::frame(c,strip::count_at),count);
        const auto values=std::make_shared<Values>();
        publish_device_ram(first+40,80,values);
        strip::complete(c);
        check(!values->reads && ld32(strip::frame(c,strip::count_at))==count+1,
              "advancing strip history joined a projected vertex");
        check(ld8(first)==(count ? 1u : 0u) && ld8(first+40)==41u && ld8(first+119)==80u,
              "overlapping strip advance changed its two retained vertices");
    }
    fill_ram(first,0,120);
}
void suspend_case() {
    shift_vertex_history();
    auto c=seed(5,1,0,true,7);finish(c,0x169470);const auto expected=draws;const auto expected_calls=native_image_fixture::source_calls(calls);
    for(unsigned pause=1;pause<=expected_calls.size();++pause) {
        c=seed(5,1,0,true,7);pause_at=pause;finish(c,0x169470);check(c.pc==paused && draws.empty(),"source callback did not suspend");
        pause_at=0;finish(c,c.r[31].w[0]);check(calls==expected_calls && draws.size()==expected.size(),"source callback resume changed");
        for(unsigned i=0;i<draws.size();++i)same(expected[i],draws[i]);
    }
    c=seed(90,1,0,true);finish(c,0x169470);const auto baseline=draws;
    for(unsigned prefix_size:{0u,3u,166u}) {
        c=seed(90,1,0,true);yield_all=true;c.budget=-1;invoke(c,0x169470);
        for(unsigned n=0;draws.size()<prefix_size && c.pc!=returned && n<1000;++n)invoke(c,c.pc);
        check((c.pc&kUnwind) && c.pc!=returned,"source strip loop did not yield");
        const auto saved_cpu=c;std::vector<std::uint8_t> ram(PS2_RAM,PS2_RAM+kRamSize);const auto prefix=draws;
        yield_all=false;finish(c,c.pc);const auto complete=draws;
        std::memcpy(PS2_RAM,ram.data(),ram.size());source_memory_revision::replace_ram(PS2_RAM);c=saved_cpu;draws=prefix;
        finish(c,c.pc);check(draws.size()==baseline.size() && draws.size()==complete.size(),"animated checkpoint lost/duplicated vertices");
        for(unsigned i=0;i<draws.size();++i){same(baseline[i],draws[i]);same(complete[i],draws[i]);}
        if(prefix_size==3) {
            const auto next=prefix.size();
            check(next+2<draws.size() && complete[next].effect_geometry && complete[next+1].effect_geometry,
                  "uninterrupted strip lost its point history at a yield");
            check(!draws[next].effect_geometry && !draws[next+1].effect_geometry && draws[next+2].effect_geometry,
                  "restored strip reused stale generations or failed to resume interpolation");
        }
    }
}
template<class F> void rejects(F call) {bool failed{};try{call();}catch(const std::runtime_error&){failed=true;}check(failed,"animated source accepted invalid boundary");}
void guards_case() {
    auto c=seed(5,0,0,true);accept=false;rejects([&]{finish(c,0x169470);});
    c=seed(5,0,0,true);const auto old=ld8(0x169470);st8(0x169470,old^1);rejects([&]{finish(c,0x169470);});st8(0x169470,old);
    c=seed(5,0,0,true);const auto tag=ld64(0xa77ff0);st64(0xa77ff0,tag^64);rejects([&]{finish(c,0x169470);});st64(0xa77ff0,tag);
    for(unsigned pc:{0x169778u,0x169784u,0x16be2cu,0x16be38u,0x169524u,0x16bdb4u}){c=seed(5,0,0,true);rejects([&]{invoke(c,pc);});}
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"requires retail ELF and case");ee_fixture::load_retail_payload(argv[1], PS2_RAM);
        source_memory_revision::replace_ram(PS2_RAM);const std::string action=argv[2];
        if(action=="rotations")rotations_case();else if(action=="update")update_case();else if(action=="spawn")spawn_case();else if(action=="geometry")geometry_case();else if(action=="temporal")temporal_case();else if(action=="camera_owner")camera_owner_case();else if(action=="retained")retained_case();else if(action=="resources")resources_case();
        else if(action=="suspend")suspend_case();else if(action=="guards")guards_case();else throw std::runtime_error("unknown case");
        std::printf("PASS %s\n",argv[2]);return 0;
    }catch(const std::exception &error){std::fprintf(stderr,"FAIL %s (count=%u variation=%u kind=%u native=%u)\n",error.what(),active_count,active_variation,active_kind,unsigned(native_mode));return 1;}
}
