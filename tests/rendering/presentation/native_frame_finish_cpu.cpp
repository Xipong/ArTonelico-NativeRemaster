#include "../../fixtures/retail_ee_image.hpp"
#include "at1_game_cadence.hpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned display=0x1b00000,output=0x1800000,stack=0x1f00000,gp=0xc00000;
constexpr unsigned returned=0x152dd4,suspended=0x12340000,game=0x1c00000;
struct Call {unsigned pc;bool operator==(const Call&) const = default;};
std::vector<Call> calls;
std::vector<bool> interrupt_changes;
unsigned timer{},sleep_mode{},suspend_at{},checks{},cases{},active_case{},preemptions{},snapshots{},acks{};
std::uint64_t clock_now{}, scan_period=18724, graphics_status{};
int thread_id=1;
bool native_mode{},yield_loop{};
void check(bool value,const char *why) {++checks;if(!value)throw std::runtime_error(why);}
void callee(Cpu&,unsigned,unsigned,unsigned);
void callback(Cpu&,unsigned,unsigned);
}

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint32_t slow_ld32(unsigned at) {
    check(!native_mode && at==0x10000000,"unexpected frame MMIO read");
    return timer;
}
std::uint64_t slow_ld64(unsigned) {throw std::runtime_error("unexpected frame 64-bit MMIO read");}
std::uint16_t slow_ld16(unsigned) {throw std::runtime_error("unexpected frame 16-bit MMIO read");}
std::uint8_t slow_ld8(unsigned) {throw std::runtime_error("unexpected frame 8-bit MMIO read");}
void slow_st64(unsigned,std::uint64_t) {throw std::runtime_error("frame finish attempted retired graphics transfer");}
void slow_st32(unsigned a,std::uint32_t v) {slow_st64(a,v);}
void slow_st16(unsigned a,std::uint16_t v) {slow_st64(a,v);}
void slow_st8(unsigned a,std::uint8_t v) {slow_st64(a,v);}
void slow_ld128(unsigned,Reg128&) {throw std::runtime_error("frame finish attempted FIFO read");}
void slow_st128(unsigned,const Reg128&) {throw std::runtime_error("frame finish attempted FIFO write");}
bool preempt(Cpu& c) {
    if(yield_loop) {++preemptions; return true;}
    c.budget=1000000;
    return false;
}
void breakpoint(Cpu&,unsigned) {throw std::runtime_error("frame cadence arithmetic trap");}
void dispatch(Cpu &c,unsigned,unsigned depth) {callback(c,c.pc,depth);}
std::uint64_t now() {return clock_now;}
std::uint64_t hblank_cycles() {return scan_period;}
void set_interrupts(Cpu &c,bool enabled) {
    interrupt_changes.push_back(enabled);
    c.cop0[12]=enabled ? (c.cop0[12]|0x10000u) : (c.cop0[12]&~0x10000u);
}
namespace kernel { int current_thread() {return thread_id;} }
namespace hw {
std::uint64_t graphics_status() {return ::graphics_status;}
void clear_vblank_latch() {++acks;at1_game_cadence::acknowledge();}
}
}

