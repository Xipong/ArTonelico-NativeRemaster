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
#include <utility>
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
    std::ifstream original(raw, std::ios::binary);
    const std::vector<char> expected(std::istreambuf_iterator<char>{original}, {});
    const auto check_program = [&](const std::vector<std::uint8_t> &elf) {
        assert(elf.size() == 61 && expected.size() >= 21 * disc::kSector + elf.size());
        assert(std::equal(elf.begin(), elf.end(), reinterpret_cast<const std::uint8_t *>(expected.data() + 21 * disc::kSector)));
    };
    const auto mount_fixture = [&] {
        return disc::open(ps2::os::utf8(raw.parent_path() / "baseline/disc.at1layout"));
    };
    const auto check_mounted_program = [&] {
        const auto image = disc::program_image();
        assert(image);
        check_program(*image);
        const auto program = disc::open_native_file(ps2::host::game_program);
        assert(program.read && program.size == image->size());
        std::vector<std::uint8_t> bytes(program.size);
        program.read(0, bytes.data(), bytes.size());
        assert(bytes == *image);
    };
    if (test == "boot") {
        assert(ps2::host::open_game_data(input.parent_path()));
        check_mounted_program();
        return 0;
    }
    if (test == "reject" || test == "reject-installed") {
        if (test == "reject-installed") {
            ps2::at1::data::Layout candidate;
            std::string why;
            assert(!candidate.open(input, why));
            assert(!candidate.component_count() && !candidate.find("MODULES/FIXTURE.IRX"));
        }
        assert(mount_fixture());
        assert(disc::find("MODULES/FIXTURE.IRX"));
        assert(!disc::open(ps2::os::utf8(input)));
        assert(!disc::is_open());
        assert(!disc::find("MODULES/FIXTURE.IRX"));
        return 0;
    }

    assert(disc::open(ps2::os::utf8(input)));

    assert(disc::find("cdrom0:\\modules/fixture.irx;1")->sector == 22);
    const auto logical = expected.size();

    if (test == "positioned") {
        // Four actual mounted consumers read disjoint windows of the same
        // held file in different orders through both source-sector and file APIs.
        // Distinct offsets must neither share the cursor nor clobber a result.
        const auto module = disc::find("MODULES/FIXTURE.IRX");
        assert(module && module->size >= 2048);
        const auto base = static_cast<std::size_t>(module->sector) * disc::kSector;
        ps2::at1::data::Layout positioned;
        std::string why;
        assert(positioned.open(input,why));
        const auto opened = positioned.open_component(module->component-1);
        assert(opened.read && opened.size == module->size);
        std::barrier start(6);
        std::array<std::jthread,6> readers;
        for (unsigned worker=0; worker<readers.size(); ++worker) {
            readers[worker] = std::jthread([&,worker] {
                std::array<char,256> bytes{};
                start.arrive_and_wait();
                for (unsigned n=0; n<192; ++n) {
                    const auto at = (n*257u+worker*331u) % (module->size-bytes.size()+1);
                    if (worker<4) {
                        opened.read(at, bytes.data(), bytes.size());
                        assert(std::equal(bytes.begin(), bytes.end(), expected.begin()+base+at));
                    } else {
                        std::array<char, disc::kSector> sector{};
                        const auto lba = 22 + (n % 2);
                        positioned.prepare_file_sectors(lba, 1)(sector.data());
                        assert(std::equal(sector.begin(), sector.end(), expected.begin()+lba*disc::kSector));
                    }
                }
            });
        }
        return 0; // jthread joins while the admitted mount and reference live
    }

    if (test == "program-snapshot") {
        // Both admitted snapshots survive a change on disk. A fresh mount must reject it.
        const auto active = disc::program_image();
        auto candidate = disc::prepare_installation(ps2::os::utf8(input.parent_path()));
        const auto snapshot = candidate.program();
        assert(snapshot && disc::program_image() == active);
        fs::resize_file(part, 0);
        check_mounted_program();
        assert(disc::publish_installation(std::move(candidate)));
        assert(!candidate.program() && disc::program_image() == snapshot);
        check_mounted_program();
        std::array<std::uint8_t, disc::kSector> sector{};
        disc::prepare_sector_read(21, 1).read(sector.data());
        assert(std::equal(sector.begin(), sector.end(), reinterpret_cast<const std::uint8_t *>(expected.data() + 21 * disc::kSector)));
        assert(!disc::open(ps2::os::utf8(input)));
        assert(!disc::program_image());
        check_program(*snapshot);
        return 0;
    }
    if (test == "truncate") {
        // Streaming files, unlike the program, still require the admitted backing file.
        fs::resize_file(part, 0);
        bool called = false;
        try {
            disc::read_sectors(22, 1, [&](auto, auto, auto) { called = true; });
            assert(false);
        } catch (const std::runtime_error &) { assert(!called); }
        std::vector<std::uint8_t> module;
        try {
            disc::read_file("MODULES/FIXTURE.IRX", 128u << 20, module);
            assert(false);
        } catch (const std::runtime_error &) { assert(module.empty()); }
        return 0;
    }
    if (test == "short") {
        const auto module = disc::find("MODULES/FIXTURE.IRX");
        assert(module);
        const auto opened = disc::open_native_file("MODULES/FIXTURE.IRX");
        constexpr std::uint64_t prefix = 77, request = 256;
        const auto content = reinterpret_cast<const std::uint8_t *>(expected.data() + module->sector * disc::kSector);
        // True partial ReadFile/pread, then EOF, in an already admitted file.
        fs::resize_file(part, prefix);
        try {
            disc::read_native_file(opened, 0, request, [](auto, auto, auto) { assert(false); });
            assert(false);
        } catch (const std::runtime_error &) {}
        {
            std::ofstream restore(part, std::ios::binary | std::ios::app);
            restore.write(reinterpret_cast<const char *>(content + prefix), module->size - prefix);
            assert(restore);
        }
        // Reuse the same backing handle and staging size after failure.
        unsigned calls = 0;
        disc::read_native_file(opened, 0, request, [&](auto at, const auto *data, auto size) {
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
        replacement << std::string(2501, '\xff');
#endif
    }

    std::vector<char> actual(2 * disc::kSector);
    disc::prepare_sector_read(22, 2).read(actual.data());
    assert(std::equal(actual.begin(), actual.end(), expected.begin() + 22 * disc::kSector));
    assert(!disc::prepare_sector_read(static_cast<std::uint32_t>(logical / disc::kSector), 1).read);
    for (auto sector : {0u, 24u, 25u}) {
        try {
            disc::read_sectors(sector, 1, [](auto, auto, auto) { assert(false); });
            assert(false);
        } catch (const std::runtime_error &) {}
    }
    std::vector<std::uint8_t> elf;
    assert(disc::read_file(ps2::host::game_program, 64u << 20, elf));
    check_program(elf);
    assert(disc::read_file("MODULES/FIXTURE.IRX", 3000, elf) && elf.size() == 2501);
    assert(std::equal(elf.begin(), elf.end(), reinterpret_cast<const std::uint8_t *>(expected.data() + 22 * disc::kSector)));

    constexpr auto from = 22 * disc::kSector;
    constexpr auto span = 2 * disc::kSector;
    std::size_t delivered = 0;
    disc::read_sectors(22, 2, [&](std::size_t at, const std::uint8_t *data, std::size_t size) {
        assert(at == delivered && size <= span - delivered);
        if (!at) {
            const auto module = disc::find("MODULES/FIXTURE.IRX");
            assert(module);
            disc::read_native_file(disc::open_native_file("MODULES/FIXTURE.IRX"), 0, 256, [&](auto inner_at, const auto *inner, auto inner_size) {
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
        disc::read_sectors(0, 1, [](auto, auto, auto) { assert(false); });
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
