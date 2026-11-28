#include "game_data_boot.hpp"
#include "at1_game_data_layout.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"

#include <algorithm>
#include <array>
#include <barrier>
#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace disc = ps2::disc;
namespace fs = std::filesystem;

int witness(const std::string &test, const fs::path &input, const fs::path &raw, const fs::path &part) {
    if (test == "retail-directory") {
        assert(disc::open(ps2::os::utf8(input)));
        const auto d = disc::find("cdrom0:\\SOUND/STREAM;1");
        assert(d && d->directory && d->sector == 267 && d->size == 156);
        return 0;
    }
    if (test == "large") {
        assert(disc::open(ps2::os::utf8(input)));
        constexpr auto at = 1ull << 32;
        constexpr auto component_start = 23 * disc::kSector;
        std::array<char, 8> result{};
        disc::read_exact_bytes(at - 3, result.data(), result.size());
        assert(std::string(result.data(), result.size()) == "large-LB");
        // The offset into this component, not only the logical LBA, is >= 4 GiB.
        disc::read_exact_bytes(component_start + at + 11, result.data(), result.size());
        assert(std::string(result.data(), result.size()) == "nt64-bit");
        return 0;
    }
    std::ifstream original(raw, std::ios::binary);
    const std::vector<char> expected(std::istreambuf_iterator<char>{original}, {});
    const auto mount_fixture = [&] {
        return disc::open(ps2::os::utf8(raw.parent_path() / "baseline/disc.at1layout"));
    };
    if (test.starts_with("boot-")) {
        assert(mount_fixture()); // refusal must not leave a previously mounted disc visible
        auto path = test.ends_with("auto") ? std::string{} : ps2::os::utf8(input);
        const auto external = ps2::os::utf8(part);
        std::string guest = external, why;
        const bool ok = ps2::host::prepare_direct_disc(external, path, guest, why);
        if (test.starts_with("boot-reject-")) {
            assert(!ok && !why.empty() && guest == external);
            assert(!disc::is_open());
            assert(!disc::find("RPK.BIN"));
        } else {
            assert(ok && why.empty());
            assert(path == ps2::os::utf8(input) && guest == "cdrom0:\\SLPS_256.04;1");
            std::vector<std::uint8_t> elf;
            assert(disc::read_file(guest, 128u << 20, elf));
            std::ifstream boot(part, std::ios::binary);
            assert(elf == std::vector<std::uint8_t>(std::istreambuf_iterator<char>{boot}, {}));
        }
        return 0;
    }
    if (test == "reject" || test == "reject-installed") {
        assert(mount_fixture());
        assert(disc::find("RPK.BIN"));
        assert(!disc::open(ps2::os::utf8(input)));
        assert(!disc::is_open());
        assert(!disc::find("RPK.BIN"));
        return 0;
    }

    assert(disc::open(ps2::os::utf8(input)));

    assert(disc::find("cdrom0:\\rpk.bin;1")->sector == 22);
    const auto logical = expected.size();

    if (test == "positioned") {
        // Four actual mounted consumers read disjoint windows of the same
        // held file in different orders while others cross logical extents.
        // Distinct offsets must neither share the cursor nor clobber a result.
        const auto rpk = disc::find("RPK.BIN");
        assert(rpk && rpk->size >= 2048);
        const auto base = static_cast<std::size_t>(rpk->sector) * disc::kSector;
        ps2::at1::data::Layout positioned;
        std::string why;
        assert(positioned.open(input,why));
        std::barrier start(6);
        std::array<std::jthread,6> readers;
        for (unsigned worker=0; worker<readers.size(); ++worker) {
            readers[worker] = std::jthread([&,worker] {
                std::array<char,256> bytes{};
                start.arrive_and_wait();
                for (unsigned n=0; n<192; ++n) {
                    const auto at = (n*257u+worker*331u) % (rpk->size-bytes.size()+1);
                    if (worker<4) {
                        positioned.read_component(rpk->component-1, at, bytes.data(), bytes.size());
                        assert(std::equal(bytes.begin(), bytes.end(), expected.begin()+base+at));
                    } else {
                        const auto across=base-100+(at%210);
                        assert(positioned.read(across, bytes.data(), bytes.size()) == bytes.size());
                        assert(std::equal(bytes.begin(), bytes.end(), expected.begin()+across));
                    }
                }
            });
        }
        return 0; // jthread joins while the admitted mount and reference live
    }

    if (test == "truncate") {
        // The request crosses from an intact component into the now-short one.
        fs::resize_file(part, 0);
        bool called = false;
        try {
            disc::read_native_bytes(21 * disc::kSector - 10, 40, [&](auto, auto, auto) { called = true; });
            assert(false);
        } catch (const std::runtime_error &) { assert(!called); }
        std::vector<std::uint8_t> elf;
        std::string program, why;
        try {
            disc::read_file("SLPS_256.04", 128u << 20, elf);
            assert(false);
        } catch (const std::runtime_error &) { assert(elf.empty()); }
        return 0;
    }
    if (test == "short") {
        const auto rpk = disc::find("RPK.BIN");
        assert(rpk);
        constexpr std::uint64_t prefix = 77, request = 256;
        const auto content = reinterpret_cast<const std::uint8_t *>(expected.data() + rpk->sector * disc::kSector);
        // True partial ReadFile/pread, then EOF, in an already admitted file.
        fs::resize_file(part, prefix);
        try {
            disc::read_native_file(*rpk, 0, request, [](auto, auto, auto) { assert(false); });
            assert(false);
        } catch (const std::runtime_error &) {}
        {
            std::ofstream restore(part, std::ios::binary | std::ios::app);
            restore.write(reinterpret_cast<const char *>(content + prefix), rpk->size - prefix);
            assert(restore);
        }
        // Reuse the same backing handle and staging size after failure.
        unsigned calls = 0;
        disc::read_native_file(*rpk, 0, request, [&](auto at, const auto *data, auto size) {
            assert(at == 0 && size == request && std::equal(data, data + size, content));
            ++calls;
        });
        assert(calls == 1);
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

    std::vector<char> actual(expected.size());
    disc::read_exact_bytes(0, actual.data(), actual.size());
    assert(actual == expected);
    disc::read_exact_bytes(logical, nullptr, 0);
    try {
        disc::read_exact_bytes(logical, actual.data(), 1);
        assert(false);
    } catch (const std::runtime_error &) {}
    disc::read_exact_bytes(22 * disc::kSector, actual.data(), 3 * disc::kSector);
    assert(std::equal(actual.begin(), actual.begin() + 3 * disc::kSector, expected.begin() + 22 * disc::kSector));
    std::vector<std::uint8_t> elf;
    std::string program, why;
    assert(disc::read_boot_program(program, why) && program == "cdrom0:\\SLPS_256.04;1");
    assert(disc::read_file(program, 128u << 20, elf) && elf.size() == 61);
    assert(disc::read_file("RPK.BIN", 3000, elf) && elf.size() == 2501);
    assert(std::equal(elf.begin(), elf.end(), reinterpret_cast<const std::uint8_t *>(expected.data() + 22 * disc::kSector)));

    constexpr auto from = 22 * disc::kSector + 9;
    constexpr auto span = 3 * disc::kSector + 19;
    std::size_t delivered = 0;
    disc::read_native_bytes(from, span, [&](std::size_t at, const std::uint8_t *data, std::size_t size) {
        assert(at == delivered && size <= span - delivered);
        if (!at) {
            const auto rpk = disc::find("RPK.BIN");
            assert(rpk);
            disc::read_native_file(*rpk, 0, 256, [&](auto inner_at, const auto *inner, auto inner_size) {
                assert(inner_at == 0 && inner_size == 256 &&
                       std::equal(inner, inner + inner_size,
                                  reinterpret_cast<const std::uint8_t *>(expected.data() + 22 * disc::kSector)));
            });
            disc::close();  // neither nested read nor retirement invalidates the outer bytes
        }
        assert(std::equal(data, data + size, reinterpret_cast<const std::uint8_t *>(expected.data() + from + at)));
        delivered += size;
    });
    assert(delivered == span && !disc::is_open());
    try {
        disc::read_native_bytes(0, 1, [](auto, auto, auto) { assert(false); });
        assert(false);
    } catch (const std::runtime_error &) {}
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
