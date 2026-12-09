#pragma once

// Offline EE analysis and AOT generation helpers.

#include "analysis.hpp"
#include "elf.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace recomp {

// entries.txt: one entry point per token, a plain address of the program or <window image name>:<offset in the window>; '#' starts a
// comment line.
struct Entries {
    std::vector<std::uint32_t> main;
    std::map<std::string, std::vector<std::uint32_t>> modules;
};
Entries read_entries(const std::string &path);

// Calls the static program makes into the window seed every image of it, so each is translated from those entry points whether or
// not it has been seen.
std::vector<std::uint32_t> window_entries(const Image &image, const Program &program, std::uint32_t base, std::uint32_t size);

struct CodeWindow {
    std::string name;
    std::vector<std::uint8_t> bytes;
    std::uint32_t size{};
    std::uint32_t base{};
};

// A window image is served only while every word of it the game runs as code is in place, so the checks are all the translated code
// words: the game writes the window's data freely, and a change any translation covers is a different image and a call into it must
// pick the other module.
std::vector<std::pair<std::uint32_t, std::uint32_t>> checks_for_window(const CodeWindow &o, const Program &program);

}  // namespace recomp
