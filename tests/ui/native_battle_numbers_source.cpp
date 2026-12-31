#include "at1_ui_bindings.hpp"
#include "at1_text_overlay.hpp"
#include "ps2/generated.hpp"
#include "native_image_source_fixture.hpp"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {

void breakpoint(Cpu&,std::uint32_t) {throw std::runtime_error("breakpoint");}
}
using namespace ps2;
namespace num=at1::battle_numbers;
namespace source=ps2::at1_battle_numbers_source;
namespace hud=at1::hud_source;
constexpr unsigned context=0x1c00000, stack_top=0x1d00000, party=0x1b00000;
constexpr unsigned return_pc=0x2b8d70, burst_return=0x2f5034;
unsigned checks{};
void check(bool yes,const char *message) {++checks;if(!yes)throw std::runtime_error(message);}
[[noreturn]] void bad_endpoint(const char *unit,unsigned entry) {
    std::cerr<<unit<<" endpoint "<<std::hex<<entry<<std::dec<<'\n';
    throw std::runtime_error("unexpected original endpoint");
}
struct Scenario {
    bool burst{}; unsigned list=0x4a2f28,row=3,current=1234,maximum=5678,bank{},prior{};
    std::uint32_t override{},encoded{};
    unsigned burst_x=530,burst_y=170;
    bool party_ticket{},collapsed{};
    unsigned first()const{return burst?0x4a2c28+4*48:list+row*48;}
    unsigned count()const{return burst?2:3;}
    unsigned end()const{return burst?0x4a2c28+6*48:list+(list==0x4a2f28?14:8)*48;}
    unsigned resume()const{return burst?burst_return:return_pc;}
};
Scenario scenario;
bool fixture_native{},accept_native=true,throw_native{},yield_dma{},mutate_flush{},want_preempt{},ready_captured{};
unsigned stock_widgets{},formatter_calls{},native_calls{},sibling_calls{},preempt_calls{};
std::vector<std::uint64_t> packet_stream;
std::vector<std::string> events;
num::Draw captured;
std::vector<std::uint8_t> baseline,ready_ram;

namespace ps2 {
bool preempt(Cpu&) {++preempt_calls;return want_preempt;}
namespace at1_text {
bool observe(Cpu&,std::uint32_t pc) {
    // This numeric-only fixture has no configured story text or active actor
    // balloon. The production list hook is still present verbatim; its text
    // owner boundary must stay inert and reject any other text endpoint.
    check(pc==0x1163e4,"unexpected text owner endpoint in numeric list");
    return false;
}
}
namespace at1_system_menu { int draw_native_list(Cpu&,const PageBinding&){return 0;} }
void fixture_list_entry(const Cpu &c) {
    if(c.r[16].w[0]==scenario.first() && !ready_captured) {
        ready_ram.assign(g_ram,g_ram+kRamSize);ready_captured=true;
        if (scenario.burst && scenario.party_ticket) {
            const auto sp=c.r[29].w[0]+112;
            const auto display=at1::ui_coordinates::DisplayMetrics{2304,1440,2304,1440,1};
            at1_battle_hud::detail::burst_fills={&c,17,42,7,ld64(sp+184),sp,
                party-at1_battle_hud::party_offset,context,4,display,1};
        }
    }
}
bool fixture_widget(Cpu&c) {
    const auto d=c.r[5].w[0];
    check(c.r[4].w[0]==context,"list must pass its own context");
    if(d>=scenario.first() && d<scenario.first()+scenario.count()*48) {
        ++stock_widgets;events.push_back("original");return false;
    }
    ++sibling_calls;events.push_back("sibling");c.pc=c.r[31].w[0];return true;
}
bool fixture_libc(Cpu&c,unsigned entry) {
    if(entry==225) {
        ++formatter_calls;
        // The standard-library endpoint supplies only bounded decimal bytes.
        // No native acceptance is admitted until libc's persistent init is done.
        const auto n=std::snprintf(reinterpret_cast<char*>(g_ram+c.r[4].w[0]),64,
            reinterpret_cast<const char*>(g_ram+c.r[5].w[0]),std::int32_t(c.r[6].w[0]));
        c.r[2].sd[0]=n;
    } else if(entry==254) c.r[2].sd[0]=std::strlen(reinterpret_cast<const char*>(g_ram+c.r[4].w[0]));
    else if(entry==242) {
        const auto *p=std::strchr(reinterpret_cast<const char*>(g_ram+c.r[4].w[0]),int(c.r[5].w[0]));
        c.r[2].d[0]=p?unsigned(reinterpret_cast<const std::uint8_t*>(p)-g_ram):0;
    } else return false;
    c.pc=c.r[31].w[0];return true;
}
void unit_008F(Cpu&c,unsigned entry,unsigned) {
    if(entry==253 && yield_dma) {yield_dma=false;c.pc=0x33fa78|kUnwind;return;}
    check(entry==253 || entry==132 || entry==239,"original DMA endpoint");
    if(entry==239) {
        check(c.r[5].w[0]==0x80000000 || c.r[5].w[0]==0x80002000,"DMA bank source");
        const auto offset=c.r[5].w[0]&8192u, bytes=c.r[6].w[0]*16u;
        check(bytes<=8192,"DMA bank span");
        const auto begin=packet_stream.size();packet_stream.resize(begin+bytes/8);
        std::memcpy(packet_stream.data()+begin,g_spr+offset,bytes);
        events.push_back("dma");
        if(mutate_flush) {mutate_flush=false;st32(scenario.first()+28,0x80404040);}
    }
    // A hardware/library call may clobber a0. The resumed list owns its repair.
    c.r[4].d[0]=0xfeed0000;c.pc=c.r[31].w[0];
}
void unit_008B(Cpu&c,unsigned entry,unsigned) {check(entry==123,"DMA wait endpoint");c.r[4].d[0]=0xfeed0001;c.pc=c.r[31].w[0];}
// GENERATED_BODIES
}

