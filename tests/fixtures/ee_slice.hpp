#pragma once

// A bounded EE routine owns RAM and scratchpad but cannot yield, perform
// device I/O, or call the scheduler. Desktop fixtures supply their own kernel.
#include "ps2/generated.hpp"
#include "ee_ram_only.hpp"
#include "retail_ee_image.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>

namespace ps2 {
bool preempt(Cpu&) { throw std::runtime_error("unexpected preemption in bounded slice"); }
}
using namespace ps2;
using ee_fixture::check;
