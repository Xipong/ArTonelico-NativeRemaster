// Production HUD post-store callbacks and memory API. Caller/list RAM is a
// controlled fixture recovered from the same source guards as the retail HUD
// tests; no retail assets, generated game, GPU or visual acceptance is claimed.
#include "at1_widescreen.hpp"
#include "at1_battle_hud.hpp"
#include "at1_encounter_gauge.hpp"
#include "at1_hud_packets.hpp"
#include "at1_window_ui.hpp"
#include "ps2/memory.hpp"
#include <cassert>
#include <cstring>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("unexpected watch");}
#define LOAD(N,T) T slow_ld##N(std::uint32_t){throw std::runtime_error("unexpected slow load");}
#define STORE(N,T) void slow_st##N(std::uint32_t,T){throw std::runtime_error("unexpected slow store");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef LOAD
#undef STORE
}
namespace {
using namespace ps2;
namespace hud=at1::hud_packets;
namespace window_ui=at1::window_ui;
constexpr unsigned listsp=0x180000,encounter_sp=0x160000,atlas=0x49d7c8;
constexpr unsigned advance_sp=0x140000,advance_descriptor=0x417990,advance_atlas=0x410f90;
constexpr unsigned hp=0x4a2d78,hpmp=0x4a2f28;
struct Row {unsigned source,type;};
constexpr std::array rows{Row{atlas,11},Row{0x49d970,0},Row{0x49da10,0},Row{0x49da60,20},
    Row{0x49db28,0},Row{0x49da60,20},Row{0x49d87c,0},Row{0xc265b0,42},
    Row{0x49da24,0},Row{0x49da60,20},Row{0x49db28,0},Row{0x49da60,20},
    Row{0x49d87c,0},Row{0xc265b0,42}};
unsigned checks{},primitives{},rejections{};
void check(bool value,const std::source_location where=std::source_location::current()) {
    ++checks;if(!value)throw std::runtime_error("HUD source check "+std::to_string(checks)+" line "+std::to_string(where.line()));
}
std::uint64_t frame42(){return 42;}
std::vector<std::uint8_t> ram_before(kRamSize);
struct Guest {
    Cpu cpu;
    std::array<std::uint8_t,kScratchpadSize> scratch;
    explicit Guest(const Cpu &c):cpu(c) {
        std::memcpy(ram_before.data(),g_ram,kRamSize);std::memcpy(scratch.data(),g_spr,scratch.size());
    }
    void unchanged(const Cpu &c)const {
        check(std::memcmp(&c,&cpu,sizeof c)==0);
        check(std::memcmp(ram_before.data(),g_ram,kRamSize)==0);
        check(std::memcmp(scratch.data(),g_spr,scratch.size())==0);
    }
};
enum class Kind {panel,number,bar,frame};
struct Source {Cpu cpu;Kind kind=Kind::panel;unsigned sprite=0;};
Cpu registers(unsigned sp) {
    Cpu c{};c.budget=98765;c.pc=0x12345678;c.sa=7;c.fcr31=0x00800001;c.facc=0x3f123456;
    for(unsigned i=0;i<32;++i){c.r[i].d[0]=0x1234567800000000ull+i;c.r[i].d[1]=0xabcdef9000000000ull+i;c.f[i]=0x3f000000+i;}
    c.hi.d[0]=0xffaabb;c.hi.d[1]=0xccdd;c.lo.d[0]=0x112233;c.lo.d[1]=0x4455;
    c.r[29].d[0]=sp;return c;
}
void lists() {
    for(unsigned base:{hp,hpmp}) {
        const unsigned count=base==hp?8:14;
        std::memset(g_ram+base,0,(count+1)*48);
        for(unsigned i=0;i<count;++i){st32(base+i*48,rows[i].source);st16(base+i*48+12,rows[i].type);}
        st32(base+16,124);st32(base+20,base==hp?52:76);
    }
}
void party_parent() {
    std::memset(g_ram+listsp-4352,0,4352+2400);
    st64(listsp+2216,0x1163f4);st64(listsp+2256,0x11907c);st64(listsp+2272,0x2b8d70);
    st64(listsp+2296,0x2b9264);st64(listsp+2368,0x1cf4a0);
}
Source panel(unsigned base,unsigned row,unsigned index=0) {
    party_parent();const auto sp=listsp-96,desc=base+row*48;
    st64(sp+48,0x114a70);st64(sp+80,0x118b90);st32(sp+40,desc);st16(desc+8,index);
    return {registers(sp),Kind::panel,ld32(desc)+20*index};
}
Source frame_piece(unsigned base,unsigned piece,bool stretched) {
    party_parent();const unsigned parent=listsp-224;
    st64(parent+216,0x11715c);st32(parent+36,listsp+272);st32(parent+184,base);
    st32(listsp+272,atlas);st8(listsp+272+35,stretched);
    constexpr std::array corners{0u,2u,6u,8u};
    constexpr std::array returns{0x120e94u,0x120eb4u,0x120ed4u,0x120ef4u};
    for(unsigned i=0;i<corners.size();++i)if(piece==corners[i]) {
        const unsigned sp=parent-96;st64(sp+48,0x114a70);st64(sp+80,returns[i]);
        return {registers(sp),Kind::panel,atlas+20*piece};
    }
    if(stretched) {
        constexpr std::array pieces{4u,1u,7u,3u,5u};
        constexpr std::array stretch_returns{0x120d88u,0x120db8u,0x120de8u,0x120e18u,0x120e48u};
        for(unsigned i=0;i<pieces.size();++i)if(piece==pieces[i]) {
            const unsigned sp=parent-112;st64(sp+64,0x115928);st64(sp+96,stretch_returns[i]);
            return {registers(sp),Kind::panel,atlas+20*piece};
        }
    }
    return {registers(parent),Kind::frame,atlas};
}
Source number(unsigned base,unsigned row) {
    party_parent();const unsigned sp=listsp-4352;
    st64(sp+4216,0x119a88);st64(sp+4224,0x11a8f4);st32(sp+4280,base+row*48);
    st64(sp+4296,0x11ba08);st64(sp+4336,0x118248);
    return {registers(sp),Kind::number,0};
}
Source bar(unsigned base,unsigned row,unsigned route) {
    party_parent();const unsigned sp=listsp-256;
    st64(sp+32,route);st32(sp+168,base+row*48);st64(sp+200,0x124458);st64(sp+240,0x118f84);
    return {registers(sp),Kind::bar,0};
}
Source encounter(unsigned row) {
    constexpr unsigned base=0x42d470;
    constexpr std::array sprites{0x415c4cu,0x415c60u,0x415c38u};
    std::memset(g_ram+base,0,4*48);std::memset(g_ram+encounter_sp,0,2400);
    for(unsigned i=0;i<3;++i)st32(base+48*i,sprites[i]);
    st64(encounter_sp+48,0x114a70);st64(encounter_sp+80,0x118b90);st32(encounter_sp+40,base+row*48);
    st32(encounter_sp+2312,0x1163f4);st32(encounter_sp+2352,0x11907c);st32(encounter_sp+2368,0x1cae58);
    return {registers(encounter_sp),Kind::panel,sprites[row]};
}
Source dialogue_advance(unsigned phase) {
    std::memset(g_ram+advance_sp,0,2400);std::memset(g_ram+advance_descriptor,0,48);
    st32(advance_descriptor,advance_atlas);st16(advance_descriptor+12,30);st32(advance_descriptor+32,phase);
    st32(advance_sp+40,advance_descriptor);st32(advance_sp+48,0x114a70);st32(advance_sp+80,0x118290);
    st32(advance_sp+2312,0x1163f4);st32(advance_sp+2352,0x11907c);
    st32(advance_sp+2368,0x143110);st32(advance_sp+2384,0x13e940);
    return {registers(advance_sp),Kind::panel,advance_atlas+20*phase};
}
void callback(const Source &s,unsigned address,std::uint64_t original) {
    auto &patch=at1_widescreen::session();
    if(s.kind==Kind::number)patch.hud_number_store(s.cpu,address,original);
    else if(s.kind==Kind::bar)patch.hud_bar_store(s.cpu,address,original);
    else patch.hud_panel_store(s.cpu,s.sprite,address,original);
}
std::uint64_t xyz(unsigned index) {
    return std::uint64_t((1728+400+index%180)*16+3) |
        (std::uint64_t((1824+20+index%350)*16+5)<<16) | (std::uint64_t(0x12345678+index)<<32);
}
void begin(bool wide=false) {
    hud::reset();hud::enabled=true;hud::frame_provider=frame42;
    window_ui::publish_display(wide?at1::ui_coordinates::DisplayMetrics{1280,720,2560,1440,7}:
                                  at1::ui_coordinates::DisplayMetrics{1440,1080,1440,1080,8});
    std::memset(g_spr,0xa5,kScratchpadSize);scratch_revision::invalidate();lists();
}
struct Expected {unsigned offset,owner;hud::Family family;std::uint64_t original,actual;};
unsigned packet_bytes(Kind kind){return kind==Kind::number?96:kind==Kind::bar?48:80;}
void pair(Source s,unsigned offset,bool wide,std::vector<Expected> &expected,hud::Family family=hud::Family::party) {
    check(window_ui::display().drawable_width==(wide?2560:1440));
    Guest before(s.cpu);
    for(unsigned i=0;i<2;++i) {
        const unsigned lane=s.kind==Kind::number?(i?88:72):s.kind==Kind::bar?(i?40:32):(i?64:48);
        const unsigned at=offset+lane;const auto original=xyz(primitives*2+i);
        // The native renderer owns placement. Neither display aspect may
        // change the source bytes; retain all XYZ/Z bits from the guest store.
        const auto actual=original;
        st64(kScratchpadBase+at,actual);
        std::memcpy(before.scratch.data()+at,&actual,8);
        callback(s,kScratchpadBase+at,original);
        expected.push_back({at,s.cpu.r[29].w[0],family,original,actual});
    }
    before.unchanged(s.cpu);++primitives;
}
void sealed(unsigned bank,unsigned bytes,const std::vector<Expected> &expected) {
    std::vector<std::uint8_t> owned(g_spr+bank,g_spr+bank+bytes);
    const auto claims=hud::seal(bank,owned);check(claims.count==expected.size()&&hud::valid(claims,bytes));
    check(claims.serial!=0);
    for(unsigned i=0;i<claims.count;++i) {
        const auto &v=claims.vertices[i];const auto &e=expected[i];
        check(v.offset==e.offset-bank&&v.owner==e.owner&&v.family==e.family);
        check(v.original==e.original&&v.actual==e.actual&&v.frame==42&&v.epoch==hud::epoch);
        check(v.display==window_ui::display());
    }
    const auto immutable=claims;
    // DMA metadata and packet bytes are owned. Source lifetime/RAM/scratch
    // mutation after sealing cannot alter their contents or issue them twice.
    st64(listsp+2216,0);std::memset(g_spr,0,kScratchpadSize);scratch_revision::invalidate();
    check(std::memcmp(&immutable,&claims,sizeof claims)==0);
    for(unsigned i=0;i<claims.count;++i)check(load<std::uint64_t>(owned.data()+claims.vertices[i].offset)==claims.vertices[i].actual);
    check(hud::seal(bank,owned).count==0);check(hud::accept(claims,bytes));check(!hud::accept(claims,bytes));
}
void reject(Source source,unsigned address=kScratchpadBase+48,const std::source_location where=std::source_location::current()) {
    if(address>=kScratchpadBase&&address<=kScratchpadBase+kScratchpadSize-8)st64(address,xyz(1));
    Guest before(source.cpu);callback(source,address,xyz(1));before.unchanged(source.cpu);
    const auto first=hud::seal(0,{g_spr,8192}),second=hud::seal(8192,{g_spr+8192,8192});
    if(first.count||second.count)throw std::runtime_error("HUD refusal "+std::to_string(rejections)+" was admitted; caller line "+std::to_string(where.line()));
    check(!first.count&&!second.count);++rejections;
}
struct Hook {void(*run)(Cpu&);Kind kind;unsigned base,offset,value,sprite_register,pc;};
/* GENERATED_HUD_HOOKS */
void pointer_group_source() {
    namespace pg=at1::presented_geometry;
    for(unsigned rewrite=0;rewrite<3;++rewrite) {
        begin(true);pg::cancel();pg::begin({42,90,7,0,13},hud::epoch.load());
        Cpu c=registers(0x120000);c.r[17].w[0]=0x411480;c.r[13].w[0]=kScratchpadBase;
        for(unsigned offset=0;offset<80;offset+=8)st64(kScratchpadBase+offset,0);
        st64(kScratchpadBase,hud::burst_fill_tag);st64(kScratchpadBase+8,hud::burst_fill_regs);
        // Execute the production transformer's actual two XYZ store seams.
        // The fixture owns source arguments, not a fabricated packet claim.
        for(unsigned i=0;i<2;++i) {
            c.r[14].d[0]=std::uint64_t((1728+(i?110:10))*16)|(std::uint64_t((1824+(i?70:20))*16)<<16);
            const auto hook=std::find_if(hooks.begin(),hooks.end(),[i](const auto &h){return h.pc==(i?0x114a00u:0x1149acu);});
            check(hook!=hooks.end());const auto before=c;hook->run(c);check(std::memcmp(&before,&c,sizeof c)==0);
        }
        check(pg::parts==1 && !pg::refused);
        pg::Source authored;authored.ticket=pg::active;authored.actions=std::make_shared<const int>(1234);
        authored.actions_revision=pg::active.identity.serial;pg::add(authored,{10,20,110,70});
        check(pg::publish(authored));const auto source=pg::find(42);check(source && source->parts==1);
        if(rewrite==1)st64(kScratchpadBase+40,ld64(kScratchpadBase+40)); // identical UV write revokes whole packet
        if(rewrite==2)hud::reset();
        const auto claims=hud::seal(0,{g_spr,80});pg::Roster admitted;
        if(!rewrite) {
            check(claims.count==2 && hud::accept(claims,80));hud::Walker walk(g_spr,claims);
            walk.begin_tag(g_spr,5,hud::burst_fill_tag,hud::burst_fill_regs);
            check(!walk.endpoint(g_spr+48,ld64(kScratchpadBase+48),true));
            const auto pair=walk.endpoint(g_spr+64,ld64(kScratchpadBase+64),false);check(bool(pair));
            {hud::Scope scope(&*pair);check(hud::active_pointer && !hud::active);const auto &p=hud::active_pointer->first;
                admitted.accept(p.frame,p.scene_invocation,p.epoch,p.reserved);}
            check(!hud::active_pointer && admitted.complete(*source));
            auto duplicate=admitted;const auto &t=source->ticket;
            duplicate.accept(t.identity.source,t.identity.serial,t.packet_epoch,0);check(!duplicate.complete(*source));
            auto foreign=*source;++foreign.ticket.identity.serial;check(!admitted.complete(foreign));
            for(const float scale:{1.f,0.75f,0.8333333f,0.5714286f}) {
                const auto image=pg::project(source,700,scale);check(bool(image));
                check(image->identity==source->ticket.identity && image->actions==source->actions && image->count==1);
                const auto &r=image->bounds[0];check(r.contains((r.left+r.right)/2,(r.top+r.bottom)/2) && r.contains(r.left,r.top));
                check(!r.contains(r.right,(r.top+r.bottom)/2) && !r.contains((r.left+r.right)/2,r.bottom));
            }
            const auto held=pg::project(source,701,0.75f);
            // Party consumption shares the existing frame slot, but cannot
            // consume input's immutable payload before native color sealing.
            const hud::ScenePartyTicket party{111,42,hud::epoch.load(),window_ui::display()};
            check(hud::begin_party(party));hud::publish_party(party,1);
            check(hud::take_party(42).count==1 && pg::find(42)==source);
            for(unsigned frame=43;frame<49;++frame) {
                pg::begin({frame,90,7,0,13},hud::epoch.load());auto next=authored;next.ticket=pg::active;check(pg::publish(next));
            }
            check(!pg::find(42) && *std::static_pointer_cast<const int>(held->actions)==1234);
            hud::reset();check(!pg::find(48) && held->identity.source==42);
        } else {check(claims.count==0 && !admitted.complete(*source));if(rewrite==2)check(!pg::find(42));}
        pg::cancel();
    }
    std::cout<<"pointer source geometry PASS: real post-store -> Claims/Walker -> complete roster, rewrite/reset and held author\n";
}
}

