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
// Private profile only; all calls are observations of the existing SDK path.
void loaded(const Cpu &) noexcept;
void relocated(const Cpu &) noexcept;
void ready(const Cpu &) noexcept;
void retire(const Cpu &) noexcept;
void freed(const Cpu &) noexcept;
void begin(const Cpu &) noexcept;
void end(const Cpu &) noexcept;
void pre_vif(const Cpu &) noexcept;
void reset() noexcept;
}
