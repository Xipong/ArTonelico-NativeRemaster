// The Python driver appends the authenticated generated draw/packet slices.
#include "at1_battle_hud.hpp"
#include "at1_widescreen.hpp"
#include "at1_encounter_gauge.hpp"
#include "at1_hud_packets.hpp"
#include "at1_window_ui.hpp"
#include "ps2/fpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*) { throw std::runtime_error("unexpected watch"); }
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected slow load"); }
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { throw std::runtime_error("unexpected slow store"); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef LOAD
#undef STORE
void slow_ld128(std::uint32_t,Reg128&) { throw std::runtime_error("unexpected slow load128"); }
void slow_st128(std::uint32_t,const Reg128&) { throw std::runtime_error("unexpected slow store128"); }
bool preempt(Cpu&) { throw std::runtime_error("unexpected preemption"); }
void breakpoint(Cpu&,std::uint32_t) { throw std::runtime_error("unexpected breakpoint"); }
}
using namespace ps2;
using namespace ps2::at1_widescreen;
void unit_0005(Cpu&,unsigned,unsigned);
void unit_0006(Cpu&,unsigned,unsigned);
void unit_0007(Cpu&,unsigned,unsigned);
void unit_000D(Cpu&,unsigned,unsigned);
void unit_000F(Cpu&,unsigned,unsigned);
void unit_0032(Cpu&,unsigned,unsigned);
void retail_unit_0032(Cpu&,unsigned,unsigned);

