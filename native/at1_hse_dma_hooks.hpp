#pragma once
// Dormant single-EE observer. No PATH1 token, queue mutation or render admission.
#include "at1_hse_owner_observation.hpp"
#include "at1_deferred_enter.hpp"
#include "at1_hse_provisional_ranges.hpp"
namespace ps2::at1_hse_dma_hooks {
namespace registers=at1_hse_register_bridge;
namespace owner=at1_hse_owner_hooks;
namespace observation=at1_hse_owner_observation;
namespace ranges=at1::hse_provisional_ranges;
inline ranges::Pending pending;
inline ranges::Identity identity;
inline bool active=false,confirmed=false;inline std::uint64_t submission_sequence=0;
inline std::uint32_t append_address{},append_sp{};
struct Flush {std::uint32_t sp{};std::uint64_t ra{};bool active{};};
inline Flush flush;
struct SpriteSource {
    at1::deferred_enter::HseSource *(*begin)(const Cpu &) noexcept;
    void (*complete)(const Cpu &) noexcept;
};
inline const SpriteSource *sprite_source = nullptr;
inline at1::deferred_enter::HseSource *source_writer=nullptr;
inline void cancel()noexcept{pending.cancel();identity={};active=confirmed=false;submission_sequence=0;append_address=append_sp=0;flush={};}
inline void cancel_if_tracking(const Cpu&)noexcept{if(active)cancel();}
inline bool valid()noexcept{
 if(!observation::enabled()){cancel();return false;}
 if(!owner::valid()||!active||!observation::owns(identity.actor)){cancel();return false;}
 if (!owner::tracked_source_matches<source_memory_revision::Proof::hse_dma,
         at1::hse_source_signatures::dma_spans>(owner::memory())) {cancel();return false;}
 return true;
}
inline void begin_after_admit(const Cpu&)noexcept{
 if(!observation::enabled()&&!active)return;
 cancel();if(!observation::enabled())return;
 const auto draw=observation::draw();
 if(!draw.admitted||draw.completed_sequence==std::numeric_limits<std::uint64_t>::max())return;
 identity={draw.actor,draw.owner_address,draw.completed_sequence+1};active=pending.begin(identity);if(active)valid();
}
inline void append_begin(const Cpu&c)noexcept{
 source_writer=sprite_source ? sprite_source->begin(c) : nullptr;
 if(!active||!valid())return;
 const auto source=registers::append(c);const auto at=source.cursor,display=source.display;
 const auto draw=observation::draw();
 if(confirmed||append_address||flush.active||!draw.admitted||draw.actor!=identity.actor||source.actor!=identity.actor.address||display!=0xae0000-5696||!at||(at&15)||!owner::range(at,112)||owner::read<std::uint32_t>(display)!=at){cancel();return;}
 append_address=at;append_sp=source.stack_pointer;
}
inline void append_complete(const Cpu&c)noexcept{
 if(sprite_source) sprite_source->complete(c);
 source_writer=nullptr;
 if(!active||!valid())return;
 const auto at=append_address;const auto source=registers::append(c);
 if(!at||source.stack_pointer!=append_sp||source.actor!=identity.actor.address||owner::read<std::uint32_t>(0xae0000-5696)!=at+112||!pending.append(at,{owner::memory().data+at,112})){cancel();return;}
 append_address=append_sp=0;
}
inline void reject_rotated(const Cpu&)noexcept{if(active)cancel();}
inline void flush_begin(const Cpu&c)noexcept{
 if(!active||!valid())return;
 const auto source=registers::flush(c);
 if(flush.active||append_address||source.display!=0xae0000-5696){cancel();return;}
 flush={source.stack_pointer,source.return_address,true};
}
inline void flush_complete(const Cpu&c)noexcept{
 if(!active)return;
 if(!valid()){cancel();return;}
 const auto source=registers::flush(c);
 if(!flush.active||flush.sp!=source.stack_pointer||flush.ra!=source.return_address){cancel();return;}
 flush={};
}
inline void observe_dma(std::uint32_t address,std::span<const std::uint8_t> bytes,bool normal,bool live_libraries)noexcept{
 if(!active)return;
 if(!valid())return;
 if(submission_sequence==std::numeric_limits<std::uint64_t>::max()){cancel();return;}
 ++submission_sequence; // Includes unowned palette/foreign PATH3 events in this window.
 if(!flush.active)return; // Palette/foreign transfers never acquire this scope.
 if(!normal||live_libraries||append_address||!pending.submit(ranges::SourceKind::hse_path3_packet,address,bytes,submission_sequence))cancel();
}
inline void complete_after_receipt(const Cpu&)noexcept{
 if(!active||!valid())return;
 owner::Receipt r;
 if(append_address||flush.active||!observation::receipt(r)||!pending.confirm({r.actor,r.owner_address,r.draw_sequence})){cancel();return;}
 confirmed=true;
}
inline void abort_after_wrapper(const Cpu&)noexcept{if(active&&!confirmed)cancel();}
inline bool take(ranges::Batch&out)noexcept{
 if(!active||!confirmed||!valid())return false;
 ranges::Batch value;if(!pending.take(observation::current(identity.actor.address),value))return false;
 owner::Receipt receipt;const bool ok=owner::take(receipt)&&ranges::Identity{receipt.actor,receipt.owner_address,receipt.draw_sequence}==identity;
 cancel();if(!ok)return false;out=value;return true;
}
}
