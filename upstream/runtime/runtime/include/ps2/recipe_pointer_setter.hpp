#pragma once
#include "ps2/cpu.hpp"
#include <cstdint>

namespace ps2::kernel {
// Exact Recipe and Items getters, or the Shop phase 3/10 update. The
// original 142F00 -> 11F31C setter owns scrolling and row-cache updates.
// A successful call restores the CPU except the 192-unit bounded budget
// charge and, for the two inventory getters only, the latched r15 ordinal.
struct ListFocus {
    std::uint32_t continuation,owner;
    int ordinal,item_id;
    bool scrolling{};
    std::uint32_t framework_stack{}; // Shop callback only
};
bool set_list_pointer_focus(Cpu &,ListFocus);
// Moves only original Shop Yes/No selector; does not accept a transaction.
bool select_shop_confirmation(Cpu &,std::uint32_t owner,std::uint32_t framework_stack,int choice);
}
