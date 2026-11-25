#include "disc_fixture.hpp"
// Real io.cpp + disc.cpp + component reader. No EE/IOP execution or devices.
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
constexpr char member[] = "cdrom0:\\RPK.BIN;1";

void open(const char *image) {
    io::reset();
    check(disc::open(image), "open installed components");
    check(disc::is_native_data(), "installed source selected");
}

void roundtrip(const char *image, const std::vector<std::uint8_t> &expected) {
    open(image);
    const int fd = io::open(member, 1);
    check(fd == 3, "allocate first fd");
    const auto entry = disc::find(member);
    check(entry && entry->size == expected.size(), "file index size");
    std::uint32_t mode = 0, size = 0;
    check(io::stat(member, mode, size) && size == expected.size() && mode == 0x0017, "file stat");
    check(io::open("cdrom0:\\MISSING", 1) == -2, "missing file");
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
    // Installed file reads need no sector buffer or temporary allocation.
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
    check(allocations == 0, "native removes one allocation per file read");
    check(ps2::cost::g_on && requested == std::uint64_t(iterations) * 17, "logical I/O accounting");
    check(io::close(fd) == 0, "close measured fd");
    std::cout << "{\"case\":\"" << "native" << "\",\"checks\":" << checks
              << ",\"measured_reads\":" << iterations << ",\"temporary_allocations\":" << allocations
              << ",\"requested_bytes\":" << requested << ",\"state_bytes\":" << saved.out.size() << "}\n";
}

void whole_files(const char *image, const std::vector<std::uint8_t> &expected) {
    open(image);
    std::vector<std::uint8_t> out{0xa5};
    const auto before = ps2::cost::g_disc_bytes;
    check(disc::read_file(member, expected.size(), out) && out == expected, "whole-file bytes");
    const auto requested = ps2::cost::g_disc_bytes - before;
    check(requested == expected.size(), "whole-file exact I/O accounting");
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
    check(ps2::cost::g_count[ps2::cost::kDisc] == reads, "invalid whole files do no I/O");
    out.assign(3, 0xa5);
    check(!disc::read_file("cdrom0:\\OUTSIDE.BIN;1", 17, out) && out.empty(), "unindexed extent cannot be read");
    check(ps2::cost::g_count[ps2::cost::kDisc] == reads, "unindexed read has no backing I/O");
    std::cout << "{\"case\":\"whole-" << "native" << "\",\"checks\":" << checks
              << ",\"requested_bytes\":" << requested << ",\"file_bytes\":" << expected.size() << "}\n";
}

void failures(const char *image, const std::vector<std::uint8_t> &expected) {
    open(image);
    const int fd = io::open(member, 1);
    check(fd >= 3, "open failure case fd");
    const auto entry = *disc::find(member);
    // A read crossing the shortened file tail must fail before guest
    // publication when the held component is truncated after mount.
    const auto at = 4u * 65536 - std::uint64_t(entry.sector) * disc::kSector - 16;
    disc_fixture::truncate_payload(ps2::os::path(image), 0);
    check(io::seek(fd, static_cast<std::int64_t>(at), 0) == static_cast<std::int64_t>(at), "seek failure");
    std::array<std::uint8_t, 64> staging{}, guest{};
    guest.fill(0xa5);
    for (int retry = 0; retry < 2; ++retry) {
        throws([&] {
            const auto n = io::read(fd, staging.data(), staging.size());
            std::memcpy(guest.data(), staging.data(), static_cast<std::size_t>(n));
        }, "native short read must throw before publication");
        check(std::all_of(guest.begin(), guest.end(), [](auto v) { return v == 0xa5; }), "guest destination stays unchanged on error");
        check(io::seek(fd, 0, 1) == static_cast<std::int64_t>(at), "failed read preserves fd position");
    }
    std::vector<std::uint8_t> file{0xa5};
    throws([&] { disc::read_file(member, expected.size(), file); }, "whole native file propagates truncation");
    check(file.empty(), "failed whole-file read publishes no partial bytes");
    throws([&] { ps2::iop::kernel::read_disc_file(member); }, "module read propagates truncation");
    check(io::seek(fd, 0, 0) == 0, "seek after refused request");
    check(io::read(fd, staging.data(), 17) == 17 && std::equal(expected.begin(), expected.begin() + 17, staging.begin()), "unrelated valid block remains readable");
    std::cout << "{\"case\":\"" << "truncated" << "\",\"checks\":" << checks << "}\n";
}

void exact_api(const char *image) {
    const auto oracle = ps2::os::utf8(ps2::os::path(image).parent_path() / "source.iso");
    const auto data = bytes(oracle.c_str());
    check(disc::open(image), "open installed exact-read fixture");
    std::array<std::uint8_t, 32> out{};
    disc::read_exact_bytes(65535, out.data(), out.size());
    check(std::equal(out.begin(), out.end(), data.begin() + 65535), "exact unaligned installed bytes");
    const auto before = ps2::cost::g_count[ps2::cost::kDisc];
    disc::read_exact_bytes(data.size(), nullptr, 0);
    throws([&] { disc::read_exact_bytes(data.size(), out.data(), 1); }, "EOF overrun");
    throws([&] { disc::read_exact_bytes(std::numeric_limits<std::uint64_t>::max(), out.data(), 2); }, "offset overflow");
    throws([&] { disc::read_exact_bytes(1, out.data(), std::numeric_limits<std::size_t>::max()); }, "size overflow");
    throws([&] { disc::read_exact_bytes(0, nullptr, 1); }, "null destination");
    check(ps2::cost::g_count[ps2::cost::kDisc] == before, "invalid/empty reads never reach backing I/O");
    const auto file = *disc::find(member);
    std::filesystem::resize_file(ps2::os::path(image).parent_path() / "assets/RPK.BIN", 4);
    out.fill(0xa5);
    throws([&] { disc::read_exact_bytes(std::uint64_t(file.sector) * disc::kSector, out.data(), out.size()); },
           "truncated installed bytes are rejected");
    check(std::all_of(out.begin() + 4, out.end(), [](auto v) { return v == 0xa5; }), "exact API does not synthesize zeroes");
    std::vector<std::uint8_t> whole{0xa5};
    throws([&] { disc::read_file(member, file.size, whole); }, "whole-file read propagates truncation");
    check(whole.empty(), "whole-file failure publishes no padded buffer");
    disc::close();
    throws([&] { disc::read_exact_bytes(0, out.data(), 1); }, "closed reader");
    throws([&] { disc::read_native_file(file, 0, out.data(), 1); }, "retired descriptor has no fallback");
    check(!disc::open(oracle), "raw byte oracle is not a runtime source");
    check(!disc::is_open() && !disc::find(member), "refused source leaves mount empty");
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
[[gnu::noinline]] void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }

int main(int argc, char **argv) {
    try {
        check(argc == 4, "case image expected required");
        const std::string mode = argv[1];
        const auto expected = bytes(argv[3]);
        if (mode == "native") roundtrip(argv[2], expected);
        else if (mode == "whole-native") whole_files(argv[2], expected);
        else if (mode == "truncated") failures(argv[2], expected);
        else if (mode == "exact") exact_api(argv[2]);
        else check(false, "unknown case");
        return 0;
    } catch (const std::exception &error) {
        count_allocations = false;
        std::cerr << error.what() << '\n';
        return 1;
    }
}
