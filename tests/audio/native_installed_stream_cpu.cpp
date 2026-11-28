#include "at1_installed_stream.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace music = ps2::at1::installed_stream;

struct File {
    mutable std::ifstream stream;
    std::uint64_t bytes;
    bool corrupt = false;
};

File open(const fs::path &path) {
    File file{std::ifstream(path, std::ios::binary), fs::file_size(path)};
    if (!file.stream) throw std::runtime_error("test file open failed");
    return file;
}

void read_file(const File &file, std::uint64_t offset, char *out, std::size_t bytes) {
    file.stream.seekg(offset);
    if (!file.stream.read(out, bytes)) throw std::runtime_error("test file short read");
    if (file.corrupt && bytes) out[0] ^= 1;
}

std::uint32_t little_endian(const char *p) {
    const auto *b = reinterpret_cast<const std::uint8_t *>(p);
    return std::uint32_t(b[0]) + (std::uint32_t(b[1]) << 8) + (std::uint32_t(b[2]) << 16) + (std::uint32_t(b[3]) << 24);
}

template<class Operation>
void refuses(Operation op) {
    try {
        op();
    } catch (const std::runtime_error &) {
        return;
    }
    throw std::runtime_error("expected read/admission refusal");
}

int main(int argc, char **argv) {
    assert(argc == 3);
    const fs::path original_path(argv[1]), installed(argv[2]);
    const auto original = open(original_path);
    assert(original.bytes == music::component_bytes);
    assert(music::matches_component(music::component_path, music::component_offset, original.bytes,
                                    music::component_sha256));
    assert(!music::matches_component(music::component_path, music::component_offset + 2048, original.bytes,
                                     music::component_sha256));
    const auto size = [](const File &f) { return f.bytes; };
    std::vector<std::string> names;
    const music::Bank<File> bank([&](std::string_view name) {
        names.emplace_back(name);
        return open(installed / name);
    }, size, read_file);
    assert(names.size() == 122 && names.front() == music::compatibility_file);

    std::vector<char> baseline((1 << 20) + 37), candidate(baseline.size());
    const auto compare = [&](std::uint64_t offset, std::size_t bytes) {
        read_file(original, offset, baseline.data(), bytes);
        if (bank.read(offset, candidate.data(), bytes) != bytes ||
            !std::equal(baseline.begin(), baseline.begin() + bytes, candidate.begin()))
            throw std::runtime_error("stream bytes differ at offset " + std::to_string(offset));
    };

    // Deliberately non-sector-sized reads of the entire extent exercise
    // cross-member and gap reconstruction, not just direct ADX file copies.
    for (std::uint64_t at = 0; at < original.bytes;) {
        const auto bytes = std::min<std::uint64_t>(baseline.size(), original.bytes - at);
        compare(at, bytes);
        at += bytes;
    }

    // Read directly from the retail AFS table to obtain a separate set of
    // member/seek requests in reverse playback-ID order. Boundaries include
    // the sectors containing ADX headers and the bytes on both sides of EOF.
    std::array<char, 8 * 121 + 16> table{};
    std::array<char, 48 * 121> filename_rows{};
    read_file(original, 0, table.data(), table.size());
    read_file(original, little_endian(table.data() + 8 + 8 * 121), filename_rows.data(), filename_rows.size());
    for (std::size_t i = 121; i-- > 0;) {
        assert(names[i + 1] == filename_rows.data() + i * 48);
        const auto start = little_endian(table.data() + 8 + 8 * i);
        const auto length = little_endian(table.data() + 12 + 8 * i);
        compare(start - 2048, 4096);
        compare(start + length - 31, 2048);
        compare(start + length / 2 + 3, 761);
    }
    assert(bank.read(original.bytes, nullptr, 0) == 0);
    refuses([&] { bank.read(original.bytes - 1, candidate.data(), 2); });
    refuses([&] { bank.read(0, nullptr, 1); });

    refuses([&] {
        const music::Bank<File> corrupt([&](std::string_view name) {
            auto file = open(installed / name);
            file.corrupt = name == music::compatibility_file;
            return file;
        }, size, read_file);
    });
    refuses([&] {
        const music::Bank<File> short_member([&](std::string_view name) {
            auto file = open(installed / name);
            if (name == names.back()) --file.bytes;
            return file;
        }, size, read_file);
    });
    std::cout << "byte-exact AFS: " << original.bytes << " bytes, 121 original ordinals, 363 boundary/seek reads\n";
}
