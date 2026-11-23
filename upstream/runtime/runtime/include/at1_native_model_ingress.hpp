#pragma once
#include "ps2/generated.hpp"

namespace ps2::at1_native_model_ingress {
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
