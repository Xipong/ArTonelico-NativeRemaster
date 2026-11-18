// Focused boundary smoke: production HLE/job bodies; controlled disc, scheduler,
// SIF completion and write8 routing. No interpreter, real MMIO, game or benchmark.
#include "iop/io.hpp"
#include "iop/kernel.hpp"
#include "iop/read_publication.hpp"
#include "iop/sif.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <map>
#include <stdexcept>

namespace fixture {
namespace iop = ps2::iop;
namespace k = iop::kernel;
struct Store {
    std::uint32_t address;
    std::uint8_t value;
    bool operator==(const Store &) const = default;
};
struct Scheduled { std::uint64_t at; k::Job job; };
std::map<std::pair<std::string, std::uint32_t>, iop::HleFunction> hles;
std::map<std::uint32_t, k::JobHandler> jobs;
std::map<std::uint32_t, ps2::sif::HleServer> servers;
std::vector<Scheduled> scheduled;
std::vector<Store> routed;
std::vector<std::uint8_t> before_read, expected;
std::uint64_t clock = 10000, stores = 0, last_offset = 0;
std::size_t last_size = 0;
unsigned checks = 0, reads = 0, probes = 0, callbacks = 0, completions = 0, wakes = 0, switches = 0, blocks = 0;
bool ready = true, fail = false, short_read = false, have_thread = false;
k::Thread waiter{};
void check(bool value, const char *why) { ++checks; if (!value) throw std::runtime_error(why); }
std::uint8_t pattern(std::uint64_t at) { return static_cast<std::uint8_t>(at * 13 + at / 257); }
void stage(std::uint64_t at, void *out, std::size_t n) {
    ++reads; last_offset = at; last_size = n;
    check(std::equal(before_read.begin(), before_read.end(), iop::g_ram), "no guest publication before backing read");
    auto *p = static_cast<std::uint8_t *>(out);
    for (std::size_t i = 0; i < n; ++i) p[i] = short_read && i >= 17 ? 0 : pattern(at + i);
    if (fail) throw std::runtime_error("backing read failed after staging bytes");
}
void clear() {
    std::fill_n(iop::g_ram, iop::kRamSize, 0xa5);
    before_read.assign(iop::g_ram, iop::g_ram + iop::kRamSize);
    expected = before_read; routed.clear(); stores = 0; reads = 0; probes = 0;
    callbacks = completions = wakes = switches = blocks = 0;
    scheduled.clear(); iop::g_watch_hi = 0; fail = short_read = have_thread = false; ready = true;
}
void want(std::uint32_t dst, std::uint64_t offset, std::size_t n) {
    expected = before_read;
    for (std::size_t i = 0; i < n; ++i) {
        const auto a = dst + static_cast<std::uint32_t>(i);
        const auto v = short_read && i >= 17 ? 0 : pattern(offset + i);
        if (iop::phys(a) < 0x00800000u) expected[iop::phys(a) & (iop::kRamSize - 1)] = v;
    }
}
void published(std::uint32_t dst, std::uint64_t offset, std::size_t n) {
    check(std::equal(expected.begin(), expected.end(), iop::g_ram), "RAM equals original ordered stores, including untouched bytes");
    std::vector<Store> want_routed;
    for (std::size_t i = 0; i < n; ++i) {
        const auto a = dst + static_cast<std::uint32_t>(i);
        if (iop::phys(a) >= 0x00800000u) want_routed.push_back({a, short_read && i >= 17 ? std::uint8_t{0} : pattern(offset + i)});
    }
    check(routed == want_routed, "fallback preserves all non-RAM addresses and byte order");
    const auto p = iop::phys(dst);
    const bool bulk = !iop::g_watch_hi && p < 0x00800000u && n <= 0x00800000u - p;
    check(stores == (bulk ? 0 : n), "ordinary RAM removes dispatch; fallback dispatches every byte");
}
void completed() { check(std::equal(expected.begin(), expected.end(), iop::g_ram), "publication precedes completion/wakeup/callback"); }
iop::Cpu call(const char *lib, std::uint32_t index, std::array<std::uint32_t, 4> args = {}) {
    iop::Cpu c{}; std::copy(args.begin(), args.end(), c.r + 4); c.r[2] = 0x5c5c5c5c;
    hles.at({lib, index})(c); return c;
}
bool same_job(const k::Job &a, const k::Job &b) {
    return a.kind == b.kind && a.a == b.a && a.b == b.b && a.c == b.c && a.d == b.d;
}
std::vector<std::uint8_t> saved(bool fsv) {
    ps2::state::Writer s; s.set_version(12);
    if (fsv) k::cdvdfsv_state(s); else k::cdvd_state(s);
    return s.out;
}
}
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize];
std::uint64_t rtc_seconds() { return 0; }
void watch_span(std::uint32_t, std::uint32_t, const char *) {}
}
namespace ps2::disc {
bool is_native_data() { return true; }
// This fixture exercises the retained staging and routing contract. The real
// native transfer fixture links disc.cpp/Layout instead of this controlled source.
bool read_native_bytes(std::uint64_t, std::size_t, const ByteSink &) { return false; }
bool read_native_movie(std::uint32_t, std::uint32_t, const ByteSink &) { return false; }
std::optional<Entry> find(const std::string &path) {
    return path == "cdrom0:DATA.BIN" ? std::optional<Entry>{{31, ps2::iop::kRamSize + 37, false}} : std::nullopt;
}
std::optional<Entry> find(const std::string &path, int) { return find(path); }
std::uint32_t layer1_start() { return 0; }
bool ready(std::uint32_t, std::uint32_t) { ++fixture::probes; return fixture::ready; }
bool read(std::uint32_t sector, std::uint32_t count, void *out) {
    fixture::stage(std::uint64_t{sector} * kSector, out, std::size_t{count} * kSector);
    return !fixture::short_read;
}
void read_native_file(const Entry &entry, std::uint64_t offset, void *out, std::size_t n) {
    fixture::stage(std::uint64_t(entry.sector) * kSector + offset, out, n);
}
bool read_native_file(const Entry &, std::uint64_t, std::size_t, const ByteSink &) { return false; }
bool read_file(const std::string &, std::size_t, std::vector<std::uint8_t> &) { return false; }
}
namespace ps2::iop {
alignas(64) std::uint8_t g_ram[kRamSize];
std::uint32_t g_watch_lo = 0, g_watch_hi = 0;
std::uint32_t read32(std::uint32_t a) { return ram32(a); }
std::uint8_t read8(std::uint32_t a) { return *ram_ptr(a); }
void write32(std::uint32_t a, std::uint32_t v) { set_ram32(a, v); }
void write8(std::uint32_t a, std::uint8_t v) {
    ++fixture::stores;
    if (phys(a) < 0x00800000u) *ram_ptr(a) = v;
    else fixture::routed.push_back({a, v});
}
void bad_span(const char *, std::uint32_t, std::uint64_t, const char *) {}
void fill_ram(const char *, std::uint32_t, std::uint8_t, std::uint64_t) {}
std::uint32_t register_hle(const std::string &lib, std::uint32_t index, HleFunction body) {
    fixture::hles[{lib, index}] = std::move(body); return index;
}
namespace kernel {
bool g_trace_hle = false;
void trace_hle(const char *, const char *, const Cpu &) {}
void register_hle_library(const std::string &, std::uint32_t) {}
std::uint64_t now() { return fixture::clock; }
// Identity conversion gives the fixture a readable clock unit; production job
// scheduling still calls the original usec_to_cycles expressions unchanged.
std::uint64_t usec_to_cycles(std::uint64_t us) { return us; }
void register_job(std::uint32_t kind, JobHandler handler) { fixture::jobs[kind] = handler; }
void schedule(std::uint64_t at, const Job &job) { fixture::scheduled.push_back({at, job}); }
Thread *current() { return fixture::have_thread ? &fixture::waiter : nullptr; }
Thread *thread(int id) { return id == fixture::waiter.id ? &fixture::waiter : nullptr; }
void block(Cpu &, WaitKind, int) { ++fixture::blocks; }
void wake(Thread &, std::uint32_t result) { fixture::check(result == 0, "original waiter result"); fixture::completed(); ++fixture::wakes; }
void reschedule() { ++fixture::switches; }
std::uint32_t call_guest(std::uint32_t address, std::uint32_t a0, std::uint32_t, std::uint32_t, std::uint32_t) {
    fixture::check(address == 0x12340 && a0 == 1, "original CD callback and argument");
    fixture::completed(); ++fixture::callbacks; return 0;
}
bool cd_busy();
}
}
namespace ps2::sif {
void register_hle_server(std::uint32_t id, HleServer server) { fixture::servers[id] = std::move(server); }
void complete_call(std::uint32_t id) {
    fixture::check(id == 0x80000595u, "original RPC completion ID"); fixture::completed(); ++fixture::completions;
}
}
namespace fixture {
void boundaries() {
    const std::array<std::pair<std::uint32_t, std::size_t>, 10> spans{{
        {0x40001, 0}, {0x801ffff1, 37}, {0xa0400021, 4096}, {17, 3 * iop::kRamSize + 37},
        {0, 0x00800000u}, {0x007ffff1, 15}, {0x007ffff1, 37}, {0x1f800000, 37}, {0x1f801c00, 37}, {0xfffffff0, 37}}};
    for (const auto &[dst, n] : spans) {
        clear(); std::vector<std::uint8_t> data(n);
        for (std::size_t i = 0; i < n; ++i) data[i] = pattern(i);
        want(dst, 0, n); iop::publish_read(dst, data.data(), n); published(dst, 0, n);
    }
}
void ioman() {
    k::install_io(); const int fd = iop::io::open("cdrom0:DATA.BIN", 1);
    check(fd >= 3, "open production fd");
    clear(); constexpr auto offset = 31u * ps2::disc::kSector;
    want(0x801ffff1, offset, iop::kRamSize);
    auto c = call("ioman", 6, {static_cast<std::uint32_t>(fd), 0x801ffff1, 0xffffffffu, 0});
    check(c.r[2] == iop::kRamSize && last_size == iop::kRamSize && reads == 1, "ioman keeps allocation cap and single backing read");
    published(0x801ffff1, offset, iop::kRamSize);
    check(iop::io::seek(fd, 0, 1) == iop::kRamSize, "fd position advances once");
    iop::io::seek(fd, 0, 0); clear(); fail = true;
    bool threw = false;
    try { call("ioman", 6, {static_cast<std::uint32_t>(fd), 0x40001, 4096, 0}); } catch (const std::runtime_error &) { threw = true; }
    check(threw && !stores && std::equal(before_read.begin(), before_read.end(), iop::g_ram), "ioman failed staging never publishes");
    check(iop::io::seek(fd, 0, 1) == 0, "failed read retains fd position");
    check(iop::io::close(fd) == 0, "close production fd");
}
void start(bool fsv, std::uint32_t dst, std::uint32_t count) {
    if (!fsv) check(call("cdvdman", 6, {31, count, dst, 0}).r[2] == 1, "sceCdRead accepted");
    else {
        const std::uint32_t args[4] = {31, count, dst, 0}; std::memcpy(ps2::g_ram + 0x100, args, sizeof args);
        check(!servers.at(0x80000595u)(0x0d, 0x100, sizeof args, 0x200, 4), "IOP RPC stays pending");
        check(ps2::load<std::uint32_t>(ps2::g_ram + 0x200) == 0, "original RPC return word");
    }
}
void asynchronous(bool fsv) {
    clear(); k::install_cdvd(); k::install_cdvdfsv();
    constexpr std::uint32_t dst = 0x803ffff1, sectors = 2, offset = 31u * ps2::disc::kSector;
    want(dst, offset, sectors * ps2::disc::kSector);
    if (!fsv) { call("cdvdman", 37, {0x12340, 0, 0, 0}); have_thread = true; waiter.id = 7; }
    start(fsv, dst, sectors);
    check(scheduled.size() == 1 && reads == 0 && stores == 0 && probes == 1, "submission probes but does not read or publish");
    const auto first = scheduled.front();
    check(first.at == clock + 400 + sectors * (fsv ? 200 : 250), "original read delay");
    check(first.job.kind == (fsv ? k::kJobFsvIopRead : k::kJobCdRead) && first.job.a == 31 && first.job.b == sectors && first.job.c == dst, "original serialized job payload");
    if (!fsv) { call("cdvdman", 11); check(blocks == 1 && k::cd_busy(), "sync waiter blocks while busy"); }
    const auto state = saved(fsv);
    clock = first.at; scheduled.clear(); ready = false; jobs.at(first.job.kind)(first.job);
    check(scheduled.size() == 1 && same_job(first.job, scheduled[0].job) && scheduled[0].at == clock + 1000, "not-ready retries same job after 1000 us");
    check(reads == 0 && !stores && !callbacks && !completions && !wakes && saved(fsv) == state, "retry does not publish or finish");
    clock = scheduled[0].at; scheduled.clear(); ready = true; fail = true; bool threw = false;
    try { jobs.at(first.job.kind)(first.job); } catch (const std::runtime_error &) { threw = true; }
    check(threw && reads == 1 && !stores && !callbacks && !completions && !wakes, "failed staged job does not finish or dispatch");
    check(std::equal(before_read.begin(), before_read.end(), iop::g_ram) && saved(fsv) == state, "failed staged job keeps RAM and saved state");
    // Explicit fixture re-invocation, not a newly invented production retry.
    fail = false; jobs.at(first.job.kind)(first.job); published(dst, offset, sectors * ps2::disc::kSector);
    check(reads == 2 && last_offset == offset && last_size == sectors * ps2::disc::kSector && scheduled.empty(), "one source read per attempt, no extra job");
    check(fsv ? completions == 1 && !callbacks && !wakes : callbacks == 1 && wakes == 1 && switches == 1 && !k::cd_busy(), "original completion/waiter ownership");
    for (const auto address : {0x801ffff1u, 0x007ffff1u, 0x1f800000u, 0x1f801c00u, 0xfffffff0u}) {
        clear(); k::install_cdvd(); k::install_cdvdfsv();
        iop::g_watch_hi = address == 0x801ffff1u ? 1 : 0;
        short_read = address == 0x1f801c00u; want(address, offset, ps2::disc::kSector);
        start(fsv, address, 1); const auto j = scheduled.back().job; scheduled.clear(); jobs.at(j.kind)(j);
        published(address, offset, ps2::disc::kSector);
        check(reads == 1, "fallback keeps single source read, including legacy false/zero-padded result");
    }
}
void stream() {
    clear(); k::install_cdvd();
    check(call("cdvdman", 57, {1, 0x40001, 0, 0}).r[2] == 0 && reads == 0, "inactive stream unchanged");
    call("cdvdman", 59, {31, 0, 0, 0});
    check(call("cdvdman", 57, {1, 0x803ffff1, 0, 0}).r[2] == 0 && reads == 0, "stream retains its narrower destination admission");
    constexpr std::uint32_t dst = 0x801ffff1, offset = 31u * ps2::disc::kSector;
    want(dst, offset, 2 * ps2::disc::kSector); fail = true; bool threw = false;
    try { call("cdvdman", 57, {2, dst, 0, 0}); } catch (const std::runtime_error &) { threw = true; }
    check(threw && std::equal(before_read.begin(), before_read.end(), iop::g_ram), "stream failure does not publish");
    fail = false; check(call("cdvdman", 57, {2, dst, 0, 0}).r[2] == 2, "stream returns delivered sectors");
    check(last_offset == offset && scheduled.empty(), "failed stream did not advance position or introduce jobs");
    published(dst, offset, 2 * ps2::disc::kSector);
    clear(); iop::g_watch_hi = 1; want(dst, offset + 2 * ps2::disc::kSector, ps2::disc::kSector);
    check(call("cdvdman", 57, {1, dst, 0, 0}).r[2] == 1, "watched stream succeeds");
    published(dst, offset + 2 * ps2::disc::kSector, ps2::disc::kSector);
}
}
int main() {
    try {
        fixture::boundaries(); fixture::ioman(); fixture::asynchronous(false); fixture::asynchronous(true); fixture::stream();
        std::cout << "{\"case\":\"iop-read-publication\",\"consumers\":4,\"checks\":" << fixture::checks << "}\n";
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