bool ignored_ram(unsigned address) {
    // Dead 116588/119a94/libc child frames are not serialized continuations of
    // an acknowledged native group. The still-live list and caller frames are.
    if(address>=stack_top-0x4000 && address<stack_top-64)return true;
    for(unsigned at:{0u,4u,48u,64u})if(address>=context+at && address<context+at+4)return true;
    if((address>=0xc26120 && address<0xc26520) || (address>=0xa7a75c && address<0xa7a760))return true;
    return false;
}
void same_live_ram(const std::vector<std::uint8_t>&other,const char *message) {
    check(other.size()==kRamSize,"RAM snapshot size");
    for(unsigned i=0;i<kRamSize;++i)if(!ignored_ram(i) && other[i]!=g_ram[i]) {
        std::cerr<<"RAM difference 0x"<<std::hex<<i<<" expected "<<unsigned(other[i])<<" got "<<unsigned(g_ram[i])<<std::dec<<'\n';
        check(false,message);
    }
    ++checks;
}
bool submit(const num::Draw&draw) {
    ++native_calls;
    check(num::valid(draw),"real consumer must accept the produced typed contract");
    // Preparation may not mutate live numeric state before native acceptance.
    same_live_ram(ready_ram,"numeric side effect before renderer ACK");

    check(draw.texture.image==scene_source::ImageSource{num::texture_descriptor,0,0} &&
          draw.texture.palette.image==scene_source::ImageSource{num::texture_descriptor,1,7},
          "native TIM2 image and latched palette lineage");
    check(bool(draw.party.invocation)==scenario.party_ticket,"exact issued HUD ticket");
    if (scenario.party_ticket) check(draw.party_ordinal==4,"one native ratio owns Burst ordinal four");
    if(throw_native)throw std::bad_alloc();
    if(!accept_native)return false;
    captured=draw;events.push_back("native");return true;
}
Cpu seed(Scenario s) {
    scenario=s;std::memcpy(g_ram,baseline.data(),baseline.size());std::memset(g_spr,0x3c,sizeof(g_spr));
    source_memory_revision::replace_ram(g_ram);
    fixture_native=false;accept_native=true;throw_native=false;yield_dma=false;mutate_flush=false;want_preempt=false;ready_captured=false;
    stock_widgets=formatter_calls=native_calls=sibling_calls=preempt_calls=0;
    packet_stream.clear();events.clear();captured={};
    at1_battle_hud::detail::burst_fills={};
    num::submitter=submit;hud::enabled=true;hud::frame_provider=+[]()->std::uint64_t{return 42;};hud::epoch=7;
    const auto base=kScratchpadBase+8192*s.bank;
    st32(context,base+16*s.prior);st32(context+4,base);st32(context+48,s.prior);st32(context+64,s.bank);st32(context+100,0);
    st32(0xa76bd8,kScratchpadBase);st32(0xa76bdc,kScratchpadBase+8192);st32(0xa76be0,0x80000000);st32(0xa76be4,0x80002000);
    st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    st64(source::detail::rgba,0x3f80000080402010ull);st32(source::detail::fade,128);st32(0xa7a798,0);
    st32(0xa7a75c,0xfffffffeu);st32(ld32(0x8fb7f8)+56,1);
    const auto texture=source::detail::texture;
    st32(texture,1024);st32(texture+4,128);st16(texture+16,1);st16(texture+26,64);st16(texture+304,7);st16(texture+306,7);
    st64(texture+32,1024u|(4ull<<14)|(0x13ull<<20)|(8ull<<26)|(7ull<<30)|(1ull<<34)|(32ull<<37)|(1ull<<61));
    static constexpr std::array<std::uint8_t,256*128> pixels{};
    static constexpr std::array<std::uint8_t,16*16*4> palette{};
    native_image_fixture::publish({{texture,0,0},256,128,0x13,pixels});
    native_image_fixture::publish({{texture,1,7},16,16,0,palette});
    constexpr auto path=at1::battle_materials::sheets[0].path;
    std::memcpy(g_ram+texture+40,path.data(),path.size());st8(texture+40+path.size(),0);
    st32(s.first()+(s.burst?48:0)+16,s.current);
    if(!s.burst)st32(s.first()+96+16,s.maximum);
    // Exercise one independently owned group at a time. Later numeric siblings
    // carry an unsupported value and must continue through the original owner.
    if(!s.burst && s.list==0x4a2f28 && s.row==3)st32(s.list+9*48+16,unsigned(-1));
    for(unsigned i=0;i<s.count();++i){st32(s.first()+48*i+28,s.override);if(s.burst?i==1:i!=1)st32(s.first()+48*i+20,s.encoded);}
    // Real 119060 wrapper and 1163B0 prologue create +32/+48 return witnesses.
    if(s.burst) {
        st64(stack_top,party+0xdd1d4-0xca170);st64(stack_top+16,0x2f58b8);st64(stack_top+32,0x1cf414);
        st32(party+4,(1728+7)*16);st32(party+8,(1824+3)*16);st64(party+448,0x10000);
        for(unsigned i=0;i<4;++i)st16(party+64+i*96+56,i%2?i:0xffff);
        if(s.collapsed) {
            // The ELMA-II close-up hides both HP cards. The third slot
            // is the visible singer with MP.
            st32(party+4,1728*16);st32(party+8,(1824+300)*16);
            constexpr unsigned ids[]{0,6,7,0xffff};
            for(unsigned i=0;i<4;++i) {
                st16(party+64+i*96+56,ids[i]);
                st32(party+64+i*96+80,i==2?2617:0);
            }
        }
    } else {st64(stack_top+8,0x2b9264);st64(stack_top+80,0x1cf4a0);}
    Cpu c{};
    for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x12340000+i;c.r[i].d[1]=0x56780000+i;}
    c.r[28].d[0]=0xa7ea70;c.r[29].d[0]=stack_top;c.r[31].d[0]=s.resume();c.budget=1000000;
    c.r[4].d[0]=context;c.r[5].d[0]=s.first();c.r[6].d[0]=s.burst?s.burst_x:470;c.r[7].d[0]=s.burst?s.burst_y:40;
    c.pc=0x119060;
    ready_ram.assign(g_ram,g_ram+kRamSize);
    return c;
}
void run(Cpu &c,unsigned depth=0) {
    unsigned turns=0;
    if(fixture_native && scenario.prior && events.empty())events.push_back("native-prefix");
    while(c.pc!=scenario.resume()) {
        check(++turns<200,"bounded source continuation");
        c.pc&=~kUnwind;
        ps2::dispatch(c,0,depth);depth=0;
    }
}
struct Result {Cpu cpu;std::vector<std::uint8_t> ram;std::vector<std::uint64_t> packets;unsigned stock,formats,siblings;std::vector<std::string> order;};
Result result(Cpu c) {
    const auto bytes=ld32(context)-ld32(context+4);
    check(bytes<8192 && bytes%16==0,"final original bank extent");
    const auto first=packet_stream.size();packet_stream.resize(first+bytes/8);
    std::memcpy(packet_stream.data()+first,g_spr+(ld32(context+4)-kScratchpadBase),bytes);
    return {c,{g_ram,g_ram+kRamSize},packet_stream,stock_widgets,formatter_calls,sibling_calls,events};
}
void same_abi(const Cpu&a,const Cpu&b) {
    for(unsigned r:{0u,16u,17u,18u,19u,20u,21u,22u,23u,26u,27u,28u,29u,30u,31u})
        check(!std::memcmp(&a.r[r],&b.r[r],sizeof(Reg128)),"live callee/caller registers");
    check(a.pc==b.pc && a.sa==b.sa,"continuation identity");
    for(unsigned f=20;f<32;++f)check(a.f[f]==b.f[f],"callee-saved floating registers");
    check((a.fcr31&~kFpuCondition)==(b.fcr31&~kFpuCondition),"FPU control and exception state");
    check(!std::memcmp(&a.vu0,&b.vu0,sizeof(Vu0Regs)) && !std::memcmp(a.cop0,b.cop0,sizeof(a.cop0)),"unrelated CPU state");
}
void packet_runs(const Result&original,const num::Draw&draw) {
    std::size_t offset=scenario.prior*2;
    const auto &row=draw.row;
    const bool burst=row.kind==num::Kind::burst;
    const auto compare_glyph=[&](unsigned at,std::size_t record) {
        const auto glyph=num::glyph(row.kind,row.scalar(at));
        const auto uv=[](unsigned u,unsigned v){return (u*16+8)|(std::uint64_t(v*16+8)<<16);};
        const auto xyz=[](int x,int y){return unsigned(x+1728*16)|(std::uint64_t(y+1824*16)<<16);};
        const auto x=row.x(at), y=row.current.y;
        check(original.packets.at(record)==uv(glyph.u,glyph.v) && original.packets.at(record+1)==xyz(x,y) &&
            original.packets.at(record+2)==uv(glyph.u+glyph.width,glyph.v+glyph.height) &&
            original.packets.at(record+3)==xyz(x+int(glyph.width*16),y+int(glyph.height*16)),
            "native glyph source and screen rectangles match retail");
    };
    for(unsigned i=0;i<(burst?2u:3u);++i) {
        const bool numeric=burst ? i==1 : i!=1;
        if(numeric) offset+=4; // ALPHA state before the numeric sprite header.
        check((original.packets.at(offset+3)&scene_source::material_texture_fields)==draw.texture.tex0 &&
            std::uint32_t(original.packets.at(offset+4))==draw.tint,"retail atlas and tint");
        if(numeric) {
            const auto count=i==2?row.maximum.number.size:row.current.number.size;
            const auto first=i==2?row.current.number.size+1:0;
            offset+=8;
            for(unsigned j=0;j<count;++j,offset+=4) compare_glyph(first+j,offset);
        } else {
            compare_glyph(row.current.number.size,offset+5);
            offset+=10;
        }
    }
    check(offset==original.packets.size(),"complete original group packet coverage");
}
void differential(Scenario s) {
    auto c=seed(s);run(c);const auto original=result(c);
    check(original.stock==s.count() && original.formats==(s.burst?1:2),"original exactly once");
    c=seed(s);fixture_native=true;run(c);
    check(native_calls==1 && stock_widgets==0 && formatter_calls==0,"native owns before formatter and packets");
    check(ld32(context+48)==s.prior && ld32(context)==ld32(context+4)+16*s.prior,
          "native draw wrote the retired transport context");
    check(packet_stream.empty(),"native number draw reached DMA");
    check(ld32(context+64)==s.bank,"native number draw changed an obsolete bank");
    check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0x3c;}),
          "native number draw wrote scratch packets");
    const auto next=std::find(events.begin(),events.end(),"native");
    check(next!=events.end(),"native ordered event");
    if(s.prior)check(next!=events.begin() && *(next-1)=="native-prefix","ordered prefix precedes native group");
    check(sibling_calls==original.siblings,"next list descriptors once");
    check(!std::memcmp(g_ram+0xc26120,ready_ram.data()+0xc26120,1024) &&
          !std::memcmp(g_ram+0xa7a75c,ready_ram.data()+0xa7a75c,4),"native numbers changed retired texture residency");
    same_abi(original.cpu,c);same_live_ram(original.ram,"accepted live RAM differential");packet_runs(original,captured);
    if(s.burst) {
        check(captured.wide && captured.row.placement.frame==42 && captured.row.placement.epoch==7,"live Burst party lineage");
        const auto target=num::percent_origin(captured.row);
        check(bool(target),"one- through six-digit Burst bounded by the roster lane");
        check(target->x+int(captured.row.width()/2)*16==627*16 && target->y==156*16,
              "entire Burst run shares the dedicated gauge row without clipping");
        if(s.collapsed && captured.row.end_x()>640*16) {
            auto classic=captured;classic.wide=false;
            auto stale=captured;++stale.row.placement.epoch;
            auto no_anchor=captured;no_anchor.row.placement={};
            auto invalid=captured;invalid.row.placement.party.right=641*16;
            check(!num::valid(classic) && !num::valid(stale) && !num::valid(no_anchor) && !num::valid(invalid),
                  "offscreen source needs an authenticated wide roster");
            if(s.party_ticket) {
                auto stale_ticket=captured;++stale_ticket.party.frame;
                check(!num::valid(stale_ticket),"discard stale window transaction");
            }
        }
    }
    c=seed(s);fixture_native=true;accept_native=false;bool failed=false;
    try{run(c);}catch(const std::runtime_error &){failed=true;}
    check(failed && native_calls==1 && !stock_widgets && !formatter_calls,
          "owned renderer refusal replayed a source group");
    same_live_ram(ready_ram,"refused native number draw committed guest state");

}
Cpu list_entry(Scenario s) {
    auto c=seed(s);
    // Execute the two actual original prologues once, stopping at their first
    // list entry through the ordinary depth boundary; no synthetic host token.
    ps2::dispatch(c,0,kMaxDepth);
    check(c.pc==0x1163b0,"wrapper depth continuation");
    ps2::dispatch(c,0,kMaxDepth);
    check(c.pc==0x116588,"list depth continuation");
    c.pc=0x1163e4;c.r[31].d[0]=0x11907c;c.r[4].d[0]=context;
    // Caller/list frames are now initialized; preparation must not alter them.
    ready_ram.assign(g_ram,g_ram+kRamSize);
    return c;
}
void refusal_guards() {
    using Change=void(*)(Cpu&);
    const Change changes[]={
        +[](Cpu&c){c.budget=-1;},+[](Cpu&c){c.r[28].d[0]=0;},
        +[](Cpu&c){st64(c.r[29].w[0]+32,0);},+[](Cpu&){st32(0x4a2f28+14*48,1);},
        +[](Cpu&){st32(0x56e288,0x3f000000);},+[](Cpu&){st16(0x49da60+14,1);},
        +[](Cpu&){st32(scenario.first()+24,0x9680d8);},+[](Cpu&){st32(scenario.first()+16,unsigned(-1));},
        +[](Cpu&){at1_tim2_transfer::invalidate(source::detail::texture,0);},+[](Cpu&){st16(source::detail::texture+16,2);},
        +[](Cpu&){st16(source::detail::texture+306,8);},+[](Cpu&){st8(source::detail::texture+40,'X');},
        +[](Cpu&){st64(source::detail::texture+32,0);},+[](Cpu&){st32(0xa7a798,1);},
        +[](Cpu&){st32(context+100,unsigned(-1));},
        +[](Cpu&){st32(ld32(0x8fb7f8)+56,0);},+[](Cpu&){st32(0x8fb7f8,kRamSize-20);},
        +[](Cpu&){hud::frame_provider=nullptr;},+[](Cpu&){hud::epoch=0;},
        +[](Cpu&){at1_tim2_transfer::invalidate(source::detail::texture,1);},
        +[](Cpu&){native_image_fixture::publish(source::detail::texture,0);},
        +[](Cpu&){
            std::array<std::uint8_t,16*16*4> wrong{};
            wrong[3]=129;
            native_image_fixture::publish({{source::detail::texture,1,7},16,16,0,wrong});
        },
        +[](Cpu&){
            std::array<std::uint8_t,16*16*4> wrong{};
            // The seeded image maps the slash and first digit columns to 0.
            // A legal CT32 color here cannot merge their paint unless neutral.
            wrong[0]=64;wrong[3]=128;
            native_image_fixture::publish({{source::detail::texture,1,7},16,16,0,wrong});
        },
        +[](Cpu&){st32(scenario.first()+28,0x80404040);},
    };
    for(auto change:changes) {
        auto c=list_entry({});change(c);const auto before=c;
        const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize),spr(g_spr,g_spr+kScratchpadSize);
        check(source::draw_list(c)==0,"unsupported source must refuse");
        check(!native_calls && !std::memcmp(&c,&before,sizeof(c)),"guard cannot submit or mutate CPU");
        check(!std::memcmp(g_ram,ram.data(),kRamSize) && !std::memcmp(g_spr,spr.data(),kScratchpadSize),"guard cannot mutate RAM or packet bank");
    }
    // No catch around renderer commit: an exception is not a refusal/replay.
    auto c=list_entry({});throw_native=true;const auto ram=ready_ram;bool threw=false;
    try{source::draw_list(c);}catch(const std::bad_alloc&){threw=true;}
    check(threw && native_calls==1 && !stock_widgets,"commit exception propagates without original replay");
    same_live_ram(ram,"exception before ACK has no guest commit");
}
void atlas_overlap_scope() {
    namespace transfer=ps2::at1_tim2_transfer;
    constexpr auto texture=source::detail::texture;
    const auto palette=[&](unsigned alpha) {
        std::array<std::uint8_t,16*16*4> pixels{};
        // A legal CT32 color, but not the neutral outline required when
        // the slash and first digit both write the same destination cell.
        pixels[0]=64;pixels[1]=80;pixels[2]=96;pixels[3]=alpha;
        native_image_fixture::publish({{texture,1,7},16,16,0,pixels});
    };
    for(const Scenario s:{Scenario{},Scenario{.maximum=567},Scenario{.burst=true,.current=780}}) {
        const bool overlap=!s.burst && s.maximum==5678;
        auto c=list_entry(s);
        const auto control=source::detail::prepare(c);
        check(bool(control),"overlap fixture does not admit the original palette");
        palette(128);
        check(!transfer::battle_atlas_ready({texture,0,0},{texture,1,7}),
              "fixture failed to reject the global overlap proof");
        const auto plan=source::detail::prepare(c);
        check(bool(plan)!=overlap,s.burst ? "a separate percent run depends on the HP slash proof" :
              overlap ? "a true slash/digit overlap bypassed its color proof" :
                        "a short HP row depends on a nonexistent slash overlap");
        if(plan) {
            check(plan->draw.row.width()==control->draw.row.width(),"palette change moved row endpoints");
            const auto &row=plan->draw.row;
            constexpr std::uint32_t color=0x80605040u;
            std::vector<std::uint32_t> pixels(std::size_t(row.width())*row.height());
            check(num::paint(row,[](unsigned,unsigned){return color;},pixels) &&
                  std::ranges::count(pixels,color)>0 &&
                  std::ranges::all_of(pixels,[](auto px){return !px || px==color;}),
                  "the disjoint row cannot preserve the legal source color");
            check(source::draw_list(c)==int(s.count()) && native_calls==1 && !stock_widgets && !formatter_calls,
                  "non-overlapping source did not commit exactly its own numeric run");
        }
        c=list_entry(s);palette(129);const auto before=c;
        check(source::draw_list(c)==0 && !native_calls && !std::memcmp(&before,&c,sizeof(c)),
              "palette above admitted alpha was accepted without a physical overlap");
    }
}
void continuation_cases() {
    Scenario s;s.prior=509;s.bank=1;
    auto c=list_entry(s);fixture_native=true;
    // The durable source list frame resumes directly. Obsolete cursor/bank
    // fields are deliberately invalid and cannot select a second path.
    st32(context,0xdead0000);st32(context+4,0xbaad0000);st32(context+48,0xffffffff);st32(context+64,99);
    ready_ram.assign(g_ram,g_ram+kRamSize);
    const auto saved_cpu=c;const auto saved_ram=ready_ram;
    c={};std::memset(g_ram,0,sizeof(g_ram));c=saved_cpu;std::memcpy(g_ram,saved_ram.data(),kRamSize);
    run(c);
    check(native_calls==1 && !stock_widgets && !formatter_calls && packet_stream.empty(),
          "restored list source did not submit one native number group");
    // The original loop owns preemption; native formatter cycles are not billed
    // as an arbitrary synthetic estimate. The next list entry remains resumable.
    c=list_entry({});fixture_native=true;want_preempt=true;c.budget=0;
    ps2::dispatch(c,0,0);
    check(c.pc==(0x1163e4|kUnwind) && native_calls==1 && preempt_calls==1,"existing list budget/preempt boundary");
    check(c.r[16].w[0]==scenario.first()+144,"resume starts after acknowledged group");
    c.budget=100000;run(c);check(native_calls==1,"preempt cannot replay accepted group");
}
void wide_stat_spacing() {
    const auto row=[](unsigned digits) {
        const auto maximum=*num::format(std::int32_t(digits));
        constexpr int u=16, current_right=500*u, end=current_right+45*u;
        return *num::pair({*num::format(1234),current_right-36*u,200*u,u},
                          {maximum,end-int(maximum.size)*9*u,200*u,u});
    };
    constexpr unsigned u=16;
    constexpr std::uint32_t outline=0x80323232u;
    const auto color=[&](unsigned,unsigned) {return outline;};
    const auto full=row(5678);
    const auto classic=num::display_row(full,false), wide=num::display_row(full,true);
    check(num::has_glyph_overlap(classic) && !num::has_glyph_overlap(wide),
          "wide stat slash still intersects the maximum's first digit");
    check(classic.current.x==full.current.x && classic.delimiter_x()==full.delimiter_x() &&
          classic.maximum.x==full.maximum.x && classic.width()==full.width(),
          "wide stat spacing changed classic coordinates");
    check(wide.current.x==full.current.x-2*u && wide.maximum.x==full.maximum.x &&
          wide.current.y==full.current.y && wide.end_x()==full.end_x(),
          "wide stat spacing moved the right anchor, baseline or digit widths");
    check(num::display_row(row(678),true).delimiter_x()==wide.delimiter_x() &&
          num::display_row(row(8),true).delimiter_x()==wide.delimiter_x(),
          "wide stat slashes do not align across different maximum values");
    std::vector<std::uint32_t> pixels(std::size_t(wide.width())*wide.height());
    check(num::paint_display(wide,nullptr,color,pixels),"wide stat ink refused by the production painter");
    const auto slash=unsigned((wide.delimiter_x()-wide.current.x)/u);
    const auto maximum=unsigned((wide.maximum.x-wide.current.x)/u);
    check(maximum==slash+10 && pixels[slash-2]==outline && pixels[slash-1]==0 &&
          pixels[slash]==outline && pixels[maximum-1]==0 && pixels[maximum]==outline,
          "wide stat separator lacks a clear pixel on either side");
    const auto burst=*num::percentage({*num::format(550),300*u,200*u,u});
    const auto visual_burst=num::display_row(burst,true);
    check(visual_burst.current.x==burst.current.x && visual_burst.end_x()==burst.end_x(),
          "wide stat spacing moved unrelated Burst percent ink");
}

