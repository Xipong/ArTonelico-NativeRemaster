#pragma once

#include "elf.hpp"
#include "r5900.hpp"

#include <cstdint>
#include <set>
#include <vector>

namespace recomp {

struct Program {
    std::uint32_t base{};
    std::uint32_t end{};
    std::vector<Op> code;  // Invalid for unreached words
    std::set<std::uint32_t> functions;
    std::set<std::uint32_t> entries;
    std::set<std::uint32_t> rejected;
    // Entries that only a guess made (a data word that points at code, an address constant, a place after a return, a stack frame): not
    // reached by a call or jump of the code that was walked. If the memory there is rewritten later it is most likely data, not code.
    std::set<std::uint32_t> weak;
    // Proved switch sites and their exact slots, for build-time coverage diagnostics.
    std::map<std::uint32_t, std::vector<std::uint32_t>> indexed_tables;

    Op op(std::uint32_t pc) const {
        return pc >= base && pc < end && !(pc & 3u) ? code[(pc - base) >> 2] : Op::Invalid;
    }
    bool is_code(std::uint32_t pc) const { return op(pc) != Op::Invalid; }
};

// How far the search for entry points goes beyond the code that the given entries reach.
struct Search {
    // Explicit JR sites using a guarded table of absolute EE addresses. A requested site that cannot be proved is an error.
    // Opt in per ELF/build profile: automatic promotion changes existing AOT unit bodies and entry indices.
    std::set<std::uint32_t> indexed_jump_tables;
    // Discover other proved bounded tables in reachable code to a fixed point.
    // Explicit sites above remain required proofs; unproved automatic candidates are ignored.
    bool discover_indexed_jump_tables = false;
};

Program analyse(const Image &image, const std::vector<std::uint32_t> &extra_entries, const Search &search = {});

}
