// Production component mount, IOP reboot, and EE/IOP file-descriptor transport.
#include "game_data_boot.hpp"
#include "at1_game_data_layout.hpp"
#include "iop/sif.cpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include "ps2/state.hpp"

#include <array>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <future>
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

std::vector<std::uint8_t> fixture_program(const fs::path &root, std::size_t length, std::uint64_t offset = 0) {
    // Tiny synthetic programs have an empty extent table after the 16-byte header.
    return reference(root / "system/memory.at1data", length, 16 + offset);
}

void remount_catalog(const fs::path &first, const fs::path &second) {
    ps2::at1::data::Layout catalog;
    std::string why;
    assert(catalog.open(first / "disc.at1layout", why) && ps2::host::open_game_data(first));
    const auto old_info = disc::find("cdrom0:\\slps_256.04;1");
    const auto direct_info = catalog.find("SLPS_256.04");
    assert(old_info && direct_info && old_info->sector == direct_info->sector &&
           old_info->size == direct_info->size && old_info->component == direct_info->component &&
           old_info->mount && !direct_info->mount);
    const auto held = disc::open_native_file("SLPS_256.04");
    const auto direct_held = catalog.open_component(direct_info->component - 1);
    const int fd = io::open("cdrom0:SLPS_256.04", 1);
    assert(fd >= 3 && io::seek(fd, 7, 0) == 7);
    ps2::state::Writer saved;
    io::state(saved);
    const auto old_bytes = fixture_program(first, 32, 7);
    const auto old_image = disc::program_image();
    assert(old_image && *old_image == fixture_program(first, old_info->size));
    assert(disc::find("MODULES/FIXTURE.IRX"));

    // Startup preparation may finish on another thread while the session's
    // current mount and its descriptors remain untouched.
    auto preparing=std::async(std::launch::async,[&] {
        auto candidate=disc::prepare_installation(ps2::os::utf8(second));
        const auto program=candidate.program();
        assert(program && *program == fixture_program(second, old_info->size));
        return candidate;
    });
    auto next=preparing.get();
    const auto next_image = next.program();
    assert(disc::program_image() == old_image && next_image != old_image);
    assert(next && disc::mount_revision()==old_info->mount && disc::find("MODULES/FIXTURE.IRX"));
    auto refused=disc::prepare_installation(ps2::os::utf8(second / "missing"));
    assert(!refused && disc::mount_revision()==old_info->mount && disc::find("MODULES/FIXTURE.IRX"));
    assert(catalog.open(second / "disc.at1layout", why) && disc::publish_installation(std::move(next)));
    assert(!next && !next.program() && !next.named_resource("Event/1.evd",1u<<20));
    assert(disc::program_image() == next_image);
    const auto current = disc::find("SLPS_256.04");
    const auto direct = catalog.find("cdrom0:\\SLPS_256.04;1");
    assert(current && direct && current->sector == direct->sector && current->size == direct->size &&
           current->component == direct->component && current->mount != old_info->mount &&
           current->sector != old_info->sector && current->component != old_info->component);
    assert(!disc::find("MODULES/FIXTURE.IRX") && !catalog.find("MODULES/FIXTURE.IRX"));
    assert(!disc::component_declared_sha256(*old_info));
    assert(disc::component_declared_sha256(*current) == catalog.component_declared_sha256(direct->component - 1));
    std::uint32_t mode{}, size{};
    const auto replacement = disc::find("MODULES/SECOND.IRX");
    assert(replacement && replacement->sector == 1 &&
           io::stat("cdrom0:MODULES/SECOND.IRX", mode, size) && mode == 0x17 && size == replacement->size);

    std::array<std::uint8_t, 32> bytes{};
    rejects([&] { io::read(fd, bytes.data(), bytes.size()); });
    assert(io::seek(fd, 0, 1) == 7);
    held.read(7, bytes.data(), bytes.size());
    assert(std::ranges::equal(bytes, old_bytes));
    direct_held.read(7, bytes.data(), bytes.size());
    assert(std::ranges::equal(bytes, old_bytes));
    const auto new_bytes = fixture_program(second, bytes.size(), 7);
    assert(new_bytes != old_bytes);
    const auto new_source = disc::open_native_file("SLPS_256.04");
    disc::read_native_file(new_source, 7, bytes.data(), bytes.size());
    assert(std::ranges::equal(bytes, new_bytes));

    // Restoring a saved descriptor resolves its stable guest name against the
    // current catalogue, even when its physical ordinal and sector changed.
    ps2::state::Reader restore(saved.out.data(), saved.out.size());
    io::state(restore);
    assert(io::read(fd, bytes.data(), bytes.size()) == static_cast<int>(bytes.size()));
    assert(std::ranges::equal(bytes, new_bytes) && io::close(fd) == 0);

    assert(!ps2::host::open_game_data(second / "missing"));
    assert(!disc::program_image() && *old_image == fixture_program(first, old_info->size));
    assert(!disc::is_open() && !disc::find("SLPS_256.04") && !disc::find("MODULES/SECOND.IRX"));
    rejects([&] { disc::read_native_file(new_source, 7, bytes.data(), bytes.size()); });
    new_source.read(7, bytes.data(), bytes.size());
    assert(std::ranges::equal(bytes, new_bytes));
    assert(!catalog.open(second / "missing.at1layout", why));
    assert(!catalog.component_count() && !catalog.find("SLPS_256.04"));
}

