#include "at1_battle_numbers_source.hpp"
#include "at1_native_ui_bridge.hpp"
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

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t) {throw std::runtime_error("unexpected IO load");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) {throw std::runtime_error("unexpected IO store");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(std::uint32_t,Reg128&) {throw std::runtime_error("IO128 load");}
void slow_st128(std::uint32_t,const Reg128&) {throw std::runtime_error("IO128 store");}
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
    unsigned burst_x=530;
    bool party_ticket{};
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
namespace at1_system_menu { int draw_native_list(Cpu&,int){return 0;} }
constexpr int at1_system_page_binding=0;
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
    check(ps2::renderer::gpu::battle_numbers_bridge::valid(draw),"real consumer must accept the produced typed contract");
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
    } else {st64(stack_top+8,0x2b9264);st64(stack_top+80,0x1cf4a0);}
    Cpu c{};
    for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x12340000+i;c.r[i].d[1]=0x56780000+i;}
    c.r[28].d[0]=0xa7ea70;c.r[29].d[0]=stack_top;c.r[31].d[0]=s.resume();c.budget=1000000;
    c.r[4].d[0]=context;c.r[5].d[0]=s.first();c.r[6].d[0]=s.burst?s.burst_x:470;c.r[7].d[0]=s.burst?170:40;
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
    check(a.pc==b.pc && a.sa==b.sa && a.base==b.base,"continuation identity");
    for(unsigned f=20;f<32;++f)check(a.f[f]==b.f[f],"callee-saved floating registers");
    check((a.fcr31&~kFpuCondition)==(b.fcr31&~kFpuCondition),"FPU control and exception state");
    check(!std::memcmp(&a.vu0,&b.vu0,sizeof(Vu0Regs)) && !std::memcmp(a.cop0,b.cop0,sizeof(a.cop0)),"unrelated CPU state");
}
void packet_runs(const Result&original,const num::Draw&draw) {
    std::size_t offset=scenario.prior*2;
    for(unsigned i=0;i<draw.run_count;++i) {
        const auto &r=draw.runs[i];
        if(r.numeric) {
            check(original.packets.at(offset)==ld64(0x94b360) && original.packets.at(offset+1)==ld64(0x94b368),"actual ALPHA tag");
            check(original.packets.at(offset+2)==0x44 && original.packets.at(offset+3)==0x42,"actual ALPHA state");offset+=4;
            check(original.packets.at(offset)==0x3400000000008001ull && original.packets.at(offset+1)==0xf160,"actual numeric header");
            if(original.packets.at(offset+2)!=0x156 || (original.packets.at(offset+3)&scene_source::material_texture_fields)!=r.tex0 || original.packets.at(offset+4)!=r.rgbaq)
                std::cerr<<"numeric header actual "<<std::hex<<original.packets.at(offset+2)<<' '<<original.packets.at(offset+3)<<' '<<original.packets.at(offset+4)<<" expected 156 "<<r.tex0<<' '<<r.rgbaq<<std::dec<<'\n';
            check(original.packets.at(offset+2)==0x156 && (original.packets.at(offset+3)&scene_source::material_texture_fields)==r.tex0 && original.packets.at(offset+4)==r.rgbaq,"numeric source lineage/tint");
            check(original.packets.at(offset+6)==(0x4400000000008000ull|r.count) && original.packets.at(offset+7)==0x5353,"actual numeric glyph tag");offset+=8;
            for(unsigned g=0;g<r.count;++g) {
                const auto&s=r.sprites[g];
                check(original.packets.at(offset)==s.uv0 && original.packets.at(offset+1)==s.xyz0 && original.packets.at(offset+2)==s.uv1 && original.packets.at(offset+3)==s.xyz1,"actual numeric UVXYZ");offset+=4;
            }
        } else {
            check(original.packets.at(offset)==0x8400000000008001ull && original.packets.at(offset+1)==0xf5353160,"actual sign header");
            const auto&s=r.sprites[0];
            check(r.count==1 && original.packets.at(offset+2)==0x156 && (original.packets.at(offset+3)&scene_source::material_texture_fields)==r.tex0 && original.packets.at(offset+4)==r.rgbaq,"sign source lineage/tint");
            check(original.packets.at(offset+5)==s.uv0 && original.packets.at(offset+6)==s.xyz0 && original.packets.at(offset+7)==s.uv1 && original.packets.at(offset+8)==s.xyz1,"actual sign UVXYZ");offset+=10;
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
        check(bool(target)==(captured.row.current.number.size<=5),"Burst bounded live placement");
        if(target) {
            check(target->x+int(captured.row.width()*16)==636*16 && target->y==(228-24)*16,"Burst follows first visible party slot");
            const auto receipt=source::detail::docked_burst;
            check(receipt.frame==42 && receipt.epoch==7 && receipt.bounds.left==target->x &&
                  receipt.bounds.top==target->y,"only acknowledged native placement reaches the ordered charge lane");
        }
    }
    c=seed(s);fixture_native=true;accept_native=false;bool failed=false;
    try{run(c);}catch(const std::runtime_error &){failed=true;}
    check(failed && native_calls==1 && !stock_widgets && !formatter_calls,
          "owned renderer refusal replayed a source group");
    if(s.burst) check(!source::detail::docked_burst.frame,"native refusal published a docked white row");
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
int main(int argc,char**argv) {try {
    check(argc==2,"retail ELF input");
    std::ifstream input(argv[1],std::ios::binary);const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    check(elf.size()==9974324,"pinned ELF size");baseline.resize(kRamSize);std::copy(elf.begin()+0x1000,elf.end(),baseline.begin()+0x100000);
    std::memcpy(g_ram,baseline.data(),kRamSize);
    std::string error;auto &wide=ps2::at1_widescreen::session();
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
    const auto c=list_entry(Scenario{.burst=true,.current=2080,.burst_x=617});
    check(!source::detail::prepare(c),"classic overhang needs the authenticated wide roster");
    refusal_guards();continuation_cases();placement_refusals();
    std::cout<<"PASS "<<checks<<" checks: actual list/formatter geometry oracle, native numbers, live RAM/ABI, ordered prefix, fatal refusal, state/list continuation\n";
} catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
