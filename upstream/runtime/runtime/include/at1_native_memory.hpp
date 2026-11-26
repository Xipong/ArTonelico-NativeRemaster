#pragma once
#include "ps2/cpu.hpp"
namespace ps2::at1_native_memory {
// Original serialized entries. WordStored resumes after its first 8-byte
// delay-slot write; that store must not be replayed after a yield/state load.
enum class Continuation : unsigned {
    Entry = 0x3d5b7c, Vectors = 0x3d5bb8,
    WordStored = 0x3d5bdc, Bytes = 0x3d5c18,
};
// Complete source-bound memset owner. No host state survives a call. The
// original return value, scratch registers and scheduler boundaries remain;
// pc is either the caller or the exact saved continuation with kUnwind.
void fill(Cpu &c, Continuation from);
// Optional ordinary-RAM batching inside the native owner. A refusal leaves the
// current iteration unchanged; it is still executed by the native owner.
unsigned fill_blocks(Cpu &c);
}
