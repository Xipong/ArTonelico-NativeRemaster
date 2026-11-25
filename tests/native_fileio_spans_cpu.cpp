#include "disc_fixture.hpp"
// Execute the exact registered FILEIO dispatcher in both packet layouts with
// production io/disc/Layout. Scheduler, EE memory and watch notifications are fixtures.
#include "iop/sif.cpp"
#include "ps2/os.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>

namespace fixture {
unsigned checks = 0, watched = 0;
bool measuring = false;
std::size_t largest = 0;
struct Watch { std::uint32_t at, size; const char *what; };
std::array<Watch, 8> watches{};
void check(bool value, const char *why) { ++checks; if (!value) throw std::runtime_error(why); }
}
void *operator new(std::size_t size) {
    if (fixture::measuring) fixture::largest = std::max(fixture::largest, size);
    if (auto *p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t size) { return ::operator new(size); }
[[gnu::noinline]] void operator delete(void *p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete(void *p, std::size_t) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void *p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void *p, std::size_t) noexcept { std::free(p); }
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize];
alignas(64) std::uint8_t g_spr[kScratchpadSize];
Options g_options;
std::uint64_t now() { return 10000; }
void watch_span(std::uint32_t at, std::uint32_t n, const char *what) {
    fixture::check(fixture::watched < fixture::watches.size(), "bounded notifications");
    fixture::watches[fixture::watched++] = {at, n, what};
}
namespace hw { void dmac_raise(unsigned) {} }
namespace iop {
void bad_span(const char *, std::uint32_t, std::uint64_t, const char *) {}
namespace kernel {
bool g_trace_hle = false;
std::uint64_t now() { return 10000; }
}
}
}
namespace {
using fixture::check;
namespace io = ps2::iop::io;
constexpr std::uint32_t args = 0x100, ret = 0x500, reply = 0x600;
std::uint32_t word(const std::vector<std::uint8_t> &b, std::size_t at) {
    std::uint32_t v; std::memcpy(&v, b.data() + at, 4); return v;
}
void set(std::vector<std::uint8_t> &b, std::size_t at, std::uint32_t v) { std::memcpy(b.data() + at, &v, 4); }
std::vector<std::uint8_t> read(const char *path) {
    std::ifstream f(ps2::os::path(path), std::ios::binary | std::ios::ate);
    check(bool(f), "open expected image"); std::vector<std::uint8_t> b(static_cast<std::size_t>(f.tellg()));
    f.seekg(0); f.read(reinterpret_cast<char *>(b.data()), b.size()); check(bool(f), "read expected image"); return b;
}
void run(const std::string &layout, const std::string &mode, const char *path, const char *original) {
    const bool asynchronous = layout == "async", failing = mode == "truncated";
    const auto source = read(original);
    check(ps2::disc::open(path), "mount installed file source");
    io::reset();
    const int opened = io::open(mode == "memory" ? "rom0:ROMVER" : "cdrom0:RPK.BIN", 1);
    check(opened == 3, "allocate real fd");
    const int fd = mode == "badfd" ? 63 : opened;
    const auto entry = ps2::disc::find("RPK.BIN"); check(entry.has_value(), "indexed expected file");
    const std::uint32_t destination = mode == "clipped" ? ps2::kRamSize - 17 : mode == "alias" ? args : 0x180000;
    const std::uint32_t requested = mode == "clipped" ? 0xffffffffu : mode == "empty" ? 0u : 160 * ps2::disc::kSector;
    const auto position = mode == "eof" ? entry->size - 13u : 0u;
    check(io::seek(opened, position, 0) == position, "set original file position");
    const std::vector<std::uint8_t> memory_file{'0','2','2','0','J','C','2','0','0','6','0','2','1','0','\n'};
    const auto available = mode == "memory" ? memory_file.size() : entry->size - position;
    const std::int32_t result = mode == "badfd" ? -9 : static_cast<std::int32_t>(
        std::min<std::size_t>({requested, ps2::kRamSize - destination, available}));
    std::fill_n(ps2::g_ram, ps2::kRamSize, 0xa5);
    const std::uint32_t old[] = {static_cast<std::uint32_t>(fd), destination, requested};
    const std::uint32_t modern[] = {reply, 0x12345678, 0x98765432, static_cast<std::uint32_t>(fd), destination, requested};
    std::memcpy(ps2::g_ram + args, asynchronous ? modern : old, asynchronous ? sizeof modern : sizeof old);
    ps2::sif::g_fileio_async = layout != "old";
    ps2::sif::g_fileio_result = reply;
    ps2::sif::g_ee_recv = 0; ps2::sif::g_processed = true;
    ps2::sif::g_outgoing.clear();
    std::vector<std::uint8_t> before(ps2::g_ram, ps2::g_ram + ps2::kRamSize), expected = before;
    if (asynchronous) set(expected, ret, 1);
    if (result > 0) {
        if (mode == "memory") std::copy_n(memory_file.begin(), result, expected.begin() + destination);
        else std::copy_n(source.begin() + entry->sector * ps2::disc::kSector + position, result, expected.begin() + destination);
    }
    if (asynchronous) {
        // The existing reply reads its three header fields after publication.
        // Preserve that packet-alias behavior while the destination itself is
        // captured before any span can overwrite the request.
        const std::uint32_t header[] = {word(expected, args), 2, word(expected, args + 4), word(expected, args + 8)};
        std::memcpy(expected.data() + reply, header, sizeof header);
        set(expected, reply + 16, static_cast<std::uint32_t>(result));
        for (unsigned i = 1; i < 4; ++i) set(expected, reply + 16 + 4 * i, 0);
    } else set(expected, ret, static_cast<std::uint32_t>(result));
    if (mode == "truncated") disc_fixture::truncate_payload(ps2::os::path(path), 0);
    const auto invoke = [&] { check(ps2::sif::fileio_call(2, args, asynchronous ? sizeof modern : sizeof old, ret, 4), "production dispatcher handled read"); };
    bool threw = false; fixture::measuring = true;
    try { invoke(); } catch (const std::runtime_error &) { threw = true; }
    fixture::measuring = false;
    if (failing) {
        check(threw, "native failure reaches dispatcher");
        if (asynchronous) set(before, ret, 1); // pre-read acknowledgment was already part of this protocol
        check(std::equal(before.begin(), before.end(), ps2::g_ram), "failure publishes no payload or completed reply");
        check(!fixture::watched && ps2::sif::g_outgoing.empty(), "failed transfer has no notifications or completion packet");
        check(io::seek(opened, 0, 1) == position, "failed read retains fd position");
        disc_fixture::repair_payload(ps2::os::path(path), source); invoke();
    } else check(!threw, "successful FILEIO read");
    check(std::equal(expected.begin(), expected.end(), ps2::g_ram), "exact payload, reply, alias and untouched memory bytes");
    check(io::seek(opened, 0, 1) == position + (result > 0 ? result : 0), "fd position advances exactly once");
    const unsigned data_events = result > 0 ? 1u : 0u;
    check(fixture::watched == data_events + (asynchronous ? 2u : 0u), "original notification count");
    if (data_events) check(fixture::watches[0].at == destination && fixture::watches[0].size == static_cast<std::uint32_t>(result) &&
                           std::string_view(fixture::watches[0].what) == "sif:file_read", "one correct data watch before reply");
    if (asynchronous) {
        check(ps2::sif::g_outgoing.size() == 1 && ps2::sif::g_outgoing.front().size() == 16, "one original completion packet");
        check(word(ps2::sif::g_outgoing.front(), 8) == 0x80000011u, "original completion command");
        check(fixture::watches[data_events].at == reply && fixture::watches[data_events + 1].at == reply + 16, "header then body watch order");
    } else check(ps2::sif::g_outgoing.empty(), "synchronous reply sends no async packet");
    if (mode == "native") check(fixture::largest == requested, "component transfer stages one exact request");
    check(io::close(opened) == 0, "close fd");
    std::cout << "{\"case\":\"" << layout << '-' << mode << "\",\"checks\":" << fixture::checks
              << ",\"largest_allocation\":" << fixture::largest << "}\n";
}
}
int main(int argc, char **argv) {
    try { check(argc == 5, "layout mode source expected arguments"); run(argv[1], argv[2], argv[3], argv[4]); }
    catch (const std::exception &e) { fixture::measuring = false; std::cerr << e.what() << '\n'; return 1; }
}