namespace {
#include "frame_finish_oracle.inc"

void callback(Cpu &c,unsigned target,unsigned depth) {
    if(target==0x106c68) { (native_mode ? native : raw)(c,target,depth);return; }
    if(target==0x13a12c) {
        st32(gp-17088,ld32(gp-17088)+1);
        c.pc=c.r[31].w[0];return;
    }
    if(target==0x1448a8)st32(game+4,ld32(game+4)+1);
    else if(target==0x1028b8)st32(game+8,ld32(game+8)+1);
    else if(target==0x3a02f8 || target==0x33dc68)st32(game+12,ld32(game+12)+1);
    else if(target==0x14d070)set32(c.r[2],sleep_mode);
    else throw std::runtime_error("unexpected real frame callback");
    calls.push_back({target});
    if(calls.size()==suspend_at) { c.pc=suspended; return; }
    if(native_mode && target==0x33dc68) { native_wait(c,target);return; }
    c.pc=c.r[31].w[0];
}

void callee(Cpu &c,unsigned unit,unsigned entry,unsigned depth) {
    if(unit==1 && entry==264) {raw(c,0x106a0c,depth);return;}
    if((unit==0x8f && (entry==253 || entry==132 || entry==239)) || (unit==0x8b && entry==123)) {
        check(!native_mode,"native frame retained obsolete SDK work");c.pc=c.r[31].w[0];return;
    }
    unsigned target{};
    if(unit==1 && entry==285)target=0x106c68;
    if(unit==0x11 && entry==69)target=0x1448a8;
    if(unit==0xe && entry==163)target=0x13a12c;
    if(unit==0 && entry==363)target=0x1028b8;
    if(unit==0x13 && entry==128)target=0x14d070;
    if(unit==0xa8 && entry==44)target=0x3a02f8;
    if(unit==0x8f && entry==128)target=0x33dc68;
    callback(c,target,depth);
}

Cpu seed(bool current,unsigned elapsed,unsigned target,unsigned pending,unsigned sleep) {
    native_mode=current;timer=elapsed;sleep_mode=sleep;suspend_at=0;
    yield_loop=false;preemptions=0;snapshots=0;calls.clear();acks=0;interrupt_changes.clear();
    clock_now=100;
    graphics_status=0;
    thread_id=1;
    at1_game_cadence::reset();
    at1_game_cadence::start_scan();
    clock_now+=elapsed*scan_period;
    std::memset(PS2_RAM+display,0xa5,128);std::memset(PS2_RAM+output,0xb7,1024);
    std::memset(PS2_RAM+game,0,16);std::memset(PS2_SPR,0xd3,kScratchpadSize);
    st32(display,output+64);st32(display+4,output);st32(display+36,123);
    st32(display+48,pending?4:0);st32(display+64,1);st32(display+68,9);
    st32(display+72,target);st32(display+100,pending==2?0xffffffffu:0);
    st32(gp-32400,0x500000);st32(gp-32396,0x510000);st32(gp-32392,0);
    st32(gp-17088,0);
    st32(at1_game_cadence::graphics_configuration+8,0);
    st16(at1_game_cadence::graphics_configuration,1);
    st32(0xade670+816,0x520000);
    Cpu c{};for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234000000000000ull+i;c.r[i].d[1]=0x5678000000000000ull+i;}
    c.r[4].d[0]=display;c.r[28].d[0]=gp;c.r[29].d[0]=stack;c.r[31].d[0]=returned;c.budget=1000000;
    return c;
}

void checkpoint(Cpu &c) {
    const Cpu saved=c;
    std::vector<std::uint8_t> ram(PS2_RAM,PS2_RAM+kRamSize);
    state::Writer writer;
    at1_game_cadence::source_state(writer);
    at1_game_cadence::reset();
    std::memset(PS2_RAM,0,kRamSize);c={};
    std::memcpy(PS2_RAM,ram.data(),ram.size());c=saved;
    state::Reader reader(writer.out.data(),writer.out.size());
    at1_game_cadence::source_state(reader);
    source_memory_revision::replace_ram(PS2_RAM);
    ++snapshots;
}

void run(Cpu &c,unsigned entry,bool snapshots_enabled=false) {
    unsigned pc=entry;const auto expected_return=c.r[31].w[0];
    for(unsigned steps=0;steps<200;++steps) {
        if(pc==at1_game_cadence::wait_resume) {
            c.pc=pc;
            check(at1_game_cadence::parked(c,thread_id),"wait admitted before its tick");
            at1_game_cadence::publish(graphics_status);
            native_wait(c,pc);
        } else (native_mode?native:raw)(c,pc,0);
        if(c.pc==expected_return)return;
        if(snapshots_enabled)checkpoint(c);
        if(c.pc==suspended){pc=c.r[31].w[0];suspend_at=0;}
        else {
            pc=c.pc&~kUnwind;
            if(pc==0x106adc)c.budget=-1;
        }
    }
    throw std::runtime_error("frame continuation did not finish");
}

std::array<unsigned,6> result() {
    return {ld32(display+36),ld32(display+68),ld32(gp-17088),
            ld32(game+4),ld32(game+8),ld32(game+12)};
}

void verify(const Cpu &c) {
    check(c.pc==returned && c.r[29].d[0]==stack,"frame return ABI changed");
    check(c.r[16].d[0]==0x1234000000000010ull && c.r[17].d[0]==0x1234000000000011ull,"frame callee-saved registers changed");
    check(ld32(display)==output+64 && ld32(display+4)==output,"frame touched a retired graphics cursor");
    check(std::all_of(PS2_SPR,PS2_SPR+kScratchpadSize,[](auto x){return x==0xd3;}),"frame touched scratch output");
}

