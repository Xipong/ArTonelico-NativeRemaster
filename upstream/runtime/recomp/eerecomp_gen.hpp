#pragma once

// Offline EE analysis and AOT generation helpers.

#include "analysis.hpp"
#include "codegen.hpp"
#include "elf.hpp"
#include "snr2.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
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

// Jumps and calls of the program that go to an address resolved when the game runs (imports of a relocatable module).
std::set<std::uint32_t> dynamic_sites(const Links &links);

// Calls the static program makes into the window seed every image of it, so each is translated from those entry points whether or
// not it has been seen.
std::vector<std::uint32_t> window_entries(const Image &image, const Program &program, std::uint32_t base, std::uint32_t size);

// A window image is served only while every word of it the game runs as code is in place, so the checks are all the translated code
// words: the game writes the window's data freely, and a change any translation covers is a different image and a call into it must
// pick the other module.
std::vector<std::pair<std::uint32_t, std::uint32_t>> checks_for_window(const Snr2Module &o, const Program &program);

// ---------------------------------------------------------------------------------------------------------------- capturing

// The code windows of an executable (what scripts/windows.py list prints): an executable LOAD segment with no file contents is a
// window the game unpacks different code into as it goes. Each is 16 KiB aligned; a second window in the same unit moves up.
inline constexpr std::uint32_t kWindowUnit = 0x4000;
inline constexpr std::uint32_t kWindowCap = 0x40000;
std::vector<std::uint32_t> code_windows(const std::vector<std::uint8_t> &elf);

// Every segment that has contents in the file, code or data: {address, size in memory}. Memory the game loads code into does not overlap them.
std::vector<std::pair<std::uint32_t, std::uint32_t>> file_segments(const std::vector<std::uint8_t> &elf);

// The executable segments that have contents in the file (what the program itself translates): {address, size in memory}.
std::vector<std::pair<std::uint32_t, std::uint32_t>> code_segments(const std::vector<std::uint8_t> &elf);

}  // namespace recomp
