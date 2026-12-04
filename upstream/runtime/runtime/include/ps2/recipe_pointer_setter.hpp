#pragma once
#include "cpu.hpp"
#include <cstdint>

namespace ps2::kernel {
// PRE 3132e8 only, independently retail-bound coordinator, real running EE CPU.
// Executes ONLY original 142f00(G, ordinal) -> 11f31c, on the caller's stack.
// Its source-bound ten-iteration path fits 192 budget units. If that reserve or
// any identity/scheduler/row guard is absent, refuses without changing CPU/RAM.
// Never refills budget, shields interrupts, pumps a scheduler, or resumes a
// suspended guest call. Unexpected partial execution is fatal, not rollback.
// Success restores the entire Cpu except charged budget and signed r15 focus;
// even PC/RA are restored (a direct-AOT label need not have c.pc == its label).
bool set_recipe_pointer_focus(Cpu &, std::uint32_t continuation,
                              std::uint32_t owner, int ordinal, int recipe_id);
// Bounded wheel burst across selectable ordinals; the original clamp owns scroll/cache.
bool scroll_recipe_pointer_focus(Cpu &,std::uint32_t continuation,
                                 std::uint32_t owner,int ordinal,int recipe_id);
// PRE 2c4ca8, original Items stack-owner/category/framework identity.
// Same bounded 142f00/11f31c call, restores full Cpu except budget and r15.
bool set_items_pointer_focus(Cpu &,std::uint32_t continuation,
                            std::uint32_t owner,int ordinal,int item_id);
// Bounded wheel burst across selectable ordinals; original clamp owns scroll/cache.
bool scroll_items_pointer_focus(Cpu &,std::uint32_t continuation,
                               std::uint32_t owner,int ordinal,int item_id);
// PRE original Shop phase3/10 callback; restores every CPU field except budget.
// Only moves the five-row selector. No currency or inventory writes.
bool set_shop_pointer_focus(Cpu &,std::uint32_t continuation,std::uint32_t owner,
                            std::uint32_t framework_stack,int ordinal,int item_id,bool scrolling);
// Moves only original Shop Yes/No selector; does not accept a transaction.
bool select_shop_confirmation(Cpu &,std::uint32_t owner,std::uint32_t framework_stack,int choice);
}
