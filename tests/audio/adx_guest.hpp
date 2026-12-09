#pragma once

#include "at1_native_music.hpp"
#include "../retail_ee_ram.hpp"
#include "../fixtures/ee_ram_only.hpp"
#include "ps2/mmi.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <vector>

namespace ps2 {
void set32(Reg128 &reg, std::uint32_t value) { reg.sd[0] = static_cast<std::int32_t>(value); }
}
