#pragma once
#include "at1_display_source.hpp"
#include "at1_native_capture.hpp"
#include "at1_backdrop_layout.hpp"
#include <atomic>
#include <span>

namespace ps2::at1_native_capture_source {
using namespace ::at1::backdrop;
struct CaptureGuard { unsigned address;std::span<const std::uint8_t> bytes; };
struct CaptureBinding { std::span<const CaptureGuard> guards; };
using Capture=bool (*)(Cpu &,const ::at1::display_resources::CaptureTile &,
                       std::span<std::uint8_t,tile_bytes>);
inline std::atomic<Capture> capture{};

inline bool capture_source_matches(const CaptureBinding &binding) {
    static source_memory_revision::CachedCheck check;
    static const CaptureGuard *identity{};
    static std::size_t count{};
    if(identity!=binding.guards.data() || count!=binding.guards.size()) {
        check={};identity=binding.guards.data();count=binding.guards.size();
    }
    return check.matches(source_memory_revision::revision(PS2_RAM,source_memory_revision::Proof::native_capture),[&] {
        if(binding.guards.empty())return false;
        for(const auto &guard:binding.guards)
            if(guard.bytes.empty() || !source_memory_revision::covers_code(
                source_memory_revision::Proof::native_capture,guard.address,guard.bytes.size()) ||
                std::memcmp(PS2_RAM+guard.address,guard.bytes.data(),guard.bytes.size()))return false;
        return true;
    });
}

// Replaces the complete per-tile graphics author, 1344AC..134538. The retained
// loop owns the destination increment, row wrap and its original safe point.
inline void capture_native_tile(Cpu &c,const CaptureBinding &binding) {
    if(!capture_source_matches(binding))throw std::runtime_error("native capture source code changed");
    const auto column=c.r[17].w[0],row=c.r[18].w[0];
    const auto base=ram_address::offset(ld32(0x58e058));
    const auto destination=ram_address::offset(c.r[16].w[0]);
    const auto sp=ram_address::offset(c.r[29].w[0]);
    if(column>=columns || row>=height/tile || !base || (base&15u) ||
       base>kRamSize-old_offset-rgb_bytes || destination!=base+current_offset+(row*columns+column)*tile_bytes ||
       !sp || (sp&15u) || sp>kRamSize-176 || c.r[19].d[0]!=0xade670 ||
       c.r[20].d[0]!=display || c.r[21].d[0]!=0xade670 || c.r[22].d[0]!=0xade670)
        throw std::runtime_error("native capture source operands changed");
    const auto resources=at1_display_source::owner.current();
    const auto bank=ld32(display+32)&1u;
    if(!resources || resources->object!=display ||
       resources->epoch!=scene_source::world_epoch.load(std::memory_order_acquire))
        throw std::runtime_error("native capture has no display resource lifetime");
    const ::at1::display_resources::CaptureTile request{resources,resources->colors[bank],column*tile,row*tile};
    const auto consumer=capture.load(std::memory_order_acquire);
    std::array<std::uint8_t,tile_bytes> bytes;
    if(!request.valid() || !consumer || !consumer(c,request,bytes))
        throw std::runtime_error("native capture was not accepted");
    for(unsigned offset=0;offset<tile_bytes;offset+=16) {
        Reg128 value;std::memcpy(&value,bytes.data()+offset,16);st128(destination+offset,value);
    }
    // At 134538 only S0/S1/S2, the loop constants and the outer stack are
    // live. The successful SDK return is retained for the eventual caller.
    c.r[17].sd[0]=std::int32_t(column+1);c.r[2].d[0]=0;c.r[31].d[0]=0x134538;c.pc=0x134538;
    c.budget-=34+unsigned(!bank); // original caller work; hardware polling is retired
}
[[noreturn]] inline void retired_capture_continuation() {
    throw std::runtime_error("retired capture SDK continuation has no native request");
}
}
