// Real io.cpp + disc.cpp + AT1PAK01 reader. No EE/IOP execution or devices.
#include "iop/io.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include "ps2/state.hpp"
#include "load_stats.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <new>
#include <random>
#include <stdexcept>
#include <vector>

// io::open consults this kernel diagnostic flag. All executed file, disc,
// serialization and container operations below are the production functions.
namespace ps2::iop::kernel { bool g_trace_hle = false; }
namespace ps2::iop::kernel { std::vector<std::uint8_t> read_disc_file(const std::string &path); }

namespace {
bool count_allocations = false;
std::uint64_t allocation_count = 0;
unsigned checks = 0;
void check(bool ok, const char *why) {
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
std::vector<std::uint8_t> bytes(const char *path) {
    std::ifstream input(ps2::os::path(path), std::ios::binary);
    check(bool(input), "open fixture");
    return {std::istreambuf_iterator<char>(input), {}};
}
template<class F> void throws(F action, const char *why) {
    bool caught = false;
    try { action(); } catch (const std::runtime_error &) { caught = true; }
    check(caught, why);
}
namespace io = ps2::iop::io;
namespace disc = ps2::disc;
constexpr char member[] = "cdrom0:\\DATA.BIN;1";

void open(const char *image, bool native) {
    io::reset();
    check(disc::open(image), "open production disc");
    check(disc::is_native_data() == native, "select native/legacy path");
}

void roundtrip(const char *image, const std::vector<std::uint8_t> &expected, bool native) {
    open(image, native);
    const int fd = io::open(member, 1);
    check(fd == 3, "allocate first fd");
    const auto entry = disc::find(member);
    check(entry && entry->size == expected.size(), "file index size");
    std::uint32_t mode = 0, size = 0;
    check(io::stat(member, mode, size) && size == expected.size() && mode == 0x0017, "file stat");
    check(io::open("cdrom0:\\MISSING", 1) == -2, "missing file");
    const int empty = io::open("cdrom0:\\EMPTY.BIN;1", 1);
    check(empty >= 3 && io::read(empty, nullptr, 0) == 0 && io::read(empty, nullptr, 1) == 0, "empty file");
    check(io::close(empty) == 0, "close empty file");
    check(io::read(-1, nullptr, 0) == -9, "bad fd before empty read");

    std::vector<std::uint8_t> out(131075);
    auto compare = [&](std::uint64_t offset, std::uint32_t request) {
        const auto at = std::min<std::uint64_t>(offset, expected.size());
        check(io::seek(fd, static_cast<std::int64_t>(offset), 0) == static_cast<std::int64_t>(at), "seek clamp");
        std::fill(out.begin(), out.end(), 0xa5);
        const auto want = static_cast<std::size_t>(std::min<std::uint64_t>(request, expected.size() - at));
        check(io::read(fd, out.data() + 1, request) == static_cast<int>(want), "read length");
        check(std::equal(expected.begin() + at, expected.begin() + at + want, out.begin() + 1), "file bytes");
        check(out.front() == 0xa5 && std::all_of(out.begin() + want + 1, out.end(), [](auto v) { return v == 0xa5; }), "destination guards");
        check(io::seek(fd, 0, 1) == static_cast<std::int64_t>(at + want), "position advances exactly");
    };
    for (const auto offset : {0ull, 1ull, 2047ull, 2048ull, 65535ull, 65536ull, 131071ull})
        for (const std::uint32_t request : {0u, 1u, 3u, 2049u, 65537u, 131073u}) compare(offset, request);
    std::mt19937_64 random(0x41543146494c45ull);
    for (int i = 0; i < 2048; ++i) compare(random() % (expected.size() + 50), static_cast<std::uint32_t>(random() % 131074));
    compare(expected.size() - 1, 65537);
    compare(expected.size(), 1);
    compare(expected.size() + 50, 1);

    check(io::seek(fd, 7, 0) == 7, "unaligned empty read position");
    const auto reads = ps2::cost::g_count[ps2::cost::kDisc];
    check(io::read(fd, nullptr, 0) == 0 && io::seek(fd, 0, 1) == 7, "empty read is no-op");
    check(ps2::cost::g_count[ps2::cost::kDisc] == reads, "empty read does no I/O");

    // Assert the existing byte-level fd ABI, not just writer/reader symmetry.
    ps2::state::Writer saved;
    io::state(saved);
    ps2::state::Writer old_layout;
    old_layout.tag("iopio");
    std::uint32_t count = 1, sector = entry->sector, length = entry->size;
    std::uint64_t position = 7;
    int key = fd;
    std::vector<std::uint8_t> memory;
    bool in_memory = false;
    old_layout.pod(count); old_layout.pod(key); old_layout.pod(sector); old_layout.pod(length);
    old_layout.pod(position); old_layout.vec(memory); old_layout.pod(in_memory);
    check(saved.out == old_layout.out, "serialized fd ABI unchanged");
    check(io::close(fd) == 0 && io::read(fd, out.data(), 1) == -9, "closed fd");
    ps2::state::Reader restored(saved.out.data(), saved.out.size());
    io::state(restored);
    check(io::seek(fd, 0, 1) == 7, "restored fd position");
    check(io::read(fd, out.data(), 17) == 17 && std::equal(expected.begin() + 7, expected.begin() + 24, out.begin()), "restored fd bytes");

    // Warm the same nonzero block and then isolate the production read calls.
    // Legacy RAW reads retain their sector buffer; native file reads need none.
    check(io::seek(fd, 7, 0) == 7 && io::read(fd, out.data(), 17) == 17, "warm read");
    constexpr unsigned iterations = 4096;
    allocation_count = 0;
    const auto before = ps2::cost::g_disc_bytes;
    for (unsigned i = 0; i < iterations; ++i) {
        io::seek(fd, 7, 0);
        count_allocations = true;
        const int got = io::read(fd, out.data(), 17);
        count_allocations = false;
        check(got == 17, "measured read");
    }
    const auto allocations = allocation_count;
    const auto requested = ps2::cost::g_disc_bytes - before;
    check(allocations == (native ? 0 : iterations), "native removes one allocation per file read");
    check(ps2::cost::g_on && requested == std::uint64_t(iterations) * (native ? 17 : disc::kSector), "logical I/O accounting");
    check(io::close(fd) == 0, "close measured fd");
    std::cout << "{\"case\":\"" << (native ? "native" : "legacy") << "\",\"checks\":" << checks
              << ",\"measured_reads\":" << iterations << ",\"temporary_allocations\":" << allocations
              << ",\"requested_bytes\":" << requested << ",\"state_bytes\":" << saved.out.size() << "}\n";
}

void whole_files(const char *image, const std::vector<std::uint8_t> &expected, bool native) {
    open(image, native);
    std::vector<std::uint8_t> out{0xa5};
    const auto before = ps2::cost::g_disc_bytes;
    check(disc::read_file(member, expected.size(), out) && out == expected, "whole-file bytes");
    const auto requested = ps2::cost::g_disc_bytes - before;
    const auto legacy_bytes = (expected.size() + disc::kSector - 1) / disc::kSector * disc::kSector;
    check(requested == (native ? expected.size() : legacy_bytes), "whole-file native/legacy I/O accounting");
    const auto module = ps2::iop::kernel::read_disc_file(member);
    check(module == expected, "actual IOP module reader consumes same bytes");
    const auto reads = ps2::cost::g_count[ps2::cost::kDisc];
    for (const char *path : {"cdrom0:\\MISSING", "cdrom0:\\DIRECTORY", "cdrom0:\\HUGE.BIN;1"}) {
        out.assign(3, 0xa5);
        check(!disc::read_file(path, 64u << 20, out) && out.empty(), "reject invalid whole-file entry");
        check(ps2::iop::kernel::read_disc_file(path).empty(), "module reader rejects invalid entry");
    }
    out.assign(3, 0xa5);
    check(!disc::read_file(member, expected.size() - 1, out) && out.empty(), "caller bound before allocation");
    out.assign(3, 0xa5);
    check(disc::read_file("cdrom0:\\EMPTY.BIN;1", 0, out) && out.empty(), "empty file succeeds");
    check(ps2::cost::g_count[ps2::cost::kDisc] == reads, "invalid and empty whole files do no I/O");
    out.assign(3, 0xa5);
    if (native) {
        throws([&] { disc::read_file("cdrom0:\\OUTSIDE.BIN;1", 17, out); }, "native extent overflow rejected");
        check(out.empty() && ps2::cost::g_count[ps2::cost::kDisc] == reads, "bad native extent never read/published");
    } else {
        check(!disc::read_file("cdrom0:\\OUTSIDE.BIN;1", 17, out), "legacy outside read returns false");
        check(out.size() == 17 && std::all_of(out.begin(), out.end(), [](auto v) { return v == 0; }),
              "legacy unsuccessful read keeps zero-filled buffer");
    }
    std::cout << "{\"case\":\"whole-" << (native ? "native" : "legacy") << "\",\"checks\":" << checks
              << ",\"requested_bytes\":" << requested << ",\"file_bytes\":" << expected.size() << "}\n";
}

void failures(const char *image, const std::vector<std::uint8_t> &expected, bool truncate) {
    open(image, true);
    const int fd = io::open(member, 1);
    check(fd >= 3, "open failure case fd");
    const auto entry = *disc::find(member);
    // Corruption is in block four. Starting 16 bytes earlier exercises a good
    // block followed by a failed one, and proves no guest publication occurs.
    const auto at = truncate ? expected.size() - 1 : (4u * 65536 - std::uint64_t(entry.sector) * disc::kSector - 16);
    if (truncate) std::filesystem::resize_file(ps2::os::path(image), std::filesystem::file_size(ps2::os::path(image)) - 1);
    check(io::seek(fd, static_cast<std::int64_t>(at), 0) == static_cast<std::int64_t>(at), "seek failure");
    std::array<std::uint8_t, 64> staging{}, guest{};
    guest.fill(0xa5);
    for (int retry = 0; retry < 2; ++retry) {
        throws([&] {
            const auto n = io::read(fd, staging.data(), truncate ? 1 : staging.size());
            std::memcpy(guest.data(), staging.data(), static_cast<std::size_t>(n));
        }, "native corruption/short read must throw before publication");
        check(std::all_of(guest.begin(), guest.end(), [](auto v) { return v == 0xa5; }), "guest destination stays unchanged on error");
        check(io::seek(fd, 0, 1) == static_cast<std::int64_t>(at), "failed read preserves fd position");
    }
    std::vector<std::uint8_t> file{0xa5};
    throws([&] { disc::read_file(member, expected.size(), file); }, "whole native file propagates corruption");
    check(file.empty(), "failed whole-file read publishes no partial bytes");
    throws([&] { ps2::iop::kernel::read_disc_file(member); }, "module read propagates corruption");
    check(io::seek(fd, 0, 0) == 0, "seek after refused request");
    check(io::read(fd, staging.data(), 17) == 17 && std::equal(expected.begin(), expected.begin() + 17, staging.begin()), "unrelated valid block remains readable");
    std::cout << "{\"case\":\"" << (truncate ? "truncated" : "crc") << "\",\"checks\":" << checks << "}\n";
}

void exact_api(const char *image) {
    auto data = bytes(image);
    bool short_read = false;
    bool zero_read = false;
    unsigned calls = 0;
    check(disc::open("bounded memory fixture", data.size(), [&](std::uint64_t at, void *out, std::size_t n) {
        ++calls;
        if (at > data.size()) return std::size_t{0};
        n = std::min(n, data.size() - static_cast<std::size_t>(at));
        if (short_read) n = std::min(n, std::size_t{4});
        if (zero_read) n = 0;
        std::memcpy(out, data.data() + at, n);
        return n;
    }), "open callback-backed disc");
    std::array<std::uint8_t, 32> out{};
    disc::read_exact_bytes(65535, out.data(), out.size());
    check(std::equal(out.begin(), out.end(), data.begin() + 65535), "exact unaligned callback bytes");
    const auto before = calls;
    disc::read_exact_bytes(data.size(), nullptr, 0);
    throws([&] { disc::read_exact_bytes(data.size(), out.data(), 1); }, "EOF overrun");
    throws([&] { disc::read_exact_bytes(std::numeric_limits<std::uint64_t>::max(), out.data(), 2); }, "offset overflow");
    throws([&] { disc::read_exact_bytes(1, out.data(), std::numeric_limits<std::size_t>::max()); }, "size overflow");
    throws([&] { disc::read_exact_bytes(0, nullptr, 1); }, "null destination");
    check(calls == before, "invalid/empty reads never reach backing I/O");
    short_read = true;
    out.fill(0xa5);
    throws([&] { disc::read_exact_bytes(65535, out.data(), out.size()); }, "short callback is rejected");
    check(std::all_of(out.begin() + 4, out.end(), [](auto v) { return v == 0xa5; }), "exact API does not synthesize zeroes");
    io::reset();
    const int fd = io::open(member, 1);
    check(fd >= 3 && !disc::is_native_data(), "callback retains legacy sector route");
    out.fill(0xa5);
    check(io::read(fd, out.data(), 10) == 10, "legacy short read behavior retained");
    check(std::all_of(out.begin() + 4, out.begin() + 10, [](auto v) { return v == 0; }), "legacy sector zero padding retained");
    const auto entry = *disc::find(member);
    std::vector<std::uint8_t> file;
    check(disc::read_file(member, entry.size, file) && file.size() == entry.size, "legacy short whole-file read succeeds");
    check(std::equal(file.begin(), file.begin() + 4, data.begin() + std::uint64_t(entry.sector) * disc::kSector), "legacy whole-file partial prefix");
    check(std::all_of(file.begin() + 4, file.end(), [](auto v) { return v == 0; }), "legacy whole-file partial tail stays padded");
    check(ps2::iop::kernel::read_disc_file(member) == file, "module reader retains short-read buffer");
    zero_read = true;
    check(!disc::read_file(member, entry.size, file) && file.size() == entry.size, "legacy empty backing read reports false with buffer");
    check(std::all_of(file.begin(), file.end(), [](auto v) { return v == 0; }), "legacy wholly missing bytes stay zero-filled");
    check(ps2::iop::kernel::read_disc_file(member) == file, "module reader retains old false-result convention");
    check(!disc::open("invalid", 0, {}), "close disc with invalid open");
    throws([&] { disc::read_exact_bytes(0, out.data(), 1); }, "closed reader");
    std::cout << "{\"case\":\"exact\",\"checks\":" << checks << "}\n";
}
}

void *operator new(std::size_t n) {
    if (count_allocations) ++allocation_count;
    if (auto *p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }

int main(int argc, char **argv) {
    try {
        check(argc == 4, "case image expected required");
        const std::string mode = argv[1];
        const auto expected = bytes(argv[3]);
        if (mode == "native" || mode == "legacy") roundtrip(argv[2], expected, mode == "native");
        else if (mode == "whole-native" || mode == "whole-legacy") whole_files(argv[2], expected, mode == "whole-native");
        else if (mode == "crc" || mode == "truncated") failures(argv[2], expected, mode == "truncated");
        else if (mode == "exact") exact_api(argv[2]);
        else check(false, "unknown case");
        return 0;
    } catch (const std::exception &error) {
        count_allocations = false;
        std::cerr << error.what() << '\n';
        return 1;
    }
}
