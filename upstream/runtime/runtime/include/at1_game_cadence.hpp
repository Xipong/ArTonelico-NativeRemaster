#pragma once

#include "at1_frame_finish_source.hpp"
#include "at1_world_map_timing.hpp"
#include "ps2/ee_clock.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace ps2::kernel { int current_thread(); }
namespace ps2::hw {
std::uint64_t graphics_status();
void clear_vblank_latch();
}

namespace ps2::at1_game_cadence {

inline constexpr unsigned wait_resume=0x33dc94;
inline constexpr unsigned graphics_configuration=0x8be8b0;
inline constexpr unsigned finish_entry=0x106b50, account_entry=0x106b6c;
inline constexpr unsigned scanlines_per_field=262;

struct Invocation {
    std::uint32_t stack{}, return_pc{};
    int thread{};

    bool matches(const Cpu &c,int current) const {
        return thread==current && stack==c.r[29].w[0];
    }

    void state(ps2::state::Stream &s) {
        s.pod(stack);s.pod(return_pc);s.pod(thread);
        if(stack>kRamSize || stack%16 || thread<=0 || thread>=256 || !return_pc || return_pc%4)
            throw std::runtime_error("Invalid frame cadence invocation");
    }
};

struct Wait {
    Invocation invocation;
    std::uint64_t after{}, status{};
    bool capture_status{}, captured{};

    void state(ps2::state::Stream &s) {
        invocation.state(s);
        s.pod(after);s.pod(status);s.pod(capture_status);s.pod(captured);
    }
};

struct Finish {
    Invocation invocation;
    std::uint32_t display{};

    void state(ps2::state::Stream &s) {
        invocation.state(s);
        s.pod(display);
        if(ram_address::offset(display)>kRamSize-76)
            throw std::runtime_error("Invalid frame cadence display");
    }
};

struct Clock {
    std::uint64_t edge{}, acknowledged{}, scan_origin{};
    unsigned field_credit{};
    bool scan_started{};
    std::vector<Wait> waits;
    std::vector<Finish> finishes;
};

inline Clock clock;

inline void reset() { clock={}; }

inline void discard_thread(int id) {
    const auto belongs_to=[=](const auto &entry) { return entry.invocation.thread==id; };
    std::erase_if(clock.waits,belongs_to);
    std::erase_if(clock.finishes,belongs_to);
}

inline void source_state(state::Stream &s) {
    s.tag("gameclk");
    s.pod(clock.edge);
    s.pod(clock.acknowledged);
    s.pod(clock.scan_origin);
    s.pod(clock.field_credit);
    s.pod(clock.scan_started);
    s.vec(clock.waits,[&](Wait &wait) { wait.state(s); });
    s.vec(clock.finishes,[&](Finish &finish) { finish.state(s); });
    if(clock.acknowledged>clock.edge ||
       std::ranges::any_of(clock.waits,[](const Wait &wait) {
           return wait.after>clock.edge || (wait.captured && (!wait.capture_status || wait.after==clock.edge));
       }))
        throw std::runtime_error("Invalid frame cadence event state");
}

inline void acknowledge() noexcept { clock.acknowledged=clock.edge; }

inline void publish(std::uint64_t status) noexcept {
    ++clock.edge;
    for(auto &wait:clock.waits) if(wait.capture_status && !wait.captured) {
        wait.status=status;
        wait.captured=true;
    }
}

inline auto find_wait(const Cpu &c,int thread) {
    return std::ranges::find_if(clock.waits,[&](const auto &wait) {
        return wait.invocation.matches(c,thread);
    });
}

inline bool waiting(const Wait &wait) noexcept {
    return !wait.captured && (clock.edge<=wait.after || clock.acknowledged==clock.edge);
}

inline bool parked(const Cpu &c,int thread) {
    if(c.pc!=wait_resume)return false;
    const auto wait=find_wait(c,thread);
    return wait!=clock.waits.end() && waiting(*wait);
}

inline void wait(Cpu &c,unsigned pc) {
    frame_finish_source::authenticate();
    const auto thread=kernel::current_thread();
    const auto existing=find_wait(c,thread);
    if(pc!=wait_resume) {
        if(existing!=clock.waits.end())throw std::runtime_error("Frame cadence wait already active");
        const auto capture=ld32(graphics_configuration+8)!=0;
        const auto enabled=(c.cop0[12] & 0x10000u)!=0;
        const Invocation invocation{c.r[29].w[0],c.r[31].w[0],thread};
        if(enabled)set_interrupts(c,false);
        hw::clear_vblank_latch();
        clock.waits.push_back({invocation,clock.edge,0,capture,false});
        if(enabled)set_interrupts(c,true);
        c.budget-=capture ? 32 : 22;
        c.pc=wait_resume|kUnwind;
        return;
    }

    if(existing==clock.waits.end())throw std::runtime_error("Missing frame cadence wait");
    if(waiting(*existing)) {
        c.pc=wait_resume|kUnwind;
        return;
    }
    const auto result=*existing;
    clock.waits.erase(existing);
    const auto enabled=(c.cop0[12] & 0x10000u)!=0;
    if(enabled)set_interrupts(c,false);
    hw::clear_vblank_latch();
    if(enabled)set_interrupts(c,true);
    const auto status=result.captured ? result.status : hw::graphics_status();
    set32(c.r[2],ld16(graphics_configuration)==1 ? ((status>>13)&1u) : 1u);
    c.budget-=15;
    set32(c.r[31],result.invocation.return_pc);
    c.pc=result.invocation.return_pc;
}

inline void start_scan() noexcept {
    clock.scan_origin=now();
    clock.scan_started=true;
}

inline void begin_scene() noexcept { clock.scan_origin=now(); }

inline unsigned scanlines() noexcept {
    if(!clock.scan_started)return 0;
    return unsigned(((now()-clock.scan_origin)/hblank_cycles())&0xffffu);
}
inline void publish_scan_interrupt(Cpu &c) {
    frame_finish_source::authenticate();st32(c.r[28].w[0]-17236u,scanlines());
}
inline void seed_scan_counter(Cpu &c) {
    frame_finish_source::authenticate();set32(c.r[4],scanlines());
}

// This GP-relative word is also the PlayTime section of GAMEFILE. The
// ordinary slot loader restores it directly, including subsecond ticks.
inline unsigned play_time(const Cpu &c) { return c.r[28].w[0]-17088u; }

inline bool increment_campaign(const Cpu &c) {
    constexpr unsigned max_ticks=0x0cdfe5c4;
    const auto address=play_time(c), ticks=ld32(address);
    if(ticks>=max_ticks)return false;
    st32(address,ticks+1);
    return true;
}

inline void account_campaign_picture(const Cpu &c,const Finish &current) {
    // Map pictures now close every field, but preserve the duration of a
    // campaign tick. No extra snapshot state: the VBlank number is saved.
    const bool map_picture=current.display==world_map_timing::graphics
        && current.invocation.return_pc==0x13cd58u && world_map_timing::active();
    if(!map_picture || (clock.edge&1u)==0)increment_campaign(c);
}

inline void campaign(Cpu &c,unsigned pc) {
    frame_finish_source::authenticate();
    switch(pc) {
    case 0x13a124: st32(play_time(c),0); c.budget-=2; break;
    case 0x13a12c: c.budget-=increment_campaign(c) ? 9 : 8; break;
    case 0x13a150: set32(c.r[2],ld32(play_time(c))/60); c.budget-=8; break;
    case 0x13a170: set32(c.r[2],ld32(play_time(c))); c.budget-=2; break;
    default: throw std::runtime_error("Invalid campaign clock entry");
    }
    c.pc=c.r[31].w[0];
}

inline void quota(Cpu &c) {
    frame_finish_source::authenticate();
    clock.field_credit=0;
    const auto display=c.r[4].w[0];
    st32(display+68,0);
    st32(display+72,c.r[5].w[0]);
    c.budget-=4;
    c.pc=c.r[31].w[0];
}

inline void close_field_account(std::uint32_t display) {
    st32(display+36,ld32(display+36)+clock.field_credit);
    st32(display+68,clock.field_credit);
    clock.field_credit=0;
}

inline bool invoke(Cpu &c,unsigned target,unsigned resume,unsigned depth) {
    set32(c.r[31],resume);
    c.pc=target;
    if(depth<kMaxDepth)dispatch(c,0,depth+1);
    return c.pc==resume;
}

// Native copies can finish before the first emulated scanline. A zero
// credit then adds a second VBlank to a one-field transition. Preserve the
// normal closing wait, callbacks and accounting; do not touch other callers.
inline unsigned picture_credit(const Finish &saved,unsigned lines) {
    if(lines)return (lines+scanlines_per_field-1)/scanlines_per_field;
    const auto ra=saved.invocation.return_pc;
    if(saved.display!=0xade9c0u || ld32(saved.display+72)!=1 ||
       (ra!=0x2bf008u && ra!=0x2b8a9cu) ||
       ld32(ra-8)!=0x0c041ad4u || ld32(ra-4)!=0x0220202du)return 0;
    if(ra==0x2bf008u)return 1; // menu shutters
    // 2B8A28: the caller keeps its capture above the 16+32 byte frames.
    // Only the active battle vortex (preset 7), not its closing iteration.
    const auto effect=saved.invocation.stack+48;
    return effect<=kRamSize-36 && ld8(effect+34) && ld8(effect+35)==7;
}

inline void finish(Cpu &c,unsigned pc,unsigned depth) {
    frame_finish_source::authenticate();
    const auto thread=kernel::current_thread();
    const auto find_current=[&] {
        const auto entry=std::ranges::find_if(clock.finishes,[&](const Finish &saved) {
            return saved.invocation.matches(c,thread);
        });
        if(entry==clock.finishes.end())throw std::runtime_error("Missing frame cadence finish");
        return entry;
    };
    if(pc==account_entry) {
        close_field_account(c.r[4].w[0]);
        increment_campaign(c);
        c.budget-=24;
        c.pc=c.r[31].w[0];
        return;
    }
    if(pc==finish_entry) {
        const auto stack=c.r[29].w[0]-16;
        if(std::ranges::any_of(clock.finishes,[&](const Finish &saved) {
               return saved.invocation.stack==stack && saved.invocation.thread==thread;
           }))
            throw std::runtime_error("Frame cadence finish already active");
        clock.finishes.push_back({{stack,c.r[31].w[0],thread},c.r[4].w[0]});
        set32(c.r[29],stack);
        c.budget-=16;
        if(!invoke(c,0x1448a8,0x106a98,depth))return;
        pc=0x106a98;
    }
    if(pc==0x106a98) {
        const auto &current=*find_current();
        account_campaign_picture(c,current);
        set32(c.r[4],ld32(current.display+72));
        c.budget-=13;
        // The game owns movie/resource updates even on an ordinary finish.
        if(!invoke(c,0x1028b8,0x106aa8,depth))return;
        pc=0x106aa8;
    }
    const auto saved=*find_current();
    if(pc==0x106aa8) {
        clock.field_credit=picture_credit(saved,scanlines());
        c.budget-=13;
    } else if(pc==0x106ae4) {
        ++clock.field_credit;
        c.budget-=7;
    } else if(pc!=0x106adc && pc!=0x106b3c)throw std::runtime_error("Invalid frame cadence finish continuation");

    if(pc!=0x106b3c) {
        const auto pause=[&] {
            if(clock.field_credit>=ld32(saved.display+72) || c.budget>=0 || !preempt(c))return false;
            c.pc=0x106adc|kUnwind;
            return true;
        };
        if(pc==0x106ae4 && pause())return;
        while(clock.field_credit<ld32(saved.display+72)) {
            c.budget-=2;
            // This dispatcher chooses movie cadence or the game clock wait.
            if(!invoke(c,0x106c68,0x106ae4,depth))return;
            ++clock.field_credit;
            c.budget-=7;
            if(pause())return;
        }
        close_field_account(saved.display);
        c.budget-=9;
        if(ld32(saved.display+72) && !invoke(c,0x106c68,0x106b3c,depth))return;
    }
    clock.finishes.erase(find_current());
    set32(c.r[29],saved.invocation.stack+16);
    c.budget-=7;
    set32(c.r[31],saved.invocation.return_pc);
    c.pc=saved.invocation.return_pc;
}

}
