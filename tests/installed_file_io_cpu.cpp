// Production component mount, IOP reboot, and EE/IOP file-descriptor transport.
#include "game_data_boot.hpp"
#include "iop/sif.cpp"
#include "ps2/disc.hpp"
#include "ps2/state.hpp"

#include <array>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>

namespace ps2::iop::kernel { bool g_trace_hle = false; }
namespace fs = std::filesystem;
namespace disc = ps2::disc;
namespace io = ps2::iop::io;

std::vector<std::uint8_t> reference(const fs::path &part, std::size_t length, std::uint64_t offset = 0) {
    std::ifstream file(part, std::ios::binary);
    std::vector<std::uint8_t> bytes(length);
    file.seekg(static_cast<std::streamoff>(offset));
    assert(file.read(reinterpret_cast<char *>(bytes.data()), bytes.size()));
    return bytes;
}

template<class Fn> void rejects(Fn operation) {
    bool threw = false;
    try { operation(); } catch (const std::runtime_error &) { threw = true; }
    assert(threw);
}

int main(int argc, char **argv) {
    assert(argc == 3);
    const auto root = fs::path(argv[1]);
    const bool retail = std::string_view(argv[2]) == "retail";
    const auto layout = root / "disc.at1layout";
    std::string selected = layout.string(), program, why;
    assert(ps2::host::prepare_direct_disc((root / "boot.elf").string(), selected, program, why));
    assert(program == "cdrom0:\\SLPS_256.04;1" && why.empty());
    for (const auto invalid : {"host0:RPK.BIN", "cdrom0:/../RPK.BIN", "cdrom0:RPK.BIN;2",
                               "RPK.BIN;1/junk", "assets/RPK.BIN", "_disc/gap-0.bin", "boot.elf"})
        assert(!disc::find(invalid));

    ps2::sif::read_reboot_image("cdrom0:\\modules/IOPRP300.IMG;1");
    assert(ps2::sif::g_fileio_async);
    assert(std::string_view(ps2::sif::g_loadfile_version, 4) == (retail ? "3000" : "3123"));

    const auto stream = [&](const char *guest, const char *host) {
        const auto part = root / host;
        const auto file = disc::find(guest);
        const auto size = fs::file_size(part);
        assert(file && file->component && !file->directory && file->size == size);
        const int fd = io::open(guest, 1);
        std::uint32_t mode = 0, length = 0;
        assert(fd >= 3 && io::stat(guest, mode, length) && mode == 0x17 && length == size);
        const auto offset = size / 2 + 3;
        std::array<std::uint8_t, 64> out{};
        assert(io::seek(fd, offset, 0) == static_cast<std::int64_t>(offset));
        assert(io::read(fd, out.data(), out.size()) == static_cast<int>(out.size()));
        assert(std::ranges::equal(out, reference(part, out.size(), offset)));
        assert(io::seek(fd, std::numeric_limits<std::int64_t>::max(), 1) == static_cast<std::int64_t>(size));
        assert(io::read(fd, out.data(), out.size()) == 0);
        assert(io::seek(fd, -7, 2) == static_cast<std::int64_t>(size - 7));
        int published = 0;
        assert(io::read_native(fd, std::numeric_limits<std::uint32_t>::max(), [&](auto at, auto *data, auto n) {
            assert(at == 0 && n == 7 && std::ranges::equal(std::span(data, n), reference(part, n, size - 7)));
            ++published;
        }) == 7);
        assert(published == 1);
        assert(io::seek(fd, -7, 2) == static_cast<std::int64_t>(size - 7));
        ps2::state::Writer saved;
        io::state(saved);
        assert(io::close(fd) == 0);
        ps2::state::Reader reader(saved.out.data(), saved.out.size());
        io::state(reader);
        assert(io::read(fd, out.data(), out.size()) == 7);
        assert(std::ranges::equal(std::span(out).first(7), reference(part, 7, size - 7)));
        auto wrong = *file;
        ++wrong.size;
        rejects([&] { disc::restore_file(wrong); });
        rejects([&] { disc::read_native_file(*file, size - 1, out.data(), 2); });
        assert(io::close(fd) == 0);
    };
    if (!retail) stream("Cdrom0:\\rpk.bin;1", "assets/RPK.BIN");
    if (!retail) stream("cdrom0:/sound/stream/stream.afs", "audio/STREAM/STREAM.AFS");
    stream("cdrom0:\\vpack\\V0000.AFS;1", "audio/voice/V0000.AFS");

    const auto rpk = *disc::find("RPK.BIN");
    if (retail) {
        // CDVD sector requests must return the same member bytes as the native game owner.
        constexpr std::uint64_t map_atlas = 0x4d50a800;
        const auto expected = reference(root / "assets/rpk/fpack/map.fp", 7501, 21 * disc::kSector);
        std::vector<std::uint8_t> actual;
        disc::read_native_bytes(std::uint64_t{rpk.sector} * disc::kSector + map_atlas,
                                expected.size(), [&](auto, const auto *data, auto n) {
                                    actual.insert(actual.end(), data, data+n);
                                });
        assert(actual == expected);
        stream("cdrom0:/SLPS_256.04", "boot.elf");
        const auto directory = disc::find("SOUND/STREAM");
        assert(directory && directory->directory && directory->sector == 267 && directory->size == 156);
        // The production CDVD lookup and IOMAN getstat must need no ISO sectors.
        std::map<std::string, disc::Entry> projected;
        for (const std::string name : {"MODULES", "VPACK", "SOUND", "MOVIE", "SOUND/SSE", "SOUND/STREAM",
                 "MOVIE/EFF", "MOVIE/MBG", "MOVIE/CS", "MOVIE/CSL", "MOVIE/BLST", "MOVIE/ED", "MOVIE/EVENT", "MOVIE/OP"}) {
            const auto entry = disc::find(name);
            assert(entry && entry->directory && !entry->component);
            std::uint32_t mode = 0, size = 0;
            assert(io::stat("cdrom0:/" + name, mode, size) && mode == 0x27 && size == entry->size);
            assert(io::open("cdrom0:/" + name, 1) == -2);
            projected.emplace(name, *entry);
        }
        assert(!disc::find("MOVIE/../SOUND") && !disc::find("MOVIE/ABSENT"));
        std::cout << projected.size() << " directory geometries from bound installed roster\n";
    } else {
        // The synthetic index claims the retail logical digest and contains
        // SOUND/STREAM, but is not the bound layout. Never guess a directory
        // extent or fall back to scanning the gap file for a PVD.
        assert(!disc::find("SOUND/STREAM"));
        // Physical truncation after mount cannot zero-fill or publish a
        // partial archive read. The old descriptor and position stay put.
        const int fd = io::open("cdrom0:RPK.BIN", 1);
        fs::resize_file(root / "assets/RPK.BIN", 8);
        rejects([&] { io::read_native(fd, 64, [](auto, auto *, auto) { assert(false); }); });
        assert(io::seek(fd, 0, 1) == 0 && io::close(fd) == 0);
    }
    disc::close();
    rejects([&] { disc::read_native_file(rpk, 0, nullptr, 0); });
}
