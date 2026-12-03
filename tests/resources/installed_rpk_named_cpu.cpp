#include "at1_game_data_layout.hpp"
#include "at1_installed_rpk.hpp"

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ps2::at1;

void check(bool condition, const char *why) {
    if (!condition) throw std::runtime_error(why);
}

void synthetic_raw() {
    constexpr std::array<std::uint8_t, 24> table{
        0,0,1,0, 1,0,0,0,  3,0,0,0,
        5,0,1,0, 2,0,0,0,  4,0,0,0};
    constexpr std::array<std::uint8_t, 11> names{'a','.','b','c',0,'B','/','C','.','d',0};
    const auto index = installed_rpk::RawIndex::from_ranges(table, names, 0x10000, 8192);
    std::array<char, 8192> archive;
    archive.fill('x');
    std::memcpy(archive.data() + 2048, "ABC", 3);
    std::memcpy(archive.data() + 4096, "DEFG", 4);
    unsigned reads = 0;
    const auto read = [&](std::uint64_t at, char *out, std::size_t count) {
        check((at == 2048 && count == 3) || (at == 4096 && count == 4), "named read crossed its member");
        ++reads;
        std::memcpy(out, archive.data() + at, count);
    };
    std::vector<std::uint8_t> bytes;
    check(index.named("B/C.d", 8, nullptr, read) == 4 && reads == 0, "size query opened the payload");
    check(index.named("b/c.d", 8, &bytes, read) == 0 && reads == 0, "unexpected case fold");
    check(index.named("B/C.d", 4, &bytes, read) == 4 && bytes == std::vector<std::uint8_t>{'D','E','F','G'},
          "raw named read gave adjacent bytes");
    const auto result = bytes;
    const auto reject = [&](auto &&operation) {
        try { operation(); }
        catch (const std::runtime_error &) { return; }
        throw std::runtime_error("invalid raw RPK request succeeded");
    };
    reject([&] { index.named("a.bc", 2, &bytes, read); });
    check(reads == 1 && bytes == result, "limit failure partially published bytes");
    reject([&] {
        index.named("a.bc", 3, &bytes, [](std::uint64_t, char *out, std::size_t) {
            *out = 'Z';
            throw std::runtime_error("synthetic short read");
        });
    });
    check(bytes == result, "short read partially published bytes");
    auto outside = table;
    outside[16] = 4;
    reject([&] { installed_rpk::RawIndex::from_ranges(outside, names, 0x10000, 8192); });
}

void installed_events(const std::filesystem::path &path, const std::filesystem::path &directory) {
    data::Layout layout;
    std::string why;
    if (!layout.open(path, why)) throw std::runtime_error(why);
    check(layout.matches_retail_index(), "not the pinned Japanese layout");
    data::Layout::ArchiveLease retained;
    data::Layout::ArchiveMember retained_member{};
    for (const auto name : {"0.evd", "975.evd"}) {
        std::ifstream input(directory / name, std::ios::binary);
        const std::vector<std::uint8_t> expected(std::istreambuf_iterator<char>(input), {});
        check(!expected.empty(), "expected independent event witness");
        const auto key = std::string("Event/") + name;
        std::vector<std::uint8_t> actual;
        check(layout.named_resource(key, 1u << 20, nullptr) == expected.size(), "named event size mismatch");
        const auto member = layout.archive_member(key);
        check(member && member->bytes == expected.size(), "archive member handle has the wrong extent");
        const auto cold = layout.archive_resource(*member);
        const auto repeated = layout.archive_resource(*member);
        check(cold == repeated && *cold == expected, "mounted archive did not retain the exact cold-read payload");
        check(layout.named_resource(key, expected.size(), &actual) == expected.size() && actual == expected,
              "named event bytes differ from the original");
        actual.assign(member->bytes, 0x5a);
        layout.read_archive_member(*member, actual.data());
        check(actual == expected, "held archive ordinal differs from the original event");
        retained = cold;
        retained_member = *member;
    }
    check(!layout.open(path / "missing.at1layout", why), "invalid remount accepted");
    std::vector<std::uint8_t> output{123};
    check(layout.named_resource("Event/0.evd", 1u << 20, &output) == 0 && output == std::vector<std::uint8_t>{123},
          "closed layout retained named resources");
    check(retained && retained->size() == retained_member.bytes, "failed remount invalidated an outstanding lease");
    if (!layout.open(path, why)) throw std::runtime_error(why);
    const auto fresh = layout.archive_resource(retained_member);
    check(fresh != retained && *fresh == *retained, "remount reused an old owner or changed the source bytes");
}
}

int main(int argc, char **argv) try {
    check(argc == 1 || argc == 3, "expected layout and independent event directory");
    synthetic_raw();
    if (argc == 3) installed_events(argv[1], argv[2]);
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
