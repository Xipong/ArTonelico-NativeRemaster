#define AT1_PACKET_TRANSPORT_HELPERS_ONLY
#include "native_packet_transport_runtime.hpp"
#include "at1_battle_hud.hpp"
#include "at1_widescreen.hpp"
#include "ps2/generated.hpp"
#include <fstream>
#include "burst_scene_ingress.inc"

using namespace ps2;
namespace hud = at1::hud_packets;
namespace battle_hud = ps2::at1_battle_hud;

namespace ps2 {
std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char *) { std::abort(); }
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { std::abort(); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { std::abort(); }
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(unsigned,Reg128 &) { std::abort(); }
void slow_st128(unsigned,const Reg128 &) { std::abort(); }
void breakpoint(Cpu &,unsigned) { std::abort(); }
namespace at1_widescreen {
// Irrelevant observers in the shared stock type-5 writer, not the new producer.
bool Patch::emit_encounter_packet_tail(Cpu &) noexcept { return false; }
void Patch::portrait_packet_store(const Cpu &,std::uint32_t) noexcept {}
std::uint64_t Patch::party_panel_xyz(const Cpu &,std::uint32_t,std::uint64_t xyz) noexcept { return xyz; }
void Patch::hud_panel_store(const Cpu &,std::uint32_t,std::uint32_t,std::uint64_t,std::uint32_t,unsigned) noexcept {}
std::uint64_t Patch::party_bar_xyz(const Cpu &,std::uint64_t xyz) noexcept { return xyz; }
void Patch::hud_bar_store(const Cpu &,std::uint32_t,std::uint64_t) noexcept {}
Patch &session() noexcept { static Patch patch; return patch; }
}
}

namespace {
constexpr unsigned parent_sp=0x1d02000, list_sp=parent_sp-112, desc=0x4a2c28;
constexpr unsigned context=0x1700000, battle=0x1800000, owner=0x1900000;
constexpr unsigned texture=0xadeae0+785*320;
struct Sample { std::uint64_t tex0,uv0,xyz0,uv1,xyz1; };
std::array<Sample,2> captured;
struct BarSample { std::uint64_t rgba,xyz0,xyz1; };
std::array<BarSample,6> captured_bars;
unsigned variant;
std::array<hud::SpritePacket,2> emitted;
void expect(bool value,const char *why) { if (!value) throw std::runtime_error(why); }

void unit_0001(Cpu &,unsigned,unsigned) { std::abort(); }
void unit_0004(Cpu &,unsigned,unsigned) { std::abort(); }
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    expect(entry==175,"nonresident type-5 material");
    c.pc=c.r[31].w[0];
}
void unit_007D(Cpu &,unsigned,unsigned);
#include "burst_writer.inc"

void unit_007D(Cpu &c,unsigned entry,unsigned depth) {
    expect(entry==172 && c.r[31].d[0]==0x1cf414 && c.r[4].d[0]==context &&
           c.r[5].d[0]==battle+battle_hud::burst_offset,"real Burst parent call drift");
    // Intermediate call frames derived from original generated prologues, as
    // in battle_hud_widescreen.cpp. Only the bound owner call and writer are
    // executed AOT here. Resident bookkeeping has its own fixture above.
    st64(list_sp+32,0x11907c); st64(list_sp+48,0x2f5034);
    st64(list_sp+64,battle+battle_hud::burst_offset); st64(list_sp+80,0x2f58b8);
    st64(list_sp+96,variant==3?0x1cf4b4:0x1cf414);
    for (unsigned i=0;i<2;++i) {
        const auto &ref=captured[i];
        const unsigned d=desc+48*i;
        set32(c.r[29],list_sp-2224);
        st64(list_sp-80,d); st64(list_sp-8,0x1163f4);
        set32(c.r[21],d);
        set32(c.r[31],0x116940);
        set32(c.r[4],context); set32(c.r[5],ld32(d));
        set32(c.r[7],ref.xyz0&65535u); set32(c.r[8],(ref.xyz0>>16)&65535u);
        set32(c.r[9],((ref.xyz1&65535u)-(ref.xyz0&65535u))/16);
        set32(c.r[10],(((ref.xyz1>>16)&65535u)-((ref.xyz0>>16)&65535u))/16);
        const auto cursor=ld32(context);
        burst_writer(c,depth+1);
        expect(c.pc==0x116940 && ld32(context)==cursor+80,"type-5 bank accounting or return changed");
        std::memcpy(emitted[i].data(),PS2_SPR+cursor-kScratchpadBase,80);
        const auto word=[&](unsigned off){return load<std::uint64_t>(emitted[i].data()+off);};
        expect(word(24)==ref.tex0 && word(40)==ref.uv0 && word(48)==ref.xyz0 &&
               word(56)==ref.uv1 && word(64)==ref.xyz1,"retail author packet differs from captured Burst fill");
        if (!i) hud::on_kernel_yield();
    }
    set32(c.r[29],parent_sp); c.pc=0x1cf414;
}

