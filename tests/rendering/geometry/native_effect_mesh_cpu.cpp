#include "at1_mesh_source.hpp"
#include "native_image_source_fixture.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned owner=0x1b00000,env=0x1b10000,output=0x1800000,stack=0x1f00000,returned=0x12345678;
constexpr unsigned vertices=0x1b20000,weights=0x1b30000,uvs=0x1b40000,indices=0x1b50000,records=0x1b60000;
unsigned image_index=25,checks{},samples{},suspensions{};
bool native_mode{},accept=true,yield_each{},suspend_each{},round_trip{};
unsigned callback_return{}, strip_publications{},indexed_publications{},indexed_vertices{},individual_publications{};
std::vector<screen_source::Draw> draws;
struct Call {unsigned pc,a,b;bool operator==(const Call&) const=default;};
std::vector<Call> calls;
void check(bool v,const char *why) {++checks;if(!v)throw std::runtime_error(why);}
bool publish(Cpu&,const screen_source::Draw &draw) {if(!accept)return false;++individual_publications;draws.push_back(draw);return true;}
bool publish_run(Cpu&,screen_source::TriangleRun run) {
    if(!accept)return false;
    if(run.depth_mesh) {
        const auto &mesh=*run.depth_mesh;
        const auto &order=mesh.draw_order();
        for(unsigned i=0;i<run.face_count;++i) {
            auto draw=run.draw;
            const auto &face=mesh.topology()[order[run.first_face+i]];
            for(unsigned p=0;p<3;++p)draw.vertices[p]=mesh.vertices()[face.points[p]].vertex();
            draws.push_back(draw);
        }
        return true;
    }
    if(run.topology==screen_source::TriangleRun::Topology::indexed) {
        ++indexed_publications;
        indexed_vertices+=static_cast<unsigned>(run.vertices.size());
        for(const auto &face:run.indices) {
            auto draw=run.draw;
            for(unsigned i=0;i<3;++i)draw.vertices[i]=run.vertices.at(face[i]);
            draws.push_back(draw);
        }
        return true;
    }
    check(run.topology==screen_source::TriangleRun::Topology::strip,"grid lost strip topology");
    check(run.grid.size()>=4 && run.grid.size()<=screen_source::TriangleRun::max_triangles+2,
          "grid exceeded transport section");
    ++strip_publications;
    for(unsigned i=2;i<run.grid.size();++i)if(!run.grid[i].suppresses_triangle()) {
        auto &d=run.draw;
        d.vertices[0]=run.grid[i-((i&1)?1:2)].vertex(run.grid_tint);
        d.vertices[1]=run.grid[i-((i&1)?2:1)].vertex(run.grid_tint);
        d.vertices[2]=run.grid[i].vertex(run.grid_tint);
        draws.push_back(d);
    }
    return true;
}
unsigned descriptor() {return at1_texture_manager::descriptors+320*image_index;}
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint64_t slow_ld64(unsigned) {throw std::runtime_error("effect attempted raw MMIO read");}
std::uint32_t slow_ld32(unsigned a) {return slow_ld64(a);}
std::uint16_t slow_ld16(unsigned a) {return slow_ld64(a);}
std::uint8_t slow_ld8(unsigned a) {return slow_ld64(a);}
void slow_st64(unsigned,std::uint64_t) {throw std::runtime_error("effect attempted raw graphics transfer");}
void slow_st32(unsigned a,std::uint32_t v) {slow_st64(a,v);}
void slow_st16(unsigned a,std::uint16_t v) {slow_st64(a,v);}
void slow_st8(unsigned a,std::uint8_t v) {slow_st64(a,v);}
void slow_ld128(unsigned,Reg128&) {throw std::runtime_error("effect attempted FIFO read");}
void slow_st128(unsigned,const Reg128&) {throw std::runtime_error("effect attempted FIFO write");}
unsigned cfc2(Cpu &c,unsigned reg){if(reg!=16)throw std::runtime_error("COP2 read");return c.vu0.status;}
void ctc2(Cpu &c,unsigned reg,unsigned value){if(reg!=16)throw std::runtime_error("COP2 write");c.vu0.status=(c.vu0.status&0x3fu)|(value&0xfc0u);}
bool preempt(Cpu&) {return yield_each;}
void breakpoint(Cpu&,unsigned) {throw std::runtime_error("source breakpoint");}
}
namespace proof {
using namespace ps2;
void callback(Cpu &c,unsigned pc) {
    if(native_mode && image_index-2u<3u && (pc==0x10d954 || pc==0x10cbd4 || pc==0x10cd80))
        throw std::runtime_error("Captured effect requested image residency");
    if(native_mode && pc==0x10d954)throw std::runtime_error("Native effect retained placement touch");
    // The heap release consumes a0 only; a1 is a caller-saved output cursor
    // in the original writer, and is not part of its source ABI.
    calls.push_back({pc,c.r[4].w[0],pc==0x1003c0?0:c.r[5].w[0]});
    if(pc==0x10694c)throw std::runtime_error("effect retained capacity flush");
    if(pc==0x10cd80)st16(descriptor()+306,ld16(descriptor()+304));
    if(native_mode)native_image_fixture::complete(pc,descriptor());
    else if(pc==0x10cbd4)st32(descriptor(),0x50007);
    else if(pc==0x10cd80)st32(descriptor()+4,0x50008);
    if(pc!=0x10d954 && pc!=0x10cbd4 && pc!=0x10cd80 && pc!=0x1003c0 && pc!=0x12ff30 && pc!=0x10e490)
        throw std::runtime_error("unexpected effect source callback");
    c.pc=c.r[31].w[0];
    if(suspend_each){callback_return=c.pc;c.pc=pc;}
}
}
#include "effect_mesh_authors.inc"
namespace {
void invoke(Cpu &c,unsigned family) {
    switch(family) {
        case 0:(native_mode?oracle::native0020:oracle::retail0020)(c,0);break;
        case 1:(native_mode?oracle::native0033:oracle::retail0033)(c,0);break;
        case 2:(native_mode?oracle::native0037:oracle::retail0037)(c,0);break;
    }
}
void run(Cpu &c,unsigned family) {
    for(unsigned guard=0;c.pc!=returned && guard<2000;++guard) {
        if(yield_each)c.budget=-1;
        invoke(c,family);
        if(c.pc==returned)break;
        check(callback_return || (c.pc&kUnwind),"effect did not stop at an owned continuation");
        if(callback_return){c.pc=callback_return;callback_return=0;}
        else c.pc&=~kUnwind;
        ++suspensions;
        if(round_trip) {
            auto saved=std::vector<unsigned char>(g_ram,g_ram+kRamSize);auto registers=c;
            std::memset(g_ram,0x6d,kRamSize);c={};std::memcpy(g_ram,saved.data(),kRamSize);c=registers;
            source_memory_revision::replace_ram(g_ram);
        }
    }
    check(c.pc==returned,"effect continuation loop did not finish");
}
void setup(bool native,unsigned variation=0,bool palette=false) {
    native_mode=native;draws.clear();calls.clear();accept=true;callback_return=0;
    yield_each=suspend_each=round_trip=false;
    std::memset(g_ram+owner,0,0x80000);std::memset(g_ram+stack-16000,0,16000);
    std::memset(g_ram+output,0xa5,0x20000);std::memset(g_spr,0xb6,sizeof(g_spr));
    st32(owner,env);st32(env,output);st32(env+4,output);st32(env+48,native?511:0);
    st32(0xade9c0,output);st32(0xade9c0+4,output);st32(0xade9c0+48,native?511:0);
    const auto d=descriptor();st32(d,variation&1?0x00050007:0x80000000u);st16(d+26,29);
    st16(d+16,palette?1:0);st32(d+4,0);st16(d+304,palette?7:3);st16(d+306,3);
    st64(d+32,0x123u|(1ull<<14)|((palette?0x13ull:0ull)<<20)|(8ull<<26)|(8ull<<30)|(1ull<<34));
    if(native && image_index-2u>=3u)native_image_fixture::seed(d);
    screen_source::submit.store(publish);screen_source::submit_run.store(publish_run);
    strip_publications=indexed_publications=indexed_vertices=individual_publications=0;
}
Cpu registers(unsigned frame,unsigned saved) {
    Cpu c{};
    for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234000000000000ull+i;c.r[i].d[1]=0x5678000000000000ull+i;}
    c.r[29].d[0]=frame;c.r[31].d[0]=returned;c.budget=1000000;
    for(unsigned i=0;i<10;++i)st64(frame+saved+8*i,i==9?returned:0x70000000+i);
    c.vu0.vf[0].w[3]=std::bit_cast<unsigned>(1.f);return c;
}
void unchanged_output() {
    check(ld32(env)==output && ld32(env+48)==511,"effect touched display cursor/capacity");
    check(ld32(0xade9c0)==output && ld32(0xade9c0+48)==511,"polygon touched display cursor/capacity");
    for(unsigned i=0;i<0x20000;++i)check(g_ram[output+i]==0xa5,"native effect wrote old output bytes");
    for(auto byte:g_spr)check(byte==0xb6,"native effect wrote scratch graphics bytes");
}
screen_source::Vertex read_point(unsigned xyz,unsigned color,unsigned stq=0,bool fog=false) {
    screen_source::Vertex v;v.x=ld32(xyz)&65535;v.y=ld32(xyz+4)&65535;
    v.z=ld32(xyz+8)&(fog?0xffffff:0xffffffff);if(fog)v.fog=ld32(xyz+12)>>4&255;
    for(unsigned j=0;j<4;++j)v.rgba|=(ld32(color+4*j)&255)<<(8*j);
    if(stq){v.s=std::bit_cast<float>(ld32(stq));v.t=std::bit_cast<float>(ld32(stq+4));v.q=std::bit_cast<float>(ld32(stq+8));}
    return v;
}
void same_vertex(const screen_source::Vertex &v,const screen_source::Vertex &w) {
    check(v.x==w.x && v.y==w.y && v.z==w.z && v.rgba==w.rgba && v.fog==w.fog,"effect position/color/fog changed");
    check(std::bit_cast<unsigned>(v.s)==std::bit_cast<unsigned>(w.s) && std::bit_cast<unsigned>(v.t)==std::bit_cast<unsigned>(w.t) &&
          std::bit_cast<unsigned>(v.q)==std::bit_cast<unsigned>(w.q),"effect perspective interpolation changed");
}
using Triangle=std::array<screen_source::Vertex,3>;
std::vector<Triangle> triangles() {
    std::vector<Triangle> result;
    for(const auto &d:draws)if(!d.material_only) {
        if(d.topology==scene_source::WorldTopology::triangles)result.push_back({d.vertices[0],d.vertices[1],d.vertices[2]});
        else if(d.topology==scene_source::WorldTopology::fan) {
            for(unsigned i=2;i<d.count;++i)result.push_back({d.vertices[0],d.vertices[i-1],d.vertices[i]});
        } else throw std::runtime_error("unexpected effect native topology");
    }
    return result;
}
void same(const std::vector<Triangle> &expected) {
    auto got=triangles();check(got.size()==expected.size(),"effect triangle count changed");
    for(unsigned i=0;i<got.size();++i)for(unsigned j=0;j<3;++j)same_vertex(expected[i][j],got[i][j]);
}
Cpu grid_setup(bool native,unsigned w,unsigned h,unsigned variation,bool indexed=false,unsigned selected=25) {
    image_index=indexed?selected:824;setup(native,variation,variation&2);
    const auto frame=stack-272;auto c=registers(frame,176);
    c.r[18].d[0]=owner;c.r[30].d[0]=frame;c.r[20].d[0]=w;c.r[22].d[0]=h;c.r[17].d[0]=0;
    st32(frame+148,env);st32(frame+152,vertices);st32(frame+156,frame);
    st32(owner+112,w-1);st32(owner+116,h-1);st32(owner+120,indexed?10000+selected:7);
    for(unsigned i=0;i<4;++i)st32(frame+48+4*i,variation*31+i*47+17);
    for(unsigned i=0;i<w*h;++i) {
        st32(vertices+32*i,27000+101*i+variation);st32(vertices+32*i+4,30000+17*i);
        st32(vertices+32*i+8,0x7f000000u+117*i);st32(vertices+32*i+12,((variation*13+i*19)&255)<<4);
        if((variation&4) && i%4==2)st32(vertices+32*i+12,ld32(vertices+32*i+12)|32768);
        st32(vertices+32*i+16,std::bit_cast<unsigned>(.125f*(i+1)));
        st32(vertices+32*i+20,std::bit_cast<unsigned>(.25f*(i+1)));
        st32(vertices+32*i+24,std::bit_cast<unsigned>(.5f+.25f*(i%4)));
    }
    if(w>=h){c.pc=0x181adc;c.r[14].d[0]=ld32(owner+120);}else{c.pc=0x181dd0;c.r[14].d[0]=ld32(owner+120);}
    return c;
}
std::vector<Triangle> grid_expected(unsigned end) {
    std::vector<Triangle> result;
    for(unsigned at=output;at<end;) {
        const auto count=ld64(at+32)&32767;
        check((ld64(at)>>47&2047)==0x7c,"raw grid material witness");
        std::vector<screen_source::Vertex> v;
        for(unsigned i=0;i<count;++i) {
            const auto p=at+48+i*48;v.push_back(read_point(p+32,p+16,p,true));
            if(i>=2 && !(ld32(p+44)&32768))
                result.push_back({v[i-(i&1?1:2)],v[i-(i&1?2:1)],v[i]});
        }
        at+=48+48*count;
    }
    return result;
}
void grid_cases() {
    for(auto size:std::array<std::pair<unsigned,unsigned>,5>{{{2,2},{5,3},{3,5},{1,4},{4,1}}})for(unsigned v=0;v<8;++v)for(bool indexed:{false,true}) {
        auto raw=grid_setup(false,size.first,size.second,v,indexed);run(raw,0);
        auto expected=grid_expected(ld32(env));auto old_calls=calls;
        auto c=grid_setup(true,size.first,size.second,v,indexed);run(c,0);
        same(expected);check(calls==native_image_fixture::source_calls(old_calls),"grid callback order changed");
        check(c.r[29].w[0]==stack,"grid return stack changed");
        for(const auto &d:draws)check(d.fog && d.smooth && d.blend && !d.fixed_uv && d.texture.image==scene_source::ImageSource{descriptor(),0,0},"grid style/image owner");
        unchanged_output();++samples;
    }
    for(const bool column:{false,true}) {
        // 138 independently authored triangles fit the retail packet budget.
        const unsigned w=column ? 2 : 70,h=column ? 70 : 2;
        auto raw=grid_setup(false,w,h,0,true);run(raw,0);
        auto reference=grid_expected(ld32(env));
        auto c=grid_setup(true,w,h,0,true);run(c,0);
        same(reference);
        check(reference.size()==138 && strip_publications==1,"grid duplicated section publication");
        // A larger native grid crosses the section bound at 180 source pairs.
        c=grid_setup(true,column ? 2 : 200,column ? 200 : 2,0,true);run(c,0);
        auto large=triangles();
        check(large.size()==398 && strip_publications==2,"grid split lost bounded ownership");
        for(unsigned i=0;i<large.size();++i) {
            const auto final_pair=1+i/2,side=i%2;
            const auto element=column ? final_pair*2+side : final_pair+200*side;
            check(large[i][2].x==((27000+101*element)&65535u),"grid section lost provoking vertex");
        }
        ++samples;
    }
    for(bool columns:{false,true}) {
        const int cost=columns ? 31 : 30;
        for(int budget:{-1,0,cost-1,cost,2*cost}) {
            auto c=grid_setup(true,8,8,0,true);
            if(columns){c.r[22].d[0]=8;c.r[23].d[0]=image_index;}
            else c.r[22].d[0]=image_index;
            set32(c.r[11],1);c.budget=budget;
            mesh_source::grid_section(c,columns);
            const auto pairs=unsigned(std::max(budget,0)/cost+1);
            check(c.r[11].d[0]==1+pairs && c.budget==budget-int(pairs)*cost,
                  "grid crossed its source preemption point");
            check(triangles().size()==2*pairs,"grid admitted geometry after its source safe point");
        }
    }
    auto raw=grid_setup(false,4,3,7,true);run(raw,0);auto expected=grid_expected(ld32(env));auto old_calls=calls;
    auto c=grid_setup(true,4,3,7,true);yield_each=suspend_each=round_trip=true;run(c,0);
    same(expected);
    // Restoring RAM discards producer readiness. Additional immutable source
    // publications are permitted; all non-image callbacks preserve order.
    auto old_nonimage=native_image_fixture::source_calls(old_calls),new_nonimage=calls;
    const auto image_call=[](const auto &call){return call.pc==0x10cbd4 || call.pc==0x10cd80;};
    std::erase_if(old_nonimage,image_call);std::erase_if(new_nonimage,image_call);
    check(new_nonimage==old_nonimage,"grid suspension duplicated source callbacks");unchanged_output();++samples;
}
Cpu polygon_setup(bool native,unsigned variation,bool retained=false,unsigned selected=25) {
    image_index=selected;setup(native,variation,variation&2);
    const auto frame=stack-(native?336:176);auto c=registers(frame,80);
    c.r[18].d[0]=owner;c.r[20].d[0]=vertices;c.r[21].d[0]=weights;c.r[22].d[0]=retained;
    st32(owner+84,2);st32(owner+104,records);st32(owner+108,indices);st32(owner+112,image_index);
    st32(owner+176,uvs);st32(owner+180,records+0x1000);st32(records+4,0);
    unsigned at=indices;
    for(unsigned n:{3u,4u}){st16(at,0);st16(at+2,n);at+=4;for(unsigned i=0;i<n;++i){st16(at,i);at+=2;}}
    for(unsigned i=0;i<4;++i) {
        st32(vertices+16*i,27000+47*i+variation);st32(vertices+16*i+4,30000+19*i);
        st32(vertices+16*i+8,0x33000000+237*i);st32(vertices+16*i+12,4080);
        if((variation&4) && i==2)st32(vertices+16*i+12,36848);
        st32(weights+4*i,std::bit_cast<unsigned>(.25f*(i+1)));
    }
    for(unsigned i=0;i<8;++i) {
        const auto uv=uvs+0x100+16*i;st32(uvs+4*i,uv);
        for(unsigned j=0;j<3;++j)st32(uv+4*j,std::bit_cast<unsigned>(.125f*(i+j+1)));
    }
    c.pc=0x1ccb54;return c;
}
std::vector<Triangle> polygon_expected(unsigned end) {
    std::vector<Triangle> result;
    for(unsigned at=output;at<end;) {
        const auto count=(ld64(at)>>60)-1;check(count==9 || count==12,"raw polygon extent");
        const unsigned n=count/3;std::array<screen_source::Vertex,4> v;
        for(unsigned i=0;i<n;++i)v[i]=read_point(at+64+48*i,at+48+48*i,at+32+48*i,true);
        result.push_back({v[0],v[1],v[2]});if(n==4)result.push_back({v[0],v[2],v[3]});
        at+=32+n*48;
    }
    return result;
}
void polygon_cases() {
    for(unsigned v=0;v<8;++v) {
        auto raw=polygon_setup(false,v);run(raw,1);auto expected=polygon_expected(ld32(0xade9c0));auto old_calls=calls;
        const auto vu=raw.vu0;
        auto c=polygon_setup(true,v);run(c,1);
        same(expected);check(calls==native_image_fixture::source_calls(old_calls),"polygon resource callback order changed");
        check(c.r[29].w[0]==stack,"polygon source frame changed");
        check(!std::memcmp(&c.vu0,&vu,sizeof(vu)),"polygon VU side effects changed");unchanged_output();++samples;
    }
    auto raw=polygon_setup(false,3);run(raw,1);auto expected=polygon_expected(ld32(0xade9c0));auto old_calls=calls;
    auto c=polygon_setup(true,3);yield_each=suspend_each=round_trip=true;run(c,1);
    same(expected);
    auto old_nonimage=native_image_fixture::source_calls(old_calls),new_nonimage=calls;
    const auto image_call=[](const auto &call){return call.pc==0x10cbd4 || call.pc==0x10cd80;};
    std::erase_if(old_nonimage,image_call);std::erase_if(new_nonimage,image_call);
    check(new_nonimage==old_nonimage,"polygon suspension changed callbacks");unchanged_output();++samples;
    // The alternate source branch owns retained sortable geometry records.
    raw=polygon_setup(false,0,true);run(raw,1);old_calls=calls;
    std::array<unsigned char,416> before{};std::memcpy(before.data(),g_ram+records+0x1000,before.size());
    c=polygon_setup(true,0,true);run(c,1);
    check(draws.empty() && calls==native_image_fixture::source_calls(old_calls),"retained geometry published early");
    check(!std::memcmp(before.data(),g_ram+records+0x1000,before.size()),"retained source geometry changed");unchanged_output();++samples;
}
Cpu sorted_setup(bool native,unsigned variation) {
    setup(native,variation);const auto frame=stack-12768;auto c=registers(frame,12688);
    c.r[21].d[0]=owner;c.r[22].d[0]=owner+0x100;c.r[20].d[0]=vertices;c.r[19].d[0]=weights;
    c.r[23].d[0]=indices;c.r[17].d[0]=records;c.r[15].d[0]=1;c.r[30].d[0]=0xffffffffff515151ull;
    st16(owner+0x100+24,variation);
    for(unsigned i=0;i<81;++i) {
        for(unsigned j=0;j<4;++j)st32(vertices+16*i+4*j,19+97*i+31*j+variation);
        st32(weights+16*i,27000+47*i+variation);st32(weights+16*i+4,30000+19*i);
        st32(weights+16*i+8,0xf0000000u+237*i);st32(weights+16*i+12,0);
    }
    for(unsigned i=0;i<156;++i)for(unsigned j=0;j<3;++j)st16(indices+6*i+2*j,(i*7+j*19)%81);
    for(unsigned i=0;i<4;++i) {st32(records+16*i,i==3?0:records+16*i+16);st32(records+16*i+4,i==2?0:1);st32(records+16*i+8,i==3?155:17*i);}
    c.pc=0x1df8ec;return c;
}
std::vector<Triangle> sorted_expected(unsigned end) {
    std::vector<Triangle> result;
    for(unsigned at=output;at<end;at+=112) {
        check((ld64(at)>>47&2047)==0x4b,"raw sorted triangle style");
        Triangle v;for(unsigned i=0;i<3;++i)v[i]=read_point(at+32+32*i,at+16+32*i);result.push_back(v);
    }
    return result;
}
void authored_depth_cases() {
    constexpr auto frame=stack-12768;
    std::vector<Triangle> expected;
    std::vector<std::pair<unsigned,int>> safe_points;
    std::vector<std::vector<std::uint8_t>> frames;
    std::vector<std::pair<unsigned,unsigned>> cursors;
    for(unsigned pattern=0;pattern<4;++pattern) for(unsigned mode=0;mode<6;++mode) {
        // Modes 2/3 resume a retail checkpoint during insertion/traversal.
        // Modes 4/5 resume a native traversal after F8 or a second EE invocation.
        auto cpu=sorted_setup(mode==1 || mode>=4,pattern);
        Cpu nested{};
        if(!mode){frames.clear();cursors.clear();}
        unsigned prefix=0,old_cursor=0,old_capacity=0;
        bool switched=false,edited=false;
        const auto prior_index=ld16(mesh_source::depth_effect::face_table+2);
        for(unsigned i=0;i<81;++i) {
            std::memcpy(g_ram+frame+16+16*i,g_ram+vertices+16*i,16);
            std::memcpy(g_ram+frame+1312+16*i,g_ram+weights+16*i,16);
            // Ties, negative keys, and both endpoints of the clipping range.
            st32(frame+1320+16*i,pattern==0 ? 40u : (i%4==0 ? 0xfffffff0u : i%4==1 ? 6400u : (i*167u)%5200u));
        }
        for(unsigned i=0;i<1024;++i) {
            st32(frame+4496+8*i,i==1023 ? 0u : frame+4496+8*(i+1));
            st32(frame+4500+8*i,0);
        }
        cpu.r[6].d[0]=mesh_source::depth_effect::face_table;
        cpu.r[4].d[0]=12;cpu.r[5].d[0]=1;cpu.r[16].d[0]=0;
        cpu.pc=0x1df800;
        yield_each=true;
        std::vector<std::pair<unsigned,int>> checkpoints;
        for(unsigned step=0;step<3000;++step) {
            // The original 512-qword emitter may hand completed work off
            // between these slices. Leave its output pointer continuous.
            if(!native_mode)st32(env+48,0);
            cpu.budget=pattern==2 ? int(20+(step*31)%213) : 1100;
            invoke(cpu,2);
            checkpoints.emplace_back(cpu.pc,cpu.budget);
            const auto memory=std::span(g_ram+frame+2624,12688u-2624);
            if(!mode) {
                frames.emplace_back(memory.begin(),memory.end());
                cursors.emplace_back(cpu.r[17].w[0],cpu.r[15].w[0]);
            } else {
                check(std::ranges::equal(memory,frames.at(step)),"depth effect changed checkpoint RAM");
                if((cpu.pc&~kUnwind)==0x1df8ec)
                    check(cursors.at(step)==std::pair(cpu.r[17].w[0],cpu.r[15].w[0]),"depth effect changed guest scheduling cursor");
            }
            if(cpu.pc==returned)break;
            check(cpu.pc&kUnwind,"depth effect lost source continuation");
            cpu.pc&=~kUnwind;
            if(!switched && ((mode==2 && cpu.pc==0x1df818 && cpu.r[16].w[0]>40) ||
                            (mode==3 && cpu.pc==0x1df8ec && ld32(env)>output) ||
                            (mode==4 && cpu.pc==0x1df8ec && !draws.empty()))) {
                auto saved=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
                auto registers=cpu;
                cpu={};std::memset(g_ram,0,kRamSize);
                std::memcpy(g_ram,saved.data(),saved.size());cpu=registers;
                source_memory_revision::replace_ram(g_ram);
                old_cursor=ld32(env);old_capacity=ld32(env+48);
                prefix=unsigned(sorted_expected(old_cursor).size());
                native_mode=true;switched=true;
            }
            if(mode==5 && !switched && cpu.pc==0x1df8ec && !draws.empty()) {
                constexpr auto other=frame-16384;
                std::memcpy(g_ram+other,g_ram+frame,2624);
                std::memset(g_ram+other+2624,0,12688-2624);
                for(unsigned i=0;i<1024;++i)
                    st32(other+4496+8*i,i==1023 ? 0 : other+4496+8*(i+1));
                nested=registers(other,12688);
                nested.r[6].d[0]=mesh_source::depth_effect::face_table;
                nested.r[4].d[0]=12;nested.r[5].d[0]=1;nested.r[16].d[0]=0;
                nested.r[21].d[0]=owner;nested.r[22].d[0]=owner+0x200;
                nested.pc=0x1df800;nested.budget=80;
                invoke(nested,2);
                check(nested.pc==(0x1df818|kUnwind) && !mesh_source::depth_effect::current(cpu),
                      "nested source failed to displace the suspended invocation");
                nested.pc&=~kUnwind;
                switched=true;
            }
            if(pattern==3 && !edited && cpu.pc==0x1df8ec && step>12) {
                st16(mesh_source::depth_effect::face_table+2,(prior_index+7)%81);
                edited=true;
            }
            if(pattern==2 && step%7==4)source_memory_revision::replace_ram(g_ram);
        }
        check(cpu.pc==returned && ld16(owner+0x100+24)==pattern+1,"depth effect did not advance its guest owner");
        st16(mesh_source::depth_effect::face_table+2,prior_index);
        if(!mode){expected=sorted_expected(ld32(env));safe_points=std::move(checkpoints);}
        else {
            check(expected.size()==156 && safe_points==checkpoints,"depth effect scheduler changed");
            if(mode>1)check(switched,"retail save never entered selected depth checkpoint");
            same(std::vector<Triangle>(expected.begin()+prefix,expected.end()));
            if(mode==1 || mode>=4)unchanged_output();
            else check(ld32(env)==old_cursor && ld32(env+48)==old_capacity,"loaded writer cursor changed");
            if(mode==5) {
                draws.clear();
                yield_each=false;nested.budget=1000000;
                run(nested,2);
                check(draws.size()==156 && ld16(owner+0x200+24)==1,"interrupted nested source did not finish");
            }
            ++samples;
        }
    }
}
// A binary from the transitional PR used a tagged scratch frame. Continue
// from the middle of its one equal-depth bucket after replacing the EE image.
void tagged_depth_checkpoint() {
    namespace d=mesh_source::depth_effect;
    auto cpu=sorted_setup(true,1);
    constexpr unsigned frame=stack-12768,ordinal=77,bucket=12;
    auto heads=frame+d::bucket_offset,ledger=frame+d::face_offset;
    cpu.r[23].d[0]=d::face_table;cpu.r[17].d[0]=heads+bucket*8;
    for(unsigned i=0;i<d::Mesh::faces;++i)st32(ledger+12*i,bucket);
    st32(ledger+4,d::old_tag);st32(ledger+8,ordinal);st32(ledger+20,ordinal+1);
    st32(heads+bucket*8+4,d::Mesh::faces);
    std::vector<Triangle> suffix;
    for(unsigned i=ordinal;i<d::Mesh::faces;++i) {
        Triangle triangle;
        for(unsigned p=0;p<3;++p)triangle[p]=mesh_source::sorted_vertex(cpu,
            ld16(d::face_table+6*(d::Mesh::faces-1-i)+2*p));
        suffix.push_back(triangle);
    }
    source_memory_revision::replace_ram(g_ram);
    run(cpu,2);same(suffix);
    check(cpu.pc==returned && ld16(owner+0x100+24)==2,"tagged depth checkpoint did not finish");
    ++samples;
}
void sorted_cases() {
    for(unsigned v=0;v<16;++v) {
        auto raw=sorted_setup(false,v);run(raw,2);auto expected=sorted_expected(ld32(env));const auto budget=raw.budget;
        auto c=sorted_setup(true,v);run(c,2);
        same(expected);check(c.budget==budget,"sorted triangle nominal source cost changed");
        check(ld16(owner+0x100+24)==v+1 && c.r[29].w[0]==stack,"sorted effect tick/return changed");unchanged_output();++samples;
    }
    auto raw=sorted_setup(false,7);run(raw,2);auto expected=sorted_expected(ld32(env));
    auto c=sorted_setup(true,7);yield_each=round_trip=true;run(c,2);
    same(expected);unchanged_output();++samples;
    // The retail writer can hold 73 faces before it calls its graphics
    // capacity callback. Observe all 156 source nodes at their retail safe
    // points and drain that counter between nodes while retaining packet bytes.
    const auto full_list=[](bool native) {
        auto c=sorted_setup(native,3);
        for(unsigned i=0;i<156;++i) {
            st32(records+16*i,i+1<156 ? records+16*(i+1) : 0);
            st32(records+16*i+4,1);
            st32(records+16*i+8,(155-i));
        }
        return c;
    };
    const auto retail_nodes=[](Cpu &cpu,unsigned nodes) {
        int spent=0;
        yield_each=true;
        for(unsigned i=0;i<nodes;++i) {
            st32(env+48,0);cpu.budget=-1;invoke(cpu,2);
            spent+=-1-cpu.budget;
            if(i+1<nodes) {
                check(cpu.pc==(0x1df8ecu|kUnwind),"retail sorted checkpoint");
                cpu.pc&=~kUnwind;
            }
        }
        check(cpu.pc==returned,"retail sorted list did not finish");
        return spent;
    };
    raw=full_list(false);retail_nodes(raw,156);
    expected=sorted_expected(ld32(env));
    c=full_list(true);run(c,2);
    same(expected);
    check(expected.size()==156 && indexed_publications==1 && indexed_vertices==81 && !individual_publications,
          "sorted section duplicated publication or projected point");
    check(ld16(owner+0x100+24)==4,"sorted list advanced tick incorrectly");

    // Exercise mixed 54/4-cycle visible/sentinel visits, including equality
    // at zero. Capture the next flag, link and budget at the retail safe point.
    for(int budget:{-1,0,53,54,55,107,108,109,111,112,113,165,166}) {
        const auto stop=[&](bool native) {
            auto cpu=sorted_setup(native,7);
            yield_each=true;cpu.budget=budget;invoke(cpu,2);
            return cpu;
        };
        raw=stop(false);expected=sorted_expected(ld32(env));
        c=stop(true);
        same(expected);
        check(c.pc==raw.pc && c.r[15].d[0]==raw.r[15].d[0] && c.r[17].d[0]==raw.r[17].d[0] &&
              c.budget==raw.budget,"sorted safe point or source register changed");
        if(expected.size()==1)check(individual_publications==1 && !indexed_publications,
                                   "one sorted triangle unnecessarily allocated a section");
    }
    // 12EC28 links 1024 zero-flag bucket heads; 1DF818 prepends
    // twelve-byte face nodes to those chains. Spread faces across the
    // whole depth range, including both extremes.
    const auto sparse=[](bool native) {
        auto c=sorted_setup(native,7);
        for(unsigned i=0;i<1024;++i) {
            st32(records+8*i,i+1<1024 ? records+8*(i+1) : 0);
            st32(records+8*i+4,0);
        }
        for(unsigned i=0;i<156;++i) {
            const auto bucket=records+8*(i*1023/155),face=records+8192+12*i;
            st32(face,ld32(bucket));st32(face+4,1);st32(face+8,155-i);
            st32(bucket,face);
        }
        c.r[15].d[0]=0;
        return c;
    };
    raw=sparse(false);const auto spent=retail_nodes(raw,1180);
    expected=sorted_expected(ld32(env));
    c=sparse(true);const auto budget=c.budget;run(c,2);same(expected);
    check(expected.size()==156 && c.budget==budget-spent && indexed_publications==1 &&
          indexed_vertices==81 && !individual_publications,"sparse sorted buckets changed order, timing or ownership");
    c=sorted_setup(true,7);
    st32(records+4,0);st32(records+20,0);st32(records+52,0);c.r[15].d[0]=0;
    run(c,2);
    check(draws.empty() && !indexed_publications && !individual_publications,"empty buckets produced geometry");
    ++samples;
}
void capture_cases() {
    using namespace ::at1;
    for(unsigned index:{2u,3u,4u})for(unsigned width:{256u,512u}) {
        auto offscreen=surface_resources::create(0xface,scene_source::world_epoch.load(),
            {width,256,display_resources::ColorFormat::rgba8,display_resources::DepthFormat::unsigned16});
        if(index!=4) {
            at1_display_source::owner.initialize(owner,scene_source::world_epoch.load(),{width,256},{width,256,true,false});
            at1_display_source::owner.bind_texture_color(index-2,index-2);
        }
        const std::shared_ptr<const void> lease=index==4?std::static_pointer_cast<const void>(offscreen):
            std::static_pointer_cast<const void>(at1_display_source::owner.current());
        const auto surface=index==4?offscreen->color.value:at1_display_source::owner.current()->colors[index-2].value;
        const auto select=[&] {
            if(index==4)at1_surface_source::select_texture(offscreen);
            // The captured owner supplies both sampler extent and immutable
            // surface. No retired descriptor bytes may select its resource.
            const auto sampler=ld64(descriptor()+32);
            std::memset(g_ram+descriptor(),0xa5,at1_texture_manager::stride);
            if(index!=4)st64(descriptor()+32,sampler);
        };
        const auto validate=[&] {
            for(const auto &d:draws)check(d.texture.surface==surface && d.surface_lease==lease &&
                !d.texture.image && !d.texture.palette,"captured effect lost its explicit lease");
            check(!draws.empty(),"captured effect emitted no native geometry");
        };
        for(auto size:std::array<std::pair<unsigned,unsigned>,2>{{{4,3},{3,4}}}) {
            auto raw=grid_setup(false,size.first,size.second,0,true,index);run(raw,0);
            auto expected=grid_expected(ld32(env));
            auto c=grid_setup(true,size.first,size.second,0,true,index);select();run(c,0);
            same(expected);validate();unchanged_output();++samples;
        }
        auto raw=polygon_setup(false,0,false,index);run(raw,1);
        auto expected=polygon_expected(ld32(0xade9c0));
        auto c=polygon_setup(true,0,false,index);select();run(c,1);
        same(expected);validate();unchanged_output();++samples;
    }
}
template<class F> void rejects(F action) {bool failed{};try{action();}catch(const std::runtime_error&){failed=true;}check(failed,"unowned effect work accepted");}
void guards() {
    auto c=grid_setup(true,3,2,0);accept=false;rejects([&]{run(c,0);});check(draws.empty(),"refused work replayed");
    c=polygon_setup(true,0);const auto saved=ld32(0x1cc874);st32(0x1cc874,saved^4);rejects([&]{run(c,1);});st32(0x1cc874,saved);
    c=polygon_setup(true,0);run(c,1);check(!draws.empty(),"code repair did not invalidate source proof");
    c=sorted_setup(true,0);const auto tag=ld64(0xa23d80);st64(0xa23d80,tag^64);rejects([&]{run(c,2);});st64(0xa23d80,tag);
    c=sorted_setup(true,0);run(c,2);check(draws.size()==3,"tag repair did not invalidate source proof");
    c.pc=0x1df920;rejects([&]{invoke(c,2);});++samples;
}
}
int main(int argc,char **argv) {
    try {
        check(argc==2,"ELF input");std::ifstream input(argv[1],std::ios::binary);
        std::vector<char> elf((std::istreambuf_iterator<char>(input)),{});check(elf.size()==9974324,"retail ELF size");
        std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
        grid_cases();polygon_cases();sorted_cases();authored_depth_cases();tagged_depth_checkpoint();capture_cases();guards();
        std::printf("PASS effect mesh: %u cases, %u checks, %u source suspensions\n",samples,checks,suspensions);return 0;
    } catch(const std::exception &error) {std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}
}
