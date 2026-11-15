// No game, renderer, card, window, EE or VU is launched by this executable.
#include "at1_game_data_pak.hpp"
#include "game_data_boot.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>

using ps2::at1::data::Pak;
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
std::vector<std::uint8_t> bytes(const std::filesystem::path &p) {
    std::ifstream f(p, std::ios::binary);
    require(bool(f), "fixture cannot open");
    return {std::istreambuf_iterator<char>(f), {}};
}
int main(int argc, char **argv) {
    try {
        require(argc >= 3, "mode and pack required");
        const std::string mode = argv[1];
        std::string why;
        if (mode == "disc" || mode == "bootstrap") {
            require(argc == 4, "pack boot required");
            std::string program;
            if (mode == "bootstrap") {
                std::string path = std::string(argv[2]) == "auto" ? "" : argv[2];
                program = argv[3];
                require(ps2::host::prepare_direct_disc(argv[3], path, program, why), why.c_str());
            } else {
                require(ps2::disc::open(argv[2]), "production disc::open failed");
            }
            require(ps2::disc::is_native_data(), "native reader not selected");
            std::vector<std::uint8_t> elf;
            std::string boot;
            require(ps2::disc::read_boot_elf(boot, elf, why), why.c_str());
            require(elf == bytes(ps2::os::path(argv[3])), "packed BOOT2 != external ELF");
            require(mode != "bootstrap" || boot == program, "host guest argv[0] lost BOOT2 identity");
            const auto entry = ps2::disc::find(boot);
            require(bool(entry), "BOOT2 entry missing");
            std::vector<std::uint8_t> sectors((elf.size() + 2047) / 2048 * 2048);
            require(ps2::disc::read(entry->sector, static_cast<std::uint32_t>(sectors.size() / 2048), sectors.data()), "production CDVD sector consumer failed");
            require(std::equal(elf.begin(), elf.end(), sectors.begin()), "CDVD sector bytes != ELF");
            require(ps2::disc::find("cdrom0:\\SYSTEM.CNF;1").has_value(), "normalized CNF lookup failed");
            std::cout << "{\"consumer\":\"" << mode << "\",\"sectors\":" << ps2::disc::sector_count()
                      << ",\"boot_bytes\":" << elf.size() << ",\"guest_boot_identity\":true,\"cdvd_exact\":true}\n";
            return 0;
        }
        Pak p;
        require(p.open(ps2::os::path(argv[2]), why), why.c_str());
        if (mode == "probe") {
            auto s = p.stats();
            std::cout << "{\"logical_bytes\":" << p.logical_bytes() << ",\"physical_bytes\":" << p.physical_bytes()
                      << ",\"startup_reads\":" << s.physical_reads << ",\"startup_bytes\":" << s.physical_bytes << "}\n";
        } else if (mode == "dump") {
            require(argc == 5, "offset size required");
            const auto n = std::stoull(argv[4]);
            require(n < (8 << 20), "dump bound");
            std::vector<char> data(n);
            p.read(std::stoull(argv[3]), data.data(), data.size());
            std::cout.write(data.data(), data.size());
        } else if (mode == "truncate") {
            // Test mutation applies only to the invocation-owned synthetic pack.
            std::filesystem::resize_file(ps2::os::path(argv[2]), p.physical_bytes() - 1);
            std::uint8_t byte = 0x7f;
            bool threw = false;
            try { p.read(p.logical_bytes() - 1, &byte, 1); } catch (const std::exception &) { threw = true; }
            require(threw && byte == 0x7f, "post-open truncation was not a hard error");
            std::cout << "{\"post_open_truncation_refused\":true}\n";
        } else if (mode == "cache") {
            std::uint8_t a[128];
            p.read(0, a, sizeof(a));
            auto before = p.stats();
            p.read(0, a, sizeof(a));
            auto after = p.stats();
            require(before.physical_bytes == after.physical_bytes && after.cache_hits > before.cache_hits, "cache did not suppress second physical read");
            std::cout << "{\"cache_hit\":true}\n";
        } else if (mode == "verify") {
            require(argc == 4, "source ISO required");
            std::ifstream iso(ps2::os::path(argv[3]), std::ios::binary);
            require(bool(iso), "read-only source open failed");
            std::vector<std::uint8_t> packed(2 << 20), original(packed.size());
            const auto start = std::chrono::steady_clock::now();
            auto compare = [&](std::uint64_t at, std::size_t n) {
                p.read(at, packed.data(), n);
                iso.clear(); iso.seekg(static_cast<std::streamoff>(at));
                require(bool(iso.read(reinterpret_cast<char *>(original.data()), n)), "short source read");
                require(std::equal(packed.begin(), packed.begin() + n, original.begin()), "original/native mismatch");
            };
            for (std::uint64_t at = 0; at < p.logical_bytes(); at += packed.size())
                compare(at, static_cast<std::size_t>(std::min<std::uint64_t>(packed.size(), p.logical_bytes() - at)));
            std::mt19937_64 rng(0x41543150414bull);
            for (int i = 0; i < 2048; ++i) {
                const auto n = static_cast<std::size_t>(1 + rng() % 131073);
                const auto length = static_cast<std::size_t>(std::min<std::uint64_t>(n, p.logical_bytes()));
                compare(rng() % (p.logical_bytes() - length + 1), length);
            }
            std::uint64_t seams = 0;
            const auto stride = std::max<std::uint64_t>(1, (p.logical_bytes() / Pak::block_bytes) / 1024);
            for (std::uint64_t at = Pak::block_bytes; at < p.logical_bytes(); at += stride * Pak::block_bytes) {
                compare(at - 1, 2); // bounded real cross-block reads, not aligned-only I/O
                ++seams;
            }
            require(p.read(p.logical_bytes(), nullptr, 0) == 0, "EOF empty read");
            bool threw = false;
            try { p.read(p.logical_bytes(), packed.data(), 1); } catch (const std::exception &) { threw = true; }
            require(threw, "EOF overrun was not refused");
            auto s = p.stats();
            std::cout << "{\"full_roundtrip_bytes\":" << p.logical_bytes() << ",\"random_reads\":2048,\"sampled_chunk_seams\":"
                      << seams << ",\"EOF_refused\":true,\"elapsed_seconds\":"
                      << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                      << ",\"physical_reads\":" << s.physical_reads << ",\"physical_read_bytes\":" << s.physical_bytes << "}\n";
        } else {
            require(false, "unknown mode");
        }
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
