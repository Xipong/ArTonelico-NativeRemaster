#pragma once
#include "ps2/cpu.hpp"
namespace ps2::at1_native_strings {
// All serialized entries of the retail strlen leaf. The native owner completes
// the scan or yields at the original backedge, without a second AOT body.
enum class Continuation { Entry, Vector, Word, Byte };
void length(Cpu &, Continuation);
}
