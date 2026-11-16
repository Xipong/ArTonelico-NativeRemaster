// Exercise the real registered sysclib handlers. Only external machine services
// are supplied here; the production installer/handlers/host algorithms are used.
#include "iop/libs.cpp"

#include <array>
#include <iostream>
#include <new>
#include <random>
#include <stdexcept>

namespace {
bool count_allocations = false;
std::size_t allocations = 0, reads = 0, writes = 0, watched_writes = 0;
unsigned checks = 0;
std::array<std::uint8_t, 4096> external{};
std::map<std::uint32_t, ps2::iop::HleFunction> handlers;
}
void *operator new(std::size_t size) {
    if (count_allocations) ++allocations;
    if (auto *p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void *operator new[](std::size_t n) { return ::operator new(n); }
void operator delete[](void *p) noexcept { ::operator delete(p); }
void operator delete[](void *p, std::size_t) noexcept { ::operator delete(p); }

namespace ps2::iop {
alignas(64) std::uint8_t g_ram[kRamSize];
Cpu g_cpu{};
std::uint32_t g_watch_lo = 0, g_watch_hi = 0;
std::uint8_t read8(std::uint32_t address) {
    ++reads;
    const auto p = phys(address);
    return p < 0x00800000u ? g_ram[p & (kRamSize - 1)] : external[p & 4095];
}
std::uint32_t read32(std::uint32_t address) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= std::uint32_t(read8(address + i)) << (i * 8);
    return value;
}
void write8(std::uint32_t address, std::uint8_t value) {
    ++writes;
    const auto p = phys(address);
    if (g_watch_hi && p >= g_watch_lo && p < g_watch_hi) ++watched_writes;
    if (p < 0x00800000u) g_ram[p & (kRamSize - 1)] = value;
    else external[p & 4095] = value;
}
void write32(std::uint32_t address, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) write8(address + i, static_cast<std::uint8_t>(value >> (i * 8)));
}
void watch_copy(const char *, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
std::uint32_t register_hle(const std::string &library, std::uint32_t index, HleFunction function) {
    if (library != "sysclib") throw std::runtime_error("unexpected library");
    handlers[index] = std::move(function);
    return index;
}
namespace kernel {
void register_hle_library(const std::string &, std::uint32_t) {}
void trace_hle(const char *, const char *, const Cpu &) {}
}
}

namespace {
namespace iop = ps2::iop;
constexpr auto mask = iop::kRamSize - 1;
void check(bool ok, const char *message) {
    ++checks;
    if (!ok) throw std::runtime_error(message);
}
std::uint8_t byte(std::uint32_t a, std::uint32_t i) { return iop::g_ram[(a + i) & mask]; }
std::uint32_t call(unsigned ordinal, std::uint32_t a, std::uint32_t b = 0, std::uint32_t n = 0,
                   bool native = true) {
    iop::Cpu cpu{};
    for (unsigned i = 0; i < 32; ++i) cpu.r[i] = 0xfedc0000u + i;
    cpu.r[4] = a; cpu.r[5] = b; cpu.r[6] = n;
    const auto before = cpu;
    allocations = 0; reads = 0; writes = 0; watched_writes = 0;
    auto &handler = handlers.at(ordinal);
    count_allocations = true;
    handler(cpu);
    count_allocations = false;
    if (native) {
        check(allocations == 0, "native handler allocates no temporary string");
        check(reads == 0, "native handler does not dispatch hardware reads");
        check(writes == 0, "native handler does not dispatch hardware writes");
    }
    const auto value = cpu.r[2]; cpu.r[2] = before.r[2];
    check(std::memcmp(&before, &cpu, sizeof cpu) == 0, "only ABI return register changes");
    return value;
}
std::uint32_t reference_find(std::uint32_t a, std::uint8_t value, std::uint32_t n) {
    for (std::uint32_t i = 0; i < n; ++i) if (byte(a, i) == value) return a + i;
    return 0;
}
int reference_compare(std::uint32_t a, std::uint32_t b, std::uint32_t n, bool string = false) {
    for (std::uint32_t i = 0; i < n; ++i) {
        const int first = byte(a, i), second = byte(b, i);
        if (first != second) return string ? (first < second ? -1 : 1) : first - second;
        if (string && !first) break;
    }
    return 0;
}
void put(std::uint32_t a, std::size_t size, std::uint8_t value) {
    for (std::size_t i = 0; i < size; ++i) iop::g_ram[(a + i) & mask] = value;
}

// Model the old handlers byte by byte from an immutable pre-call RAM image.
// In particular overlap reads never observe any byte already written by the
// operation, and strncpy alone dispatches non-RAM writes through the bus.
void copy_case(unsigned ordinal, std::uint32_t dst, std::uint32_t src,
               std::uint32_t count = 0, bool native = true) {
    const std::vector<std::uint8_t> before(iop::g_ram, iop::g_ram + iop::kRamSize);
    auto expected = before;
    auto expected_external = external;
    const auto length = [&](std::uint32_t address, std::size_t limit) {
        std::size_t n = 0;
        while (n < limit && before[(address + n) & mask]) ++n;
        return n;
    };
    const auto output = ordinal == 20 ? dst + static_cast<std::uint32_t>(length(dst, 4096)) : dst;
    const auto limit = ordinal == 30 ? std::min(count, iop::kRamSize) : 4096u;
    const auto source_size = length(src, limit);
    const auto size = ordinal == 30 ? limit : source_size + 1;
    for (std::size_t i = 0; i < size; ++i) {
        const auto value = i < source_size ? before[(src + i) & mask] : std::uint8_t{0};
        const auto address = output + static_cast<std::uint32_t>(i);
        if (ordinal == 30 && iop::phys(address) >= 0x00800000u)
            expected_external[iop::phys(address) & 4095] = value;
        else expected[address & mask] = value;
    }
    check(call(ordinal, dst, src, count, native) == dst, "copy handler preserves destination alias return");
    check(std::memcmp(iop::g_ram, expected.data(), expected.size()) == 0, "copy preserves snapshot bytes and untouched RAM");
    check(external == expected_external, "copy preserves non-RAM destination routing");
}

void string_copies(std::mt19937 &rng) {
    for (unsigned trial = 0; trial < 100; ++trial) {
        constexpr std::uint32_t src = 0x40000, dst = 0x60000;
        for (auto ordinal : {20u, 23u, 30u}) {
            put(src, 8193, 0xc5); put(src + rng() % 4500, 1, 0);
            put(dst, 8193, 0x81); put(dst + rng() % 97, 1, 0);
            copy_case(ordinal, dst | (trial % 2 ? 0xa0000000u : 0u),
                      src | (trial % 3 ? 0x80000000u : 0u), rng() % 8193);
        }
    }
    for (auto ordinal : {20u, 23u, 30u}) {
        for (auto distance : {0, 1, -1, 31, -31, 128, -128}) {
            constexpr std::uint32_t src = 0x40000;
            put(src - 256, 10240, 0x88); put(src + 93, 1, 0);
            copy_case(ordinal, 0x80000000u | (src + distance), 0xa0000000u | src, 137);
        }
        for (auto positions : {std::array<std::uint32_t, 2>{mask - 6, 0x60000},
                               std::array<std::uint32_t, 2>{0x60000, mask - 6},
                               std::array<std::uint32_t, 2>{mask - 3, mask - 8}}) {
            const auto src = positions[0], dst = positions[1];
            put(dst, 128, 0x33); put(dst + 17, 1, 0);
            put(src, 128, 0xe9); put(src + 65, 1, 0);
            copy_case(ordinal, 0xa0000000u | dst, 0x80000000u | src, 91, false);
        }
    }
    put(0x40000, 5000, 0xe1); put(0x60000, 9000, 0xf2);
    copy_case(23, 0x60000, 0x40000);  // cap appends a synthetic NUL at 4096
    put(0x60000, 9000, 0xf2);
    copy_case(20, 0x60000, 0x40000);  // both strings reach the old 4096 cap
    put(0x1000, 32, 0xc7); put(0x1020, 1, 0);
    copy_case(23, 0xbf802000u, 0xbf801000u);  // old RAM-only arbitrary aliases
    copy_case(20, 0xbf802000u, 0xbf801000u);
    copy_case(30, 0xbf802000u, 0xbf801000u, 73, false);
    check(writes == 73, "strncpy MMIO fallback preserves byte stores");
    copy_case(30, UINT32_MAX, UINT32_MAX, 0);
    put(0x40000, 300, 0x93); put(0x40000 + 37, 1, 0);
    iop::g_watch_lo = 0x60000; iop::g_watch_hi = 0x60000 + 100;
    copy_case(30, 0xa0060000u, 0x40000, 100, false);
    check(writes == 100 && watched_writes == 100, "strncpy retains watched byte stores and zero padding");
    iop::g_watch_lo = iop::g_watch_hi = 0;
    put(0, 37, 0xc2); put(37, 1, 0);
    copy_case(30, 0x80000000u, 0xa0000000u, UINT32_MAX);
    put(0x40000, 37, 0x92); put(0x40000 + 37, 1, 0);
    copy_case(30, mask - 7, 0x40000, iop::kRamSize + 37, false);
    check(writes == iop::kRamSize, "wrapped strncpy retains the 2 MiB write cap");
}
}

int main() {
    try {
        iop::kernel::install_sysclib();
        std::mt19937 rng(0x61c1b);
        for (auto &b : iop::g_ram) b = static_cast<std::uint8_t>(1 + rng() % 255);
        for (unsigned trial = 0; trial < 800; ++trial) {
            const auto a = (trial % 2 ? 0xa0000000u : 0u) | (trial % 5 ? rng() & mask : mask - rng() % 7);
            const auto b = (trial % 3 ? 0x80000000u : 0u) | (rng() & mask);
            const auto n = rng() % 5000, needle = rng();
            check(call(10, a, needle, n) == reference_find(a, static_cast<std::uint8_t>(needle), n), "memchr exact virtual pointer");
            check(call(11, a, b, n) == static_cast<std::uint32_t>(reference_compare(a, b, n)), "memcmp exact byte difference");
            check(call(22, a, b) == static_cast<std::uint32_t>(reference_compare(a, b, 4096, true)), "strcmp sign and truncation");
            check(call(29, a, b, n) == static_cast<std::uint32_t>(reference_compare(a, b, std::min<std::uint32_t>(n, 4096), true)), "strncmp bound");
        }
        constexpr std::uint32_t a = iop::kRamSize - 31, b = 0x20000;
        for (auto length : {0u, 1u, 30u, 31u, 32u, 127u, 4095u, 4096u, 65535u}) {
            put(a, 65536, 0xe9); put(b, 65536, 0xe9);
            put(a + length, 1, 0); put(b + length, 1, 0);
            check(call(27, 0xa0000000u | a) == length, "strlen terminator including mirrored boundary");
            check(call(22, a, b) == 0, "equal strings with high bytes and mirrored bounds");
            check(call(29, a, b, UINT32_MAX) == 0, "huge strncmp retains 4096-byte cutoff");
            if (length) {
                put(b + std::min(length - 1, 4095u), 1, 0xff);
                check(call(22, a, b) == std::uint32_t(-1), "late high-byte string mismatch");
            }
        }
        put(a, 65536, 0x80);
        check(call(27, a) == 65536, "unterminated strlen remains bounded");
        put(b, 65536, 0x80);
        check(call(11, a, b, 65536) == 0, "equal bytes span multiple native chunks");
        put(b + 65535, 1, 0);
        check(call(11, a, b, 65536) == 128, "memcmp magnitude is not normalized");
        check(call(27, 0xffffffe0u) == 65536, "string owner retains arbitrary masked RAM alias");
        check(call(10, UINT32_MAX, 0, 0, false) == 0 && reads == 0, "zero-length invalid memchr reads nothing");
        check(call(11, UINT32_MAX, UINT32_MAX, 0, false) == 0 && reads == 0, "zero-length invalid memcmp reads nothing");
        external.fill(0x55); external[9] = 0x77;
        check(call(10, 0xbf801003u, 0x77, 12, false) == 0xbf801009u && reads == 7, "MMIO memchr preserves read order and early stop");
        put(0x1000, 1, 0xff);
        check(call(11, 0x1000, 0xbf801003u, 4, false) == 0xaa && reads == 2, "mixed RAM/MMIO memcmp dispatches both reads");
        put(mask - 1, 2, 0x55);
        check(call(10, 0x007ffffeu, 0x33, 4, false) == 0 && reads == 4, "read crossing ordinary RAM window stays in compatibility route");
        string_copies(rng);
        std::cout << "{\"checks\":" << checks << ",\"allocations_per_native_call\":0,\"hardware_reads_per_native_call\":0,\"hardware_writes_per_native_call\":0}\n";
    } catch (const std::exception &error) {
        count_allocations = false;
        std::cerr << error.what() << '\n';
        return 1;
    }
}
