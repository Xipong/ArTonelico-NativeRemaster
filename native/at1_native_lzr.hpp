#pragma once

#include "ps2/cpu.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ps2::at1_native_lzr {

// These values are the original serialized continuation PCs. No host decoder
// state survives a call, including a suspended, partially copied token.
enum class Continuation : unsigned {
    Token = 0x1037f0, LiteralRun = 0x1038c8, FillRun = 0x103900,
    FillStored = 0x103904, ReferenceRun = 0x10394c,
};
enum class Result { Complete, Diagnostic, Suspended };

// Own every token and inner-loop continuation. Memory operations retain the
// existing MMIO routing; the original caller owns allocation, prologue,
// error reporting and epilogue. Suspended already publishes pc | kUnwind.
Result decode(Cpu &c, Continuation from);

// Decode an owned resource span without placing it in guest memory.
std::vector<std::uint8_t> decode(std::span<const std::uint8_t> source, std::size_t maximum_size);

// Optional bounded batching inside the native engine. A refusal leaves this
// token boundary unchanged (possibly after earlier complete tokens), and the
// general native path handles it. Exposed for the transaction/guard tests.
bool decode_tokens(Cpu &c) noexcept;

}
