#pragma once
#include "at1_installed_stream.hpp"
#include "at1_sha256.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace ps2::host {
inline constexpr char game_program[] = "cdrom0:\\SLPS_256.04;1";

// An EXE-only update can encounter an installation made before tracks.at1.
// Convert that authenticated installation record once, before mounting assets.
inline void upgrade_music_catalog(const std::filesystem::path &directory) {
    namespace fs = std::filesystem;
    namespace music = at1::installed_stream;
    const auto bank = directory / music::component_path;
    const auto target = bank / music::track_catalog;
    if (!fs::is_directory(bank) || fs::exists(target)) return;
    const auto source = bank / "stream.layout.bin";
    if (!os::path_without_links(source) || !fs::is_regular_file(source)) return;
    std::array<std::uint8_t, 26414> old{};
    std::ifstream input(source, std::ios::binary);
    if (!input.read(reinterpret_cast<char *>(old.data()), old.size()) ||
        input.peek() != std::char_traits<char>::eof())
        throw std::runtime_error("cannot read the installed music index");
    constexpr ::at1::identity::Hash digest{
        0x57,0x3d,0x11,0x88,0x8a,0x1e,0x63,0x18,0x57,0x37,0x8a,0x32,0x19,0x02,0x52,0xd8,
        0xd1,0xa4,0x80,0x21,0x98,0x6e,0xdc,0x08,0xf1,0x73,0xc9,0xb3,0x93,0x8b,0xd0,0xb0};
    if (::at1::identity::sha256(old) != digest)
        throw std::runtime_error("the installed music index differs from the retail import");
    // The pinned record contains the 121 original file sizes and cue names.
    const auto *p = old.data() + 8 + 8 * music::member_count;
    const auto names = std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
                       std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
    const auto table = old.size() - (music::component_bytes - names);
    std::array<std::uint8_t, music::member_count * 36> records{};
    for (std::size_t i = 0; i < music::member_count; ++i) {
        const auto *name = old.data() + table + 48 * i;
        const auto *end = static_cast<const std::uint8_t *>(std::memchr(name, 0, 32));
        auto *row = records.data() + 36 * i;
        std::memcpy(row, old.data() + 12 + 8 * i, 4);
        std::memcpy(row + 4, name, end - name);
    }
    std::string why;
    if (!os::path_without_links(target) ||
        (!os::create_file_once(target, records.data(), records.size(), why) && !fs::is_regular_file(target)))
        throw std::runtime_error("cannot publish tracks.at1 in the installed music directory: " + why);
}

inline bool open_game_data(const std::filesystem::path &directory) {
    try {
        upgrade_music_catalog(directory);
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[game-data] %s\n", error.what());
        disc::close();
        return false;
    }
    return disc::open(os::utf8(directory / "disc.at1layout"));
}

inline std::vector<std::uint8_t> read_boot(const disc::NativeFile &program) {
    if (!program.read || !program.size || program.size > (64u << 20))
        throw std::runtime_error("cannot read bounded installed boot.elf");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(program.size));
    program.read(0, bytes.data(), bytes.size());
    return bytes;
}
}