void run(unsigned mode,unsigned scenario) {
    fresh(mode); variant=scenario;
    hud::enabled.store(true);
    const int width=scenario==4?1440:1920;
    at1::window_ui::publish_display({width,1080,width,1080,5});
    hud::frame_provider.store(+[]()->std::uint64_t { return 77; });
    constexpr unsigned used=10; // one preceding, byte-identical but unowned tag
    st32(context,kScratchpadBase+16*used); st32(context+4,kScratchpadBase); st32(context+48,used);
    st32(battle,owner); st32(owner,context); st64(parent_sp+184,0x1cdc3c);
    st32(texture,0); st16(texture+16,0); st64(texture+32,captured[0].tex0); st64(0xa7a778,0x80808080);
    Cpu c{}; c.budget=5000;
    set32(c.r[29],parent_sp); set32(c.r[23],battle); set32(c.r[30],owner);
    set32(c.r[22],context); set32(c.r[16],battle+battle_hud::burst_offset);
    burst_invocation(c,0);
    expect(!battle_hud::detail::burst_fills.invocation,"EE window did not close at 1CF414");
    // An identical adjacent packet proves ownership attaches to the exact lane.
    std::memset(g_spr,0,80); std::memcpy(g_spr+80,emitted[0].data(),80);
    hud::on_kernel_yield();
    if (scenario==1) st64(kScratchpadBase+160+56,ld64(kScratchpadBase+160+56));
    if (scenario==2) hud::reset();
    if (scenario==5) g_spr[160+32]^=1; // payload drift without a tracked scratch write
    ps2::dma_fixture::deliver(2,0x80000000,20);
    if (mode && scenario==6) hud::reset(); // queued but not observed
    flush();
    const auto observed=ps2::gs::writes;
    unsigned n=0;
    std::uint64_t invocation=0;
    for (const auto &w:ps2::gs::hud_writes) if (w.battle) {
        expect(w.reg==5 && w.before==1 && !w.portrait && !w.pair,"scope leaked onto other writes or target");
        const auto &v=w.battle->first;
        const unsigned expected=(scenario==1 || scenario==5) ? 1 : n;
        expect(v.reserved==expected && v.offset==160+80*expected+48 && v.actual==captured[expected].xyz0 &&
               w.value==captured[expected].xyz1 && v.frame==77 && v.owner==parent_sp,"wrong Burst member or order");
        const auto vertex=[](std::uint64_t word) {
            battle_scene_test::Vertex v{};
            v.x=word&65535u; v.y=(word>>16)&65535u; v.z=word>>32;
            return v;
        };
        const battle_scene_test::Vertex gs_vertices[]{vertex(captured[expected].xyz0),vertex(w.value)};
        hud::Scope scope(&*w.battle);
        const auto part=battle_scene_test::scene_party_sprite(gs_vertices,expected+5);
        expect(part && part->primitive==expected+5 && part->part.ordinal==expected && !part->part.card &&
               part->part.ticket.frame==77 && part->part.ticket.invocation==v.scene_invocation,
               "native scene ingress lost the ordered stock member");
        if (n++) expect(v.scene_invocation==invocation,"same owner split into multiple invocations");
        invocation=v.scene_invocation;
    }
    const unsigned want=scenario==0 || (!mode && scenario==6) ? 2u : scenario==1 || scenario==5 ? 1u : 0u;
    expect(n==want,"wrong Burst witness count after DMA/GIF");
    expect(!hud::active_scene_party && !hud::active && !hud::active_portrait,"scope escaped exact second XYZ2");
    fresh(mode);
    ps2::dma_fixture::deliver(2,0x80000000,20); flush();
    expect(ps2::gs::writes==observed,"the Burst claim altered stock GS writes");
}

