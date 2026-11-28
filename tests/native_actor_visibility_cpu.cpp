// Runs private original AOT. The texture binding call is an explicit controlled
// boundary; projection, rejection and all three packet writers are original.
#include "at1_widescreen.hpp"
#include "at1_scene_capture.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on = false;
std::uint32_t g_watch_base{}, g_watch_end{};
void watch_hit(unsigned, unsigned, const char*) { throw std::runtime_error("watch"); }
std::uint8_t slow_ld8(unsigned) { throw std::runtime_error("slow read8"); }
std::uint16_t slow_ld16(unsigned) { throw std::runtime_error("slow read16"); }
std::uint32_t slow_ld32(unsigned) { throw std::runtime_error("slow read32"); }
std::uint64_t slow_ld64(unsigned) { throw std::runtime_error("slow read64"); }
void slow_ld128(unsigned, Reg128&) { throw std::runtime_error("slow read128"); }
void slow_st8(unsigned, std::uint8_t) { throw std::runtime_error("slow write8"); }
void slow_st16(unsigned, std::uint16_t) { throw std::runtime_error("slow write16"); }
void slow_st32(unsigned, std::uint32_t) { throw std::runtime_error("slow write32"); }
void slow_st64(unsigned, std::uint64_t) { throw std::runtime_error("slow write64"); }
void slow_st128(unsigned, const Reg128&) { throw std::runtime_error("slow write128"); }
bool preempt(Cpu&) { throw std::runtime_error("preempt"); }
unsigned material_calls{};
void material_call(Cpu &c, unsigned address) {
    if (address != 0x10d954) throw std::runtime_error("unexpected material boundary");
    ++material_calls;
    c.pc = c.r[31].w[0];
}
}
#include "actor_visibility_aot.inc"

namespace {
using namespace ps2;
constexpr unsigned sp=0x1e00000, actor=0x1a00000, component=0x1800000;
constexpr unsigned context=0xd01850, table=0xd11e20, command=0x1700000;
constexpr unsigned scratch=0x70000100;
unsigned checks{};
void check(bool ok, const char *why) { ++checks; if (!ok) throw std::runtime_error(why); }
unsigned bits(float value) { return std::bit_cast<unsigned>(value); }
std::vector<std::uint8_t> initial;
std::uint64_t frame{};
std::uint64_t motion_frame{};
std::uint64_t motion_number() { return motion_frame; }

Cpu projected(unsigned continuation, float x, float y, float width=32, float height=48,
              float w=1, unsigned mirror=0) {
    std::memcpy(g_ram, initial.data(), kRamSize);
    std::memset(g_spr, 0x65, kScratchpadSize);
    store(g_ram+table+4, actor);
    store(g_ram+sp+296, 0x1b5294u);
    store(g_ram+sp+192, 0u);
    store(g_ram+sp+196, 1u);
    store(g_ram+sp+208, 0u);
    store(g_ram+context, command);
    store(g_ram+command, scratch);
    store(g_ram+command+48, 0u);
    store(g_ram+actor+64+144, std::uint64_t(mirror)<<33);
    store(g_ram+actor+64+8, 0x1c00000u); // initialized animation owner for the retail projector fixture
    std::memset(g_ram+component,0,28);
    store(g_ram+component, std::uint16_t(9));
    store(g_ram+component+2, std::uint16_t(17));
    store(g_ram+component+20, 0u);
    std::memset(g_ram+0xadeae0, 0, 320); // Source texture descriptor zero.
    Cpu c{};
    c.pc=0x128f2c;c.budget=10000;c.r[31].w[0]=continuation;
    c.r[29].w[0]=sp;c.r[30].w[0]=context;c.r[20].w[0]=actor+64;
    c.r[19].w[0]=component;c.r[21].w[0]=0;c.r[22].w[0]=32;c.r[23].w[0]=48;
    c.r[4].w[0]=sp+128;c.r[5].w[0]=sp+64;c.r[6].w[0]=continuation==0x127e40?2:4;
    c.vu0.vf[0].w[3]=bits(1);
    c.vu0.vf[20].w[0]=bits(1);c.vu0.vf[21].w[1]=bits(1);c.vu0.vf[22].w[2]=bits(1);
    c.vu0.vf[23].w[0]=bits(1728);c.vu0.vf[23].w[1]=bits(1824);
    c.vu0.vf[23].w[2]=bits(100);c.vu0.vf[23].w[3]=bits(w);
    std::memcpy(g_ram+context+208, &c.vu0.vf[20], 64);
    for (unsigned i=0;i<c.r[6].w[0];++i) {
        const bool right=c.r[6].w[0]==2 ? i==1 : i==1 || i==2;
        const bool bottom=c.r[6].w[0]==2 ? i==1 : i>=2;
        const unsigned p=sp+64+i*16;
        store(g_ram+p,bits(x+(right?width:0)));store(g_ram+p+4,bits(y+(bottom?height:0)));
        store(g_ram+p+8,bits(0));store(g_ram+p+12,bits(1));
    }
    original_projector::run(c);
    check(c.pc==continuation,"original projector continuation");
    material_calls=0;
    return c;
}

bool decision(const Cpu &c, unsigned continuation) {
    const Cpu before=c;
    std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize), spr(g_spr,g_spr+kScratchpadSize);
    const bool visible=at1_widescreen::session().native_sprite_visible(c,continuation);
    check(!std::memcmp(&before,&c,sizeof c),"predicate changed source CPU");
    check(!std::memcmp(ram.data(),g_ram,kRamSize),"predicate changed source RAM");
    check(!std::memcmp(spr.data(),g_spr,kScratchpadSize),"predicate changed scratchpad");
    return visible;
}

