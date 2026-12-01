#include "at1_geometry_record_source.hpp"
#include "../../native_image_source_fixture.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned display=0x1800000,record=display+0x1000,packet=display+0x2000,object=display+0x3000;
constexpr unsigned descriptor=0xadeae0+320*12,stack=0x1f00000,returned=0x12345678,paused=0x87654321;
struct Call {unsigned pc,a,b;bool operator==(const Call&)const=default;};
std::vector<Call> calls;
std::vector<screen_source::Draw> draws;
std::vector<scene_source::WorldMaterial> materials;
bool native_mode{},accept=true;
unsigned pause_call{},call_count{};
void check(bool value,const char *reason) {if(!value)throw std::runtime_error(reason);}
bool draw(Cpu&,const screen_source::Draw &value) {if(!accept)return false;draws.push_back(value);return true;}
bool material(Cpu&,const scene_source::WorldMaterial &value) {if(!accept)return false;materials.push_back(value);return true;}
void callee(Cpu&,unsigned,unsigned,unsigned);
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};unsigned g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*) {throw std::runtime_error("native geometry wrote output transport");}
std::uint64_t slow_ld64(unsigned) {throw std::runtime_error("unexpected geometry MMIO read");}
std::uint32_t slow_ld32(unsigned a) {return slow_ld64(a);}
std::uint16_t slow_ld16(unsigned a) {return slow_ld64(a);}
std::uint8_t slow_ld8(unsigned a) {return slow_ld64(a);}
void slow_st64(unsigned,std::uint64_t) {throw std::runtime_error("native geometry attempted raw graphics");}
void slow_st32(unsigned a,std::uint32_t v) {slow_st64(a,v);}
void slow_st16(unsigned a,std::uint16_t v) {slow_st64(a,v);}
void slow_st8(unsigned a,std::uint8_t v) {slow_st64(a,v);}
void slow_ld128(unsigned,Reg128&) {throw std::runtime_error("unexpected geometry FIFO read");}
void slow_st128(unsigned,const Reg128&) {throw std::runtime_error("native geometry attempted FIFO output");}
bool preempt(Cpu&) {return false;}
}
namespace {
#include "geometry_records_oracle.inc"
void callee(Cpu &c,unsigned unit,unsigned entry,unsigned) {
    if(unit==1 && entry==259) {
        check(!native_mode,"native record retained a capacity drain");
        st32(display,packet);st32(display+48,0);set32(c.r[2],0);c.pc=c.r[31].w[0];return;
    }
    check(unit==3,"unexpected geometry source dependency");
    const unsigned pc=entry==175?0x10d954:entry==92?0x10cbd4:entry==108?0x10cd80:0;
    check(pc!=0,"unexpected source resource entry");calls.push_back({pc,c.r[4].w[0],c.r[5].w[0]});
    if(native_mode)native_image_fixture::complete(pc,descriptor);
    if(entry==92)st32(descriptor,0x2800);
    if(entry==108) {st32(descriptor+4,0x2900);st16(descriptor+306,ld16(descriptor+304));}
    set32(c.r[2],0);c.pc=++call_count==pause_call?paused:c.r[31].w[0];
}
void run(Cpu &c,unsigned pc,bool native_execution) {
    if(native_execution && (pc==0x135e0c || pc==0x135fcc))native_image_fixture::seed(descriptor);
    if(pc>=0x154d84 && pc<0x154e90)(native_execution?native0015:raw0015)(c,pc,0);
    else (native_execution?native000D:raw000D)(c,pc,0);
}
Cpu seed(unsigned owner,unsigned variation,bool native_execution) {
    g_watch_on=false;native_mode=native_execution;calls.clear();draws.clear();materials.clear();
    call_count=pause_call=0;accept=true;
    std::memset(PS2_RAM+display,0,0x4000);std::memset(PS2_RAM+packet,0xa5,0x1000);
    std::memset(PS2_RAM+descriptor,0,320);
    st32(display,packet);st32(display+48,0);st32(object,display);st32(record+8,12);
    st32(descriptor,0x2800);st16(descriptor+26,7);st64(descriptor+32,0x1123456789ull);
    const bool textured=owner==0x135e0c || owner==0x135fcc;
    const bool fan=owner==0x135fcc || owner==0x136290;
    for(unsigned i=0;i<(fan?4u:3u);++i) {
        const auto first=record+16+i*(textured?48:32),color=first+(textured?16:0),position=color+16;
        if(textured) {
            st32(first,std::bit_cast<unsigned>(float(i+variation)*0.125f));
            st32(first+4,std::bit_cast<unsigned>(float(variation)-float(i)*0.25f));
            st32(first+8,std::bit_cast<unsigned>(0.25f+float(i+1)*0.125f));
        }
        for(unsigned j=0;j<4;++j)st32(color+4*j,0x12340000u+17*variation+11*i+7*j);
        st32(position,0x12340000u+27648u+variation*17+i*25);
        st32(position+4,0x43210000u+29184u+variation*31+i*19);
        st32(position+8,0x80000000u+0x123450u+variation*13+i*29);
        st32(position+12,((45+variation+i)*16)|((variation&(1u<<i))?0x8000u:0));
    }
    Cpu c{};for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234567800000000ull+i;c.r[i].d[1]=0x8765432100000000ull+i;}
    c.r[4].d[0]=display;c.r[5].d[0]=record;c.r[29].d[0]=stack;c.r[31].d[0]=returned;c.budget=1000000;
    screen_source::submit.store(draw);screen_source::submit_material.store(material);
    if(native_execution){g_watch_base=display;g_watch_end=display+64;g_watch_on=true;}
    return c;
}
screen_source::Draw reference() {
    screen_source::Draw out;
    const auto header=ld64(packet),registers=ld64(packet+8);const auto primitive=unsigned(header>>47)&2047u;
    out.topology=scene_source::WorldTopology(primitive&7);out.smooth=primitive&8;out.textured=primitive&16;
    out.fog=primitive&32;out.blend=primitive&64;out.antialias=primitive&128;out.fixed_uv=primitive&256;out.context=primitive>>9&1;
    const auto words=unsigned(header>>60)&15;screen_source::Vertex vertex;float s=0,t=0,q=1;
    for(unsigned i=0;i<words;++i) {
        const auto field=(registers>>(4*i))&15;
        const auto at=packet+16+16*i;
        if(field==6)out.texture.tex0=ld64(at)&scene_source::material_texture_fields;
        else if(field==2){s=std::bit_cast<float>(ld32(at));t=std::bit_cast<float>(ld32(at+4));q=std::bit_cast<float>(ld32(at+8));}
        else if(field==1){vertex.rgba=0;for(unsigned j=0;j<4;++j)vertex.rgba|=(ld32(at+4*j)&255u)<<(8*j);}
        else if(field==4){vertex.x=ld32(at)&65535u;vertex.y=ld32(at+4)&65535u;vertex.z=(ld32(at+8)>>4)&0xffffff;
            vertex.fog=std::uint8_t(ld32(at+12)>>4);vertex.s=s;vertex.t=t;vertex.q=q;
            check(out.count<4,"reference geometry count");out.vertices[out.count++]=vertex;}
        else throw std::runtime_error("reference record schema changed");
    }
    return out;
}
using Triangle=std::array<screen_source::Vertex,3>;
std::vector<Triangle> triangles(const screen_source::Draw &draw,unsigned variation,bool filter) {
    std::vector<Triangle> result;
    for(unsigned i=2;i<draw.count;++i)if(!filter || !(variation&(1u<<i)))
        result.push_back({draw.vertices[draw.topology==scene_source::WorldTopology::fan?0:i-2],draw.vertices[i-1],draw.vertices[i]});
    return result;
}
bool same_vertex(const screen_source::Vertex &a,const screen_source::Vertex &b) {
    return a.x==b.x && a.y==b.y && a.z==b.z && a.rgba==b.rgba && a.fog==b.fog &&
        std::bit_cast<unsigned>(a.s)==std::bit_cast<unsigned>(b.s) &&
        std::bit_cast<unsigned>(a.t)==std::bit_cast<unsigned>(b.t) &&
        std::bit_cast<unsigned>(a.q)==std::bit_cast<unsigned>(b.q);
}
void compare(const screen_source::Draw &expected,unsigned variation) {
    const auto a=triangles(expected,variation,true);std::vector<Triangle> b;
    for(const auto &actual:draws) {
        check(actual.smooth==expected.smooth && actual.textured==expected.textured && actual.fog==expected.fog &&
            actual.blend==expected.blend && actual.antialias==expected.antialias && actual.fixed_uv==expected.fixed_uv &&
            actual.context==expected.context,"native geometry changed artistic material");
        if(actual.textured)check(actual.texture.tex0==expected.texture.tex0,"source sampling policy changed");
        auto values=triangles(actual,0,false);b.insert(b.end(),values.begin(),values.end());
    }
    check(a.size()==b.size(),"source clipping suppression or fan topology changed");
    for(unsigned i=0;i<a.size();++i)for(unsigned j=0;j<3;++j)
        check(same_vertex(a[i][j],b[i][j]),"native source STQ/color/fog/projected position changed");
}
void preserved(const Cpu &before,const Cpu &after) {
    check(after.pc==returned && after.r[29].w[0]==stack,"source return/stack changed");
    for(unsigned i=16;i<24;++i)check(before.r[i].d[0]==after.r[i].d[0],"source callee register changed");
    check(before.r[30].d[0]==after.r[30].d[0],"source frame pointer changed");
    check(ld32(display)==packet && !ld32(display+48),"native geometry touched output cursor");
    for(unsigned i=0;i<512;++i)check(PS2_RAM[packet+i]==0xa5,"native geometry generated output records");
}
void geometry_case() {
    unsigned count{};
    for(auto owner:{0x135e0cu,0x135fccu,0x1361bcu,0x136290u})for(unsigned variation=0;variation<16;++variation) {
        auto old=seed(owner,variation,false);run(old,owner,false);const auto expected=reference();const auto saved=native_image_fixture::source_calls(calls);
        auto next=seed(owner,variation,true);run(next,owner,true);g_watch_on=false;
        compare(expected,variation);check(saved==calls,"native geometry changed resource order");preserved(old,next);++count;
    }
    std::printf("%u actual projected triangle/fan cases\n",count);
}
void resources_case() {
    for(auto owner:{0x135e0cu,0x135fccu})for(bool resident:{false,true})for(bool palette:{false,true}) {
        const auto prepare=[&](bool native_execution){auto c=seed(owner,0,native_execution);
            st32(descriptor,resident?0x2800:~0u);st16(descriptor+16,palette?2:0);st32(descriptor+4,~0u);
            st16(descriptor+304,1);st16(descriptor+306,0);st64(descriptor+32,0x13ull<<20);return c;};
        auto old=prepare(false);run(old,owner,false);const auto expected=reference();const auto saved=native_image_fixture::source_calls(calls);
        auto next=prepare(true);run(next,owner,true);g_watch_on=false;
        compare(expected,0);check(saved==calls && draws.size()==1,"source resource dependencies changed");
        check(draws[0].texture.image.object==descriptor,"source image was inferred from a sampler address");
        if(palette)check(draws[0].texture.palette.image.object==descriptor && draws[0].texture.palette.image.bank==1,
            "source palette bank ownership changed");
        preserved(old,next);
    }
    for(auto owner:{0x135e0cu,0x135fccu})for(unsigned alias:{2u,3u,4u}) {
        auto c=seed(owner,0,true);st32(record+8,alias);
        const auto surface=native_image_fixture::surface(alias,record,64,32);run(c,owner,true);
        check(c.pc==returned && draws.size()==1 && calls.empty(),"captured geometry retained descriptor callbacks");
        check(draws[0].texture.surface==surface.id && draws[0].surface_lease && !draws[0].texture.image,
              "captured geometry lost its native owner");
        native_image_fixture::retire_surface(record);
    }
}
void suspend_case() {
    for(auto owner:{0x135e0cu,0x135fccu}) {
        auto expected=seed(owner,0,true);st32(descriptor,~0u);st16(descriptor+16,2);st32(descriptor+4,~0u);
        run(expected,owner,true);const auto saved_calls=calls;const auto saved_draws=draws;
        for(unsigned at=1;at<=saved_calls.size();++at) {
            auto c=seed(owner,0,true);st32(descriptor,~0u);st16(descriptor+16,2);st32(descriptor+4,~0u);pause_call=at;
            run(c,owner,true);check(c.pc==paused && draws.empty(),"source resource did not suspend before publication");
            run(c,c.r[31].w[0],true);g_watch_on=false;
            check(c.pc==returned && calls==saved_calls && draws.size()==saved_draws.size(),"source resource resume changed");
            for(unsigned i=0;i<draws[0].count;++i)check(same_vertex(draws[0].vertices[i],saved_draws[0].vertices[i]),"suspended geometry changed");
        }
    }
}
void material_case() {
    for(unsigned context=0;context<2;++context)for(auto value:{0ull,0x50000ull,0x7100bull,0xfedcba9876543210ull}) {
        auto old=seed(0,0,false);old.r[4].d[0]=object;old.r[5].d[0]=context;st64(object+680+56*context,value);
        run(old,0x154d84,false);const auto expected=ld64(packet+16),address=ld64(packet+24);
        auto next=seed(0,0,true);next.r[4].d[0]=object;next.r[5].d[0]=context;st64(object+680+56*context,value);
        run(next,0x154d84,true);g_watch_on=false;
        check(address==0x47+context && materials.size()==1 && draws.empty(),"source test material context changed");
        const auto &actual=materials[0].values.contexts[context];
        check(actual.fields==scene_source::WorldMaterialContext::test && actual.test_value==expected,"source alpha/depth policy changed");
        preserved(old,next);
    }
    for(auto owner:{0x135d78u,0x135de8u}) {
        auto c=seed(0,0,true);st32(0x58ebb8,0x2345678);st32(0x58eba8,0xaabbccdd);
        run(c,owner,true);g_watch_on=false;
        check(ld32(0x58eba8)==(owner==0x135d78?0x2345678u:0u),"source palette converter selection changed");
        check(c.pc==returned && materials.empty() && draws.empty(),"CPU selector published graphics work");
    }
}
template<class F> void rejects(F call) {bool rejected{};try{call();}catch(const std::runtime_error&){rejected=true;}check(rejected,"source boundary accepted invalid input");}
void guards_case() {
    for(unsigned at:{0x135e0cu,0xa770d8u,0x154d84u,0x9927a8u}) {
        auto c=seed(0x135e0c,0,true);const auto before=ld8(at);st8(at,before^1);
        rejects([&]{run(c,0x135e0c,true);});st8(at,before);c=seed(0x135e0c,0,true);run(c,0x135e0c,true);
    }
    auto c=seed(0x1361bc,0,true);accept=false;rejects([&]{run(c,0x1361bc,true);});
    c=seed(0x135e0c,0,true);st32(record+8,~0u);rejects([&]{run(c,0x135e0c,true);});
    for(unsigned pc:{0x135ed8u,0x135ee4u,0x136098u,0x136100u,0x1361f0u,0x1362c4u,
                      0x136aa0u,0x137398u,0x137c04u,0x154df8u,0x135e60u,0x136020u}) {
        c=seed(0x135e0c,0,true);rejects([&]{run(c,pc,true);});
    }
}
}
int main(int argc,char **argv) {try {
    check(argc==3,"requires retail ELF and case");std::ifstream input(argv[1],std::ios::binary);check(bool(input),"missing ELF");
    input.seekg(0x1000);input.read(reinterpret_cast<char*>(PS2_RAM+0x100000),9938616);check(bool(input),"short ELF");
    source_memory_revision::replace_ram(PS2_RAM);const std::string test=argv[2];
    if(test=="geometry")geometry_case();else if(test=="resources")resources_case();else if(test=="suspend")suspend_case();
    else if(test=="material")material_case();else if(test=="guards")guards_case();else throw std::runtime_error("unknown case");
    std::printf("PASS %s\n",test.c_str());return 0;
}catch(const std::exception &error){std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}}
