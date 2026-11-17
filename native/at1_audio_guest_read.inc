// Private shared RAM-only read. Included once by at1_native_music.cpp.
namespace {
bool word(std::uint32_t address, std::uint32_t &out) {
    // Deliberately NOT ld32/fast: tracing malformed pointers must not touch MMIO,
    // a watch hook, scratchpad, wrap an address or enter the compatibility path.
    if ((address & 3) || address > kRamSize-4) return false;
    std::memcpy(&out, PS2_RAM+address, 4); return true;
}
}
