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
    std::array<char, 8 * 121 + 16> table{};
    std::array<char, 48 * 121> filename_rows{};
    read_file(original, 0, table.data(), table.size());
    read_file(original, little_endian(table.data() + 8 + 8 * 121), filename_rows.data(), filename_rows.size());
    for (std::size_t i = 121; i-- > 0;) {
        assert(names[i + 1] == filename_rows.data() + i * 48);
        const auto start = little_endian(table.data() + 8 + 8 * i);
        const auto length = little_endian(table.data() + 12 + 8 * i);
        assert(bank.member_size(i) == length);
        for (std::size_t at = 0; at < length; at += candidate.size()) {
            const auto count = std::min<std::size_t>(candidate.size(), length - at);
            read_file(original, start + at, baseline.data(), count);
            bank.read_member(i, at, candidate.data(), count);
            assert(std::equal(baseline.begin(), baseline.begin() + count, candidate.begin()));
        }
        bank.read_member(i, length, nullptr, 0);
        refuses([&] { bank.read_member(i, length, candidate.data(), 1); });
    }
    assert(!bank.member_size(121));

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
    std::cout << "Compared tracks from " << original.bytes << " bytes, 121 original ordinals\n";
}
