// Real CDVDFSV search / read RPC and scheduled EE publication; test-only
// observers distinguish the logical view from file-relative positioned reads.
#include "at1_game_data_layout.hpp"
#include "iop/kernel.hpp"
#include "iop/sif.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <vector>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;
namespace disc = ps2::disc;
namespace k = ps2::iop::kernel;
constexpr unsigned args_at = 0x1000, ret_at = 0x2000;
constexpr unsigned read_rpc = 0x80000595, search_rpc = 0x80000597;
constexpr std::uint64_t clock_at = 10000;
struct Physical {
    dev_t device;
    ino_t inode;
    std::uint64_t offset, size;
    bool operator==(const Physical &) const = default;
};
using Range = std::pair<std::uint64_t, std::size_t>;
std::vector<Physical> physical;
std::vector<Range> logical;
std::vector<k::Job> jobs;
std::map<std::uint32_t, k::JobHandler> handlers;
std::map<std::uint32_t, ps2::sif::HleServer> servers;
std::vector<std::uint8_t> expected;
unsigned watches = 0, completions = 0, target = 0;
unsigned fail_at_read = 0;
std::uint64_t due_at = 0;
constexpr std::uint8_t untouched = 0xa5;

extern "C" ssize_t __real_pread(int, void *, size_t, off_t);
extern "C" ssize_t __wrap_pread(int fd, void *out, size_t size, off_t at) {
    struct stat st{};
    assert(::fstat(fd, &st) == 0 && (::fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY);
    physical.push_back({st.st_dev, st.st_ino, static_cast<std::uint64_t>(at), size});
    if (fail_at_read && physical.size() >= fail_at_read) return 0;  // injected EOF, never change media
    return __real_pread(fd, out, size, at);
}
extern "C" std::size_t __real__ZN3ps23at14data6Layout4readEmPvm(ps2::at1::data::Layout *, std::uint64_t, void *, std::size_t);
extern "C" std::size_t __wrap__ZN3ps23at14data6Layout4readEmPvm(ps2::at1::data::Layout *layout, std::uint64_t at, void *out, std::size_t n) {
    logical.emplace_back(at, n);
    return __real__ZN3ps23at14data6Layout4readEmPvm(layout, at, out, n);
}

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize];
std::uint64_t rtc_seconds() { return 0; }
void watch_span(std::uint32_t at, std::uint32_t n, const char *) {
    assert(at == target && n == expected.size());
    assert(std::equal(expected.begin(), expected.end(), g_ram + target));
    ++watches;
}
}
namespace ps2::iop {
alignas(64) std::uint8_t g_ram[kRamSize];
std::uint32_t g_watch_lo = 0, g_watch_hi = 0;
void write8(std::uint32_t, std::uint8_t) { assert(false); }
void bad_span(const char *, std::uint32_t, std::uint64_t, const char *) { assert(false); }
namespace kernel {
bool g_trace_hle = false;
std::uint64_t now() { return clock_at; }
std::uint64_t usec_to_cycles(std::uint64_t us) { return us; }
void schedule(std::uint64_t due, const Job &j) { due_at = due; jobs.push_back(j); }
// The bounded worker is exercised with the actual CDVD/FSV jobs in
// iop_read_publication_cpu; this fixture also verifies the synchronous fallback.
void stage_disc_read(const Job &) {}
std::unique_ptr<std::uint8_t[]> await_disc_read(const Job &) { return {}; }
void register_job(std::uint32_t type, JobHandler handler) { handlers.emplace(type, std::move(handler)); }
}
}
namespace ps2::sif {
void register_hle_server(std::uint32_t id, HleServer server) { servers.emplace(id, std::move(server)); }
void complete_call(std::uint32_t id) {
    assert(id == read_rpc && watches == 1);
    assert(std::equal(expected.begin(), expected.end(), ps2::g_ram + target));
    ++completions;
}
}

void packet(unsigned at, std::uint32_t word) { ps2::store(ps2::g_ram + at, word); }
void search(const std::string &name, std::uint32_t sector, std::uint32_t bytes) {
    constexpr unsigned path_offset = 0x24, packet_size = 0x128;
    assert(name.size() < packet_size - path_offset);
    std::memcpy(ps2::g_ram + args_at + path_offset, name.c_str(), name.size() + 1);
    packet(args_at, 0xdeadbeef); packet(args_at + 4, 0xdeadbeef);
    assert(servers.at(search_rpc)(0, args_at, packet_size, ret_at, 4));
    assert(ps2::load<std::uint32_t>(ps2::g_ram + ret_at) == (bytes ? 1u : 0u));
    assert(ps2::load<std::uint32_t>(ps2::g_ram + args_at) == (bytes ? sector : 0xdeadbeef));
    assert(ps2::load<std::uint32_t>(ps2::g_ram + args_at + 4) == (bytes ? bytes : 0xdeadbeef));
    assert(physical.empty() && logical.empty());
}