void placement_refusals() {
    Scenario s;s.burst=true;
    for(unsigned fault=0;fault<3;++fault) {
        const auto c=list_entry(s);
        if(fault==0)st64(party+448,0);
        if(fault==1)st64(stack_top+32,0);
        if(fault==2)for(unsigned i=0;i<4;++i)st16(party+64+i*96+56,0xffff);
        const auto plan=source::detail::prepare(c);
        check(bool(plan) && !num::percent_origin(plan->draw.row),"hidden/foreign/empty party cannot relocate Burst");
    }
}
void classic_burst_numbers() {
    ::at1::camera::publish_x_scale(::at1::camera::classic_x_scale);
    for(unsigned x:{530u,597u,598u,759u}) {
        auto c=list_entry({.burst=true,.current=410,.burst_x=x,.burst_y=141,.collapsed=true});
        if(x>597) {
            st64(party+448,0);
            check(!source::detail::prepare(c),"hidden roster moved an offscreen classic Burst");
            st64(party+448,0x10000);
        }
        check(source::draw_list(c)==2 && native_calls==1 && !captured.wide && !captured.party.invocation,
              "classic close camera dropped the active Burst row without a window ticket");
        const auto &row=captured.row;
        const auto paint=num::display_row(row,captured.wide);
        check(row.current.x==int(x-36)*16 && row.end_x()==int(x+43)*16 &&
              paint.current.x==int(std::min(x,597u)-36)*16 && paint.current.y==117*16 &&
              paint.width()==79 && paint.end_x()<=640*16 && !num::percent_origin(row),
              "classic Burst must shift only the painted row and only by its overflow");
        if(x>597) {
            auto stale=captured;++stale.row.placement.epoch;
            auto wrong_aspect=captured;wrong_aspect.wide=true;
            check(!num::valid(stale) && !num::valid(wrong_aspect),"stale roster authorized a classic close-up");
        }
    }
    ::at1::camera::publish_x_scale(::at1::camera::wide_x_scale);
}
void burst_panel() {
    namespace h=ps2::at1_battle_hud;
    constexpr int u=16, base_x=1728*u, base_y=1824*u;
    constexpr unsigned owner=party+h::burst_offset-h::party_offset;
    ps2::at1_widescreen::Patch cold;
    for(const std::array camera : std::array{std::array{469,168},std::array{597,180},
                                           std::array{598,180},std::array{759,141}}) {
        const auto [x,y]=camera;
        const auto list=list_entry(Scenario{.burst=true,.current=410,.burst_x=unsigned(x),
                                            .burst_y=unsigned(y),.collapsed=x>=598});
        const auto sp=list.r[29].w[0];
        st16(owner+40+100,x);
        st16(owner+40+102,y);
        // Full track, partial bottom-up fill, top rail and bottom cap.
        constexpr std::array bounds{std::array{7,20,17,120},std::array{7,43,17,120},
                                    std::array{0,0,26,106},std::array{0,106,26,141}};
        for(unsigned i=0;i<bounds.size();++i) {
            const bool fill=i<2;
            auto leaf=list;
            const auto leaf_sp=sp-(fill?2304u:2320u);
            set32(leaf.r[29],leaf_sp);
            const auto desc=h::burst_base+48*i;
            st64(leaf_sp+40,desc);
            if(fill) {
                st64(leaf_sp+2224,desc);
                st64(leaf_sp+64,0x116940);
                st64(leaf_sp+2296,0x1163f4);
            } else {
                st64(leaf_sp+48,0x114a70);
                st64(leaf_sp+80,0x118b90);
                st64(leaf_sp+2312,0x1163f4);
            }
            const auto sprite=ld32(desc);
            const auto [x0,y0,x1,y1]=bounds[i];
            screen_source::Draw draw;
            draw.count=2;draw.frame=42;draw.textured=true;draw.fixed_uv=true;
            draw.texture.image={num::texture_descriptor,0,0};
            draw.vertices[0]={unsigned(base_x+(x+x0)*u),unsigned(base_y+(y+y0)*u),42,0x80706050,108,124};
            draw.vertices[1]={unsigned(base_x+(x+x1)*u),unsigned(base_y+(y+y1)*u),42,0x80706050,188,924};
            const auto old=draw;
            check(h::place_burst_gauge(leaf,fill?6:0,sprite,draw,true),"owned gauge accepts all four sprites");
            for(unsigned j=0;j<2;++j) {
                const auto &a=old.vertices[j],&b=draw.vertices[j];
                check(int(b.x)-int(a.x)==(614-x)*u && int(b.y)-int(a.y)==(180-y)*u &&
                      a.u==b.u && a.v==b.v && a.z==b.z && a.rgba==b.rgba,
                      "gauge uses a stable common translation without rescaling its live fill");
            }
            auto other=old;
            check(!h::place_burst_gauge(leaf,fill?6:0,sprite+20,other,true) && other.vertices[0].x==old.vertices[0].x,
                  "foreign sprite cannot use Burst's lane");
            ::at1::camera::publish_x_scale(::at1::camera::classic_x_scale);
            st64(party+448,0);
            check(!h::place_burst_gauge(leaf,fill?6:0,sprite,other,false) && other.vertices[0].x==old.vertices[0].x,
                  "hidden party cannot bring back an offscreen gauge");
            st64(party+448,0x10000);
            for(auto *session:{&cold,&ps2::at1_widescreen::session()}) {
                auto classic=old;
                session->screen_draw(leaf,sprite,fill?6:0,classic);
                for(unsigned j=0;j<2;++j) {
                    const auto &a=old.vertices[j],&b=classic.vertices[j];
                    check(int(b.x)-int(a.x)==std::min(0,597-x)*u && a.y==b.y &&
                          a.u==b.u && a.v==b.v && a.z==b.z && a.rgba==b.rgba,
                          "classic gauge and fill must follow the percent sign on cold boot and resize");
                }
            }
            ::at1::camera::publish_x_scale(::at1::camera::wide_x_scale);
        }
    }
}

