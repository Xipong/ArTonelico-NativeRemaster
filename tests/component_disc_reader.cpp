#include "game_data_boot.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace disc = ps2::disc;
namespace fs = std::filesystem;

int witness(const std::string &test, const fs::path &input, const fs::path &raw, const fs::path &part) {
    if (test == "retail-directory") {
        assert(disc::open(ps2::os::utf8(input)));
        const auto d = disc::find("cdrom0:\\SOUND/STREAM;1", 1);
        assert(d && d->directory && d->sector == 267 && d->size == 156);
        assert(disc::open_component_fixture(ps2::os::utf8(input)));
        const auto oracle = disc::find("sound/stream");
        assert(oracle && oracle->directory && d->sector == oracle->sector && d->size == oracle->size);
        return 0;
    }
    if (test == "large") {
        assert(disc::open_component_fixture(ps2::os::utf8(input)) && disc::is_native_data());
        constexpr auto at = 1ull << 32;
        std::array<char, 8> result{};
        assert(disc::sector_count() == at / disc::kSector + 2);
        disc::read_exact_bytes(at - 3, result.data(), result.size());
        assert(std::string(result.data(), result.size()) == "large-LB");
        return 0;
    }
    std::ifstream original(raw, std::ios::binary);
    const std::vector<char> expected(std::istreambuf_iterator<char>{original}, {});
    const auto mount_fixture = [&] {
        return disc::open("in-memory guest fixture", expected.size(), [&](std::uint64_t at, void *out, std::size_t size) {
            if (at >= expected.size()) return std::size_t{0};
            size = std::min<std::size_t>(size, expected.size() - at);
            std::memcpy(out, expected.data() + at, size);
            return size;
        });
    };
    if (test == "scan-native") {
        assert(disc::open(ps2::os::utf8(input)) && disc::is_native_data());
        const auto file = *disc::find("RPK.BIN");
        std::ifstream payload(input.parent_path() / "assets/RPK.BIN", std::ios::binary);
        const std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>{payload}, {});
        std::array<std::uint8_t, 257> buffer{};
        std::vector<std::uint8_t> received;
        const disc::ScanSink sink = [&](std::span<const std::uint8_t> chunk) {
            assert(!chunk.empty() && chunk.size() <= buffer.size());
            received.insert(received.end(), chunk.begin(), chunk.end());
        };
        const auto refused = [&](const auto &run) {
            try { run(); } catch (const std::runtime_error &) { return; }
            throw std::runtime_error("invalid native scan accepted");
        };
        for (unsigned repeat = 0; repeat < 2; ++repeat) {
            received.clear(); disc::scan_native_file(file, buffer, sink); assert(received == bytes);
        }
        auto invalid = file; invalid.directory = true;
        refused([&] { disc::scan_native_file(invalid, buffer, sink); });
        invalid = file; invalid.component = 0;
        refused([&] { disc::scan_native_file(invalid, buffer, sink); });
        refused([&] { disc::scan_native_file(file, {}, sink); });
        refused([&] { disc::scan_native_file(file, buffer, {}); });
        unsigned calls = 0;
        refused([&] { disc::scan_native_file(file, buffer, [&](auto) {
            ++calls; throw std::runtime_error("sink failure");
        }); });
        assert(calls == 1);
        received.clear(); disc::scan_native_file(file, buffer, sink); assert(received == bytes);
        disc::close();
        refused([&] { disc::scan_native_file(file, buffer, sink); });
        assert(disc::open(ps2::os::utf8(input)));
        refused([&] { disc::scan_native_file(file, buffer, sink); });
        const auto fresh = *disc::find("RPK.BIN");
        fs::resize_file(input.parent_path() / "assets/RPK.BIN", 300);
        refused([&] { disc::scan_native_file(fresh, buffer, sink); });
        return 0;
    }
    if (test.starts_with("boot-")) {
        assert(mount_fixture()); // refusal must not leave a previously mounted disc visible
        auto path = test.ends_with("auto") ? std::string{} : ps2::os::utf8(input);
        const auto external = ps2::os::utf8(part);
        std::string guest = external, why;
        const bool ok = ps2::host::prepare_direct_disc(external, path, guest, why);
        if (test.starts_with("boot-reject-")) {
            assert(!ok && !why.empty() && guest == external);
            assert(!disc::is_open() && !disc::is_native_data() && disc::sector_count() == 0);
            assert(!disc::find("DATA.BIN") && disc::layer1_start() == 0);
        } else {
            assert(ok && why.empty() && disc::is_native_data());
            assert(path == ps2::os::utf8(input) && guest == "cdrom0:\\SLPS_256.04;1");
            std::vector<std::uint8_t> elf;
            assert(disc::read_boot_elf(guest, elf, why));
            std::ifstream boot(part, std::ios::binary);
            assert(elf == std::vector<std::uint8_t>(std::istreambuf_iterator<char>{boot}, {}));
        }
        return 0;
    }
    if (test == "reject" || test == "reject-installed") {
        assert(mount_fixture());
        assert(disc::find("DATA.BIN"));
        assert(!(test == "reject" ? disc::open_component_fixture(ps2::os::utf8(input)) : disc::open(ps2::os::utf8(input))));
        assert(!disc::is_open() && !disc::is_native_data() && disc::sector_count() == 0);
        assert(!disc::find("DATA.BIN") && disc::layer1_start() == 0);
        return 0;
    }

    assert(disc::open_component_fixture(ps2::os::utf8(input)) && disc::is_native_data());

    assert(disc::sector_count() == 80 && disc::layer1_start() == 40);
    assert(disc::find("cdrom0:\\data.bin;1")->sector == 26);
    assert(disc::find("DATA.BIN", 1)->sector == 65);
    const auto logical = disc::sector_count() * disc::kSector;

    if (test == "truncate") {
        // The request crosses from an intact component into the now-short one.
        fs::resize_file(part, 0);
        bool called = false;
        try {
            disc::read_native_bytes(23 * disc::kSector - 10, 40, [&](auto, auto, auto) { called = true; });
            assert(false);
        } catch (const std::runtime_error &) { assert(!called); }
        std::vector<std::uint8_t> elf;
        std::string program, why;
        assert(!disc::read_boot_elf(program, elf, why) && elf.empty() && !why.empty());
        return 0;
    }
    if (test == "held") {
        // POSIX can replace the pathname while mounted. The old open file
        // remains the backing source. Windows denies replacement until unmount.
        const auto displaced = part.parent_path() / "displaced.bin";
        std::error_code error;
        fs::rename(part, displaced, error);
#ifdef _WIN32
        assert(error);
#else
        assert(!error);
        std::ofstream replacement(part, std::ios::binary);
        replacement << std::string(61, '\xff');
#endif
    }

    assert(expected.size() == logical);
    std::vector<char> actual(expected.size());
    disc::read_exact_bytes(0, actual.data(), actual.size());
    assert(actual == expected);
    disc::read_exact_bytes(logical, nullptr, 0);
    try {
        disc::read_exact_bytes(logical, actual.data(), 1);
        assert(false);
    } catch (const std::runtime_error &) {}
    assert(disc::read(22, 3, actual.data()));
    assert(std::equal(actual.begin(), actual.begin() + 3 * disc::kSector, expected.begin() + 22 * disc::kSector));
    std::vector<std::uint8_t> elf;
    std::string program, why;
    assert(disc::read_boot_elf(program, elf, why) && program == "cdrom0:\\GAME.ELF;1" && elf.size() == 61);
    assert(disc::read_file("DATA.BIN", 3000, elf) && elf.size() == 2501);
    assert(std::equal(elf.begin(), elf.end(), reinterpret_cast<const std::uint8_t *>(expected.data() + 26 * disc::kSector)));

    constexpr auto from = 22 * disc::kSector + 9;
    constexpr auto span = 3 * disc::kSector + 19;
    std::size_t delivered = 0;
    assert(disc::read_native_bytes(from, span, [&](std::size_t at, const std::uint8_t *data, std::size_t size) {
        assert(at == delivered && size <= span - delivered);
        if (!at) assert(mount_fixture());  // reentrant swap must not invalidate the span
        assert(std::equal(data, data + size, reinterpret_cast<const std::uint8_t *>(expected.data() + from + at)));
        delivered += size;
    }));
    assert(delivered == span && !disc::is_native_data());
    assert(!disc::read_native_bytes(0, 1, [](auto, auto, auto) { assert(false); }));
    assert(disc::read(22, 3, actual.data()));
    assert(std::equal(actual.begin(), actual.begin() + 3 * disc::kSector, expected.begin() + 22 * disc::kSector));
#ifdef _WIN32
    if (test == "held") fs::rename(part, part.parent_path() / "displaced.bin");
#endif
    return 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
#else
int main(int argc, char **argv) {
#endif
    assert(argc == 5);
    try {
        return witness(ps2::os::utf8(fs::path(argv[1])), argv[2], argv[3], argv[4]);
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
