#pragma once
#include "ps2/cpu.hpp"
#include <cstdint>
namespace ps2::kernel {
// PRE2c4ad0 only: use original selector move11efbc, restore full ABI except
// charged budget and the original getter result r2. Original category rebuild
// remains next in the source, including inventory filtering and list mapping.
bool select_items_category(Cpu&,std::uint32_t owner,int category);
}
