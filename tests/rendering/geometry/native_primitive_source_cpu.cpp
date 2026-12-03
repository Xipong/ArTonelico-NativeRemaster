// The only old output author in this test is the independently compiled retail
// oracle. Every candidate draw executes the final production source transform.
#include "at1_primitive_source.hpp"
#include <fstream>
#include <iostream>
#include <random>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};

bool preempt(Cpu &){throw std::runtime_error("unexpected primitive preemption");}
void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected primitive breakpoint");}
#define LOAD(N,T) T slow_ld##N(unsigned){throw std::runtime_error("primitive load outside RAM");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(unsigned,T){throw std::runtime_error("primitive store outside RAM");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(unsigned,Reg128&){throw std::runtime_error("primitive load outside RAM");}
void slow_st128(unsigned,const Reg128&){throw std::runtime_error("primitive store outside RAM");}
unsigned cfc2(Cpu &c,unsigned reg){if(reg!=16)throw std::runtime_error("COP2 read");return c.vu0.status;}
void ctc2(Cpu &c,unsigned reg,unsigned value){if(reg!=16)throw std::runtime_error("COP2 write");c.vu0.status=(c.vu0.status&0x3fu)|(value&0xfc0u);}
}
using namespace ps2;
namespace {
constexpr unsigned queue=0x1700000,packet=0x1710000,source=0x1720000,parameters=0x1730000,stack=0x1e00000;
constexpr unsigned sprite=0x1740000,part=0x1750000,texture_index=8,descriptor=0xadeae0+320*texture_index;
constexpr unsigned returned=0x12345678;
std::vector<screen_source::Draw> draws;
std::vector<at1_battle_pointer::PrimitiveDraw> pointers;
std::vector<unsigned> calls;
unsigned checks{},cases{};bool candidate{};
void check(bool value,const char *why){++checks;if(!value)throw std::runtime_error(why);}
void test_callee(Cpu &,unsigned);
#include "primitive_aot.inc"
void test_callee(Cpu &c,unsigned target) {
    calls.push_back(target);
    if(target==0x1120b8){if(candidate)native_stq(c);else oracle_stq(c);return;}
    if(target==0x10694c){st32(queue,packet);st32(queue+48,0);}
    else if(target!=0x10d954 && target!=0x10cbd4 && target!=0x10cd80 && target!=0x10e194 && target!=0x10e02c)
        throw std::runtime_error("unexpected primitive callee "+std::to_string(target));
    c.pc=c.r[31].w[0];
}
Cpu cpu() {
    st32(queue,packet);st32(queue+4,packet);st32(queue+48,0);
    Cpu c{};c.budget=1000000;c.r[29].w[0]=stack;c.r[31].w[0]=returned;
    c.r[4].w[0]=queue;c.r[5].w[0]=source;
    c.vu0.vf[0].f[3]=1;
    for(unsigned i=0;i<4;++i)c.vu0.vf[16+i].f[i]=1;
    calls.clear();draws.clear();pointers.clear();return c;
}
void float_at(unsigned address,float value){st32(address,std::bit_cast<unsigned>(value));}
struct Expected {std::vector<screen_source::Vertex> vertices;std::vector<bool> emit;unsigned primitive{};std::uint64_t color{},st{},uv{};};
Expected packed(unsigned count,bool stq,bool fog) {
    Expected out;out.primitive=unsigned(ld64(packet)>>47)&2047;
    unsigned rgba=0;float q=1;
    if(!stq)rgba=(ld32(packet+32)&255)|((ld32(packet+36)&255)<<8)|((ld32(packet+40)&255)<<16)|((ld32(packet+44)&255)<<24);
    for(unsigned i=0;i<count;++i) {
        screen_source::Vertex v;
        unsigned position;
        if(stq) {
            const auto p=packet+32+48*i;v.s=std::bit_cast<float>(ld32(p));v.t=std::bit_cast<float>(ld32(p+4));q=std::bit_cast<float>(ld32(p+8));
            rgba=(ld32(p+16)&255)|((ld32(p+20)&255)<<8)|((ld32(p+24)&255)<<16)|((ld32(p+28)&255)<<24);
            out.st=ld64(p);position=p+32;
        } else {
            const auto p=packet+48+32*i;v.u=ld32(p)&16383;v.v=ld32(p+4)&16383;
            out.uv=v.u|(std::uint64_t(v.v)<<16);position=p+16;
        }
        v.x=ld32(position)&65535;v.y=ld32(position+4)&65535;v.z=fog?(ld32(position+8)>>4)&0xffffff:ld32(position+8);
        v.fog=fog?std::uint8_t(ld32(position+12)>>4):0;v.rgba=rgba;v.q=q;
        out.vertices.push_back(v);out.emit.push_back(!(ld32(position+12)&0x8000));
    }
    out.color=std::uint64_t(rgba)|(std::uint64_t(std::bit_cast<unsigned>(q))<<32);return out;
}
Expected reglist(unsigned count) {
    Expected out;out.primitive=ld32(packet+16);out.color=ld64(packet+24);
    for(unsigned i=0;i<count;++i) {
        const auto xy=ld64(packet+32+8*i);screen_source::Vertex v;
        v.x=unsigned(xy)&65535;v.y=unsigned(xy>>16)&65535;v.z=unsigned(xy>>32);v.rgba=unsigned(out.color);
        out.vertices.push_back(v);out.emit.push_back(true);
    }
    return out;
}
using Primitive=std::vector<screen_source::Vertex>;
std::vector<Primitive> assembled(const Expected &source) {
    const auto kind=source.primitive&7;const unsigned size=(kind==1 || kind==6)?2:3;
    std::vector<Primitive> out;
    if(kind==4)for(unsigned i=2;i<source.vertices.size();++i) {
        if(source.emit[i])out.emplace_back(source.vertices.begin()+i-2,source.vertices.begin()+i+1);
    } else for(unsigned i=size-1;i<source.vertices.size();i+=size)if(source.emit[i])
        out.emplace_back(source.vertices.begin()+i+1-size,source.vertices.begin()+i+1);
    return out;
}
void equal(const screen_source::Vertex &a,const screen_source::Vertex &b) {
    check(a.x==b.x && a.y==b.y && a.z==b.z,"primitive source position differs from retail");
    check(a.rgba==b.rgba && a.fog==b.fog,"primitive source color/fog differs from retail");
    check(a.u==b.u && a.v==b.v,"primitive source UV differs from retail");
    check(std::bit_cast<unsigned>(a.s)==std::bit_cast<unsigned>(b.s) && std::bit_cast<unsigned>(a.t)==std::bit_cast<unsigned>(b.t) &&
          std::bit_cast<unsigned>(a.q)==std::bit_cast<unsigned>(b.q),"primitive source STQ differs from retail");
}
void compare(const Expected &expected,bool textured,bool fixed_uv) {
    check(!draws.empty(),"source did not publish ordered material");
    std::vector<Primitive> actual;
    for(const auto &draw:draws) {
        check(draw.textured==textured && draw.fixed_uv==fixed_uv && draw.blend==bool(expected.primitive&64) &&
              draw.fog==bool(expected.primitive&32) && draw.smooth==bool(expected.primitive&8),"primitive style differs");
        if(textured)check(draw.texture.tex0==ld64(descriptor+32) && draw.texture.image.object==descriptor,"primitive texture owner differs");
        if(!draw.material_only) {
            Expected values;values.primitive=unsigned(draw.topology);
            values.vertices.assign(draw.vertices.begin(),draw.vertices.begin()+draw.count);values.emit.assign(draw.count,true);
            auto geometry=assembled(values);actual.insert(actual.end(),geometry.begin(),geometry.end());
        }
    }
    const auto wanted=assembled(expected);check(actual.size()==wanted.size(),"source primitive count differs");
    for(unsigned i=0;i<wanted.size();++i) {
        check(actual[i].size()==wanted[i].size(),"source primitive vertex count differs");
        for(unsigned j=0;j<wanted[i].size();++j)equal(actual[i][j],wanted[i][j]);
    }
    const auto &material=draws.back().material;
    check(material.primitive_value==expected.primitive && material.color_value==expected.color,"terminal primitive/RGBAQ differs");
    check(material.st_value==expected.st && material.uv_value==expected.uv,"terminal ST/UV differs");
    check(!(material.fields&scene_source::WorldMaterialValues::fog),"XYZF source changed persistent fog");
}
void complete_calls(std::vector<unsigned> expected) {
    std::erase(expected,0x10694c);check(calls==expected,"source resource/material callback order differs");
}
}
int main(int argc,char **argv){try{
    check(argc==2,"retail ELF required");std::ifstream input(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    auto word=[&](unsigned at){unsigned value{};std::memcpy(&value,elf.data()+at,4);return value;};
    for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto at=word(28)+32*i;if(word(at)==1)std::copy_n(elf.data()+word(at+4),word(at+16),g_ram+word(at+8));}
    source_memory_revision::replace_ram(g_ram);
    screen_source::submit.store(+[](Cpu&,const screen_source::Draw &draw){draws.push_back(draw);return true;});
    at1_battle_pointer::primitive_draw_observer=+[](const at1_battle_pointer::PrimitiveDraw &draw){pointers.push_back(draw);};
    st64(descriptor+32,0);st16(descriptor+16,0);
    std::mt19937 random(7107);
    for(unsigned variant=0;variant<64;++variant) {
        st32(source,random());for(unsigned i=0;i<12;++i)st16(source+4+2*i,random());
        auto old=cpu();oracle_border(old);auto expected=reglist(8);
        auto native=cpu();native_border(native);compare(expected,false,false);
        check(native.pc==old.pc && native.r[29].d[0]==old.r[29].d[0],"border continuation");++cases;
        old=cpu();oracle_strip(old);expected=reglist(4);
        native=cpu();native_strip(native);compare(expected,false,false);
        check(native.pc==old.pc && native.r[29].d[0]==old.r[29].d[0],"strip continuation");++cases;
    }
    for(unsigned variant=0;variant<48;++variant) {
        for(unsigned lane=0;lane<4;++lane)st32(source+4*lane,random());
        st32(source+144,texture_index);st32(source+148,3);
        for(unsigned i=0;i<4;++i) {
            for(unsigned lane=0;lane<4;++lane)float_at(source+16+16*i+4*lane,float((random()%10000)+1)/17.f);
            st32(source+80+16*i,1728*16+(random()%10240));st32(source+84+16*i,1824*16+random()%7168);
            st32(source+88+16*i,random());st32(source+92+16*i,variant%4==0 && i>=2?32768:17+random()%600);
        }
        st32(descriptor,variant&1?~0u:2);st16(descriptor+16,variant%3);st32(descriptor+4,variant&2?~0u:1);
        st16(descriptor+304,3);st16(descriptor+306,variant&4?3:2);
        auto old=cpu();candidate=false;oracle_stq(old);auto expected=packed(4,true,false);auto old_calls=calls;
        auto native=cpu();candidate=true;native_stq(native);compare(expected,true,false);complete_calls(old_calls);
        check(native.pc==old.pc && native.r[29].d[0]==old.r[29].d[0] && pointers.empty(),"STQ continuation");++cases;
    }
    for(bool fog:{false,true})for(unsigned variant=0;variant<24;++variant) {
        std::fill(g_ram+source,g_ram+source+228,0);
        st32(0xc26aa0,0);st32(source+224,fog?parameters:0);st32(source+208,texture_index);st32(source+212,3);
        st32(descriptor,variant&1?~0u:2);st16(descriptor+16,variant%3);
        for(unsigned lane=0;lane<4;++lane)st32(source+64+4*lane,random());
        for(unsigned i=0;i<4;++i) {
            const float w=8+8*i+variant;
            float_at(source+16*i,(1728.f+20.f*i)*w);float_at(source+16*i+4,(1824.f+15.f*i)*w);
            float_at(source+16*i+8,100.f*w);float_at(source+16*i+12,w);
            for(unsigned lane=0;lane<4;++lane)float_at(source+80+16*i+4*lane,float((random()%10000)+1)/17.f);
        }
        float_at(parameters+32,16);float_at(parameters+36,40);float_at(parameters+40,variant%6?255:2048);
        float_at(parameters+44,variant%5?7:2048);st32(parameters+56,248);st32(parameters+60,24);st32(parameters+64,16);st32(parameters+72,7);
        auto old=cpu();candidate=false;oracle_fog(old);auto expected=packed(4,true,fog);auto old_calls=calls;
        auto native=cpu();candidate=true;native_fog(native);compare(expected,true,false);complete_calls(old_calls);
        check(native.pc==old.pc && native.r[29].d[0]==old.r[29].d[0],"projected strip continuation");
        const bool complete=expected.emit[2] && expected.emit[3];
        check(pointers.size()==unsigned(complete),"native pointer publication count");
        if(complete) {
            check(pointers[0].stack==stack-80 && pointers[0].primitive==source,"native pointer source context");
            for(unsigned i=0;i<4;++i)check(pointers[0].vertices[i][0]==expected.vertices[i].x && pointers[0].vertices[i][1]==expected.vertices[i].y,"pointer source vertices differ");
        }
        ++cases;
    }
    for(unsigned shape=0;shape<3;++shape)for(unsigned flips=0;flips<16;++flips)for(unsigned alpha:{0u,63u,128u,255u}) {
        st32(part+20,(17u<<3)|(flips&3));st64(sprite+144,std::uint64_t(flips>>2)<<33);
        st16(part,990+flips);st16(part+2,1000-flips);st8(sprite+116,13);st8(sprite+117,81);st8(sprite+118,177);st8(sprite+119,alpha);
        st32(stack+192,flips&1?0x87654321:0);st32(stack+208,7);st32(stack+196,8);
        for(unsigned i=0;i<4;++i) {
            st32(stack+128+16*i,1728*16+128+(i&1)*1200);st32(stack+132+16*i,1824*16+256+(i>>1)*1800);
            st32(stack+136+16*i,0x80123456+i);st32(stack+140+16*i,(flips==15 && i>0)?0x8000:1);
        }
        const auto setup=[&] {
            auto c=cpu();c.r[16].w[0]=queue;c.r[17].w[0]=texture_index;c.r[18].w[0]=texture_index;c.r[19].w[0]=part;c.r[20].w[0]=sprite;
            c.r[21].w[0]=texture_index;c.r[22].w[0]=91;c.r[23].w[0]=117;return c;
        };
        auto old=setup();if(shape==0)oracle_hse_rectangle(old);else if(shape==1)oracle_hse_strip(old);else oracle_hse_rotated(old);
        auto expected=packed(shape==0?2:4,false,false);
        auto native=setup();
        at1_actor_projection::Part projection;
        const unsigned count=shape==0 ? 2 : 4;
        for(unsigned i=0;i<count;++i)
            projection.add({std::uint16_t(1728*16+128+(i&1)*1200),std::uint16_t(1824*16+256+(i>>1)*1800),
                            0x80123456+i,flips==15 && i>0});
        set32(native.r[30],0xd01850);
        at1_actor_projection::start(native,{},true);
        auto *invocation=at1_actor_projection::active(native);
        invocation->component=part;
        invocation->part=projection;
        auto group=std::make_shared<at1_hse_timeline::Group>(8);
        auto &source=group->back();
        source=::at1::hse_source::decode_part(std::span<const std::uint8_t,28>(PS2_RAM+part,28),part);
        source.width=91;source.height=117;
        invocation->pose={group,0,0,7};
        if(shape==0)native_hse_rectangle(native);else if(shape==1)native_hse_strip(native);else native_hse_rotated(native);
        at1_actor_projection::finish(native);
        compare(expected,true,true);check(native.r[14].w[0]==old.r[14].w[0],"projected sprite part continuation");++cases;
    }
    // Replacing a watched instruction invalidates only its source proof; no
    // draw or picking geometry can be published from the changed author.
    auto c=cpu();st32(0x10f0e8,ld32(0x10f0e8)^1);bool refused=false;
    try{native_border(c);}catch(const std::runtime_error&){refused=true;}
    check(refused && draws.empty() && pointers.empty(),"changed primitive source published output");
    std::cout<<"PASS source primitives cases="<<cases<<" checks="<<checks<<" exact geometry/UV/STQ/fog/material/ADC/continuations\n";
}catch(const std::exception &error){std::cerr<<error.what()<<'\n';return 1;}}
