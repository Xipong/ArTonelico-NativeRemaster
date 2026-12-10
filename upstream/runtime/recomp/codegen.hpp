#pragma once

#include "analysis.hpp"
#include "elf.hpp"
#include "native_plan.hpp"

#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace recomp {

struct CodegenOptions {
    std::string output;
    std::uint32_t unit_bits = 14;
    std::set<std::uint32_t> probes;
    NativePlan native_plan;
    std::optional<FixturePlan> fixture_plan;
    bool quiet = false;  // no line on stdout
};

struct Translation {
    const Image *image{};
    const Program *program{};
    std::string prefix;
    std::string name;
    std::uint32_t size{};
    std::vector<std::pair<std::uint32_t, std::uint32_t>> checks;
    bool fixed_module{};
    std::uint32_t fixed_base{};
};

void generate(const std::vector<Translation> &translations, const CodegenOptions &options);

}