int file_io_main(int argc, char **argv) {
    assert(argc == 3 || argc == 4);
    const auto root = ps2::os::path(argv[1]);
    if (argc == 4) {
        assert(std::string_view(argv[2]) == "remount");
        remount_catalog(root, ps2::os::path(argv[3]));
        return 0;
    }
    const bool retail = std::string_view(argv[2]) == "retail";
    disc::AssetBytes boot;
    if (retail) {
        auto prepared=disc::prepare_installation(ps2::os::utf8(root));
        boot = prepared.program();
        assert(boot && boot->size() >= 8 && !disc::program_image());
        const auto event=prepared.named_resource("Event/1.evd",1u<<20);
        assert(!disc::is_open() && !disc::named_resource("Event/1.evd",1u<<20));
        assert(event && !event->empty() && *event==reference(root/"assets/rpk/Event/1.evd",event->size()));
        assert(disc::publish_installation(std::move(prepared)));
        assert(disc::program_image() == boot);
        const auto program = disc::open_native_file(ps2::host::game_program);
        assert(program.read && program.size == boot->size());
        std::vector<std::uint8_t> bytes(program.size);
        program.read(0, bytes.data(), bytes.size());
        assert(bytes == *boot);
        const auto live=disc::named_resource("Event/1.evd",1u<<20);
        assert(live && *event==*live);
    } else assert(ps2::host::open_game_data(root));
    for (const auto invalid : {"host0:MODULES/FIXTURE.IRX", "cdrom0:/../MODULES/FIXTURE.IRX", "cdrom0:MODULES/FIXTURE.IRX;2",
                               "MODULES/FIXTURE.IRX;1/junk", "system/MODULES/FIXTURE.IRX", "_disc/gap-0.bin", "boot.elf",
                               "system/memory.at1data", "database/items.at1db"})
        assert(!disc::find(invalid));

    const auto modules = ps2::sif::read_reboot_image("cdrom0:\\modules/IOPRP300.IMG;1");
    assert(modules && std::string_view(modules->loadfile.data(), 4) == (retail ? "3000" : "3123"));

    const auto stream = [&](const char *guest, std::uint64_t size, auto expected) {
        const auto file = disc::find(guest);
        assert(file && file->component && !file->directory && file->size == size);
        const int fd = io::open(guest, 1);
        std::uint32_t mode = 0, length = 0;
        assert(fd >= 3 && io::stat(guest, mode, length) && mode == 0x17 && length == size);
        const auto offset = size / 2 + 3;
        std::array<std::uint8_t, 64> out{};
        assert(io::seek(fd, offset, 0) == static_cast<std::int64_t>(offset));
        assert(io::read(fd, out.data(), out.size()) == static_cast<int>(out.size()));
        assert(std::ranges::equal(out, expected(out.size(), offset)));
        assert(io::seek(fd, std::numeric_limits<std::int64_t>::max(), 1) == static_cast<std::int64_t>(size));
        assert(io::read(fd, out.data(), out.size()) == 0);
        assert(io::seek(fd, -7, 2) == static_cast<std::int64_t>(size - 7));
        int published = 0;
        assert(io::read_to(fd, std::numeric_limits<std::uint32_t>::max(), [&](auto at, auto *data, auto n) {
            assert(at == 0 && n == 7 && std::ranges::equal(std::span(data, n), expected(n, size - 7)));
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
        assert(std::ranges::equal(std::span(out).first(7), expected(7, size - 7)));
        rejects([&] { disc::read_native_file(disc::open_native_file(guest), size - 1, out.data(), 2); });
        assert(io::close(fd) == 0);
    };
    const auto stream_file = [&](const char *guest, const char *host) {
        const auto part = root / host;
        stream(guest, fs::file_size(part), [&](auto n, auto offset) { return reference(part, n, offset); });
    };
    if (!retail) stream_file("Cdrom0:\\modules/fixture.irx;1", "system/MODULES/FIXTURE.IRX");
    if (!retail) stream_file("cdrom0:/sound/stream/fixture.afs", "audio/STREAM/FIXTURE.AFS");
    stream_file("cdrom0:\\vpack\\V0000.AFS;1", "audio/voice/V0000.AFS");

    const auto module = disc::open_native_file("SLPS_256.04");
    if (retail) {
        assert(!disc::find("RPK.BIN") && !disc::find("SOUND/STREAM/STREAM.AFS"));
        const auto member = disc::named_resource("fpack/map.fp", 64u << 20);
        assert(member);
        const auto expected = reference(root / "assets/rpk/fpack/map.fp", 7501, 21 * disc::kSector);
        const auto contents = std::span(*member).subspan(21 * disc::kSector, expected.size());
        assert(std::ranges::equal(contents, expected));
        stream("cdrom0:/SLPS_256.04", boot->size(), [&](auto n, auto offset) {
            return std::span(*boot).subspan(offset, n);
        });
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
        const int fd = io::open("cdrom0:MODULES/FIXTURE.IRX", 1);
        const auto path = root / "system/MODULES/FIXTURE.IRX";
        const auto intact = reference(path, fs::file_size(path));
        fs::resize_file(path, 8);
        rejects([&] { io::read_to(fd, 64, [](auto, auto *, auto) { assert(false); }); });
        assert(io::seek(fd, 0, 1) == 0 && io::close(fd) == 0);
        std::ofstream restore(path, std::ios::binary | std::ios::trunc);
        restore.write(reinterpret_cast<const char *>(intact.data()), intact.size());
        assert(restore);
    }
    const int held_fd = io::open("cdrom0:SLPS_256.04", 1);
    assert(held_fd >= 3);
    const auto first = retail ? std::vector<std::uint8_t>(boot->begin(), boot->begin() + 8) : fixture_program(root, 8);
    disc::close();
    rejects([&] { disc::read_native_file(module, 0, nullptr, 0); });
    rejects([&] { io::read_to(held_fd, 8, [](auto, auto *, auto) { assert(false); }); });
    assert(io::seek(held_fd, 0, 1) == 0);
    // Worker reads retain their exact file. Publication still needs the old
    // generation and cannot be revived by opening the same installation again.
    std::array<std::uint8_t, 8> kept{};
    module.read(0, kept.data(), kept.size());
    assert(std::ranges::equal(kept, first));
    assert(ps2::host::open_game_data(root));
    rejects([&] { io::read(held_fd, kept.data(), kept.size()); });
    assert(io::seek(held_fd, 0, 1) == 0 && io::close(held_fd) == 0);
    disc::close();
    return 0;
}
