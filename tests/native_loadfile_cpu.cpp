#include "disc_fixture.hpp"
// Execute the production LOADFILE body, ELF parser and disc/container readers.
// Only guest RAM and its diagnostic watch hook are fixtures; no IOP scheduler,
// game, GPU or host device is exercised here.
#include "iop/sif.cpp"
#include "ps2/os.hpp"
#include "load_stats.hpp"
#include <fstream>
#include <iostream>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
unsigned watched_spans = 0;
void watch_span(std::uint32_t, std::uint32_t, const char *) { ++watched_spans; }
}

namespace {
unsigned checks = 0;
void check(bool ok, const char *why) {
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
constexpr std::uint32_t args = 0x2000, result = 0x3000, segment = 0x100000, section = 0x200000;
std::vector<std::uint8_t> bytes(const char *name) {
    std::ifstream file(ps2::os::path(name), std::ios::binary);
    check(bool(file), "open ELF fixture");
    return {std::istreambuf_iterator<char>(file), {}};
}
void prepare(const char *path, const char *part) {
    std::memset(ps2::g_ram, 0xa5, ps2::kRamSize);
    std::memset(ps2::g_ram + args, 0, 512);
    std::strcpy(reinterpret_cast<char *>(ps2::g_ram + args + 8), path);
    std::strcpy(reinterpret_cast<char *>(ps2::g_ram + args + 260), part);
    ps2::watched_spans = 0;
}
std::uint32_t word(std::uint32_t at) {
    std::uint32_t value;
    std::memcpy(&value, ps2::g_ram + at, sizeof value);
    return value;
}
void untouched(std::uint32_t at, std::size_t count) {
    check(std::all_of(ps2::g_ram + at, ps2::g_ram + at + count, [](auto v) { return v == 0xa5; }), "guest sentinel unchanged");
}
void call() { check(ps2::sif::load_ee_elf(args, result, 16), "LOADFILE handled"); }
}

int main(int argc, char **argv) try {
    check(argc == 4, "mode image expected ELF");
    const std::string mode = argv[1];
    const auto expected = bytes(argv[3]);
    check(expected.size() >= 805, "fixture includes segment and named section");
    std::vector<std::uint8_t> image;
    std::size_t read_limit = std::numeric_limits<std::size_t>::max();
    if (mode == "load-short" || mode == "load-zero") {
        image = bytes(argv[2]);
        check(ps2::disc::open("legacy short fixture", image.size(), [&](std::uint64_t offset, void *out, std::size_t n) {
            if (offset > image.size()) return std::size_t{0};
            n = std::min({n, image.size() - static_cast<std::size_t>(offset), read_limit});
            std::memcpy(out, image.data() + offset, n);
            return n;
        }), "open legacy callback");
        read_limit = mode == "load-short" ? 4 : 0;
    } else if (mode == "load-legacy") check(disc_fixture::open_callback(argv[2]), "open callback source");
    else check(ps2::disc::open_component_fixture(argv[2]), "open component source");
    const bool native = mode == "load-native" || mode == "load-truncated";
    check(ps2::disc::is_native_data() == native, "native selection");
    if (mode == "load-truncated")
        disc_fixture::truncate_payload(ps2::os::path(argv[2]), 0);
    prepare("cdrom0:\\DATA.BIN;1", "all");
    const auto before = ps2::cost::g_disc_bytes;
    if (mode == "load-truncated") {
        bool threw = false;
        try { ps2::sif::load_ee_elf(args, result, 16); } catch (const std::runtime_error &) { threw = true; }
        check(threw, "native read failure propagates");
        untouched(result, 16); untouched(segment, expected.size()); untouched(section, 64);
        check(ps2::watched_spans == 0, "failed read publishes neither ELF nor reply");
        check(!std::strcmp(reinterpret_cast<const char *>(ps2::g_ram + args + 8), "cdrom0:\\DATA.BIN;1"), "failed load preserves request path");
        check(!std::strcmp(reinterpret_cast<const char *>(ps2::g_ram + args + 260), "all"), "failed load preserves requested section");
    } else if (mode == "load-short" || mode == "load-zero") {
        call();
        check(word(result) == 0 && word(result + 12) == static_cast<std::uint32_t>(mode == "load-zero" ? -203 : -201), "legacy read/error distinction preserved");
        untouched(segment, expected.size()); untouched(section, 64);
        check(ps2::watched_spans == 1, "legacy refusal publishes reply only");
    } else {
        call();
        check(word(result) == segment + 16 && word(result + 4) == 0 && word(result + 12) == 0, "LOADFILE entry/gp/error ABI");
        check(std::equal(expected.begin() + 512, expected.end(), ps2::g_ram + segment), "entire segment copied from exact file bytes");
        untouched(segment - 1, 1); untouched(segment + expected.size() - 512, 1024); untouched(section, 64);
        check(ps2::watched_spans == 2, "one segment and reply publication");
        const auto requested = ps2::cost::g_disc_bytes - before;
        check(requested == (native ? expected.size() : (expected.size() + 2047) / 2048 * 2048), "actual LOADFILE native/legacy byte count");
        prepare("cdrom0:\\DATA.BIN;1", ".slice"); call();
        check(std::equal(expected.begin() + 768, expected.begin() + 805, ps2::g_ram + section), "named ELF section bytes");
        untouched(section - 1, 1); untouched(section + 37, 1); untouched(segment, 1024);
        for (const char *path : {"cdrom0:\\MISSING", "cdrom0:\\EMPTY.BIN;1", "cdrom0:\\HUGE.BIN;1"}) {
            prepare(path, "all"); call();
            check(word(result) == 0 && word(result + 12) == static_cast<std::uint32_t>(-203), "unreadable file keeps KE_FILEERR");
            untouched(segment, 1024); untouched(section, 64);
        }
    }
    std::cout << "{\"case\":\"" << mode << "\",\"checks\":" << checks << "}\n";
    return 0;
} catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
