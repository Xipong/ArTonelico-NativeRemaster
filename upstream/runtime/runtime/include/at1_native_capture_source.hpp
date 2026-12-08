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

// 1348D0 copies 840 KiB from the current bank into the old bank before
// capture. Within an uninterrupted prefix, r5-r8 only transport bytes:
// the next original iteration overwrites them before a branch can suspend.
// Leave that iteration to the guest, including its observable register values.
inline bool copy_bank_prefix(Cpu &c,const CaptureBinding &binding,bool whole_rows) {
    constexpr unsigned row_bytes=1024,step=64,rows_in_bank=rgb_bytes/row_bytes;
    constexpr unsigned row_cost=5+16*19+4;
    const auto row=c.r[12].d[0];
    if(row>=rows_in_bank || c.r[9].d[0]!=0x590000 || c.r[10].d[0]!=old_offset ||
       c.r[11].d[0]!=current_offset || (whole_rows && c.budget<int(row_cost)))return false;
    constexpr unsigned buffer_ptr=0x58e058;
    auto base=c.r[14].w[0],offset=unsigned(row)*row_bytes;
    if(!whole_rows) {
        const auto end=c.r[13].w[0],src=c.r[15].w[0];
        if(c.r[13].d[0]!=end)return false;
        if(end<current_offset+offset+row_bytes || src>=end || end-src>row_bytes || (end-src)%step)return false;
        base=end-current_offset-offset-row_bytes;
        if(c.r[14].w[0]!=src-current_offset+old_offset)return false;
        offset+=row_bytes-(end-src);
    }
    if(!base || (base&15u) || base>kRamSize-old_offset-rgb_bytes)return false;
    const auto dst=base+old_offset+offset,src=base+current_offset+offset;
    const auto count=whole_rows ? std::min<unsigned>(c.budget/row_cost,rows_in_bank-1-unsigned(row)) :
        std::min<unsigned>(unsigned(std::max(0,c.budget))/19,(row_bytes-1-offset%row_bytes)/step);
    if(whole_rows && !count)return false;
    const auto bytes=count*(whole_rows ? row_bytes : step);
    if(whole_rows && (ram_uncontended_span(buffer_ptr,4).size()!=4 || ld32(buffer_ptr)!=base))return false;
    // A changing base or self-modifying copy loop must keep its original
    // individual loads and stores. The source/old banks themselves are disjoint.
    const auto total=bytes+(whole_rows?0:32);
    if(dst<buffer_ptr+4 && buffer_ptr<dst+total)return false;
    for(const auto &guard:binding.guards)
        if(dst<guard.address+guard.bytes.size() && guard.address<dst+total)return false;
    if(!capture_source_matches(binding))throw std::runtime_error("native bank copy source code changed");
    move_ram(dst,src,total);
    if(whole_rows) {
        c.r[12].sd[0]=std::int32_t(row+count);
        c.budget-=int(count*row_cost);
    } else {
        c.r[14].sd[0]=std::int32_t(dst+bytes);
        c.r[15].sd[0]=std::int32_t(src+bytes);
        c.budget-=int(count*19);
    }
    return true;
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
    auto &pending=at1_backdrop_source::pending_backdrop;
    std::shared_ptr<const ::at1::display_resources::CaptureReceipt> receipt;
    if(const auto publish=issue.load(std::memory_order_acquire))receipt=publish(request);
    else if(const auto read=capture.load(std::memory_order_acquire))
        receipt=std::make_shared<::at1::display_resources::ReadyCapture>(read(request));
    if(!receipt)throw std::runtime_error("native capture was not accepted");
    if(!first)at1_backdrop_source::end_current_capture();
    pending.before(request,base,menu);
    publish_device_ram(destination,count*tile_bytes,receipt->guest_bytes());
    pending.after(request,receipt);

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