void cadence_case() {
    for(auto entry:{0x106b50u,0x106b6cu})for(unsigned pending=0;pending<3;++pending)
    for(auto period:{18724u,18874u})
    for(auto elapsed:{0u,1u,261u,262u,263u,1048u})for(auto target:{0u,1u,4u})for(unsigned sleep=0;sleep<2;++sleep) {
        ++active_case;
        scan_period=period;
        auto old=seed(false,elapsed,target,pending,sleep);run(old,entry);
        const auto expected=result();const auto callbacks=calls;
        auto current=seed(true,elapsed,target,pending,sleep);run(current,entry);
        check(result()==expected && calls==callbacks,"frame cadence or callbacks changed");
        verify(current);++cases;
    }
}

void transition_case() {
    // The tiny native capture costs <1 line. It should finish exactly as a
    // normal one-line picture, including its resource callbacks and final wait.
    constexpr auto graphics=0xade9c0u,effect=stack+32,entry=0x106b50u;
    for(unsigned lines:{0u,1u,263u})for(unsigned quota:{0u,1u,2u})
    for(unsigned preset:{6u,7u})for(bool active:{false,true})
    for(auto ra:{returned,0x2bf69cu,0x2b8a9cu,0x2bf008u}) {
        const bool transition=ra==0x2bf008u || (ra==0x2b8a9cu && active && preset==7);
        const auto expected_lines=!lines && quota==1 && transition ? 1u : lines;
        auto old=seed(false,expected_lines,quota,0,0);run(old,entry);
        const auto expected=result();const auto callbacks=calls;
        auto c=seed(true,lines,quota,0,0);
        std::memcpy(PS2_RAM+graphics,PS2_RAM+display,128);
        set32(c.r[4],graphics);set32(c.r[16],effect);
        st8(effect+34,active);st8(effect+35,preset);
        set32(c.r[31],ra);
        const bool resume=expected_lines!=lines;
        if(resume)suspend_at=2;
        run(c,entry,resume);
        check((!resume || snapshots>0) && callbacks==calls && c.r[29].w[0]==stack &&
              ld32(graphics+36)==expected[0] && ld32(graphics+68)==expected[1] &&
              ld32(gp-17088)==expected[2],
              "transition cadence or callbacks changed");
        ++cases;
    }
}

void suspend_case() {
    constexpr unsigned entry=0x106b50u;
    for(unsigned sleep=0;sleep<2;++sleep) {
        auto baseline=seed(true,0,5,1,sleep);run(baseline,entry);
        const auto expected=result();const auto callbacks=calls;
        for(unsigned n=1;n<=callbacks.size();++n) {
            auto c=seed(true,0,5,1,sleep);suspend_at=n;run(c,entry,true);
            check(snapshots>0 && result()==expected && calls==callbacks,"frame callback checkpoint changed work");
            verify(c);++cases;
        }
        auto c=seed(true,0,5,1,sleep);yield_loop=true;c.budget=-1;run(c,entry,true);
        check(preemptions>=1 && snapshots>=1 && result()==expected && calls==callbacks,"frame loop checkpoint changed work");
        verify(c);++cases;
    }
}

template<class F> void rejects(F call) {bool rejected{};try{call();}catch(const std::runtime_error&){rejected=true;}check(rejected,"frame accepted a retired or changed source");}
void guards_case() {
    for(auto entry:{0x106b50u,0x106b6cu}) {
        auto c=seed(true,0,2,1,0);st8(entry,ld8(entry)^1);rejects([&]{native(c,entry);});
        st8(entry,ld8(entry)^1);c=seed(true,0,2,1,0);run(c,entry);verify(c);++cases;
    }
    for(auto pc:{0x106a0cu,0x106a38u,0x106a44u,0x106a4cu,0x106b28u,0x106b98u,0x106ba4u,0x106bacu,0x106bf0u,0x106c20u}) {
        auto c=seed(true,0,2,1,0);rejects([&]{native(c,pc);});++cases;
    }
    auto c=seed(true,0,2,1,0);suspend_at=1;native(c,0x106b50);
    check(c.pc==suspended,"frame first callback did not suspend");const auto pc=c.r[31].w[0];
    checkpoint(c);st8(0x106a0c,ld8(0x106a0c)^1);rejects([&]{native(c,pc);});
    st8(0x106a0c,ld8(0x106a0c)^1);++cases;
}

