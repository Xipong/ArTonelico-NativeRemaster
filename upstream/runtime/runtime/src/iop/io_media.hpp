#pragma once
#include "ps2/disc.hpp"

namespace ps2::iop::io {
namespace {

constexpr char rom_region() { return 'J'; }

using DiscFile = disc::InstalledFile;

}
}