int main() try {
    // Complete 9-piece frames through both inline and stretched routes, each
    // member of HP/MP rows, and every numeric digit packet. Four-card repetition
    // is covered by ownership and unique scratch offsets, not shared atlas ID.
    for(bool wide:{false,true})for(bool mp:{false,true})for(bool stretch:{false,true}) {
        begin(wide);const unsigned base=mp?hpmp:hp,bank=(stretch?8192:0);
        unsigned offset=bank;std::vector<Expected> expected;
        const auto add=[&](Source s){pair(s,offset,wide,expected);offset+=packet_bytes(s.kind);};
        for(unsigned piece=0;piece<9;++piece)add(frame_piece(base,piece,stretch));
        add(panel(base,1,mp?10:7)); // the selected ordinary/special character name
        for(unsigned row:{2u,4u,6u})add(panel(base,row)); // HP, slash, backing
        if(mp)for(unsigned row:{8u,10u,12u})add(panel(base,row)); // MP, slash, backing
        for(unsigned row:{3u,5u,9u,11u})if(mp||row<8)for(unsigned digit=0;digit<10;++digit) {
            st32(base+row*48+20,digit*1111);add(number(base,row));
        }
        for(unsigned row:{7u,13u})if(mp||row<8)for(unsigned route:{0x1246d8u,0x12487cu})add(bar(base,row,route));
        check(offset-bank<=8192);sealed(bank,offset-bank,expected);
    }
    for(unsigned name:{0u,1u,2u,3u,4u,5u,6u,7u,10u}) {
        begin();std::vector<Expected> expected;pair(panel(hp,1,name),0,false,expected);sealed(0,80,expected);
    }
    for(bool wide:{false,true}) {
        begin(wide);std::vector<Expected> expected;
        for(unsigned row=0;row<3;++row)pair(encounter(row),row*80,wide,expected,hud::Family::encounter);
        sealed(0,240,expected); // frame + backing + mutable live fill
    }
    // One complete animated quad, all six type30 phases. Source XYZ remains
    // identical in both display aspects; anchoring belongs to the renderer.
    for(bool wide:{false,true})for(unsigned phase=0;phase<6;++phase) {
        begin(wide);std::vector<Expected> expected;
        pair(dialogue_advance(phase),0,wide,expected,hud::Family::dialogue_advance);
        for(const auto &v:expected)check(v.actual==v.original);
        sealed(0,80,expected);
    }

    // Every recovered party caller, list, descriptor and sprite witness matters.
    for(unsigned offset:{2216u,2256u,2272u,2296u,2368u}) {
        begin();auto s=panel(hp,2);st64(listsp+offset,ld64(listsp+offset)^0x100000000ull);reject(s);
    }
    for(unsigned bad=0;bad<8;++bad) {
        begin();auto s=panel(hpmp,2);
        if(bad==0)st32(hpmp+14*48,1);
        if(bad==1)st32(hpmp+16,123);
        if(bad==2)st32(hpmp+20,52);
        if(bad==3)st32(hpmp+13*48,0x49da60);
        if(bad==4)st16(hpmp+13*48+12,20);
        if(bad==5){std::memcpy(g_ram+0x190000,g_ram+hpmp+2*48,48);st32(s.cpu.r[29].w[0]+40,0x190000);}
        if(bad==6)s.sprite=0x49da24; // shared atlas, wrong paired descriptor
        if(bad==7)st32(s.cpu.r[29].w[0]+40,hpmp+2*48+1);
        reject(s);
    }
    for(unsigned index:{8u,9u,11u,65535u}){begin();reject(panel(hp,1,index));}
    for(unsigned bad=0;bad<6;++bad) {
        begin();auto s=frame_piece(hp,4,true);const unsigned sp=s.cpu.r[29].w[0];
        if(bad==0)st64(sp+96,0x120db8);
        if(bad==1)st64(sp+64,0x11592c);
        if(bad==2)st8(listsp+272+35,0);
        if(bad==3)st32(listsp-224+36,listsp+288);
        if(bad==4)st32(listsp+272,0x411020);
        if(bad==5)st64(listsp-224+216,0x117140);
        reject(s);
    }
    begin();{auto s=frame_piece(hp,2,true);s.sprite=atlas;reject(s);}
    for(unsigned offset:{4216u,4224u,4296u,4336u,4280u}) {
        begin();auto s=number(hpmp,9);st64(s.cpu.r[29].w[0]+offset,0);reject(s);
    }
    begin();reject(number(hp,2)); // shared font/card row cannot own numbers
    for(unsigned offset:{32u,168u,200u,240u}) {
        begin();auto s=bar(hp,7,0x1246d8);st64(s.cpu.r[29].w[0]+offset,0);reject(s);
    }
    for(unsigned offset:{48u,80u,2312u,2352u,2368u,40u}) {
        begin();auto s=encounter(1);st32(encounter_sp+offset,0);reject(s);
    }
    for(unsigned bad=0;bad<4;++bad) {
        begin();auto s=encounter(1);const unsigned desc=0x42d470+48;
        if(bad==0)s.sprite=0x415c4c;
        if(bad==1)st16(desc+8,1);
        if(bad==2)st16(desc+12,20);
        if(bad==3){std::memcpy(g_ram+0x190000,g_ram+desc,48);st32(encounter_sp+40,0x190000);}
        reject(s);
    }
    for(unsigned phase=0;phase<6;++phase)for(unsigned offset:{48u,80u,2312u,2352u,2368u,2384u}) {
        begin();auto s=dialogue_advance(phase);st32(advance_sp+offset,0);reject(s);
    }
    for(unsigned bad=0;bad<8;++bad) {
        begin();auto s=dialogue_advance(3);
        if(bad==0){std::memcpy(g_ram+0x190000,g_ram+advance_descriptor,48);st32(advance_sp+40,0x190000);}
        if(bad==1)st32(advance_descriptor,advance_atlas+20);
        if(bad==2)st16(advance_descriptor+8,1);
        if(bad==3)st16(advance_descriptor+12,0);
        if(bad==4)st32(advance_descriptor+32,4); // same atlas, different live animation phase
        if(bad==5)s.sprite=advance_atlas-20;
        if(bad==6)s.sprite=advance_atlas+6*20;
        if(bad==7)++s.sprite;
        reject(s);
    }
    for(unsigned bad=0;bad<7;++bad) {
        begin();auto s=panel(hp,2);unsigned address=kScratchpadBase+48;
        if(bad==0)address=0x1000;
        if(bad==1)address=kScratchpadBase-8;
        if(bad==2)address=kScratchpadBase+kScratchpadSize;
        if(bad==3)++address;
        if(bad==4)hud::enabled=false;
        if(bad==5)hud::frame_provider=nullptr;
        if(bad==6)window_ui::publish_display({});
        reject(s,address);
    }
    // No stale legacy transform or mismatched upper XYZ bits can certify the
    // current source contract, including otherwise valid family/owner chains.
    for(bool wide:{false,true})for(unsigned family=0;family<5;++family)for(unsigned high=0;high<2;++high) {
        begin(wide);auto s=family==0?panel(hp,2):family==1?number(hp,3):
            family==2?bar(hp,7,0x1246d8):family==3?encounter(1):dialogue_advance(2);
        const auto original=xyz(0);
        const std::uint64_t actual=high?(original^(1ull<<45)):at1_battle_hud::right_xyz(original);
        check(actual!=original);st64(kScratchpadBase+48,actual);
        Guest before(s.cpu);callback(s,kScratchpadBase+48,original);before.unchanged(s.cpu);
        check(hud::seal(0,{g_spr,80}).count==0);++rejections;
    }
    // Lane provenance: an adjacent UV write preserves XYZ; any rewrite of its
    // own lane, even with identical bits, retires the post-store witness.
    for(unsigned rewrite=0;rewrite<3;++rewrite) {
        begin();auto s=panel(hp,2);st64(kScratchpadBase+48,xyz(0));callback(s,kScratchpadBase+48,xyz(0));
        if(rewrite==0)st64(kScratchpadBase+56,0xabcdef); // other half of the quadword
        if(rewrite==1)st64(kScratchpadBase+48,xyz(0));
        if(rewrite==2)store(g_spr+48,xyz(1)); // raw byte mismatch, without the revision helper
        const auto claims=hud::seal(0,{g_spr,80});check(claims.count==(rewrite==0?1u:0u));hud::drop(claims);
    }

    // These functions are the actual three statements extracted from the
    // instrumenter's output, not hand-written equivalents. Each original
    // source register, address register, CPU budget and other guest byte stays.
    check(hooks.size()==16);
    for(const auto &hook:hooks) {
        begin();Source s=hook.kind==Kind::number?number(hp,3):hook.kind==Kind::bar?bar(hp,7,0x1246d8):
            hook.kind==Kind::frame?frame_piece(hp,4,false):panel(hp,1,7);
        const unsigned address=kScratchpadBase+512;
        s.cpu.r[hook.base].w[0]=address-hook.offset;
        s.cpu.r[hook.value].d[0]=xyz(hook.pc);
        if(hook.sprite_register)s.cpu.r[hook.sprite_register].w[0]=s.sprite;
        Guest before(s.cpu);const auto original=s.cpu.r[hook.value].d[0];
        std::memcpy(before.scratch.data()+512,&original,8);
        hook.run(s.cpu);before.unchanged(s.cpu);
        const auto claims=hud::seal(0,{g_spr,1024});check(claims.count==1);
        check(claims.vertices[0].offset==512&&claims.vertices[0].original==original&&claims.vertices[0].actual==original);
        check(claims.vertices[0].owner==s.cpu.r[29].w[0]&&claims.vertices[0].frame==42);hud::drop(claims);
    }
    // The actual generic sprite stores1149ac/114a00 carry every dialogue phase
    // through the new family branch, preserving the original value register.
    unsigned advance_seams=0;
    for(const auto &hook:hooks)if(hook.pc==0x1149ac||hook.pc==0x114a00)for(unsigned phase=0;phase<6;++phase) {
        begin();auto s=dialogue_advance(phase);const unsigned address=kScratchpadBase+512;
        s.cpu.r[hook.base].w[0]=address-hook.offset;s.cpu.r[hook.value].d[0]=xyz(phase);
        s.cpu.r[hook.sprite_register].w[0]=s.sprite;
        Guest before(s.cpu);const auto original=s.cpu.r[hook.value].d[0];
        std::memcpy(before.scratch.data()+512,&original,8);hook.run(s.cpu);before.unchanged(s.cpu);
        const auto claims=hud::seal(0,{g_spr,1024});check(claims.count==1);
        const auto &v=claims.vertices[0];
        check(v.family==hud::Family::dialogue_advance&&v.offset==512&&v.owner==advance_sp);
        check(v.original==original&&v.actual==original&&v.frame==42);hud::drop(claims);++advance_seams;
    }
    check(advance_seams==12);
    // Negative ordering control: moving the real callback before its store
    // must lose the witness, even though the final packet bytes are identical.
    begin();{auto s=panel(hp,2);st64(kScratchpadBase+48,xyz(0));
        callback(s,kScratchpadBase+48,xyz(0));st64(kScratchpadBase+48,xyz(0));
        check(hud::seal(0,{g_spr,80}).count==0);}
    pointer_group_source();
    std::cout<<"native HUD source PASS: "<<primitives<<" primitive pairs, "<<rejections<<" refusals, "<<hooks.size()
        <<" actual instrumented store seams; "<<checks<<" checks; CPU/RAM unchanged, owned original/actual XYZ\n";
    std::cout<<"dialogue advance source PASS: six phases, identity XYZ at both display aspects, complete caller chain and12 actual store invocations\n";
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
