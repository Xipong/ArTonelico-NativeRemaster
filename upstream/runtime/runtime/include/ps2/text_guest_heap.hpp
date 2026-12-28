#pragma once
#include "ps2/cpu.hpp"
#include <cstdint>
#include <span>
#include <string>

namespace ps2::kernel {
struct TextProtectedSpan { std::uint32_t address, size; };
// Retail AT1 only, real g_cpu on its registered EE thread, exact label seam.
// One allocation attempt per process after guards pass. No free/hot reload API:
// immutable bytes are retained until process termination. A declined precondition
// is non-mutating; completed NULL allocation is safe refusal; partial execution,
// timeout, inconsistent ABI/heap or invalid returned address is fatal (throws).
bool allocate_text_blob(Cpu &cpu, std::uint32_t continuation,
                        std::uint32_t bytes, std::span<const TextProtectedSpan> protected_spans,
                        std::uint32_t &base, std::string &error);
}