// Real fixed-size writers and final roster with a bounded substitute for the
// parent calls and the already separate native numbers ACK test double.
void mixed(unsigned mode,unsigned scenario) {
    fresh(mode); variant=20+scenario;
    hud::reset(); hud::enabled.store(true);
    at1::window_ui::publish_display({1920,1080,1920,1080,5});
    constexpr unsigned party=battle+battle_hud::party_offset;
    const bool mp=scenario>=4;
    const bool damage=scenario==4 || scenario==6;
    const unsigned base=mp?0x4a2f28:0x4a2d78;
    st32(context,kScratchpadBase); st32(context+4,kScratchpadBase); st32(context+48,0);
    st32(battle+ battle_hud::burst_offset,0);
    st64(party+448,0x10000);
    for (unsigned i=0;i<4;++i) st16(party+64+96*i+56,i==0?0:0xffff);
    st32(party+64+80,mp?100:0);
    Cpu c{}; c.budget=20000;
    set32(c.r[29],parent_sp); set32(c.r[23],battle); set32(c.r[30],owner);
    set32(c.r[22],context); set32(c.r[16],battle+battle_hud::burst_offset);
    // Enter the Burst parent, execute both fills at their real writer, then
    // resume the remaining rows below (the isolated fill test returned early).
    battle_hud::begin_burst_fills(c);
    set32(c.r[31],0x1cf414); set32(c.r[4],context); set32(c.r[5],battle+battle_hud::burst_offset);
    unit_007D(c,172,0);
    auto stock=[&](unsigned sp,unsigned ra,unsigned sprite,bool stretch) {
        set32(c.r[29],sp+(stretch?80:64)); set32(c.r[31],ra);
        set32(c.r[4],context); set32(c.r[5],sprite);
        set32(c.r[6],(1728+505)*16); set32(c.r[7],(1824+320)*16);
        set32(c.r[8],104); set32(c.r[9],26);
        if (stretch) stretch_writer(c,0); else quad_writer(c,0);
        expect(c.pc==ra,"type-0/stretch writer did not return normally");
    };
    auto row=[&](unsigned list,unsigned d,unsigned wanted,bool card,bool submit=true) {
        set32(c.r[29],list); set32(c.r[16],d); set32(c.r[19],context);
        const auto n=battle_hud::party_number(c);
        expect(n.ticket.invocation && n.ordinal==wanted && n.card==card,"wrong typed roster part");
        if (submit) battle_hud::accept_party_number(c,n);
    };
    for (unsigned i=2;i<4;++i) {
        const unsigned sp=list_sp-2320, d=desc+48*i;
        st64(sp+40,d); st64(sp+80,0x118b90); st64(sp+2312,0x1163f4);
        set32(c.r[21],d);
        stock(sp,0x114a70,ld32(d),false);
    }
    row(list_sp,desc+4*48,4,false);
    set32(c.r[29],parent_sp);
    battle_hud::end_burst_fills(c);
    battle_hud::begin_party_cards(c);
    constexpr unsigned list=parent_sp-160, fmt=list-2224, fr=fmt-224;
    st64(list,party+64); st64(list+32,0x11907c); st64(list+48,0x2b8d70);
    st64(list+64,0); st64(list+72,0x2b9264); st64(list+128,context);
    st64(list+136,battle); st64(list+144,0x1cf4a0); st64(fmt+2216,0x1163f4);
    st64(fr+216,0x11715c); st32(fr+36,fmt+272); st32(fmt+272,0x49d7c8); st8(fmt+307,1);
    st32(fr+184,base);
    for (const auto [ret,i] : {std::pair{0x120d88u,4u},{0x120db8u,1u},{0x120de8u,7u},{0x120e18u,3u},{0x120e48u,5u}}) {
        st64(fr-112+96,ret);
        stock(fr-112,0x115928,0x49d7c8+20*i,true);
    }
    for (const auto [ret,i] : {std::pair{0x120e94u,0u},{0x120eb4u,2u},{0x120ed4u,6u},{0x120ef4u,8u}}) {
        st64(fr-96+80,ret);
        stock(fr-96,0x114a70,0x49d7c8+20*i,false);
    }
    const auto label=[&](unsigned i) {
        const auto d=base+48*i, sp=fmt-96;
        st64(sp+80,0x118b90);
        set32(c.r[21],d);
        stock(sp,0x114a70,ld32(d)+20*ld16(d+8),false);
    };
    label(1);label(2);row(list,base+3*48,16,true,scenario!=1);label(6);
    constexpr unsigned bar=fmt-256, object=fmt+1984;
    const auto solid=[&](unsigned i, unsigned sample, bool edge, unsigned stripe) {
        const unsigned ra=edge?0x12487c:0x1246d8, rect=bar+48+(edge?48:32);
        const auto &[rgba,xyz0,xyz1]=captured_bars[sample];
        st32(rect,rgba);
        st16(rect+4,(xyz0&65535u)/16-1728); st16(rect+6,((xyz0>>16)&65535u)/16-1824); st16(rect+8,xyz0>>32);
        st16(rect+10,(xyz1&65535u)/16-1728); st16(rect+12,((xyz1>>16)&65535u)/16-1824); st16(rect+14,xyz1>>32);
        st64(bar+200,0x124458); st64(bar+240,0x118f84);
        st32(bar+168,base+48*i);
        const auto cursor=ld32(context);
        set32(c.r[29],bar+48); set32(c.r[31],ra); set32(c.r[4],context); set32(c.r[5],rect);
        set32(c.r[17],object); set32(c.r[20],stripe);
        bar_writer(c,0);
        expect(c.pc==ra && ld32(context)==cursor+48 && ld64(cursor+24)==rgba &&
               ld64(cursor+32)==xyz0 && ld64(cursor+40)==xyz1,"retail bar packet differs from captured solid");
    };
    const auto begin_solid=[&](unsigned i, unsigned bands, unsigned diff) {
        st16(base+i*48+8,5); st16(object+112,bands); st32(object+136,diff);
        st8(object+144,1); st8(object+145,scenario==3);
    };
    begin_solid(7,2,0);
    solid(7,0,false,0); solid(7,1,false,1);
    if (!scenario) expect(battle_hud::bar(bar),"solid writer ancestry differs from the retail fixture");
    if (!scenario) expect(battle_hud::detail::burst_fills.next==20,"solid writer did not record both live stripes");
    if (mp) {
        label(8);row(list,base+9*48,21,true);label(12);
        begin_solid(13,scenario==8?3:2,damage?0x3f800000:0x80000000);
        solid(13,2,false,0);
        if (scenario!=5) solid(13,3,false,scenario==7?0:1);
        if (damage) {
            solid(13,4,true,0);
            if (scenario!=6) solid(13,5,true,1);
        }
    }
    set32(c.r[29],parent_sp);
    if (scenario==2) expect(!hud::take_party(77).count,"unreturned invocation has a roster");
    battle_hud::end_party_cards(c);
    const auto end=ld32(context)-kScratchpadBase;
    ps2::dma_fixture::deliver(2,0x80000000,end/16); flush();
    const auto roster=hud::take_party(77);
    const auto want=scenario==0?20u:scenario==4?27u:scenario==9?25u:0u;
    expect(roster.count==want,"failed issued-roster case");
    expect(!hud::take_party(77).count,"roster reused at second seal");
    if (want) {
        unsigned count=0;
        for (const auto &w:ps2::gs::hud_writes) if (w.battle) {
            const auto &v=w.battle->first;
            const auto ordinal=count+(count>=4)+(count>=15)+(count>=19);
            expect(v.reserved==ordinal && v.scene_invocation==roster.ticket.invocation &&
                   hud::scene_party_card(v.family)==(count>=4),"mixed producer lost a stock member");
            ++count;
        }
        expect(count==want-2u-unsigned(mp),"wrong 80/48-byte GIF member count");
    }
    const auto observed=ps2::gs::writes;
    fresh(mode);
    ps2::dma_fixture::deliver(2,0x80000000,end/16); flush();
    expect(ps2::gs::writes==observed,"party roster altered the GS stream");
}
}

int main(int argc,char **argv) try {
    expect(argc==3,"retail and capture fixture required");
    std::ifstream image(argv[1],std::ios::binary); image.seekg(4096);
    image.read(reinterpret_cast<char *>(g_ram+0x100000),9938616);
    expect(bool(image),"retail PT_LOAD fixture unavailable");
    std::ifstream trace(argv[2]);
    for (auto &[tex0,uv0,xyz0,uv1,xyz1]:captured) trace>>tex0>>uv0>>xyz0>>uv1>>xyz1;
    for (auto &[rgba,xyz0,xyz1]:captured_bars) trace>>rgba>>xyz0>>xyz1;
    expect(bool(trace),"Burst and party solid draw fixture unavailable");
    for (unsigned mode=0;mode<3;++mode) for (unsigned scenario=0;scenario<7;++scenario) run(mode,scenario);
    for (unsigned mode=0;mode<3;++mode) for (unsigned scenario=0;scenario<10;++scenario) mixed(mode,scenario);
    std::cout<<"BURST TYPE5 TRANSPORT PASS\n";
} catch(const std::exception &e) {std::cerr<<e.what()<<" (variant "<<variant<<")\n";return 1;}
