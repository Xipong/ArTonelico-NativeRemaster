#pragma once
#include "at1_display_source.hpp"
#include "at1_native_capture.hpp"
#include "at1_backdrop_source.hpp"
#include <atomic>
#include <span>
#include <vector>

namespace ps2::at1_native_capture_source {
using namespace ::at1::backdrop;
struct CaptureGuard { unsigned address;std::span<const std::uint8_t> bytes; };
struct CaptureBinding { std::span<const CaptureGuard> guards; };
using Capture=::at1::display_resources::CapturedTiles (*)(const ::at1::display_resources::CaptureSpan &);
inline std::atomic<Capture> capture{};
using Issue=std::shared_ptr<const ::at1::display_resources::CaptureReceipt> (*)(const ::at1::display_resources::CaptureSpan &);
inline std::atomic<Issue> issue{};

inline bool capture_source_matches(const CaptureBinding &binding) {
    static source_memory_revision::CachedCheck check;
    static const CaptureGuard *identity{};
    static std::size_t count{};
    if(identity!=binding.guards.data() || count!=binding.guards.size()) {
        check={};identity=binding.guards.data();count=binding.guards.size();
    }
    return check.matches(source_memory_revision::revision(ram_identity(),source_memory_revision::Proof::native_capture),[&] {
        if(binding.guards.empty())return false;
        for(const auto &guard:binding.guards)
            if(guard.bytes.empty() || !source_memory_revision::covers_code(
                source_memory_revision::Proof::native_capture,guard.address,guard.bytes.size()) ||
                std::memcmp(ram_access_range(guard.address,guard.bytes.size()),guard.bytes.data(),guard.bytes.size()))return false;
        return true;
    });
}

// An uninterrupted span can share one surface version. Leave the final
// tile's increment, row wrap and scheduler check to the original 134538 tail.
inline void capture_native_span(Cpu &c,const CaptureBinding &binding) {
    if(!capture_source_matches(binding))throw std::runtime_error("native capture source code changed");
    const auto column=c.r[17].w[0],row=c.r[18].w[0];
    constexpr unsigned buffer_ptr=0x58e058,display_counter=display+32;
    const auto base=ram_address::offset(ld32(buffer_ptr));
    const auto destination=ram_address::offset(c.r[16].w[0]);
    const auto sp=ram_address::offset(c.r[29].w[0]);
    if(column>=columns || row>=rows || !base || (base&15u) ||
       base>kRamSize-old_offset-rgb_bytes || destination!=base+current_offset+(row*columns+column)*tile_bytes ||
       !sp || (sp&15u) || sp>kRamSize-176 || c.r[19].d[0]!=0xade670 ||
       c.r[20].d[0]!=display || c.r[21].d[0]!=0xade670 || c.r[22].d[0]!=0xade670)
        throw std::runtime_error("native capture source operands changed");
    const auto resources=at1_display_source::owner.current();
    const auto bank=ld32(display_counter)&1u;
    if(!resources || resources->object!=display ||
       resources->epoch!=scene_source::world_epoch.load(std::memory_order_acquire))
        throw std::runtime_error("native capture has no display resource lifetime");
    const auto first=row*columns+column;
    auto remaining=tile_count-first;
    const auto overlaps=[&](unsigned address,std::size_t size) {
        return destination<address+size && address<destination+remaining*tile_bytes;
    };
    // These guest writes could change admission or bank selection for the
    // next tile. Keep a watch's register context at the original tile too.
    if(overlaps(buffer_ptr,4) || overlaps(display_counter,4))
        remaining=1;
    for(const auto &guard:binding.guards)
        if(overlaps(guard.address,guard.bytes.size()))remaining=1;

    // Costs come from the authenticated body and tail. The tail calls
    // preempt only after the budget becomes strictly negative.
    const auto body_cost=34+int(!bank);
    unsigned count=0;
    int cost=0,tail_cost=0;
    do {
        cost+=body_cost+tail_cost;
        ++count;
        tail_cost=3+((first+count)%columns==0 ? 4 : 0);
    } while(count<remaining && cost+tail_cost<=c.budget);

    const auto caller=ld64(sp+168);
    const bool menu=caller==0x2bef84 || caller==0x2cdcf8;
    const ::at1::display_resources::CaptureSpan request{resources,resources->colors[bank],first,count,true};
    if(!request.valid())throw std::runtime_error("native capture was not accepted");
    if(const auto publish=issue.load(std::memory_order_acquire)) {
        auto receipt=publish(request);
        if(!receipt)throw std::runtime_error("native capture was not accepted");
        // Preserve the guest write at its original logical source boundary.
        // No await here: unrelated instructions and scheduler events may
        // continue. The first overlapping RAM observation resolves it.
        auto &pending=at1_backdrop_source::pending_backdrop;
        pending.before(request,base,menu);
        const auto publication=at1_backdrop_source::capture_publication_epoch;
        at1_backdrop_source::capture_ram_frontier=defer_ram_write(destination,count*tile_bytes,
            [request,base,menu,receipt,publication](std::uint8_t *output) {
                const auto result=receipt->await();
                const auto bytes=result.rgb();
                if(bytes.size()!=request.count*tile_bytes)
                    throw std::runtime_error("native capture was not accepted");
                if(publication==at1_backdrop_source::capture_publication_epoch) {
                    if(!request.first_tile)at1_backdrop_source::finish_current_capture();
                    at1_backdrop_source::backdrop_capture.append(request,base,result,menu);
                }
                std::memcpy(output,bytes.data(),bytes.size());
            },receipt);
        pending.after(request,receipt);
    } else {
        const auto consumer=capture.load(std::memory_order_acquire);
        if(!consumer)throw std::runtime_error("native capture was not accepted");
        const auto result=consumer(request);
        const auto bytes=result.rgb();
        if(bytes.size()!=count*tile_bytes)throw std::runtime_error("native capture was not accepted");
        if(!first)at1_backdrop_source::end_current_capture();
        at1_backdrop_source::backdrop_capture.append(request,base,result,menu);
        copy_to_ram(destination,bytes.data(),bytes.size());
    }

    // Only the loop registers and the successful SDK return are live here.
    const auto last=first+count-1;
    if(count>1)c.r[16].sd[0]=std::int32_t(c.r[16].w[0]+(count-1)*tile_bytes);
    c.r[17].sd[0]=std::int32_t(last%columns+1);
    if(last/columns!=row)c.r[18].sd[0]=std::int32_t(last/columns);
    c.r[2].d[0]=0;c.r[31].d[0]=0x134538;c.pc=0x134538;
    c.budget-=cost;
}
[[noreturn]] inline void retired_capture_continuation() {
    throw std::runtime_error("retired capture SDK continuation has no native request");
}
}