std::vector<std::uint8_t> packet(unsigned continuation) {
    const unsigned size=continuation==0x127e40?112:176;
    return {g_spr+256,g_spr+256+size};
}

void verify_motion() {
    namespace motion=at1_scene_capture::actor_motion;
    auto &wide=at1_widescreen::session();
    at1_scene_capture::configure(false,motion_number);
    for(unsigned pc:{0x127e40u,0x128144u,0x1284f8u}) {
        const auto sample=[&](float x,bool render=true,unsigned cel=0,std::span<const std::uint8_t> old={}) {
            check(wide.begin_frame(++frame),"motion source frame");
            auto c=projected(pc,x,96);
            // This slice starts after both prologues. Motion authenticates
            // the saved return of the 127a88 wrapper *and* its field caller;
            // the earlier visibility-only fixture uses just its own seam.
            store(g_ram+sp+296,std::uint64_t(0x127ab0));
            store(g_ram+sp+352,std::uint64_t(0x1b5294));
            if(!old.empty()) std::copy(old.begin(),old.end(),g_spr+256);
            store(g_ram+actor+64+124,cel);
            store(g_ram+0xadeae0+32,0x20157c85ddb09d00ull);
            if(render)motion_actor::run(c);else original_actor::run(c);
            check(material_calls==1,"motion retains one original material call");
            const auto bytes=packet(pc);
            check(ld32(command)==scratch+bytes.size(),"motion retains original scratch allocation");
            for(unsigned i=0;i<(pc==0x127e40?2u:4u);++i)
                check(load<unsigned>(bytes.data()+64+i*32)==ld32(sp+128+i*16),"motion retains projected endpoints");
            wide.finish_frame(frame);
            return bytes;
        };
        ++motion_frame;
        const auto stock=sample(80,false), first=sample(80);
        at1_geometry::Draw a,b;
        check(!motion::decode(stock,b)&&motion::decode(first,a),"private writer supplies native tags, not the stock packet");
        check(a.header.tex0==0x20157c85ddb09d00ull&&a.header.family==unsigned(at1_geometry::Family::actor),"source material and actor family");
        check(a.motion_part==(motion::actor_namespace|(std::uint64_t{motion::max_parts}<<2)),"real actor registry slot and ordered part");
        for(unsigned i=0;i<first.size();i+=4) {
            unsigned mask=0xffffffffu;
            if(i>=32&&i<=44) mask=255u;
            if(i==48||i==52||i==80||i==84) mask=16383u;
            check((load<unsigned>(stock.data()+i)&mask)==(load<unsigned>(first.data()+i)&mask),"modified a live GS operand");
        }
        if(a.header.count==4) {
            const auto first_triangle=motion::triangle(a,0), second_triangle=motion::triangle(a,1);
            check(first_triangle.motion_part!=second_triangle.motion_part&&second_triangle.header.prim==0x153&&
                  first_triangle.vertices[1].x==second_triangle.vertices[0].x&&
                  second_triangle.vertices[2].x==a.vertices[3].x,"strip provenance and actual queue order");
        }
        ++motion_frame;
        check(motion::decode(sample(83),b)&&b.motion_part==a.motion_part&&b.motion_lifetime==a.motion_lifetime&&
              b.vertices[0].x-a.vertices[0].x==3,"consecutive modified retail projections share a lifetime");
        if (a.header.count==2) {
            check(a.header.prim==0x156u && b.header.prim==a.header.prim && a.header.tex0==b.header.tex0,
                "ordinary projector must preserve the authentic fixed-UV sprite and ordered texture binding");
            for (unsigned i=0;i<2;++i)
                check(b.vertices[i].x-a.vertices[i].x==3 && b.vertices[i].y==a.vertices[i].y &&
                      b.vertices[i].u==a.vertices[i].u && b.vertices[i].v==a.vertices[i].v && b.vertices[i].z==a.vertices[i].z,
                      "both real projected sprite corners translate without changing UV or depth");
        }
        ++motion_frame;
        check(motion::decode(sample(84,true,1),b)&&b.motion_lifetime!=a.motion_lifetime,"cel replacement splits actor lifetime");
        const auto cel=b.motion_lifetime;
        ++motion_frame;
        st32(table+4,actor); // even the same value is a registry rewrite, not continuity
        check(motion::decode(sample(85,true,1),b)&&b.motion_lifetime!=cel,"same-address actor reuse splits lifetime");
        const auto stale=sample(85,false,1,first); // stock writer overwrites the stamped words in the same slot
        check(!motion::decode(stale,b),"unannotated scratch reuse must not acquire motion");
        at1_scene_capture::retire_for_guest_reset();
        check(!motion::decode(first,b),"retired render queue claim must not acquire motion");
    }
    at1_scene_capture::configure(false);
}
}