int main(int argc, char **argv) {
    assert(argc == 4);
    const fs::path root(argv[1]);
    assert(disc::open((root / "disc.at1layout").string()));
    assert(physical.size() == 1 && logical.empty());  // only the validated layout index
    physical.clear();
    k::install_cdvdfsv();
    std::ifstream plan(argv[2]), oracle(argv[3], std::ios::binary);
    assert(plan && oracle);
    unsigned n, cases = 0, movie_selections = 0;
    plan >> n;
    for (unsigned i = 0; i < n; ++i) {
        std::string name;
        std::uint32_t sector, bytes;
        assert(plan >> name >> sector >> bytes);
        search(name, sector, bytes);
    }
    // No guest path, empty request or giant intersecting range can open files.
    const auto never = [](auto, auto, auto) { assert(false); };
    assert(!disc::read_native_movie(0, 0, never));
    if (const auto opening = disc::find("MOVIE/AT_OP01.SFD"); opening && opening->sector == 1804251) {
        bool refused = false;
        try { disc::read_native_movie(opening->sector, UINT32_MAX, never); }
        catch (const std::runtime_error &) { refused = true; }
        assert(refused && physical.empty() && logical.empty());
    }
    std::uint32_t sector, count, destination;
    unsigned reads, logical_reads, failure;
    while (plan >> sector >> count >> destination >> reads >> logical_reads >> failure) {
        ++cases;
        std::vector<Physical> wanted;
        std::vector<Range> compat;
        for (unsigned i = 0; i < reads; ++i) {
            std::string path;
            std::uint64_t offset, length;
            assert(plan >> path >> offset >> length);
            struct stat st{};
            assert(::stat((root / path).c_str(), &st) == 0);
            wanted.push_back({st.st_dev, st.st_ino, offset, length});
        }
        for (unsigned i = 0; i < logical_reads; ++i) {
            std::uint64_t offset;
            std::size_t length;
            assert(plan >> offset >> length);
            compat.emplace_back(offset, length);
        }
        if (!logical_reads) ++movie_selections;
        target = destination & (ps2::kRamSize - 1);
        expected.resize(std::min<std::size_t>(count * disc::kSector, ps2::kRamSize - target));
        assert(!expected.empty() && oracle.read(reinterpret_cast<char *>(expected.data()), expected.size()));
        const auto after = std::min<std::size_t>(ps2::kRamSize, target + expected.size() + 16);
        std::fill(ps2::g_ram + target - 16, ps2::g_ram + after, untouched);
        const auto unchanged = [](auto a, auto b) {
            return std::all_of(ps2::g_ram + a, ps2::g_ram + b, [](auto byte) { return byte == untouched; });
        };
        completions = watches = 0;
        packet(args_at, sector); packet(args_at + 4, count); packet(args_at + 8, destination); packet(args_at + 12, 0x421);
        packet(ret_at, 0xdeadbeef);
        assert(!servers.at(read_rpc)(1, args_at, 16, ret_at, 4));
        assert(ps2::load<std::uint32_t>(ps2::g_ram + ret_at) == 0);
        assert(due_at == clock_at + 400 + count * 200 && jobs.size() == 1);
        const auto j = jobs.back(); jobs.clear();
        // A complete single-component movie uses the named file; mixed
        // spans cannot borrow the installed byte view from the bounded worker.
        // An unbound layout can stage the ordinary logical path only.
        if (auto source=disc::prepare_native_ee_read(sector,count); source.read) {
            assert(!logical_reads || (logical_reads==1 && compat[0]==Range(std::uint64_t(sector)*disc::kSector,std::size_t(count)*disc::kSector)));
            assert(disc::native_read_current(source.mount));
            if (!failure) {
                std::vector<std::uint8_t> staged(std::size_t(count)*disc::kSector);
                source.read(staged.data());
                assert(physical==wanted && logical==compat && std::equal(expected.begin(),expected.end(),staged.begin()));
                physical.clear(); logical.clear();
            }
        } else if (!logical_reads) assert(reads!=1);
        assert(j.kind == k::kJobFsvRead && j.a == sector && j.b == count && j.c == destination);
        assert(physical.empty() && logical.empty() && unchanged(target - 16, after));
        fail_at_read = failure;
        bool threw = false;
        try { handlers.at(j.kind)(j); } catch (const std::runtime_error &) { threw = true; }
        fail_at_read = 0;
        assert(threw == (failure != 0));
        assert(physical == wanted && logical == compat);
        physical.clear(); logical.clear();
        assert(jobs.empty());
        if (failure) assert(!watches && !completions && unchanged(target - 16, after));
        else {
            assert(watches == 1 && completions == 1);
            assert(unchanged(target - 16, target) && unchanged(target + expected.size(), after));
        }
    }
    assert(plan.eof() && oracle.peek() == std::ifstream::traits_type::eof());
    disc::close();
    assert(!disc::read_native_movie(1804251, 1, never) && physical.empty() && logical.empty());
    std::cout << cases << " EE packets checked; " << movie_selections << " used no logical-disc byte reads\n";
}
