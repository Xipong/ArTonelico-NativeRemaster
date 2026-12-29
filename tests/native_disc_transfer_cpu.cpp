#include "disc_fixture.hpp"
// Production ioman/CDVD job bodies and real installed-data readers. Only kernel
// scheduling, SIF completion, and memory owners are supplied by this fixture.
#include "iop/io.hpp"
#include "iop/kernel.hpp"
#include "iop/sif.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <new>
#include <stdexcept>

namespace fixture {
namespace iop = ps2::iop;
namespace k = iop::kernel;
unsigned checks = 0, completions = 0;
std::uint64_t stores = 0;
bool ee = false;
std::atomic<bool> measuring{false};
std::atomic<std::size_t> largest{0};
std::map<std::pair<std::string, std::uint32_t>, iop::HleFunction> hles;
std::map<std::uint32_t, k::JobHandler> jobs;
std::map<std::uint32_t, ps2::sif::HleServer> servers;
constexpr std::uint32_t read_call = 0x1234;
std::vector<k::Job> scheduled;
std::vector<std::uint8_t> expected, before;
std::uint32_t destination = 0, requested = 0;
int descriptor = -1;
void check(bool value, const char *why) { ++checks; if (!value) throw std::runtime_error(why); }
std::uint8_t *memory() { return ee ? ps2::g_ram : iop::g_ram; }
std::size_t memory_size() { return ee ? ps2::kRamSize : iop::kRamSize; }
void completed() { check(std::equal(expected.begin(), expected.end(), memory()), "entire transfer precedes completion"); }
iop::Cpu call(const char *lib, std::uint32_t index, std::array<std::uint32_t, 4> args = {}) {
    iop::Cpu c{}; std::copy(args.begin(), args.end(), c.r + 4);
    hles.at({lib, index})(c); return c;
}
}
void *operator new(std::size_t size) {
    if (fixture::measuring.load(std::memory_order_relaxed)) {
        auto previous = fixture::largest.load(std::memory_order_relaxed);
        while (previous < size && !fixture::largest.compare_exchange_weak(previous, size, std::memory_order_relaxed)) {}
    }
    if (auto *p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t size) { return ::operator new(size); }
// Keep allocation hooks out of callers so GCC does not diagnose the intentional
// malloc/free implementation of replacement new/delete as a mismatched pair.
[[gnu::noinline]] void operator delete(void *p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete(void *p, std::size_t) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void *p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void *p, std::size_t) noexcept { std::free(p); }
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize];
std::uint64_t rtc_seconds() { return 0; }
}
namespace ps2::iop {
alignas(64) std::uint8_t g_ram[kRamSize];
std::uint32_t g_watch_lo = 0, g_watch_hi = 0;
std::uint32_t read32(std::uint32_t a) { return ram32(a); }
std::uint8_t read8(std::uint32_t a) { return *ram_ptr(a); }
void write32(std::uint32_t a, std::uint32_t v) { set_ram32(a, v); }
void write8(std::uint32_t a, std::uint8_t v) { ++fixture::stores; *ram_ptr(a) = v; }
void bad_span(const char *, std::uint32_t, std::uint64_t, const char *) {}
void fill_ram(const char *, std::uint32_t, std::uint8_t, std::uint64_t) {}
std::uint32_t kernel::def(const std::string &lib, std::uint32_t index, const char *, HleFunction body) {
    fixture::hles[{lib, index}] = std::move(body); return index;
}
namespace kernel {
bool g_trace_hle = false;
void register_hle_library(const std::string &, std::uint32_t) {}
std::uint64_t now() { return 10000; }
std::uint64_t usec_to_cycles(std::uint64_t us) { return us; }
void register_job(std::uint32_t kind, JobHandler handler) { fixture::jobs[kind] = handler; }
void schedule(std::uint64_t at, const Job &job) {
    fixture::check(at == now(), "installed read is eligible at the first IOP dispatch");
    fixture::scheduled.push_back(job);
}
bool in_interrupt() { return false; }
Thread *current() { return nullptr; }
Thread *thread(int) { return nullptr; }
void block(Cpu &, WaitKind, int) {}
void wake(Thread &, std::uint32_t) { fixture::completed(); }
void reschedule() {}
std::uint32_t call_guest(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
    fixture::completed(); return 0;
}
}
}
namespace ps2::sif {
void register_hle_server(std::uint32_t id, HleServer server) { fixture::servers[id] = std::move(server); }
void complete_call(std::uint32_t id) {
    fixture::check(id == fixture::read_call, "owning RPC call ID"); fixture::completed(); ++fixture::completions;
}
}
namespace fixture {
void prepare(const std::string &consumer, const std::vector<std::uint8_t> &source, bool clipped, bool watched) {
    ee = consumer == "ee" || consumer == "stream";
    destination = ee ? (clipped ? ps2::kRamSize - 17 : 0x180000) : iop::kRamSize - 17;
    requested = clipped ? ps2::disc::kSector : 160 * ps2::disc::kSector;
    std::fill_n(ps2::g_ram, ps2::kRamSize, 0xa5);
    std::fill_n(iop::g_ram, iop::kRamSize, 0xa5);
    k::install_io(); k::install_cdvd(); k::install_cdvdfsv();
    iop::g_watch_hi = watched ? 1 : 0;
    scheduled.clear();
    if (consumer == "ioman") {
        descriptor = iop::io::open("cdrom0:MODULES/FIXTURE.IRX", 1); check(descriptor >= 3, "open actual indexed file");
    }
    before.resize(memory_size()); expected.resize(memory_size());
    // Include worker allocations, which can happen before the scheduled job.
    measuring = true;
    if (consumer == "cdvd") {
        check(call("cdvdman", 6, {31, requested / ps2::disc::kSector, destination, 0}).r[2] == 1, "original CDVD admission");
    } else if (consumer != "ioman") {
        const bool streaming = consumer == "stream";
        const auto method = streaming ? 9u : ee ? 1u : 0x0du;
        const auto &rpc = servers.at(0x80000595u);
        std::uint32_t args[4] = {31, requested / ps2::disc::kSector, destination, 0};
        if (streaming) {
            args[3] = 1;
            std::memcpy(ps2::g_ram + 0x100, args, sizeof args);
            check(rpc(method, 0x100, sizeof args, 0x200, 4, read_call) && ps2::ld32(0x200) == 1,
                  "EE stream starts at the requested sector");
            args[3] = 2;
        }
        std::memcpy(ps2::g_ram + 0x100, args, sizeof args);
        check(!rpc(method, 0x100, sizeof args, 0x200, 4, read_call), "RPC remains pending");
        if (streaming)
            check(ps2::ld32(0x200) == args[1], "the EE stream reports the scheduled sector count");
    }
    const auto amount = ee ? std::min<std::size_t>(requested, ps2::kRamSize - destination) : requested;
    for (std::size_t i = 0; i < amount; ++i)
        check(memory()[(destination + i) % memory_size()] == 0xa5, "submission did not publish data");
    check(!stores && !completions, "submission does not complete or write memory");
    std::copy_n(memory(), memory_size(), before.begin());
    std::copy(before.begin(), before.end(), expected.begin());
    for (std::size_t i = 0; i < amount; ++i)
        expected[(destination + i) % memory_size()] = source[31 * ps2::disc::kSector + i];
}
void execute(const std::string &consumer) {
    if (consumer == "ioman")
        check(call("ioman", 6, {static_cast<std::uint32_t>(descriptor), destination, requested, 0}).r[2] == requested, "original file return count");
    else {
        check(scheduled.size() == 1, "one original scheduled read");
        const auto job = scheduled.front(); jobs.at(job.kind)(job);
    }
}
void run(const std::string &consumer, const std::string &mode, const std::filesystem::path &image,
         const std::filesystem::path &original) {
    std::ifstream f(original, std::ios::binary | std::ios::ate);
    check(bool(f), "open logical byte oracle");
    std::vector<std::uint8_t> source(static_cast<std::size_t>(f.tellg())); f.seekg(0);
    f.read(reinterpret_cast<char *>(source.data()), source.size()); check(bool(f), "read logical byte oracle");
    check(ps2::disc::open(image.string()), "mount installed components");
    const bool clipped = mode == "clipped" || mode == "clipped-truncated";
    const bool truncated = mode == "truncated" || mode == "clipped-truncated";
    const bool failing = truncated || mode == "unmounted";
    // Truncate a held file before submitting, not in a race with read-ahead.
    // The clipped EE write needs only 17 bytes but must read the full sector.
    if (mode == "clipped-truncated")
        std::filesystem::resize_file(image.parent_path() / "system/MODULES/FIXTURE.IRX", 133);
    else if (truncated) disc_fixture::truncate_payload(image, 0);
    prepare(consumer, source, clipped, mode == "watched");
    if (mode == "unmounted") ps2::disc::close();
    bool threw = false;
    try { execute(consumer); } catch (const std::runtime_error &) { threw = true; }
    measuring = false;
    if (failing) {
        check(threw, "backing failure propagated");
        check(!completions && !stores, "failure does not complete or write memory");
        check(std::equal(before.begin(), before.end(), memory()), "late source failure leaves all guest RAM untouched");
        if (consumer == "ioman") check(iop::io::seek(descriptor, 0, 1) == 0, "failed native transfer retains fd position");
        // Restore the data, then retry the same operation. A failed named
        // file read keeps its position and remains on the held component.
        if (mode == "unmounted") check(ps2::disc::open(image.string()), "remount the installed data");
        else disc_fixture::repair_payload(image, source);
        execute(consumer);
    } else check(!threw, "successful transfer");
    check(std::equal(expected.begin(), expected.end(), memory()), "all bytes and untouched RAM match original route");
    if (consumer == "ioman") check(iop::io::seek(descriptor, 0, 1) == requested, "fd advances exactly once");
    check(completions == ((consumer == "fsv" || ee) ? 1u : 0u), "original completion count");
    if (mode == "native") check(largest == requested, "component transfer stages one exact request");
    if (mode == "watched") check(stores == requested && largest >= requested, "watched IOP spans retain original staging/byte dispatch");
    std::cout << "{\"case\":\"" << consumer << '-' << mode << "\",\"checks\":" << checks
              << ",\"requested_bytes\":" << requested << ",\"largest_allocation\":" << largest.load() << "}\n";
}
}
int main(int argc, char **argv) {
    try { fixture::check(argc == 5, "consumer mode image expected arguments"); fixture::run(argv[1], argv[2], argv[3], argv[4]); }
    catch (const std::exception &e) { fixture::measuring = false; std::cerr << e.what() << '\n'; return 1; }
}