void centered_burst_aperture() {
    namespace coords=at1::ui_coordinates::source;
    namespace camera=at1::camera;
    constexpr int u=coords::gs_units;
    for(const auto scale:{camera::wide_x_scale,camera::x_scale({16,10}),camera::x_scale({21,9}),.999f}) {
        int center=-1;
        for(const auto value:{0,9,99,999,9999,99999,999999}) {
            const num::PercentAnchor party{{505*u,629*u,325*u},42,7,scale};
            const auto row=num::percentage({*num::format(value),700*u,117*u,u},party);
            check(bool(row),"wide aperture admits full percentage run even when its source is totally offscreen");
            const auto origin=num::percent_origin(*row);
            check(bool(origin),"admitted percentage has a wide origin");
            const int midpoint=origin->x/u+int(row->width()/2);
            if(center<0)center=midpoint;
            const auto left=coords::wide_x(origin->x/double(u),coords::Anchor::center,scale);
            const auto right=coords::wide_x(origin->x/double(u)+row->width(),coords::Anchor::center,scale);
            check(midpoint==center && midpoint==num::BurstPanel::center_x(scale) &&
                  left>=8 && right<=632.5,
                  "all digit counts stay centered over their gauge and within the fitted right margin");
            check(origin->y/u==156 && origin->y/u+int(row->height())==178,
                  "full number stays below notices and above the gauge");
        }
    }
    const auto to_stage=[](double x) {return coords::wide_x(x,coords::Anchor::center,camera::wide_x_scale);};
    check(to_stage(num::BurstPanel::center_x(camera::wide_x_scale))==550.25,
          "16:9 panel anchors near the exact 4:3 viewport fraction");
}

