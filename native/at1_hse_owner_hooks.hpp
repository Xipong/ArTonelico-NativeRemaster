#pragma once
// Legacy source hook entrypoints: the CPU/register dependency ends here.
// Default singleton, source validation and lazy context-read order are unchanged.
#include "at1_hse_source_adapter.hpp"
#include "at1_hse_register_bridge.hpp"
namespace ps2::at1_hse_owner_hooks {
namespace registers=at1_hse_register_bridge;
inline at1::hse_actor_session::Session<Receipt> session;
inline constinit SourceAdapter source_adapter{session};
inline bool is_enabled()noexcept{return source_adapter.is_enabled();}
inline Draw pending_draw()noexcept{return source_adapter.pending_draw();}
inline at1::hse_owner_layout::MemoryView memory()noexcept{return source_adapter.memory();}
inline bool range(std::uint32_t address,std::size_t bytes)noexcept{return source_adapter.range(address,bytes);}
template<class T> inline T read(std::uint32_t address)noexcept{return source_adapter.read<T>(address);}
inline bool source_matches()noexcept{return source_adapter.source_matches();}
inline void invalidate()noexcept{source_adapter.invalidate();}
inline bool valid()noexcept{return source_adapter.valid();}
inline bool configure(const std::uint8_t* memory,std::size_t size,bool on=false)noexcept{return source_adapter.configure(memory,size,on);}
inline bool inputs(std::uint32_t owner,Inputs&out)noexcept{return source_adapter.inputs(owner,out);}
inline void reset_begin(const Cpu&c)noexcept{source_adapter.reset_begin([&c]()noexcept{return registers::reset(c);});}
inline void reset_complete(const Cpu&c)noexcept{source_adapter.reset_complete([&c]()noexcept{return registers::reset(c);});}
inline void draw_begin(const Cpu&c)noexcept{source_adapter.draw_begin([&c]()noexcept{return registers::owner_entry(c);});}
inline void draw_admit(const Cpu&c)noexcept{source_adapter.draw_admit([&c]()noexcept{return registers::owner_phase(c);});}
inline void draw_complete(const Cpu&c)noexcept{source_adapter.draw_complete([&c]()noexcept{return registers::owner_phase(c);});}
inline void draw_abort(const Cpu&c)noexcept{source_adapter.draw_abort();}
inline bool take(Receipt&out)noexcept{return source_adapter.take(out);}
}
