// CPU-only fixture for the actual passive observe -> write_trace_json producer.
// No decoder, generated tree, playback, device, host lifecycle or guest execution.
#include "at1_native_music.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>
namespace ps2 {  alignas(16) std::uint8_t g_ram[kRamSize]{}; std::uint8_t g_spr[kScratchpadSize]{}; }
namespace {
using namespace ps2::at1_native_music;
constexpr std::uint32_t h1=0x20000, h2=0x20100, ptr=0x120000;
ps2::Cpu c{};
std::uint64_t clock_calls{};
ClockSnapshot probe() noexcept {
    ++clock_calls;
    ClockSnapshot result{clock_calls * 6144, clock_calls / 800, 1000 + clock_calls,
            7, 800 + clock_calls, 9, 3, 700 + clock_calls, true, true};
    result.adma_valid=true;result.adma_epoch=2;result.adma_iop_cycles=clock_calls*768;
    result.spu_output_frames=32;result.spu_sink_frames=32;
    result.adma_accepted={256,512};result.adma_consumed={32,32};result.adma_queued={224,480};
    return result;
}
ClockSnapshot full_clock() noexcept {
    ++clock_calls;
    constexpr auto max = std::numeric_limits<std::uint64_t>::max();
    return {max, max, max, max, max, max, max, max, true, true, max, max, max, max,
            {max, max}, {max, max}, {max, max}, {max, max}, {max, max}, true};
}
std::vector<std::uint8_t> expected_ram;
void require(bool b,const char *s) { if(!b) throw std::runtime_error(s); }
void put(std::uint32_t at,std::uint32_t value) {
    std::memcpy(ps2::g_ram+at,&value,4);
    std::memcpy(expected_ram.data()+at,&value,4);
}
void status(std::uint32_t h,unsigned value) {
    ps2::g_ram[h+1]=expected_ram[h+1]=std::uint8_t(value);
}
void emit(std::uint32_t pc) {
    const auto before=c;
    observe(c,pc);
    require(!std::memcmp(&before,&c,sizeof c),"observe changed CPU/PC/budget");
}
void stat(std::uint32_t h,unsigned value) {
    status(h,value); c.r[4].w[0]=h; emit(0x3A7A58);
    c.r[16].w[0]=h; c.r[4].w[0]=0xFFFFFFFC; c.r[2].w[0]=value; emit(0x3A7A74);
}
void time(std::uint32_t h,std::uint32_t p,unsigned value) {
    put(p,value); put(p+4,48000);
    c.r[4].w[0]=h; c.r[5].w[0]=p; c.r[6].w[0]=p+4; emit(0x3A7DD8);
    c.r[16].w[0]=h; c.r[17].w[0]=p; c.r[18].w[0]=p+4;
    c.r[4].w[0]=0xFFFFFFFC; emit(0x3A7E0C);
}
void scalar(std::uint32_t entry,std::uint32_t after,unsigned value) {
    c.r[4].w[0]=h1; emit(entry);
    c.r[16].w[0]=h1; c.r[4].w[0]=0xFFFFFFFC; c.r[2].w[0]=value; emit(after);
}
void control(std::uint32_t entry,std::uint32_t after,unsigned value) {
    c.r[4].w[0]=h1; c.r[5].w[0]=value; emit(entry);
    c.r[16].w[0]=h1; c.r[17].w[0]=value; c.r[4].w[0]=0xFFFFFFFC; emit(after);
}
void game_play(unsigned cue) {
    c.r[4].w[0]=0; c.r[5].w[0]=cue; emit(0x1482D0);
}
}
int main(int argc,char **argv) try {
    require(argc==2,"one capture mode required");
    const std::string_view mode=argv[1];
    std::fill_n(ps2::g_ram+h1,200,0xAB); std::fill_n(ps2::g_ram+h2,200,0xCD);
    expected_ram.assign(ps2::g_ram,ps2::g_ram+ps2::kRamSize);
    put(0x8D4B00,0xDEADBEEF); status(h1,0); status(h2,0);
    c.budget=-17; c.pc=0x123456;
    require(!configure_trace("wrong ELF", probe),"wrong ELF accepted");
    emit(0x1482D0); require(trace_stats().observed==0 && clock_calls==0,"disabled observer ran");
    require(configure_trace(retail_sha256, probe),"retail binding refused");
    if(mode=="dispatch") {
        // Exercise the real observer at every source-bound entry/result with
        // different valid handles in a0/s0 and different time output pointers.
        struct Expected { std::uint32_t pc; unsigned handle; bool poll; };
        constexpr Expected points[] = {
            {0x1482D0,0,false}, {0x148348,0,false}, {0x148628,0,false},
            {0x3A7968,4,false}, {0x3A7984,16,false},
            {0x3A7A58,4,true}, {0x3A7A74,16,true},
            {0x3A8770,4,false}, {0x3A8798,16,false},
            {0x3A9428,4,false}, {0x3A9450,16,false},
            {0x3A96B0,4,false}, {0x3A96D8,16,false},
            {0x3A7DD8,4,true}, {0x3A7E0C,16,true},
            {0x3A81A8,4,true}, {0x3A81C4,16,true},
            {0x3A9120,4,true}, {0x3A913C,16,true},
            {0x3A93C0,4,true}, {0x3A93DC,16,true},
        };
        c.r[4].w[0]=h1; c.r[16].w[0]=h2;
        c.r[5].w[0]=ptr; c.r[6].w[0]=ptr+4;
        c.r[17].w[0]=ptr+8; c.r[18].w[0]=ptr+12;
        put(ptr,123); put(ptr+4,44100); put(ptr+8,456); put(ptr+12,48000);
        for (const auto &point:points) {
            const auto observed=trace_stats().observed, clocks=clock_calls;
            for (const auto unknown:{0u,point.pc-4,point.pc+4,0xFFFFFFFFu}) emit(unknown);
            require(trace_stats().observed==observed && clock_calls==clocks,"unknown trace point admitted");
            const auto retained=trace_events().size();
            emit(point.pc); emit(point.pc);
            require(trace_stats().observed==observed+2,"source trace point missing");
            require(trace_events().size()==retained+(point.poll?1:2),"trace poll/control routing");
            const auto &event=trace_events()[retained];
            const auto expected=point.handle?c.r[point.handle].w[0]:0;
            require(event.argument_handle.address==expected,"trace phase handle register");
            require(event.argument_handle.valid==bool(point.handle),"trace phase handle snapshot");
            const bool time_result=point.pc==0x3A7E0C;
            require(event.time_output_valid[0]==time_result && event.time_output_valid[1]==time_result,
                    "trace time result routing");
            if(time_result) require(event.time_outputs[0]==456 && event.time_outputs[1]==48000,
                                    "trace time result registers");
        }
    } else if(mode=="flood") {
        for(unsigned i=0;i<6000;++i) { c.budget=-int(i); put(0x8D4B00,i); stat(h1,0); }
        game_play(17); game_play(18);
        control(0x3A96B0,0x3A96D8,1); control(0x3A96B0,0x3A96D8,0);
        control(0x3A8770,0x3A8798,128); control(0x3A8770,0x3A8798,256);
        control(0x3A9428,0x3A9450,1); control(0x3A9428,0x3A9450,0);
        control(0x3A7968,0x3A7984,0);
        // A control starts a fresh baseline for subsequent polls.
        stat(h1,0); emit(0x148348); emit(0x148628);
    } else if(mode=="variants") {
        for(unsigned s:{0u,3u,5u,3u}) stat(h1,s);
        stat(h2,3);
        time(h1,ptr,12345); time(h1,ptr+8,12346); time(h1,ptr,12347);
        for(unsigned s:{0u,1u,0u}) scalar(0x3A9120,0x3A913C,s);
        for(unsigned s:{0u,1u,0u}) scalar(0x3A93C0,0x3A93DC,s);
    } else if(mode=="clock") {
        status(h1,3);
        for(unsigned i=0;i<6000;++i) time(h1,ptr,i*32);
        for(unsigned i=0;i<6000;++i) scalar(0x3A81A8,0x3A81C4,i*32);
        time(h1,ptr,32); // clock rewind: never sampled away
        put(ptr,64); put(ptr+4,44100);
        c.r[16].w[0]=h1; c.r[17].w[0]=ptr; c.r[18].w[0]=ptr+4;
        c.r[4].w[0]=0xFFFFFFFC; emit(0x3A7E0C); // second output changed
        scalar(0x3A81A8,0x3A81C4,4); // sample-count rewind
        status(h1,5); time(h1,ptr,999999); time(h1,ptr+8,1000000);
    } else if(mode=="poll-pressure" || mode=="reclaim") {
        const unsigned count=mode=="reclaim" ? 512 : 3000;
        for(unsigned i=0;i<count;++i) { c.r[4].w[0]=0x02000000+i*4; emit(0x3A7A58); }
        if(mode=="poll-pressure") { game_play(17); control(0x3A7968,0x3A7984,0); }
        else {
            for(unsigned i=0;i<2049;++i) { c.r[5].w[0]=i; emit(0x148628); }
            c.r[4].w[0]=0xFFFFFFFF; emit(0x3A7A58);
        }
    } else if(mode=="invalid") {
        for(auto p:{0u,1u,0x01FFFFFCu,0xFFFFFFFCu}) {
            c.r[16].w[0]=p; c.r[17].w[0]=p; c.r[18].w[0]=0xFFFFFFFC;
            emit(0x3A7E0C);
        }
        emit(0xDEADBEEF);
    } else if(mode=="reset") {
        for(unsigned i=0;i<32;++i) stat(h1,3);
        require(!configure_trace("wrong ELF", probe),"wrong ELF accepted after capture");
        require(trace_events().empty() && trace_stats().observed==0,"reset retained stale events");
        require(configure_trace(retail_sha256, probe),"retail reconfigure refused");
        stat(h1,3);
    } else if(mode=="disabled") {
        disable_trace(); emit(0x1482D0); emit(0x3A7A58);
    } else if(mode=="max-json") {
        require(configure_trace(retail_sha256, full_clock),"retail binding refused");
        for(auto &r:c.r) for(auto &w:r.w) w=std::numeric_limits<std::uint32_t>::max();
        c.budget=std::numeric_limits<std::int32_t>::min();
        put(0x8D4B00,std::numeric_limits<std::uint32_t>::max());
        c.r[4].w[0]=h1;
        for(unsigned i=0;i<2048;++i) emit(0x3A7968);
    } else throw std::runtime_error("unknown capture mode");
    const auto calls = clock_calls;
    disable_trace(); const auto stats=trace_stats(); emit(0x1482D0);
    require(clock_calls == calls, "disabled observer called clock provider");
    if (mode == "flood") require(calls == trace_events().size(), "coalesced polls called clock provider");
    if (mode == "disabled") require(calls == 0, "disabled clock provider ran");
    if (mode == "reclaim") require(calls == 2560, "rejected events sampled clock");
    if (mode == "max-json") require(calls == trace_capacity, "unbounded clock work");
    require(stats.observed==trace_stats().observed,"disabled trace counted an event");
    require(!std::memcmp(expected_ram.data(),ps2::g_ram,expected_ram.size()),"observe changed guest RAM");
    // The production serializer must ignore integer stream formatting.
    std::cout<<std::hex; write_trace_json(std::cout);
    require(bool(std::cout),"JSON output failure");
    std::cerr<<"CPU and full guest RAM invariance passed\n";
    return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }

