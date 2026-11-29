#pragma once
// CPU-free borrowed source adaptation. Context getters are internal, noexcept
// value readers invoked only at the original validation/lifecycle read point.
// Not scene ownership, RAM ownership, a native actor or a multi-context API.
#include "at1_hse_actor_session.hpp"
#include "at1_hse_owner_layout.hpp"
#include "at1_hse_source_signatures.hpp"
#include "at1_hse_source_calls.hpp"
#include <array>
#include <cstring>
#include <type_traits>
namespace ps2::at1_hse_owner_hooks {
namespace calls=at1::hse_source_calls;
using Ticket=at1::hse_owner_epoch::Ticket;
using OwnerLayout=at1::hse_owner_layout::Layout;
struct Receipt {
 Ticket actor{};std::uint32_t owner_address{};
 Inputs inputs{};std::array<std::uint32_t,3> output_xyz{};
 std::uint64_t draw_sequence{}; // observed call sequence, NEVER a simulation tick
};
struct Reset {Ticket ticket{};std::uint32_t sp{};std::uint64_t ra{};};
struct Draw {std::uint32_t owner{},sp{};std::uint64_t ra{};Ticket actor{};Inputs inputs{};bool admitted{};};
// Borrowed source adaptation, not the CPU-free owned observation Session.
// Its Session reference must outlive the adapter. The published hook entrypoints
// still dispatch to the one default-disabled instance in at1_hse_owner_hooks.hpp.
class SourceAdapter {
 using SourceCheck=bool (*)(at1::hse_owner_layout::MemoryView) noexcept;
 SourceCheck source_check_{};
 const std::uint8_t* ram_=nullptr;
 std::size_t ram_bytes_{};
 bool enabled_=false;
 Reset reset_{};
 Draw draw_{};
 at1::hse_actor_session::Session<Receipt>& session_;
public:
 explicit constexpr SourceAdapter(at1::hse_actor_session::Session<Receipt>& session)noexcept:session_(session){}
 SourceAdapter(const SourceAdapter&)=delete;
 SourceAdapter& operator=(const SourceAdapter&)=delete;
 bool is_enabled()const noexcept{return enabled_;}
 Draw pending_draw()const noexcept{return draw_;}
at1::hse_owner_layout::MemoryView memory()noexcept{return {ram_,ram_bytes_};}
bool range(std::uint32_t address,std::size_t bytes)noexcept{return memory().contains(address,bytes);}
template<class T> T read(std::uint32_t address)noexcept{return memory().read<T>(address);}
bool source_matches()noexcept{
 const auto view=memory();
 return source_check_ ? source_check_(view) :
     at1::hse_source_signatures::matches(view,at1::hse_source_signatures::owner_spans);
}
void invalidate()noexcept{enabled_=false;session_.clear_ownership();reset_={};draw_={};session_.discard_receipt();}
bool valid()noexcept{if(!enabled_)return false;if(!source_matches()){invalidate();return false;}return true;}
bool configure(const std::uint8_t* memory,std::size_t size,bool on=false,SourceCheck check=nullptr)noexcept{
 invalidate();ram_=memory;ram_bytes_=size;source_check_=check;
 if(!on)return true;
 if(size!=32u*1024u*1024u||!source_matches())return false;
 enabled_=true;return true;
}
bool inputs(std::uint32_t owner,Inputs&out)noexcept{return at1::hse_owner_layout::read_inputs(memory(),owner,out);}

template<class Read> void reset_begin(Read&&read_context)noexcept{
 static_assert(noexcept(read_context()));
 static_assert(std::is_same_v<decltype(read_context()),at1::hse_hook_contexts::ResetCall>);
 if(!valid())return;
 if(reset_.ticket.address){invalidate();return;}
 reset_={};draw_={};session_.discard_receipt();
 const auto source=read_context();const auto address=source.actor;if(!calls::reset_entry(memory(),source))return;
 reset_={session_.begin_reset(address),source.stack_pointer,source.return_address};
}
template<class Read> void reset_complete(Read&&read_context)noexcept{
 static_assert(noexcept(read_context()));
 static_assert(std::is_same_v<decltype(read_context()),at1::hse_hook_contexts::ResetCall>);
 if(!valid())return;
 const auto pending=reset_;reset_={};const auto source=read_context();
 if(calls::reset_return(source,pending.ticket.address,pending.sp,pending.ra))session_.complete_reset(pending.ticket);
 else if(pending.ticket.address)session_.retire(pending.ticket.address);
}
template<class Read> void draw_begin(Read&&read_context)noexcept{
 static_assert(noexcept(read_context()));
 static_assert(std::is_same_v<decltype(read_context()),at1::hse_hook_contexts::OwnerEntry>);
 if(!valid())return;
 if(draw_.owner||reset_.ticket.address){invalidate();return;}
 draw_={};session_.discard_receipt();
 const auto source=read_context();const auto owner=source.owner,sp=source.stack_pointer;
 if(!calls::draw_entry(memory(),source))return;
 draw_={owner,sp,source.return_address,session_.current(owner+OwnerLayout::actor_offset),{},false};
}
template<class Read> void draw_admit(Read&&read_context)noexcept{
 static_assert(noexcept(read_context()));
 static_assert(std::is_same_v<decltype(read_context()),at1::hse_hook_contexts::OwnerPhase>);
 if(!valid())return;
 const auto source=read_context();
 if(!draw_.owner||draw_.admitted||!calls::draw_phase(source,draw_.owner,draw_.sp)||!session_.owns(draw_.actor)||!inputs(draw_.owner,draw_.inputs)){draw_={};return;}
 draw_.admitted=true;
}
template<class Read> void draw_complete(Read&&read_context)noexcept{
 static_assert(noexcept(read_context()));
 static_assert(std::is_same_v<decltype(read_context()),at1::hse_hook_contexts::OwnerPhase>);
 if(!valid())return;
 session_.discard_receipt();const auto pending=draw_;draw_={};Inputs current;const auto source=read_context();
 if(!pending.admitted||!calls::draw_return(memory(),source,pending.owner,pending.sp,pending.ra)||!session_.owns(pending.actor)||!inputs(pending.owner,current)||current!=pending.inputs)return;
 if(!session_.can_publish()){invalidate();return;}
 session_.publish({pending.actor,pending.owner,current,at1::hse_owner_layout::read_output(memory(),pending.owner),0});
}
void draw_abort()noexcept{if(!valid())return;draw_={};}
bool take(Receipt&out)noexcept{
 if(!valid())return false;
 return session_.take(out);
}
};
}
