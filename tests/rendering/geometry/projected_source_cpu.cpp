#include "at1_projected_source.hpp"
#include "../../native_image_source_fixture.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned record=0x1c00000,object=0x1b00000,env=0x1b01000,output=0x1800000,stack=0x1f00000,returned=0x12345678;
constexpr unsigned image_index=12,descriptor=0xadeae0+320*image_index;
std::vector<screen_source::Draw> draws;
struct Call {unsigned pc,a,b;bool operator==(const Call&) const=default;};
std::vector<Call> calls;
int thread_id=1;
bool late_event{},stop_stq{};
bool native_mode{},accept=true,preempt_once{},suspend_once{};
void check(bool value,const char *why) {if(!value)throw std::runtime_error(why);}
bool publish(Cpu&,const screen_source::Draw &draw) {if(!accept)return false;draws.push_back(draw);return true;}
}
namespace ps2::kernel {int current_thread(){return thread_id;}bool in_handler(){return false;}}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint64_t slow_ld64(unsigned) {throw std::runtime_error("unexpected source MMIO read");}
std::uint32_t slow_ld32(unsigned a) {return slow_ld64(a);}
std::uint16_t slow_ld16(unsigned a) {return slow_ld64(a);}
std::uint8_t slow_ld8(unsigned a) {return slow_ld64(a);}
void slow_st64(unsigned,std::uint64_t) {throw std::runtime_error("source attempted raw graphics transfer");}
void slow_st32(unsigned a,std::uint32_t v) {slow_st64(a,v);}
void slow_st16(unsigned a,std::uint16_t v) {slow_st64(a,v);}
void slow_st8(unsigned a,std::uint8_t v) {slow_st64(a,v);}
void slow_ld128(unsigned,Reg128&) {throw std::runtime_error("source attempted raw FIFO read");}
void slow_st128(unsigned,const Reg128&) {throw std::runtime_error("source attempted raw FIFO write");}
bool preempt(Cpu &c) {
    if(stop_stq && c.r[13].w[0]>=output && c.r[13].w[0]<output+224) {
        stop_stq=false;return true;
    }
    return std::exchange(preempt_once,false);
}
void breakpoint(Cpu&,unsigned) {throw std::runtime_error("source breakpoint");}
}
#include "projected_source_oracle.inc"
namespace proof {
using namespace ps2;
void unit_0001(Cpu&,unsigned,unsigned) {throw std::runtime_error("projected source retained a capacity flush");}
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    unsigned pc{};
    switch(entry) {case 209:pc=0x10e194;break;case 175:pc=0x10d954;break;
                  case 92:pc=0x10cbd4;break;case 108:pc=0x10cd80;break;
                  default:throw std::runtime_error("unexpected source resource callback");}
    calls.push_back({pc,c.r[4].w[0],c.r[5].w[0]});
    if(late_event){preempt_once=true;c.budget=-100;}
    if(native_mode)native_image_fixture::complete(pc,descriptor);
    // The test boundary owns upload completion. Actual source call sites,
    // selection predicates, order and suspension continuations execute above.
    if(pc==0x10e194)st32(0xc26534,c.r[5].w[0]);
    if(pc==0x10cd80)st16(descriptor+306,ld16(descriptor+304));
    c.pc=std::exchange(suspend_once,false)?pc:c.r[31].w[0];
}
void unit_0015(Cpu &c,unsigned entry,unsigned depth) {
    (native_mode?oracle::native0015:oracle::raw0015)(c,pc_0015(entry),depth);
}
void unit_0016(Cpu &c,unsigned entry,unsigned depth) {
    const auto pc=pc_0016(entry);
    if(pc>=0x15873c && pc<0x15884c)oracle::projector(c,pc,depth);
    else (native_mode?oracle::native0016:oracle::raw0016)(c,pc,depth);
}
}
namespace {
constexpr std::array authors{0x155634u,0x155b64u,0x155c58u,0x156b64u,0x1571b4u,0x157fc8u,0x15811cu};
unsigned count(unsigned owner) {return owner==0x155c58 || owner==0x156b64 || owner==0x15811c?4:2;}
unsigned input_offset(unsigned owner) {
    switch(owner) {case 0x155634:return 32;case 0x155b64:case 0x155c58:return 16;
                  case 0x156b64:case 0x15811c:return 80;case 0x1571b4:return 48;case 0x157fc8:return 32;}
    throw std::runtime_error("source owner");
}
void setup(unsigned owner,unsigned variation=0,bool outside=false) {
    draws.clear();calls.clear();accept=true;suspend_once=false;preempt_once=false;
    std::memset(g_ram+record,0,512);std::memset(g_ram+env,0xa5,128);std::memset(g_ram+output,0xa5,2048);
    st32(object,env);st32(env,output);st32(env+4,output);st32(env+48,0);
    st32(descriptor,0x80000000u);st32(descriptor+4,0);st16(descriptor+16,0);
    st64(descriptor+32,0x123u|(1ull<<14)|(4ull<<26)|(4ull<<30)|(1ull<<34));
    st16(descriptor+304,3);st16(descriptor+306,3);
    for(unsigned i=0;i<4;++i)st32(record+4*i,(37+variation+31*i)&255);
    if(owner==0x155634)for(unsigned i=0;i<4;++i)st32(record+16+4*i,(51+variation+17*i)&255);
    if(owner==0x155c58)for(unsigned i=0;i<4;++i)st32(record+4*i,0x80604020u+variation+0x1010101*i);
    if(owner==0x156b64) {
        st32(record+144,image_index);st32(record+148,7);
        for(unsigned i=0;i<4;++i) {
            st32(record+16+16*i,std::bit_cast<unsigned>(.125f*(i+1)));
            st32(record+20+16*i,std::bit_cast<unsigned>(.25f*(i+1)));
            st32(record+24+16*i,std::bit_cast<unsigned>(1.f));
        }
    }
    if(owner==0x1571b4) {st16(record+80,image_index);st8(record+82,variation&1);}
    if(owner==0x155634)st32(record+64,variation&1);
    if(owner==0x155b64)st32(record+48,variation&1);
    if(owner==0x1571b4 || owner==0x157fc8 || owner==0x15811c)for(unsigned i=0;i<count(owner);++i) {
        const auto uv=record+16+(owner==0x157fc8?32:16)*i;
        st32(uv,0x80000000u+17+variation+31*i);st32(uv+4,0xfffffff0u+variation+17*i);
    }
    for(unsigned i=0;i<count(owner);++i) {
        const auto at=record+input_offset(owner)+(owner==0x157fc8?32:16)*i;
        const bool integer=owner==0x157fc8 || owner==0x15811c;
        const float w=owner==0x156b64?float(i+1):1.f;
        const float x=outside?-100.f:float(1740+variation+43*i)*w;
        const float y=float(1830+variation+31*i)*w,z=float(200+37*i)*w;
        const float values[]{x,y,z,w};
        for(unsigned j=0;j<4;++j)st32(at+4*j,integer?unsigned(std::int32_t(values[j])):std::bit_cast<unsigned>(values[j]));
    }
    screen_source::submit.store(publish);
    at1_surface_source::clear();at1_surface_source::select_texture(0x56781234,std::make_shared<unsigned>(7));
}
Cpu registers() {
    Cpu c{};for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234000000000000ull+i;c.r[i].d[1]=0x5678000000000000ull+i;}
    c.r[4].d[0]=object;c.r[5].d[0]=record;c.r[6].d[0]=ld64(descriptor+32);c.r[29].d[0]=stack;c.r[31].d[0]=returned;
    c.vu0.vf[0].w[3]=std::bit_cast<unsigned>(1.f);
    for(unsigned i=0;i<4;++i)c.vu0.vf[20+i].w[i]=std::bit_cast<unsigned>(1.f);
    c.budget=1000000;return c;
}
void invoke(Cpu &c,unsigned pc,bool native) {
    native_mode=native;
    if(native && (pc==0x156b64 || pc==0x1571b4))native_image_fixture::seed(descriptor);
    if(pc>=0x15873c && pc<0x15884c)oracle::projector(c,pc);
    else if(pc<0x158000)(native?oracle::native0015:oracle::raw0015)(c,pc,0);
    else (native?oracle::native0016:oracle::raw0016)(c,pc,0);
}
unsigned rgba(unsigned at) {unsigned out{};for(unsigned i=0;i<4;++i)out|=(ld32(at+4*i)&255u)<<(8*i);return out;}
screen_source::Draw emitted(unsigned owner) {
    screen_source::Draw out;
    auto primitive=unsigned(ld64(output)>>47)&2047u;
    if(owner==0x155c58)primitive=unsigned(ld64(output+16));
    out.topology=scene_source::WorldTopology(primitive&7);out.smooth=primitive&8;out.textured=primitive&16;
    out.fog=primitive&32;out.blend=primitive&64;out.antialias=primitive&128;out.fixed_uv=primitive&256;out.context=primitive>>9&1;
    out.count=count(owner);
    for(unsigned i=0;i<out.count;++i) {
        auto &v=out.vertices[i];unsigned xyz{},uv{};
        if(owner==0x155634) {v.rgba=rgba(output+16+i*32);xyz=output+32+i*32;}
        else if(owner==0x155b64) {v.rgba=rgba(output+16);xyz=output+32+i*16;}
        else if(owner==0x155c58) {
            v.rgba=ld32(output+24+i*16);const auto value=ld64(output+32+i*16);
            v.x=value&65535;v.y=value>>16&65535;v.z=value>>32;continue;
        } else if(owner==0x156b64) {
            v.rgba=rgba(output+48+i*48);xyz=output+64+i*48;
            v.s=std::bit_cast<float>(ld32(output+32+i*48));v.t=std::bit_cast<float>(ld32(output+36+i*48));
            v.q=std::bit_cast<float>(ld32(output+40+i*48));
        } else {v.rgba=rgba(output+16);xyz=output+64+i*32;uv=output+48+i*32;}
        v.x=ld32(xyz)&65535;v.y=ld32(xyz+4)&65535;v.z=ld32(xyz+8);
        if(uv){v.u=ld32(uv)&16383;v.v=ld32(uv+4)&16383;}
    }
    return out;
}
void same(const screen_source::Draw &a,const screen_source::Draw &b) {
    check(a.count==b.count && a.context==b.context && a.topology==b.topology,"source topology/context changed");
    check(a.smooth==b.smooth && a.textured==b.textured && a.fog==b.fog && a.blend==b.blend &&
          a.antialias==b.antialias && a.fixed_uv==b.fixed_uv,"source artistic primitive policy changed");
    for(unsigned i=0;i<a.count;++i) {
        const auto &v=a.vertices[i],&w=b.vertices[i];
        check(v.x==w.x && v.y==w.y && v.z==w.z && v.rgba==w.rgba,"source projected geometry or color changed");
        check(v.u==w.u && v.v==w.v && v.s==w.s && v.t==w.t && v.q==w.q,"source texture coordinates changed");
    }
}
void shapes() {
    unsigned samples{};
    for(const auto owner:authors)for(unsigned variation=0;variation<12;++variation)for(bool outside:{false,true}) {
        setup(owner,variation,outside);auto raw=registers();invoke(raw,owner,false);
        const auto has_draw=ld32(env)!=output;screen_source::Draw expected;if(has_draw)expected=emitted(owner);
        const auto expected_calls=native_image_fixture::source_calls(calls);
        setup(owner,variation,outside);auto c=registers();const auto before=c;
        st32(env+48,511);
        invoke(c,owner,true);
        check(c.pc==returned && c.r[29].d[0]==stack,"projected source did not return through its ABI");
        for(unsigned reg=16;reg<=23;++reg)check(!std::memcmp(&before.r[reg],&c.r[reg],sizeof(Reg128)),"callee-saved projected register changed");
        check(calls==expected_calls,"source residency callback order changed");
        check(ld32(env)==output && ld32(env+48)==511,"native projected draw touched output cursor/capacity");
        for(unsigned i=0;i<2048;++i)check(g_ram[output+i]==0xa5,"native projected author generated old output");
        check(draws.size()==unsigned(has_draw),"source projection admission changed");
        if(has_draw)same(expected,draws.front());
        ++samples;
    }
    check(samples==168,"projected source coverage");
}
void resources() {
    for(const auto owner:{0x156b64u,0x1571b4u})for(bool resident:{false,true})for(bool bank:{false,true}) {
        setup(owner);st32(descriptor,resident?0x00050007u:0x80000000u);st16(descriptor+26,29);
        st16(descriptor+16,2);st16(descriptor+304,bank?9:3);
        st64(descriptor+32,0x123u|(1ull<<14)|(0x13ull<<20)|(4ull<<26)|(4ull<<30)|(1ull<<55));
        auto raw=registers();invoke(raw,owner,false);const auto expected_calls=native_image_fixture::source_calls(calls);
        const auto expected=emitted(owner);
        setup(owner);st32(descriptor,resident?0x00050007u:0x80000000u);st16(descriptor+26,29);
        st16(descriptor+16,2);st16(descriptor+304,bank?9:3);
        st64(descriptor+32,0x123u|(1ull<<14)|(0x13ull<<20)|(4ull<<26)|(4ull<<30)|(1ull<<55));
        auto c=registers();invoke(c,owner,true);
        check(draws.size()==1 && calls==expected_calls,"projected image/palette callbacks changed");same(expected,draws.front());
        const auto &texture=draws.front().texture;
        check(texture.image==scene_source::ImageSource{descriptor,0,0} && !texture.surface,"descriptor native image identity");
        check(texture.palette.image==scene_source::ImageSource{descriptor,1,bank?9u:3u},"completed palette bank ownership");
        check(!(texture.tex0&~scene_source::material_texture_fields),"retired texture address leaked into native policy");
    }
    setup(0x157fc8);auto c=registers();invoke(c,0x157fc8,true);
    const auto saved=draws.front();at1_surface_source::clear();
    check(saved.texture.surface==0x56781234 && saved.surface_lease,"projected surface lifetime was not captured");
    for(const auto owner:{0x156b64u,0x1571b4u})for(unsigned alias:{2u,3u,4u}) {
        setup(owner);
        const unsigned capture=at1_texture_manager::descriptors+alias*at1_texture_manager::stride;
        std::memcpy(PS2_RAM+capture,PS2_RAM+descriptor,320);
        st64(capture+32,(6ull<<26)|(5ull<<30)|(1ull<<34));
        if(owner==0x156b64)st32(record+144,alias);else st16(record+80,alias);
        c=registers();invoke(c,owner,false);const auto expected=emitted(owner);
        calls.clear();const auto surface=native_image_fixture::surface(alias,record,64,32);
        c=registers();invoke(c,owner,true);
        check(draws.size()==1 && calls.empty(),"captured projected source retained descriptor callbacks");same(expected,draws.front());
        const auto captured=draws.front();native_image_fixture::retire_surface(record);
        check(captured.texture.surface==surface.id && captured.surface_lease &&
              !captured.texture.image && !captured.texture.palette,"capture slot used descriptor address identity");
    }
}
void suspend() {
    setup(0x156b64);auto raw=registers();invoke(raw,0x156b64,false);const auto expected=emitted(0x156b64);
    setup(0x156b64);auto c=registers();suspend_once=true;invoke(c,0x156b64,true);
    check(draws.empty() && c.pc==0x10cbd4,"source upload did not suspend before publication");
    invoke(c,c.r[31].w[0],true);check(draws.size()==1 && c.pc==returned,"source upload continuation lost draw");same(expected,draws.front());
    setup(0x15811c);c=registers();c.budget=-100;preempt_once=true;invoke(c,0x15811c,true);
    check(draws.empty() && (c.pc&kUnwind),"source projector preemption was lost");
    for(unsigned n=0;c.pc!=returned && n<20;++n) {c.budget=100000;invoke(c,c.pc&~kUnwind,true);}
    check(c.pc==returned && draws.size()==1,"source projector continuation did not complete");
}
void stq_continuation() {
    constexpr unsigned resume=0x156cec;
    for(unsigned pause=1;pause<4;++pause)for(unsigned variation=0;variation<8;++variation) {
        screen_source::Draw expected;
        Cpu suspended{};
        std::array<unsigned,2> edited{};
        for(bool native:{false,true}) {
            setup(0x156b64,variation);
            auto c=registers();
            late_event=true;
            invoke(c,0x156b64,native);
            late_event=false;
            for(unsigned i=1;i<pause;++i) {
                check(c.pc==(resume|kUnwind) && c.r[12].w[0]==i,"missed vertex yield");
                c.budget=-1;preempt_once=true;invoke(c,resume,native);
            }
            check(c.pc==(resume|kUnwind) && c.r[12].w[0]==pause && draws.empty(),"incorrect STQ suspension");
            if(!native)suspended=c;
            else {
                for(auto reg:{8,12,13,14,15})check(c.r[reg].d[0]==suspended.r[reg].d[0] &&
                    c.r[reg].d[1]==suspended.r[reg].d[1],"STQ suspended register mismatch");
                check(!std::memcmp(&c.vu0,&suspended.vu0,sizeof c.vu0) && c.f[0]==suspended.f[0] &&
                      c.budget==suspended.budget,"STQ VU/FPU or event timing mismatch");
                state::Writer out;projected_strip::state(out);
                projected_strip::parked.clear();
                state::Reader in(out.out.data(),out.out.size());projected_strip::state(in);in.require_end();
            }
            // Already emitted XYZ, RGBA and STQ survive later guest stores.
            // Remaining vertices sample the changed lanes when their turn runs.
            const auto sp=c.r[29].w[0];
            st32(sp+16,0x1234);st32(record+16,std::bit_cast<unsigned>(.999f));
            st32(record,0x7b);
            st32(sp+16+pause*16,0x4321);
            std::mt19937 operands(19*variation+pause);
            for(unsigned i=pause;i<4;++i) {
                const int w=int(operands()%65535)-32767;
                st32(sp+28+16*i,unsigned(w ? w : 1));
                for(unsigned lane=0;lane<3;++lane) {
                    const float coordinate=float(int(operands()%65536)-32768)/256.f;
                    st32(record+16+16*i+lane*4,std::bit_cast<unsigned>(coordinate));
                }
            }
            // Descriptor selection finished before the first vertex.
            st32(record+144,UINT32_MAX);
            edited={0x4321,0x7b};
            c.budget=100000;invoke(c,resume,native);
            check(c.pc==returned,"STQ resume failed");
            if(!native)expected=emitted(0x156b64);
            else {
                check(draws.size()==1 && projected_strip::parked.empty(),"duplicate or incomplete STQ");
                same(expected,draws.front());
                check(draws.front().vertices[pause].x==edited[0] &&
                      (draws.front().vertices[pause].rgba&255)==edited[1] &&
                      draws.front().texture.image.object==descriptor,"incorrect resumed sampling");
            }
        }
    }
    for(unsigned index:{2u,3u,4u}) {
        setup(0x156b64);
        const auto object=record+0x500;
        auto original=native_image_fixture::surface(index,object,64,32);
        const auto old_id=original.id;
        std::weak_ptr<const void> old_lease=original.lease;
        original.lease.reset();
        st32(record+144,index);
        auto c=registers();c.budget=-1000;stop_stq=true;invoke(c,0x156b64,true);
        check(c.pc==(resume|kUnwind) && calls.empty(),"surface strip failed to yield");
        native_image_fixture::retire_surface(object);
        const auto replacement=native_image_fixture::surface(index,object,64,32);
        check(old_id!=replacement.id && !old_lease.expired(),"suspended sampler lost the original bank");
        if(index==4) {
            state::Writer out;projected_strip::state(out);projected_strip::parked.clear();
            check(old_lease.expired(),"retired surface survived its last draw");
            state::Reader in(out.out.data(),out.out.size());projected_strip::state(in);
            check(!projected_strip::restore_surface(replacement.id,{}),"restored wrong sampler owner");
            old_lease=projected_strip::restore_surface(old_id,{});
            check(!old_lease.expired(),"restored physical bank lost its strip owner");
        }
        c.budget=100000;invoke(c,resume,true);
        check(draws.size()==1 && draws.front().texture.surface==old_id &&
              draws.front().surface_lease==old_lease.lock(),"rebinding redirected the partial strip");
        draws.clear();check(old_lease.expired(),"completed strip retained the old bank");
    }
    state::Writer old;old.format_version=state::image_receipt_version;projected_strip::state(old);
    check(old.out.empty(),"legacy strip checkpoint offset changed");
    state::Reader legacy(old.out.data(),old.out.size());legacy.format_version=old.format_version;
    projected_strip::state(legacy);legacy.require_end();
}
template<class F> void rejects(F action) {bool failed{};try{action();}catch(const std::runtime_error&){failed=true;}check(failed,"unowned projected work accepted");}
void guards() {
    setup(0x157fc8);at1_surface_source::clear();auto c=registers();rejects([&]{invoke(c,0x157fc8,true);});check(draws.empty(),"missing surface submitted");
    setup(0x156b64);at1_surface_source::clear();st32(record+144,4);c=registers();
    rejects([&]{invoke(c,0x156b64,true);});check(draws.empty(),"unselected capture descriptor submitted");
    setup(0x155634);accept=false;c=registers();rejects([&]{invoke(c,0x155634,true);});
    setup(0x155634);const auto saved=ld32(0x155634);st32(0x155634,saved^4);c=registers();rejects([&]{invoke(c,0x155634,true);});
    st32(0x155634,saved);c=registers();invoke(c,0x155634,true);check(draws.size()==1,"source code repair did not invalidate proof");
    const auto tag=ld64(0x9927f0);st64(0x9927f0,tag^64);c=registers();rejects([&]{invoke(c,0x155634,true);});st64(0x9927f0,tag);
    c=registers();rejects([&]{invoke(c,0x1556b8,true);});
    for(unsigned pc:{0x15573cu,0x15586cu,0x155a04u,0x156440u,0x1566d4u,0x156904u,0x156d74u,0x156fa0u,0x1582e4u,0x158420u,0x1585c0u,0x156c0cu,0x157238u}) {
        c=registers();rejects([&]{invoke(c,pc,true);});
    }
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"arguments");std::ifstream input(argv[1],std::ios::binary);std::vector<char> elf((std::istreambuf_iterator<char>(input)),{});
        check(elf.size()==9974324,"retail ELF input");std::memcpy(ps2::g_ram+0x100000,elf.data()+0x1000,9938616);
        const std::string action=argv[2];if(action=="stq")stq_continuation();else if(action=="shapes")shapes();else if(action=="resources")resources();else if(action=="suspend")suspend();else if(action=="guards")guards();else check(false,"unknown case");
        std::printf("PASS %s\n",argv[2]);return 0;
    } catch(const std::exception &error) {std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}
}
