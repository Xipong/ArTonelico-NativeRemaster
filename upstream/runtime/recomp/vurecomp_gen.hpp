#pragma once

// Offline VU compiler for recorded programs.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ps2::vurecomp {

// One program to compile: its key, entry (recorded as %016llX_%04X.bin) and
// the complete code memory: 4 KiB for VU0, 16 KiB for VU1.
struct Input {
    std::uint64_t key = 0;
    std::uint32_t entry = 0;
    std::vector<std::uint8_t> code;
    int unit = 1;
    // When the input was recorded (any increasing number; 0 = unknown). With times, a program goes into a file chosen by its place in the
    // recording order, so recording more programs changes the last files and leaves the earlier ones as they were: the tool gives the time
    // of the .bin file. Without times the programs are sorted by key and cut into files in that order.
    std::uint64_t order = 0;
};

struct Result {
    std::size_t programs = 0;      // programs written, jump targets included
    std::size_t jump_targets = 0;  // of them, programs that no input named but an input jumps to
    std::size_t skipped = 0;       // left to the interpreter (too many pipeline states)
    std::vector<std::uint64_t> keys;
};

// Writes vu1_NNN.cpp files and the static registration table into out_dir.
// with_targets includes programs reached by JALR-style calls.
Result generate_files(std::vector<Input> inputs, const std::filesystem::path &out_dir, std::size_t per_file = 16, bool with_targets = true);

}  // namespace ps2::vurecomp
