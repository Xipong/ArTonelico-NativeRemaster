#include "disc_fixture.hpp"
// CPU-only: execute the production registered ioman read used by EZMIDI.
// HLE registration and byte-store/MMIO are controlled boundaries, not an IOP
// interpreter, sequencer, SPU2 or audio device. Disc/PAK/io/state are production.
#include "iop/io.hpp"
#include "iop/kernel.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include "ps2/state.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

namespace fixture {
struct Store {
    std::uint32_t address;
    std::uint8_t value;
    bool operator==(const Store &) const = default;
};
std::map<std::pair<std::string, std::uint32_t>, ps2::iop::HleFunction> hles;
std::vector<Store> routed;
std::uint64_t byte_stores{};
unsigned checks{}, transfers{};
void check(bool ok, const char *why) {
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
}
namespace ps2::iop {
alignas(64) std::uint8_t g_ram[kRamSize];
std::uint32_t g_watch_lo{}, g_watch_hi{};
std::uint32_t read32(std::uint32_t a) { return ram32(a); }
void write32(std::uint32_t a, std::uint32_t v) { set_ram32(a, v); }
void write8(std::uint32_t a, std::uint8_t v) {
    // Model hw.cpp's byte-store routing. Recording every dispatch also proves
    // the positive path actually removes the original per-byte HLE work.
    ++fixture::byte_stores;
    if (phys(a) < 0x00800000u) *ram_ptr(a) = v;
    else fixture::routed.push_back({a, v});
}
std::uint32_t register_hle(const std::string &library, std::uint32_t index, HleFunction body) {
    fixture::hles[{library, index}] = std::move(body);
    return static_cast<std::uint32_t>(fixture::hles.size());
}
namespace kernel {
bool g_trace_hle = false;
void register_hle_library(const std::string &, std::uint32_t) {}
void trace_hle(const char *, const char *, const Cpu &) {}
}
}
namespace {
namespace io = ps2::iop::io;
namespace iop = ps2::iop;
namespace disc = ps2::disc;
using fixture::check;
constexpr char member[] = "cdrom0:\\MODULES/FIXTURE.IRX;1";
std::vector<std::uint8_t> bytes(const char *path) {
    std::ifstream file(ps2::os::path(path), std::ios::binary);
    check(bool(file), "open fixture bytes");
    return {std::istreambuf_iterator<char>(file), {}};
}
iop::Cpu cpu(int fd, std::uint32_t dst, std::uint32_t size) {
    iop::Cpu c;
    std::memset(&c, 0x5c, sizeof c);
    c.r[4] = static_cast<std::uint32_t>(fd); c.r[5] = dst; c.r[6] = size;
    return c;
}
void invoke(iop::Cpu &c) { fixture::hles.at({"ioman", 6})(c); }
void return_only(const iop::Cpu &before, const iop::Cpu &after, int result) {
    auto want = before; want.r[2] = static_cast<std::uint32_t>(result);
    check(std::memcmp(&want, &after, sizeof want) == 0, "exact CPU result, all other state unchanged");
}
void clear() {
    std::memset(iop::g_ram, 0xa5, iop::kRamSize);
    fixture::routed.clear(); fixture::byte_stores = 0;
}
void transfer(int fd, std::uint32_t dst, std::uint32_t size,
              const std::vector<std::uint8_t> &data, std::size_t position = 0, bool watch = false) {
    check(io::seek(fd, static_cast<std::int64_t>(position), 0) == static_cast<std::int64_t>(position), "seek input");
    const auto n = std::min({std::size_t(size), std::size_t(iop::kRamSize), data.size() - position});
    clear(); iop::g_watch_hi = watch ? 1 : 0;
    std::vector<std::uint8_t> expected(iop::kRamSize, 0xa5);
    std::vector<fixture::Store> routed;
    for (std::size_t i = 0; i < n; ++i) {
        const auto a = dst + static_cast<std::uint32_t>(i);
        if (iop::phys(a) < 0x00800000u) expected[iop::phys(a) & (iop::kRamSize - 1)] = data[position + i];
        else routed.push_back({a, data[position + i]});
    }
    auto c = cpu(fd, dst, size), before = c;
    invoke(c);
    return_only(before, c, static_cast<int>(n));
    check(std::equal(expected.begin(), expected.end(), iop::g_ram), "entire RAM including untouched bytes matches original stores");
    check(fixture::routed == routed, "scratchpad/MMIO dispatch order, addresses and bytes preserved");
    const auto p = iop::phys(dst);
    const bool bulk = !watch && p < 0x00800000u && n <= 0x00800000u - p;
    check(fixture::byte_stores == (bulk ? 0 : n), "RAM fast path removes byte dispatch; watch/MMIO keep original path");
    check(io::seek(fd, 0, 1) == static_cast<std::int64_t>(position + n), "fd advances by exactly returned bytes");
    ++fixture::transfers;
    iop::g_watch_hi = 0;
}
void ordinary(const char *image, const std::vector<std::uint8_t> &data) {
    check(disc::open(image), "open installed component reader");
    iop::kernel::install_io();
    const int fd = io::open(member, 1);
    check(fd == 3 && data.size() > iop::kRamSize, "file crosses the existing 2 MiB admission cap");
    for (auto dst : {0x40001u, iop::kRamSize - 17u, 0x803ffff1u, 0xa0400021u})
        for (auto size : {0u, 1u, 17u, 2048u, 65536u, 0xffffffffu}) transfer(fd, dst, size, data);
    for (auto dst : {0x007ffff1u, 0x1f800000u, 0x1f801c00u, 0xfffffff0u})
        transfer(fd, dst, 37, data);
    transfer(fd, 0x40001, 37, data, 0, true);
    transfer(fd, iop::kRamSize - 17, 37, data, 0, true);
    transfer(fd, 0x40001, 4096, data, data.size() - 13);
    transfer(fd, iop::kRamSize - 17, 4096, data, data.size());

    // Existing state bytes/layout and file position survive publication changes.
    check(io::seek(fd, 123, 0) == 123, "state position");
    ps2::state::Writer saved; io::state(saved);
    ps2::state::Reader fields(saved.out.data(), saved.out.size());
    fields.tag("files");
    check(fields.count(0) == 1, "single serialized file descriptor");
    int handle{};
    std::string name;
    std::uint32_t length{};
    std::uint64_t position{};
    fields.pod(handle); fields.str(name); fields.pod(length); fields.pod(position);
    check(handle == fd && name == member && length == data.size() && position == 123,
          "checkpoint retains the installed filename, extent and seek position");
    transfer(fd, 0x40001, 53, data);
    ps2::state::Reader restore(saved.out.data(), saved.out.size()); io::state(restore);
    ps2::state::Writer restored; io::state(restored);
    check(restored.out == saved.out && io::seek(fd, 0, 1) == 123, "state restores exact bytes and read position");
    transfer(fd, iop::kRamSize - 17, 53, data, 123);

    for (auto request : {cpu(-9, 0x40001, 37), cpu(fd, 0x40001, 0)}) {
        clear(); const auto before = request;
        invoke(request);
        return_only(before, request, before.r[4] == static_cast<std::uint32_t>(fd) ? 0 : -9);
        check(!fixture::byte_stores && fixture::routed.empty(), "invalid/zero requests do not publish");
        check(std::all_of(iop::g_ram, iop::g_ram + iop::kRamSize, [](auto v) { return v == 0xa5; }), "invalid/zero RAM untouched");
    }
    check(io::close(fd) == 0, "close file");
    std::cout << "{\"case\":\"audio-file-" << "native"
              << "\",\"checks\":" << fixture::checks << ",\"transfers\":" << fixture::transfers
              << ",\"state_bytes\":" << saved.out.size() << "}\n";
}
void failure(const char *image, const std::vector<std::uint8_t> &data) {
    check(disc::open(image), "open installed component fixture");
    iop::kernel::install_io(); const int fd = io::open(member, 1);
    check(fd == 3, "open failing file");
    const auto ent = *disc::find(member);
    const auto at = 4u * 65536 - std::uint64_t(ent.sector) * disc::kSector - 16;
    disc_fixture::truncate_payload(ps2::os::path(image), 0);
    check(io::seek(fd, static_cast<std::int64_t>(at), 0) == static_cast<std::int64_t>(at), "seek failing read");
    for (unsigned retry = 0; retry < 3; ++retry) {
        clear(); auto c = cpu(fd, iop::kRamSize - 17, 64), before = c;
        bool threw = false;
        try { invoke(c); } catch (const std::runtime_error &) { threw = true; }
        check(threw, "native short read propagates");
        check(std::memcmp(&before, &c, sizeof c) == 0, "exception publishes no CPU result");
        check(fixture::byte_stores == 0 && fixture::routed.empty(), "failed staging is not published");
        check(std::all_of(iop::g_ram, iop::g_ram + iop::kRamSize, [](auto v) { return v == 0xa5; }), "all guest RAM unchanged on failed installed-file read");
        check(io::seek(fd, 0, 1) == static_cast<std::int64_t>(at), "failed read retains fd position");
    }
    transfer(fd, 0x40001, 17, data);
    check(io::close(fd) == 0, "failing fd remains usable");
    std::cout << "{\"case\":\"audio-file-" << "truncated"
              << "\",\"checks\":" << fixture::checks << "}\n";
}
}
int main(int argc, char **argv) {
    try {
        check(argc == 4, "mode image expected");
        const std::string mode = argv[1]; const auto data = bytes(argv[3]);
        if (mode == "audio-file-native") ordinary(argv[2], data);
        else if (mode == "audio-file-truncated") failure(argv[2], data);
        else check(false, "unknown mode");
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