namespace {
using CpuImage=std::array<std::uint8_t,sizeof(Cpu)>;
std::vector<CpuImage> type0_args;
std::vector<std::pair<CpuImage,std::uint64_t>> tint_results;
bool tracing_type0=false;
}
void fixture_type0_args(const Cpu &cpu) {
    if (!tracing_type0) return;
    CpuImage bytes{};
    std::memcpy(bytes.data(),&cpu,bytes.size());
    type0_args.push_back(bytes);
}
void fixture_tint_result(const Cpu &cpu) {
    if (!tracing_type0) return;
    CpuImage bytes{};
    std::memcpy(bytes.data(),&cpu,bytes.size());
    tint_results.emplace_back(bytes,ld64(0xa7a778));
}
void check(bool ok,const char *message) { if (!ok) throw std::runtime_error(message); }
// Seed the already-uploaded texture/state boundary; do not simulate the GS.
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    check(entry==175,"unexpected texture state call");
    c.pc=c.r[31].w[0];
}
void unit_0001(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected DMA flush"); }
void unit_0004(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected texture upload"); }
void unit_0011(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected animation sound"); }

namespace {
constexpr unsigned kList=0x42d470,kFill=0x415c60,kTexture=0xae08e0;
constexpr unsigned kSp=0x1e00000,kContext=0x1700000,kBuffer=0x1800000,kWidget=0x1900000,kClone=0x1910000;
constexpr unsigned kReturn=0x11111110;
constexpr std::uint64_t kTex0=2307398293664116544ull; // Draws 614–616 in retained field capture.
using SpritePacket=std::array<std::uint64_t,10>;
using Packets=std::vector<SpritePacket>;

enum class Route { retail, foreign_caller, cloned_list, wrong_sprite };

struct GuestDraw {
    Cpu cpu{};
    std::array<std::uint8_t, 96> widget{};
    std::array<std::uint8_t, 4*48> list{};
    std::array<std::uint8_t, 20> sprite{};
    std::array<std::uint8_t, 64> context{};
    std::array<std::uint8_t, 4096> stack{};
    std::array<std::uint8_t, 256> gif{};
    std::optional<at1_encounter_gauge::PreparedDraw> prepared;

    void capture(const Cpu &c) {
        cpu=c;
        const auto copy=[](auto &array,unsigned address) {
            std::memcpy(array.data(),g_ram+address,array.size());
        };
        copy(widget,kWidget);
        copy(list,kList);
        copy(sprite,kFill);
        copy(context,kContext);
        copy(stack,kSp-stack.size());
        copy(gif,kBuffer);
        if (c.pc==0x119060 && c.r[31].w[0]==at1_encounter_gauge::kDrawReturn) {
            prepared.emplace();
            check(at1_encounter_gauge::capture_prepared_draw(c,*prepared),"bound producer capture");
            check(prepared->count==(ld8(kWidget+87)?3u:2u),"prepared family coverage");
        }
    }

    void compare_to(const GuestDraw &other) const {
        const auto &a=cpu,&b=other.cpu;
        check(std::memcmp(a.r,b.r,sizeof(a.r))==0,"guest GPR ABI");
        check(std::memcmp(&a.hi,&b.hi,sizeof(a.hi))==0 &&
              std::memcmp(&a.lo,&b.lo,sizeof(a.lo))==0,"guest HI/LO ABI");
        check(std::memcmp(a.f,b.f,sizeof(a.f))==0 && a.fcr31==b.fcr31 && a.facc==b.facc,"guest FPU ABI");
        check(a.budget==b.budget && a.pc==b.pc && a.sa==b.sa,"guest budget/continuation ABI");
        check(widget==other.widget && list==other.list && sprite==other.sprite,"guest widget/descriptor/sprite bytes");
        check(context==other.context && stack==other.stack,"guest context/stack bytes");
        check(gif==other.gif,"GIF bytes differ from retail AOT");
        check(bool(prepared)==bool(other.prepared),"producer capture availability");
        if (prepared) {
            check(prepared->x==other.prepared->x && prepared->y==other.prepared->y &&
                  prepared->count==other.prepared->count,"producer capture geometry");
            for(unsigned i=0;i<prepared->count;++i) {
                check(prepared->sprites[i].descriptor==other.prepared->sprites[i].descriptor &&
                      prepared->sprites[i].sprite==other.prepared->sprites[i].sprite,
                      "producer capture source bytes differ from retail AOT");
            }
        }
    }
};

using Gauge = void (*)(Cpu&,unsigned,unsigned);
struct DrawInput {
    unsigned percent, hue=1;
    bool visible=true, animate=false;
    std::int32_t alpha_scale=128;
};

Packets draw(const std::vector<std::uint8_t> &elf,DrawInput in,Route route=Route::retail,
             Gauge gauge=unit_0032, GuestDraw *final=nullptr, std::array<GuestDraw, 2> *resume=nullptr,
             bool scratch=false) {
    // Restore the mutable retail fill and descriptor, not synthetic packets.
    std::memcpy(g_ram+kList,elf.data()+kList-0xff000,4*48);
    std::memcpy(g_ram+kFill,elf.data()+kFill-0xff000,20);
    std::memset(g_ram+kWidget,0,96);
    std::memset(g_ram+kContext,0,64);
    auto *packet_memory=scratch?g_spr:g_ram+kBuffer;
    const auto packet_address=scratch?kScratchpadBase:kBuffer;
    std::memset(packet_memory,0x5a,256);
    std::memset(g_ram+kSp-4096,0xa5,4096);
    st32(kContext,packet_address);
    st32(kContext+48,0);
    st64(kTexture+32,kTex0);
    st32(0xc265dc,std::uint32_t(in.alpha_scale));
    st64(0xa7a778,0x80808080);
    st32(0xa7a798,0);

    Cpu c{};
    for (unsigned i=1;i<32;++i) c.r[i].d[1]=0xdeadbeeful+i;
    c.hi.d[1]=0xf00dface;
    c.lo.d[1]=0xcafef00d;
    c.budget=1000000;
    c.r[4].w[0]=kContext;
    c.r[28].w[0]=kWidget; // Context flags read relative to gp stay zero in this fixture.
    c.r[29].w[0]=kSp;
    c.r[31].w[0]=kReturn;
    if (route==Route::retail) {
        st32(kWidget+4,1728*16);
        st32(kWidget+8,1824*16);
        st16(kWidget+36,in.visible);
        st16(kWidget+82,220);
        st16(kWidget+84,180);
        st8(kWidget+87,in.percent);
        st8(kWidget+89,in.animate ? (in.percent+53)%101 : in.percent);
        st8(kWidget+88,in.hue);
        st8(kWidget+90,in.animate ? (in.hue+1)%101 : in.hue);
        st16(kWidget+28,in.animate ? 4 : 0);
        st32(kWidget+20,(1728+3)*16);
        st32(kWidget+24,(1824-3)*16);
        c.r[5].w[0]=kWidget;
        if (!resume) {
            gauge(c,270,0); // Actual widget: 1CAD24 -> animation, color and type-0 GIF draw.
        } else {
            // Exercise the native/generated ABI when guest execution returns
            // to the dispatcher at each nested call's depth boundary.
            constexpr unsigned dispatch_depth=~0u;
            gauge(c,270,dispatch_depth);
            check(c.pc==0x1cab88 && c.r[31].w[0]==0x1cad50,"update continuation");
            gauge(c,266,0);
            check(c.pc==0x1cad50,"update resume PC");
            gauge(c,271,dispatch_depth);
            check(c.pc==0x135474 && c.r[31].w[0]==0x1cadb4,"native tint call continuation");
            (*resume)[0].capture(c);
            unit_000D(c,151,0);
            check(c.pc==0x1cadb4,"fill resume PC");
            gauge(c,272,dispatch_depth);
            check(c.pc==0x119060 && c.r[31].w[0]==0x1cae58,"native draw call continuation");
            (*resume)[1].capture(c);
            unit_0006(c,77,0);
            check(c.pc==0x1cae58,"draw resume PC");
            gauge(c,273,0);
        }
    } else {
        c.r[5].w[0]=kList;
        if (route==Route::cloned_list) {
            std::memcpy(g_ram+kClone,g_ram+kList,4*48);
            c.r[5].w[0]=kClone;
        }
        if (route==Route::wrong_sprite) st32(kList,0x415c60); // A gauge sprite, wrong descriptor pairing.
        if (route!=Route::foreign_caller) c.r[31].w[0]=0x1cae58;
        unit_0006(c,77,0); // Same native list and producer, with one ownership condition removed.
    }
    const auto return_pc=route==Route::cloned_list || route==Route::wrong_sprite ? 0x1cae58u : kReturn;
    check(c.pc==return_pc && c.r[29].w[0]==kSp,"native draw return/stack ABI");
    const auto size=ld32(kContext)-packet_address;
    check(size==(route!=Route::retail ? 3u : !in.visible ? 0u : !in.percent ? 2u : 3u)
                 *sizeof(SpritePacket),"native packet count");
    if (final) final->capture(c);
    Packets packets(size/sizeof(SpritePacket));
    if (size) std::memcpy(packets.data(),packet_memory,size);
    return packets;
}

unsigned x(unsigned native_x) { return (1728+native_x)*16; }
unsigned y(unsigned native_y) { return (1824+native_y)*16; }
unsigned u(unsigned texel) { return texel*16+8; }
void retail_sprite(const SpritePacket &p,unsigned left,unsigned right,unsigned top,unsigned bottom,
                   unsigned u0,unsigned u1,unsigned v0,unsigned v1) {
    check(p[2]==342 && p[3]==kTex0,"native sprite PRIM/TEX0");
    check(p[6]==(x(left)|(std::uint64_t(y(top))<<16)) &&
          p[8]==(x(right)|(std::uint64_t(y(bottom))<<16)),"native positions disagree with field capture");
    check(p[5]==(u(u0)|(u(v0)<<16)) && p[7]==(u(u1)|(u(v1)<<16)),"native UVs disagree with field capture");
}

void compare(const Packets &expected,const Packets &actual) {
    check(expected==actual,"native gauge observation changed source packet bytes");
}
}

int main(int argc,char **argv) { try {
    check(argc==2,"expected retail ELF path");
    std::ifstream input(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    check(elf.size()==9974324,"retail ELF size");
    std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
    auto &patch=session();
    // All legal fill levels against multiple hue/animation states, plus the
    // hidden path. Compare the actual old AOT in the very same GIF consumer.
    const auto equivalent=[&](DrawInput input, bool split=false) {
        GuestDraw before, after;
        std::array<GuestDraw, 2> old_resume, new_resume;
        draw(elf,input,Route::retail,retail_unit_0032,&before,split ? &old_resume : nullptr);
        draw(elf,input,Route::retail,unit_0032,&after,split ? &new_resume : nullptr);
        before.compare_to(after);
        if (split) for (unsigned i=0;i<old_resume.size();++i) old_resume[i].compare_to(new_resume[i]);
    };
    for (unsigned percent=0;percent<=100;++percent)
        for (unsigned hue:{0u,1u,65u,66u,67u,99u,100u}) {
            equivalent({percent,hue});
            equivalent({percent,hue,true,true});
        }
    equivalent({70,76,false});
    equivalent({0,1},true);
    equivalent({61,1},true);
    equivalent({100,99,true,true},true);
    constexpr std::array<unsigned,4> fills{100,61,1,0};
    std::array<Packets,fills.size()> stock;
    for (unsigned i=0;i<fills.size();++i) {
        stock[i]=draw(elf,{fills[i]},Route::retail,retail_unit_0032); // Classic retail oracle.
        const unsigned fill=fills[i]*130/100;
        retail_sprite(stock[i].front(),457,587,399,413,0,130,0,14);
        if (fill) retail_sprite(stock[i][1],587-fill,587,399,413,130-fill,130,0,14);
        retail_sprite(stock[i].back(),436,640,334,448,52,256,14,128);
    }
    check(stock[0][0][4]==0x80000000 && stock[0][2][4]==0x80808080,"backing and frame RGBA");
    const auto foreign=draw(elf,{100},Route::foreign_caller),clone=draw(elf,{100},Route::cloned_list);
    const auto wrong=draw(elf,{100},Route::wrong_sprite);
    std::string error;
    check(patch.bind_cold_boot(elf,error),error.c_str());
    check(draw(elf,{100})==stock[0],"unframed draw must stay classic");
    std::uint64_t frame=0;
    for (unsigned i=0;i<fills.size();++i) {
        check(patch.begin_frame(++frame),"wide frame");
        compare(stock[i],draw(elf,{fills[i]}));
        const auto stamp=patch.finish_frame(frame);
        check(stamp.aspect==DisplayAspect::hor_plus_16_9 && stamp.ui_vertices==stock[i].size()*2,"wide ownership/count");
    }
    check(patch.begin_frame(++frame),"foreign controls frame");
    check(draw(elf,{100},Route::foreign_caller)==foreign,"foreign caller admitted");
    check(draw(elf,{100},Route::cloned_list)==clone,"copied list admitted");
    compare(wrong,draw(elf,{100},Route::wrong_sprite));
    check(patch.finish_frame(frame).ui_vertices==4,"wrong resource pairing admitted");
    check(patch.begin_frame(++frame),"movie frame");
    patch.movie_packet();
    check(draw(elf,{100})==stock[0],"movie must stay classic");
    const auto movie=patch.finish_frame(frame);
    check(movie.aspect==DisplayAspect::native_4_3 && movie.ui_vertices==0,"movie presentation changed");
    // Exercise the selected replacement on the real source owners. The
    // exact generated fallback still runs when live guest code drift refuses
    // the native tail; toggling the checked source word does not alter AOT.
    namespace hud=at1::hud_packets;
    hud::enabled=true;
    hud::frame_provider=+[]()->std::uint64_t{return 77;};
    constexpr unsigned tail_pc=0x114914;
    const auto tail_word=ld32(tail_pc);
    constexpr unsigned layout_pc=0x118b58;
    const auto layout_word=ld32(layout_pc);
    constexpr unsigned tint_pc=0x11660c;
    const auto tint_word=ld32(tint_pc);
    unsigned tails=0,layouts=0,tints=0;
    for(unsigned percent=0;percent<=100;++percent) {
        for(const auto input:{DrawInput{percent,1},DrawInput{percent,99,true,true},DrawInput{percent,55,true,true,-127}}) {
            check(patch.begin_frame(++frame),"packet tail comparison frame");
            const auto before=patch.native_encounter_packet_tails();
            const auto layouts_before=patch.native_encounter_type0_layouts();
            GuestDraw original,native;
            std::array<GuestDraw,2> original_resume,native_resume;
            const auto tints_before=patch.native_encounter_tints();
            type0_args.clear();tint_results.clear();tracing_type0=true;
            st32(tail_pc,tail_word^1);st32(layout_pc,layout_word^1);st32(tint_pc,tint_word^1);
            const auto old=draw(elf,input,Route::retail,unit_0032,&original,&original_resume);
            check(patch.native_encounter_packet_tails()==before,"live code drift admitted");
            check(patch.native_encounter_type0_layouts()==layouts_before,"layout source drift admitted");
            const auto original_args=type0_args;type0_args.clear();
            check(patch.native_encounter_tints()==tints_before,"tint source drift admitted");
            const auto original_tints=tint_results;tint_results.clear();
            st32(tail_pc,tail_word);st32(layout_pc,layout_word);st32(tint_pc,tint_word);
            const auto now=draw(elf,input,Route::retail,unit_0032,&native,&native_resume);
            tracing_type0=false;
            check(!type0_args.empty() && type0_args==original_args,"type0 retained call CPU arguments changed");
            check(old==now,"native tail changed retail GIF");
            original.compare_to(native);
            for(unsigned i=0;i<original_resume.size();++i)original_resume[i].compare_to(native_resume[i]);
            check(patch.native_encounter_packet_tails()-before==now.size(),"original encounter tail was not bypassed");
            check(patch.native_encounter_type0_layouts()-layouts_before==now.size(),
                "type0 layout was not natively prepared for each emitted sprite");
            // At zero fill the guest still visits its descriptor, but its
            // unowned empty sprite is intentionally left on the original tint path.
            check(tint_results.size()==3 && tint_results==original_tints,
                "type0 tint changed retail CPU or RGBAQ");
            check(patch.native_encounter_tints()-tints_before==now.size(),
                "original encounter tint was not bypassed");
            tails+=unsigned(now.size());layouts+=unsigned(now.size());tints+=unsigned(now.size());
            patch.finish_frame(frame);
        }
    }
    std::cout<<"PASS native encounter RGBAQ tint: "<<tints<<" matched retail CPU and RGBAQ results\n";
    check(tails>0 && layouts==tails && tints==tails,"no native producer coverage");
    std::cout<<"PASS native encounter type0 layout: "<<layouts<<" layouts, matching guest output and retained calls\n";

    at1::window_ui::publish_display({1280,720,1920,1080,3});
    check(patch.begin_frame(++frame),"scratch tail comparison frame");
    const auto run_scratch=[&](bool native) {
        std::array<std::uint64_t,30> lanes{};
        for(unsigned i=0;i<lanes.size();++i)
            lanes[i]=scratch_revision::snapshot64(i*8).revision;
        st32(tail_pc,native?tail_word:tail_word^1);
        const auto before=patch.native_encounter_packet_tails();
        const auto packets=draw(elf,{61},Route::retail,unit_0032,nullptr,nullptr,true);
        check(packets.size()==3 && patch.native_encounter_packet_tails()-before==(native?3u:0u),
            "scratch native tail coverage");
        for(unsigned i=0;i<lanes.size();++i)
            check(scratch_revision::snapshot64(i*8).revision-lanes[i]==unsigned(i%10!=9),
                "scratch lane revision or padding changed");
        auto claims=hud::seal(0,{g_spr,3*80});
        check(hud::accept(claims,3*80) && claims.count==6,"authentic scratch XYZ was not sealed");
        for(unsigned i=0;i<6;++i) {
            const auto &v=claims.vertices[i];
            check(v.offset==80*(i/2)+(i%2?64u:48u) &&
                v.actual==packets[i/2][i%2?8u:6u] && v.original==v.actual &&
                v.family==hud::Family::encounter,"scratch HUD endpoint proof changed");
        }
        return packets;
    };
    const auto scratch_old=run_scratch(false);
    check(scratch_old==run_scratch(true),"native scratch GIF bytes changed");
    const auto before_watch=patch.native_encounter_packet_tails();
    g_watch_on=true; // Empty watch range; still refuse the grouped native tail.
    const auto watched=draw(elf,{61});
    g_watch_on=false;
    check(watched==scratch_old && patch.native_encounter_packet_tails()==before_watch,
        "memory watch mode bypassed original producer");
    patch.finish_frame(frame);

    std::cout<<"PASS native scratch packet tail: 3 sprites, same lane revisions and 6 sealed XYZ claims\n";
    std::cout<<"PASS actual native packet tail: "<<tails<<" tails, matched guest state and GIF bytes\n";
    std::cout<<"PASS native encounter draw vs retail AOT: fill 0..100, hue/animation variants, guest state and GIF bytes, depth resumes, wide geometry and ownership\n";
    return 0;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; } }