int main(int argc,char **argv) { try {
    using namespace ps2;
    check(argc==2,"ELF required");
    std::ifstream input(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    check(elf.size()==9974324,"ELF size");
    std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
    initial.assign(g_ram,g_ram+kRamSize);
    auto &wide=at1_widescreen::session();std::string error;
    // With the native view disabled, these instrumented call sites retain the
    // original 4:3 rejection and all CPU/RAM/SPR side effects byte-for-byte.
    for(const unsigned pc:{0x127e40u,0x128144u,0x1284f8u}) {
        auto native=projected(pc,-80,96),original=native;
        std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize),spr(g_spr,g_spr+kScratchpadSize);
        original_actor::run(original);native_actor::run(native);
        check(!std::memcmp(&original,&native,sizeof native),"4:3 rejection CPU differs");
        check(!std::memcmp(ram.data(),g_ram,kRamSize)&&!std::memcmp(spr.data(),g_spr,kScratchpadSize),"4:3 source bytes differ");
        check(!material_calls,"4:3 added a material call");
    }
    std::memcpy(g_ram,initial.data(),kRamSize);
    check(wide.bind_cold_boot(elf,error),"retail bind");
    for (const unsigned pc : {0x127e40u,0x128144u,0x1284f8u}) {
        for (unsigned mirror=0;mirror<4;++mirror) {
            check(wide.begin_frame(++frame),"source frame");
            Cpu source=projected(pc,80,96,32,48,1,mirror), native=source;
            check(source.r[2].sd[0]==0,"onscreen source accepted");
            std::vector<std::uint8_t> before(g_ram,g_ram+kRamSize);
            original_actor::run(source);
            std::vector<std::uint8_t> expected(g_ram,g_ram+kRamSize), spr(g_spr,g_spr+kScratchpadSize);
            const auto baseline=packet(pc);const unsigned calls=material_calls;
            std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0x65,kScratchpadSize);material_calls=0;
            native_actor::run(native);
            check(!std::memcmp(&source,&native,sizeof source),"onscreen CPU differs");
            check(!std::memcmp(expected.data(),g_ram,kRamSize),"onscreen RAM differs");
            check(!std::memcmp(spr.data(),g_spr,kScratchpadSize),"onscreen packets differ");
            check(calls==1&&material_calls==calls,"original material call count");
            for (const float x : {-80.f,680.f}) {
                auto c=projected(pc,x,96,32,48,1,mirror);
                check(c.r[2].sd[0]==-1,"source fringe must reject");
                check(decision(c,pc),"native fringe rejected");
                auto original=c;original_actor::run(original);
                check(!material_calls&&ld32(command)==scratch,"source rejected before material/packet");
                c=projected(pc,x,96,32,48,1,mirror);
                std::array<std::uint8_t,432> actor_before{};std::memcpy(actor_before.data(),g_ram+actor,432);
                native_actor::run(c);
                check(material_calls==1,"native material preparation count");
                const auto native_packet=packet(pc);
                auto translated=baseline;
                for(unsigned i=0;i<(pc==0x127e40?2u:4u);++i) {
                    const unsigned offset=64+i*32;
                    unsigned old;std::memcpy(&old,translated.data()+offset,4);
                    const unsigned next=old+static_cast<int>((x-80)*16);
                    std::memcpy(translated.data()+offset,&next,4);
                    check(load<unsigned>(native_packet.data()+offset)==ld32(sp+128+i*16),"source XYZ compressed or rewritten");
                }
                check(native_packet==translated,"packet differs beyond authored X positions");
                check(!std::memcmp(actor_before.data(),g_ram+actor,432),"actor gameplay data changed");
                check(ld32(command)==scratch+native_packet.size(),"one packet allocation");
            }
            wide.finish_frame(frame);
        }
        check(wide.begin_frame(++frame),"negative source frame");
        for (const auto x : {-210.f,800.f}) {
            auto c=projected(pc,x,96);
            check(c.r[2].sd[0]==-1 && !decision(c,pc),"16:9 actor outside");
            ::at1::camera::publish_x_scale(.5f);
            check(decision(c,pc),"same authenticated source actor visible on 8:3 chart");
            auto y_outside=projected(pc,x,448);
            check(!decision(y_outside,pc),"8:3 must retain source Y rejection");
            ::at1::camera::publish_x_scale(1.f);
            c=projected(pc,x,96);
            check(!decision(c,pc),"identity chart retains source rejection in bound frame");
            ::at1::camera::publish_x_scale(.75f);
        }
        for (const auto edge : std::array<std::array<float,2>,4>{{{-138.625f,1},{-138.6875f,0},{746.625f,1},{746.6875f,0}}}) {
            auto c=projected(pc,edge[0],96);
            check(c.r[2].sd[0]==-1,"edge source must reject");
            check(decision(c,pc)==bool(edge[1]),"native 1/64-pixel viewport boundary");
        }
        for (const auto xy : std::array<std::array<float,2>,6>{{{-150,96},{750,96},{-80,-60},{680,448},{-1800,96},{2500,96}}}) {
            auto c=projected(pc,xy[0],xy[1]);
            check(c.r[2].sd[0]==-1&&!decision(c,pc),"outside/native or Y/hardware rejection lost");
            const auto original=c;const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize);
            auto expected=c;original_actor::run(expected);native_actor::run(c);
            check(!material_calls&&ld32(command)==scratch,"rejected component emitted");
            check(!std::memcmp(&expected,&c,sizeof c),"rejected control flow changed");
            check(!std::memcmp(ram.data(),g_ram,kRamSize),"rejected source memory changed");
            (void)original;
        }
        for(float w : {-1.f,0.f}) {
            auto c=projected(pc,-80,96,32,48,w);
            check(c.r[2].sd[0]==-1&&!decision(c,pc),"W rejection lost");
        }
        // Both horizontal branch outcomes are now derived from the same
        // projected source, rather than conditioning native on a stock reject.
        auto inward=projected(pc,80,96);
        inward.r[2].sd[0]=-1;inward.r[8].d[0]=0;inward.r[10].d[0]=0;
        check(decision(inward,pc),"native visible actor depends on stale X flags");
        auto outward=projected(pc,750,96);
        outward.r[2].d[0]=0;outward.r[8].d[0]=1;outward.r[10].d[0]=1;
        check(!decision(outward,pc),"stock acceptance overrides native aperture");
        auto c=projected(pc,-80,96);
        const auto valid=c;
        c.r[12].w[0]=0;check(!decision(c,pc),"incomplete projection rescued");c=valid;
        c.r[30].w[0]+=16;check(!decision(c,pc),"foreign camera accepted");c=valid;
        c.r[31].w[0]+=4;check(!decision(c,pc),"foreign continuation accepted");c=valid;
        c.vu0.vf[20].w[0]^=1;check(!decision(c,pc),"camera matrix drift accepted");c=valid;
        store(g_ram+sp+296,0x1db810u);check(!decision(c,pc),"battle/UI caller accepted");store(g_ram+sp+296,0x1b5294u);
        store(g_ram+table+4,0u);check(!decision(c,pc),"unowned actor accepted");store(g_ram+table+4,actor);
        store(g_ram+table+8,actor);check(!decision(c,pc),"duplicate actor accepted");store(g_ram+table+8,0u);
        g_ram[0x128f2c]^=1;check(!decision(c,pc),"projector drift accepted");g_ram[0x128f2c]^=1;
        g_ram[0x128144]^=1;check(!decision(c,pc),"producer drift accepted");g_ram[0x128144]^=1;
        wide.movie_packet();check(!decision(c,pc),"movie accepted");wide.finish_frame(frame);
        check(!decision(c,pc),"sealed source frame accepted");
    }
    verify_motion();
    std::cout<<"PASS original actor projector/3 packet arms: "<<checks<<" checks; source coordinates and motion identity retained\n";
    return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n';return 1; } }
