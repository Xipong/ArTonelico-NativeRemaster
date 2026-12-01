#include "ps2/generated.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned stack=0x1f00000,returned=0x12345678,paused=0x76543210;
constexpr unsigned counter=0x8d5c48,active=0x8d5c20,exit_flag=0x8d5cb8,done=0x8d5cc0,profile=0x8d5cf4;
bool native_mode{},pause_calls{},finish_in_work{};
unsigned limit{},iterations{},profile_mode{},preemptions{},checkpoints{},cases{},checks{};
std::vector<std::uint64_t> background;
void check(bool value,const char *why) {++checks;if(!value)throw std::runtime_error(why);}
struct Event {
    unsigned pc,sp,active,flag;
    std::uint64_t count;
    std::array<std::uint64_t,8> arguments;
    bool operator==(const Event&)const=default;
};
std::vector<Event> events;
}

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};unsigned g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*){throw std::runtime_error("retired entry wrote source memory");}
bool preempt(Cpu&){++preemptions;return true;}
#define LOAD(N,T) T slow_ld##N(unsigned){throw std::runtime_error("unexpected device read");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(unsigned,T){throw std::runtime_error("unexpected device write");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t)
void slow_st64(unsigned address,std::uint64_t value) {
    check(!native_mode && address==0x120000e0,"native profiling thread wrote graphics MMIO");
    background.push_back(value);
}
void slow_ld128(unsigned,Reg128&){throw std::runtime_error("unexpected device read");}
void slow_st128(unsigned,const Reg128&){throw std::runtime_error("unexpected device write");}
}

namespace proof {
void callee(Cpu &c,unsigned pc,unsigned) {
    Event event{pc,c.r[29].w[0],ld32(active),ld16(profile),ld64(counter),{}};
    for(unsigned i=0;i<8;++i)event.arguments[i]=c.r[i+4].d[0];
    events.push_back(event);
    if(pc==0x342f20) {
        check(c.r[29].w[0]==stack && ld64(done)==1,"thread completion changed");
        c.pc=returned;return;
    }
    if(pc==0x3bd2b8) {
        ++iterations;
        check(ld32(active)==1,"source work callback lost its active flag");
        if(profile_mode==2)st16(profile,iterations&1?0xffff:0);
        if(profile_mode==3)st16(profile,iterations&1?0:0xffff);
        if(finish_in_work && iterations==limit)st64(exit_flag,1);
        set32(c.r[2],0x24680000u+iterations);
    } else {
        check(pc==0x39f388 && !ld32(active),"thread wait/callback order changed");
        if(!finish_in_work && iterations==limit)st64(exit_flag,1);
        set32(c.r[2],0x35790000u+iterations);
    }
    c.pc=pause_calls?paused:c.r[31].w[0];
}
}

#include "native_font_sdk_oracle.inc"

namespace {
Cpu seed(bool native,unsigned count,unsigned flags,bool end_in_work,bool pauses,bool short_budget) {
    std::memset(g_ram,0,sizeof(g_ram));
    std::fill(g_spr,g_spr+kScratchpadSize,0x5a);
    native_mode=native;iterations=preemptions=0;limit=count;profile_mode=flags;
    pause_calls=pauses;finish_in_work=end_in_work;events.clear();background.clear();
    st64(counter,0xfffffffffffffff0ull);st64(exit_flag,count?0:1);
    st16(profile,flags==1 || flags==3?0xabcd:0);
    Cpu c{};
    for(unsigned i=1;i<32;++i) {
        c.r[i].d[0]=0x1234567800000000ull+i;
        c.r[i].d[1]=0xabcdef0123456000ull+i;
    }
    set32(c.r[29],stack);set32(c.r[31],0x11223344);
    c.fcr31=0x12340000;c.budget=short_budget?40:100000;
    return c;
}

void restore(Cpu &c) {
    const Cpu saved=c;
    const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize);
    c={};std::memset(g_ram,0,sizeof(g_ram));
    std::memcpy(g_ram,ram.data(),ram.size());c=saved;
    source_memory_revision::replace_ram(g_ram);++checkpoints;
}

void run(Cpu &c,bool native,bool round_trip) {
    auto owner=native?extracted::native_thread:extracted::original_thread;
    unsigned pc=0x39efe8;
    for(unsigned step=0;step<100;++step) {
        if(pc==0x342f20)proof::callee(c,pc,0);
        else owner(c,pc,0);
        if(c.pc==returned)return;
        if(c.pc==paused)pc=c.r[31].w[0];
        else {
            check(c.pc&kUnwind,"unexpected thread source continuation");
            pc=c.pc&~kUnwind;c.budget+=100000;
        }
        if(round_trip)restore(c);
    }
    throw std::runtime_error("thread source failed to finish");
}

void thread_case(unsigned count,unsigned flags,bool end_in_work,bool pauses,bool short_budget) {
    auto old=seed(false,count,flags,end_in_work,pauses,short_budget);run(old,false,false);
    const auto old_events=events;
    const auto old_preemptions=preemptions;
    const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize);
    if(count && flags)check(!background.empty(),"retail oracle did not exercise graphics writes");
    auto next=seed(true,count,flags,end_in_work,pauses,short_budget);run(next,true,true);
    check(background.empty(),"thread retained graphics debug output");
    check(events==old_events,"thread callback order/arguments/source state changed");
    check(!std::memcmp(&old,&next,sizeof(Cpu)),"thread final CPU state or source budget changed");
    check(!std::memcmp(ram.data(),g_ram,ram.size()),"thread CPU memory effects changed");
    check(preemptions==old_preemptions,"thread source preemption changed");
    check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto x){return x==0x5a;}),"thread touched graphics scratch data");
    ++cases;
}

void reject_sdk_entries() {
    Cpu c=seed(true,0,0,false,false,false);const Cpu before=c;
    g_watch_on=true;g_watch_base=0;g_watch_end=kRamSize;
    for(const auto &[owner,pc]:extracted::retired) {
        bool rejected{};
        try {owner(c,pc,0);}
        catch(const std::runtime_error &error) {
            rejected=std::string_view(error.what())=="Unreachable retired graphics author";
        }
        check(rejected,"retired SDK entry executed");
        check(!std::memcmp(&c,&before,sizeof(c)),"retired SDK entry changed the CPU");
        check(events.empty() && background.empty(),"retired SDK entry dispatched work");
    }
    g_watch_on=false;
}
}

int main() {
    reject_sdk_entries();
    for(unsigned count:{0u,1u,4u})for(unsigned flags=0;flags<4;++flags)
        for(bool finish:{false,true})for(bool pauses:{false,true})for(bool short_budget:{false,true})
            thread_case(count,flags,finish,pauses,short_budget);
    std::printf("PASS native font and material SDK retirement: %zu rejected entries, %u thread cases, %u RAM/CPU checkpoints, %u checks\n",
                std::size(extracted::retired),cases,checkpoints,checks);
}