int main(int argc,char**argv) {try {
    check(argc==2,"retail ELF input");
    std::ifstream input(argv[1],std::ios::binary);const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    check(elf.size()==9974324,"pinned ELF size");baseline.resize(kRamSize);std::copy(elf.begin()+0x1000,elf.end(),baseline.begin()+0x100000);
    std::string error;auto &wide=ps2::at1_widescreen::session();
    classic_burst_numbers();
    std::memcpy(g_ram,baseline.data(),kRamSize);
    check(wide.bind_cold_boot(elf,error),error.c_str());check(wide.begin_frame(42),"source wide frame");
    for(unsigned bank:{0u,1u})for(unsigned prior:{0u,7u,509u}) {
        Scenario s;s.bank=bank;s.prior=prior;differential(s);s.row=9;s.current=7;s.maximum=99;differential(s);
        s.burst=true;s.current=2520;differential(s);
    }
    for(unsigned value:{0u,1u,99u,999999u}){Scenario s;s.list=0x4a2d78;s.current=value;s.maximum=9999;differential(s);s.burst=true;differential(s);}
    Scenario tinted;tinted.override=0x60201030;differential(tinted);tinted.burst=true;differential(tinted);
    Scenario encoded;encoded.encoded=1016032064;differential(encoded);encoded.burst=true;differential(encoded);
    Scenario overhang;overhang.burst=true;overhang.current=2080;overhang.burst_x=617;overhang.party_ticket=true;
    differential(overhang);
    const Scenario close{.burst=true,.current=780,.burst_x=759,.burst_y=141,.party_ticket=true,.collapsed=true};
    differential(close);
    differential({.burst=true,.current=2150,.burst_x=759,.burst_y=141,.party_ticket=true,.collapsed=true});
    differential({.burst=true,.current=1440,.burst_x=579,.burst_y=180,.party_ticket=true,.collapsed=true});
    auto live=list_entry(close);
    ready_captured=false;ps2::fixture_list_entry(live);
    check(bool(source::detail::prepare(live)),"live close camera fixture");
    st32(party+64+2*96+80,0);
    check(!source::detail::prepare(live),"entire party below the scene");
    st32(party+64+2*96+80,2617);
    live.r[18].sd[0]=INT64_MAX-15;
    check(!source::detail::prepare(live),"unrepresentable Burst origin");
    // The headless/native 16:9 canvas has no host-window party transaction.
    // The exact same list and visible card still own the placement.
    differential({.burst=true,.current=780,.burst_x=759,.burst_y=141,.collapsed=true});
    differential({.burst=true,.current=780,.burst_x=530,.burst_y=180,.collapsed=true});
    differential({.burst=true,.current=999999,.burst_x=759,.burst_y=141,.collapsed=true});
    const auto clipped=list_entry(Scenario{.burst=true,.current=780,.burst_x=759,.burst_y=141,.collapsed=true});
    st64(party+448,0);
    check(!source::detail::prepare(clipped),"a hidden first digit needs a visible roster");
    auto classic=list_entry(Scenario{.burst=true});
    // A window can be resized back to 4:3 without unbinding the native
    // renderer. Preserve stock placement through that transition as well.
    ::at1::camera::publish_x_scale(::at1::camera::classic_x_scale);
    const auto classic_plan=source::detail::prepare(classic);
    check(classic_plan && !num::percent_origin(classic_plan->draw.row),"4:3 keeps authored Burst position");
    const auto stats=list_entry(Scenario{});
    const auto classic_stats=source::detail::prepare(stats);
    check(classic_stats && !classic_stats->draw.wide,"returning to 4:3 kept wide HP/MP spacing");
    ::at1::camera::publish_x_scale(::at1::camera::wide_x_scale);
    const auto wide_stats=source::detail::prepare(stats);
    check(wide_stats && wide_stats->draw.wide,"returning to 16:9 lost wide HP/MP spacing");
    const auto painted=[](const num::Draw &draw){return num::display_row(draw.row,draw.wide);};
    check(painted(classic_stats->draw).delimiter_x()==classic_stats->draw.row.delimiter_x() &&
          painted(wide_stats->draw).delimiter_x()==classic_stats->draw.row.delimiter_x()-2*16,
          "queued HP/MP rows must retain the aspect active at submission");
    refusal_guards();atlas_overlap_scope();continuation_cases();placement_refusals();wide_stat_spacing();
    classic_burst_numbers();burst_panel();centered_burst_aperture();
    std::cout<<"PASS "<<checks<<" checks: actual list/formatter geometry oracle, native numbers, live RAM/ABI, ordered prefix, fatal refusal, state/list continuation\n";
} catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