void world_map_case() {
    using namespace at1_game_cadence;
    using namespace world_map_timing::checkpoint;
    using world_map_timing::owner_slot;
    using world_map_timing::graphics;
    using world_map_timing::requested_fields;
    reset();
    st32(owner_slot,game);
    Cpu c{};
    set32(c.r[4],graphics);set32(c.r[28],gp);
    check(ld32(0x2cef04)==0x24050002,"retail map quota changed");
    set32(c.r[5],ld32(0x2cef04)&0xffffu);
    quota(c);
    const Finish map{{stack,0x13cd58u,1},graphics};
    st32(gp-17088,0);
    set32(c.r[4],game);
    st32(game+28,0xc1000000u);
    c.f[0]=0x3f800000u;
    c.vu0.vf[5].w[0]=c.vu0.vf[5].w[1]=c.vu0.vf[5].w[2]=c.vu0.vf[5].w[3]=0x3f800000u;
    minimap_step(c);zoom_step(c);exit_fade_step(c);
    publish(0);account_campaign_picture(c,map);
    check(ld32(graphics+requested_fields)==2 && camera_steps()==20 && gradient_steps(19)==19 &&
          c.f[0]==0x3f800000u && c.vu0.vf[5].w[2]==0x3f800000u && ld32(game+28)==0xc1000000u &&
          ld32(gp-17088)==1,"two-field map changed retail motion or campaign time");

    // Snapshot after an odd edge inside a legacy move. The next picture
    // must finish the pair, not begin another one after loading.
    st32(graphics+requested_fields,1);
    st32(gp-17088,0);
    at1_game_cadence::clock.finishes.push_back(map);
    checkpoint(c);
    check(one_field() && camera_steps()==40,"restored map lost its movement units");
    check(gradient_steps(39)==19 && gradient_steps(38)==0 &&
          gradient_steps(37)==18 && gradient_steps(1)==0 && gradient_steps(0xffffffffu)==0xffffffffu,
          "packed gradient state must advance exactly once per two new frames");
    minimap_step(c);
    check(c.f[0]==0x3f000000u,"map minimap step was not halved");
    zoom_step(c);
    check(c.vu0.vf[5].w[2]==0x3f000000u && c.vu0.vf[5].w[3]==0x3f800000u,
          "zoom must scale displacement but preserve homogeneous W");
    exit_fade_step(c);
    check(ld32(game+28)==0xc0800000u,"map fade must keep its duration");
    for(unsigned n=1;n<40;++n) {
        publish(0);account_campaign_picture(c,at1_game_cadence::clock.finishes.at(0));
        check(ld32(gp-17088)==(n+1)/2,"restored map lost campaign tick parity");
    }
    check(ld32(gp-17088)==20,"map made the campaign clock run faster");
    st32(owner_slot,0);
    publish(0);
    account_campaign_picture(c,map);
    check(ld32(gp-17088)==21 && camera_steps()==20,
          "map cadence escaped its scene");
    ++cases;
}

void event_case() {
    using namespace at1_game_cadence;
    for(bool capture:{false,true})for(bool enabled:{false,true}) {
        auto c=seed(true,0,0,0,0);
        c.cop0[12]=enabled ? 0x10001u : 1u;
        st32(graphics_configuration+8,capture);
        publish(0);
        native_wait(c,0x33dc68);
        c.pc&=~kUnwind;
        check(parked(c,thread_id) && acks==1,"wait consumed the old IRQ before arming");
        checkpoint(c);
        publish(0x2000u);
        check(!parked(c,thread_id),"native VBlank did not make its waiter ready");
        if(capture)publish(0);
        graphics_status=capture ? 0 : 0x2000u;
        native_wait(c,wait_resume);
        check(c.pc==returned && c.r[2].w[0]==1 && acks==2,"native wait missed field parity or acknowledgement");
        check(c.cop0[12]==(enabled ? 0x10001u : 1u),"wait changed interrupted mode");
        check(interrupt_changes==(enabled ? std::vector<bool>{false,true,false,true} : std::vector<bool>{}),
              "wait changed interrupt-control boundaries");
        ++cases;
    }
    auto c=seed(true,0,0,0,0);
    thread_id=2;
    native_wait(c,0x33dc68);
    c.pc&=~kUnwind;
    discard_thread(2);
    check(!parked(c,thread_id),"terminated thread still owned its native wait");
    ++cases;
}
}

int main(int argc,char **argv) {
    try {
        check(argc==3,"requires retail ELF and case");ee_fixture::load_retail_payload(argv[1], PS2_RAM);
        source_memory_revision::replace_ram(PS2_RAM);const std::string test=argv[2];
        if(test=="cadence"){cadence_case();transition_case();}else if(test=="suspend")suspend_case();
        else if(test=="guards")guards_case();else if(test=="event")event_case();else if(test=="world-map")world_map_case();
        else throw std::runtime_error("unknown case");
        std::printf("PASS %s: %u scenarios, %u checks\n",test.c_str(),cases,checks);return 0;
    }catch(const std::exception &error){std::fprintf(stderr,"FAIL case %u: %s\n",active_case,error.what());return 1;}
}
