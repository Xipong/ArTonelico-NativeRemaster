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
constexpr char member[] = "cdrom0:\\DATA.BIN;1";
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
void ordinary(const char *image, const std::vector<std::uint8_t> &data, bool native) {
    check(disc::open(image) && disc::is_native_data() == native, "open actual native/legacy reader");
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
    ps2::state::Writer saved; saved.set_version(12); io::state(saved);
    check(saved.out.size() == 37, "unchanged single disc fd state representation");
    transfer(fd, 0x40001, 53, data);
    ps2::state::Reader restore(saved.out.data(), saved.out.size()); restore.set_version(12); io::state(restore);
    ps2::state::Writer restored; restored.set_version(12); io::state(restored);
    check(restored.out == saved.out && io::seek(fd, 0, 1) == 123, "state restores exact bytes and read position");
    transfer(fd, iop::kRamSize - 17, 53, data, 123);

    for (auto request : {cpu(-9, 0x40001, 37), cpu(fd, 0x40001, 0)}) {
        clear(); const auto before = request;
        invoke(request);
        return_only(before, request, before.r[4] == static_cast<std::uint32_t>(fd) ? 0 : -9);
        check(!fixture::byte_stores && fixture::routed.empty(), "invalid/zero requests do not publish");
        check(std::all_of(iop::g_ram, iop::g_ram + iop::kRamSize, [](auto v) { return v == 0xa5; }), "invalid/zero RAM untouched");
    }
    const int empty = io::open("cdrom0:\\EMPTY.BIN;1", 1);
    clear(); auto c = cpu(empty, 0x40001, 37), before = c; invoke(c);
    return_only(before, c, 0); check(!fixture::byte_stores, "empty file has no publication");
    check(io::close(empty) == 0 && io::close(fd) == 0, "close fds");
    std::cout << "{\"case\":\"audio-file-" << (native ? "native" : "legacy")
              << "\",\"checks\":" << fixture::checks << ",\"transfers\":" << fixture::transfers
              << ",\"state_bytes\":" << saved.out.size() << "}\n";
}
void legacy_short(const char *image, const std::vector<std::uint8_t> &data) {
    const auto raw = bytes(image);
    unsigned available = 0xffffffffu;
    check(disc::open("short legacy reader", raw.size(), [&](std::uint64_t at, void *out, std::size_t n) {
        if (at > raw.size()) return std::size_t{0};
        n = std::min({n, raw.size() - static_cast<std::size_t>(at), std::size_t(available)});
        if (n) std::memcpy(out, raw.data() + at, n);
        return n;
    }), "open callback-backed legacy disc");
    iop::kernel::install_io(); const int fd = io::open(member, 1);
    check(fd == 3 && !disc::is_native_data(), "legacy file fd");
    std::vector<std::uint8_t> wanted(37, 0);
    available = 4; std::copy_n(data.begin(), 4, wanted.begin());
    transfer(fd, iop::kRamSize - 17, 37, wanted);
    available = 0; std::fill(wanted.begin(), wanted.end(), 0);
    transfer(fd, 0x40001, 37, wanted);
    check(io::close(fd) == 0, "close legacy fd");
    std::cout << R"({"case":"audio-file-short","checks":)" << fixture::checks << "}\n";
}
void failure(const char *image, const std::vector<std::uint8_t> &data, bool truncate) {
    check(disc::open(image) && disc::is_native_data(), "open real native pack");
    iop::kernel::install_io(); const int fd = io::open(member, 1);
    check(fd == 3, "open failing file");
    const auto ent = *disc::find(member);
    const auto at = truncate ? data.size() - 1 : 4u * 65536 - std::uint64_t(ent.sector) * disc::kSector - 16;
    if (truncate) std::filesystem::resize_file(ps2::os::path(image), std::filesystem::file_size(ps2::os::path(image)) - 1);
    check(io::seek(fd, static_cast<std::int64_t>(at), 0) == static_cast<std::int64_t>(at), "seek failing read");
    for (unsigned retry = 0; retry < 3; ++retry) {
        clear(); auto c = cpu(fd, iop::kRamSize - 17, truncate ? 1 : 64), before = c;
        bool threw = false;
        try { invoke(c); } catch (const std::runtime_error &) { threw = true; }
        check(threw, "native CRC/short read propagates");
        check(std::memcmp(&before, &c, sizeof c) == 0, "exception publishes no CPU result");
        check(fixture::byte_stores == 0 && fixture::routed.empty(), "failed staging is not published");
        check(std::all_of(iop::g_ram, iop::g_ram + iop::kRamSize, [](auto v) { return v == 0xa5; }), "all guest RAM unchanged on failed multi-block read");
        check(io::seek(fd, 0, 1) == static_cast<std::int64_t>(at), "failed read retains fd position");
    }
    transfer(fd, 0x40001, 17, data);
    check(io::close(fd) == 0, "failing fd remains usable");
    std::cout << "{\"case\":\"audio-file-" << (truncate ? "truncated" : "crc")
              << "\",\"checks\":" << fixture::checks << "}\n";
}
}
int main(int argc, char **argv) {
    try {
        check(argc == 4, "mode image expected");
        const std::string mode = argv[1]; const auto data = bytes(argv[3]);
        if (mode == "audio-file-native" || mode == "audio-file-legacy") ordinary(argv[2], data, mode == "audio-file-native");
        else if (mode == "audio-file-short") legacy_short(argv[2], data);
        else if (mode == "audio-file-crc" || mode == "audio-file-truncated") failure(argv[2], data, mode == "audio-file-truncated");
        else check(false, "unknown mode");
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
