#pragma once
#include <array>
#include <cstdint>

namespace ps2 { struct Cpu; }

namespace ps2::at1_native_model_ingress {
struct PoseWitness {
    std::uint64_t generation{}, timeline{}, layout{};
    std::array<std::uint8_t,64> camera{}; // exact author camera columns, copied at pre-VIF
    bool operator==(const PoseWitness &) const = default;
};
// Source-bound loader/Shape seams. SDK calls and game state are retained;
// the live renderer can retire only a fully accepted source-owned raster.
void loaded(const Cpu &) noexcept;
void relocated(const Cpu &) noexcept;
void ready(const Cpu &) noexcept;
void retire(const Cpu &) noexcept;
void freed(const Cpu &) noexcept;
void begin(const Cpu &) noexcept;
void end(const Cpu &) noexcept;
void pre_vif(const Cpu &) noexcept;
void shape_begin(const Cpu &) noexcept;
void shape_end(const Cpu &) noexcept;
void reset() noexcept;
}
