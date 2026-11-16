// Actual private PAK checksum, with an independent bitwise IEEE oracle.
// Include the implementation only in this standalone console test; no new API.
#include "at1_game_data_pak.cpp"
#include <iostream>
#include <random>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
std::uint32_t reference(const std::uint8_t *p, std::size_t n) {
    std::uint32_t c = 0xffffffffu;
    while (n--) {
        c ^= *p++;
        for (unsigned bit = 0; bit < 8; ++bit)
            c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0);
    }
    return c ^ 0xffffffffu;
}
std::uint64_t cases = 0;
void compare(const std::uint8_t *p, std::size_t n) {
    require(ps2::at1::data::crc32(p, n) == reference(p, n), "CRC32/IEEE mismatch");
    ++cases;
}
}

int main() {
    try {
        // Concurrent FIRST use also covers initialization of all eight slices.
        const std::uint8_t vector[] = {'1','2','3','4','5','6','7','8','9'};
        std::array<std::thread, 8> threads;
        std::array<std::uint32_t, 8> results{};
        for (std::size_t i = 0; i < threads.size(); ++i)
            threads[i] = std::thread([&, i] { results[i] = ps2::at1::data::crc32(vector, sizeof vector); });
        for (auto &thread : threads) thread.join();
        for (auto result : results) require(result == 0xcbf43926u, "IEEE check vector/concurrent initialization");
        compare(nullptr, 0);
        std::vector<std::uint8_t> bytes(65536 + 16);
        std::mt19937 rng(0x415431);
        for (auto &byte : bytes) byte = static_cast<std::uint8_t>(rng());
        for (std::size_t alignment = 0; alignment < 16; ++alignment) {
            for (std::size_t n = 0; n <= 128; ++n) compare(bytes.data() + alignment, n);
            for (std::size_t n = 65529; n <= 65536; ++n) compare(bytes.data() + alignment, n);
        }
        // Single-bit changes at every byte of a short vector, including tails.
        for (std::size_t i = 0; i < 64; ++i)
            for (unsigned bit = 0; bit < 8; ++bit) {
                bytes[i] ^= std::uint8_t(1u << bit);
                compare(bytes.data(), 64);
                bytes[i] ^= std::uint8_t(1u << bit);
            }
        for (unsigned value : {0u, 255u}) {
            std::fill(bytes.begin(), bytes.end(), std::uint8_t(value));
            compare(bytes.data(), 65536);
        }

        // Put every 0..64-byte tail against an inaccessible page: no overread,
        // including the zero-size pointer at the protected boundary itself.
#ifdef _WIN32
        SYSTEM_INFO info{}; GetSystemInfo(&info);
        const auto page = std::size_t(info.dwPageSize);
        auto *memory = static_cast<std::uint8_t *>(VirtualAlloc(nullptr, 2 * page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        require(memory != nullptr, "VirtualAlloc");
        DWORD previous = 0;
        require(VirtualProtect(memory + page, page, PAGE_NOACCESS, &previous) != 0, "VirtualProtect");
#else
        const auto page = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
        auto *memory = static_cast<std::uint8_t *>(mmap(nullptr, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        require(memory != MAP_FAILED, "mmap");
        require(mprotect(memory + page, page, PROT_NONE) == 0, "mprotect");
#endif
        std::fill_n(memory, page, std::uint8_t(0xa5));
        for (std::size_t n = 0; n <= 64; ++n) compare(memory + page - n, n);
#ifdef _WIN32
        require(VirtualFree(memory, 0, MEM_RELEASE) != 0, "VirtualFree");
#else
        require(munmap(memory, 2 * page) == 0, "munmap");
#endif
        std::cout << "{\"ieee_cases\":" << cases << ",\"concurrent_first_use\":8,\"guard_page_tails\":65}\n";
        return 0;
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
