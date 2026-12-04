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
    check(argc == 3, "expected layout and independent event directory");
    installed_events(argv[1], argv[2]);
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
