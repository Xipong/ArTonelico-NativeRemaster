#pragma once
#include "at1_pointer.hpp"

namespace ps2 { struct Cpu; }
namespace ps2::at1_pointer {

// The EVD parser can rebuild the same guest descriptor at the same address.
class ChoiceLifetime {
public:
    Binding binding() const noexcept { return live_; }
    void reset() { live_ = {}; }
    void before_instruction(const Cpu &, std::uint32_t pc, ::at1::source_ui::SourceRamView ram);

private:
    Binding live_{};
    std::uint64_t generation_{};
};
} // namespace ps2::at1_pointer
