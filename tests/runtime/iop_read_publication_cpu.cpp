// Focused boundary smoke: production HLE/job bodies; controlled disc, scheduler,
// SIF completion and write8 routing. No interpreter, real MMIO, game or benchmark.
#include "../fixtures/ram_probe.hpp"
#include "iop/io.hpp"
#include "iop/kernel.hpp"
#include "iop/cdvd_media.hpp"
#include "iop/read_publication.hpp"
#include "iop/sif.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "at1_geometry.hpp"
#include "at1_movie_read_source.hpp"
#include "at1_movie_file.hpp"
#include "../fixtures/ee_ram_only.hpp"
#include <future>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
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
constexpr std::uint32_t read_call = 0x1234;
std::vector<Scheduled> scheduled;
std::vector<Store> routed;
std::vector<std::uint8_t> before_read, expected;
std::uint64_t clock = 10000, rtc = 0, stores = 0, last_offset = 0;
std::size_t last_size = 0;
unsigned checks = 0, reads = 0, callbacks = 0, completions = 0, wakes = 0, switches = 0, blocks = 0;
bool fail = false, short_read = false, have_thread = false;
std::function<void()> ee_staging_check, ee_completion_check;
k::Thread waiter{};
struct AsyncRead {
    std::mutex mutex;
    std::condition_variable cv;
    bool enabled{}, entered{}, proceed{}, finished{}, fail{};
    unsigned calls{};
    std::uint64_t mount=1;
    std::thread::id owner;
} async_read;
ps2::disc::NativeFile named_movie;

void check(bool value, const char *why) { ++checks; if (!value) throw std::runtime_error(why); }
std::uint8_t pattern(std::uint64_t at) { return static_cast<std::uint8_t>(at * 13 + at / 257); }
void stage(std::uint64_t at, void *out, std::size_t n) {
    ++reads; last_offset = at; last_size = n;
    check(std::equal(before_read.begin(), before_read.end(), iop::g_ram), "no guest publication before backing read");
    if (ee_staging_check) ee_staging_check();
    auto *p = static_cast<std::uint8_t *>(out);
    const auto available = short_read ? std::min<std::size_t>(17, n) : n;
    for (std::size_t i = 0; i < available; ++i) p[i] = pattern(at + i);
    if (short_read) throw std::runtime_error("short installed read");
    if (fail) throw std::runtime_error("backing read failed after staging bytes");
}
void clear() {
    std::fill_n(iop::g_ram, iop::kRamSize, 0xa5);
    before_read.assign(iop::g_ram, iop::g_ram + iop::kRamSize);
    expected = before_read; routed.clear(); stores = 0; reads = 0;
    callbacks = completions = wakes = switches = blocks = 0;
    waiter = {};
    scheduled.clear(); iop::g_watch_hi = 0; fail = short_read = have_thread = false;
}
void want(std::uint32_t dst, std::uint64_t offset, std::size_t n) {
    expected = before_read;
    for (std::size_t i = 0; i < n; ++i) {
        const auto a = dst + static_cast<std::uint32_t>(i);
        const auto v = pattern(offset + i);
        if (iop::phys(a) < 0x00800000u) expected[iop::phys(a) & (iop::kRamSize - 1)] = v;
    }
}
void published(std::uint32_t dst, std::uint64_t offset, std::size_t n) {
    check(std::equal(expected.begin(), expected.end(), iop::g_ram), "RAM equals original ordered stores, including untouched bytes");
    std::vector<Store> want_routed;
    for (std::size_t i = 0; i < n; ++i) {
        const auto a = dst + static_cast<std::uint32_t>(i);
        if (iop::phys(a) >= 0x00800000u) want_routed.push_back({a, pattern(offset + i)});
    }
    check(routed == want_routed, "fallback preserves all non-RAM addresses and byte order");
    const auto p = iop::phys(dst);
    const bool bulk = !iop::g_watch_hi && p < 0x00800000u && n <= 0x00800000u - p;
    check(stores == (bulk ? 0 : n), "ordinary RAM removes dispatch; fallback dispatches every byte");
}
void completed() {
    check(std::equal(expected.begin(), expected.end(), iop::g_ram), "publication precedes completion/wakeup/callback");
    if (ee_completion_check) ee_completion_check();
}
iop::Cpu call(const char *lib, std::uint32_t index, std::array<std::uint32_t, 4> args = {}) {
    iop::Cpu c{}; std::copy(args.begin(), args.end(), c.r + 4); c.r[2] = 0x5c5c5c5c;
    hles.at({lib, index})(c); return c;
}
std::vector<std::uint8_t> saved(bool fsv) {
    ps2::state::Writer s;
    if (fsv) k::cdvdfsv_state(s); else k::cdvd_state(s);
    return s.out;
}
}
namespace ps2 {
std::uint64_t rtc_seconds() { return fixture::rtc; }
}
namespace ps2::at1_archive_io { void service_device() {} }
namespace ps2::disc {
NativeFile open_native_movie(const std::string &name) {
    return name=="TEST.SFD" ? fixture::named_movie : NativeFile{};
}
std::optional<std::uint32_t> native_movie_sector(const std::string &name) {
    return (name=="TEST.SFD" || name=="COPY.SFD") ? std::optional<std::uint32_t>(100) : std::nullopt;
}
// The controlled installed reader publishes only after the entire read.
void read_sectors(std::uint32_t sector, std::uint32_t count, const ByteSink &sink) {
    const auto offset = std::uint64_t{sector} * kSector;
    const auto n = std::size_t{count} * kSector;
    std::vector<std::uint8_t> bytes(n);
    fixture::stage(offset, bytes.data(), n);
    sink(0, bytes.data(), n);
}
NativeRead prepare_sector_read(std::uint32_t sector, std::uint32_t count) {
    const auto offset = std::uint64_t{sector} * kSector;
    const auto n = std::size_t{count} * kSector;
    auto &a=fixture::async_read;
    if (!a.enabled) return {};
    return {a.mount, [offset,n](void *out) {
        auto &a=fixture::async_read;
        std::unique_lock lock(a.mutex);
        ++a.calls;
        a.entered=true;
        a.cv.notify_all();
        if (std::this_thread::get_id()==a.owner ||
            !a.cv.wait_for(lock,std::chrono::seconds(2),[&] { return a.proceed; })) {
            a.finished=true;
            a.cv.notify_all();
            throw std::runtime_error("async fixture did not enter the controlled worker");
        }
        auto *dst=static_cast<std::uint8_t *>(out);
        for (std::size_t i=0; i<n; ++i) dst[i]=fixture::pattern(offset+i);
        a.finished=true;
        a.cv.notify_all();
        if (a.fail) throw std::runtime_error("installed source failed after staging");
    }};
}
bool native_read_current(std::uint64_t mount) { return mount==fixture::async_read.mount; }
std::optional<Entry> find(const std::string &path) {
    return path == "cdrom0:DATA.BIN" ? std::optional<Entry>{{31, ps2::iop::kRamSize + 37, false, 1, fixture::async_read.mount}} : std::nullopt;
}
NativeFile open_native_file(const std::string &name) {
    const auto entry = find(name);
    if (!entry) return {};
    return {entry->mount, entry->size, [sector = entry->sector](std::uint64_t offset, void *out, std::size_t n) {
        fixture::stage(std::uint64_t(sector) * kSector + offset, out, n);
    }};
}
void read_native_file(const NativeFile &file, std::uint64_t offset, void *out, std::size_t n) {
    file.read(offset, out, n);
}
void read_native_file(const NativeFile &entry, std::uint64_t offset, std::size_t n, const ByteSink &sink) {
    std::vector<std::uint8_t> bytes(n);
    read_native_file(entry, offset, bytes.data(), n);
    sink(0, bytes.data(), n);
}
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
std::uint32_t kernel::def(const std::string &lib, std::uint32_t index, const char *, HleFunction body) {
    fixture::hles[{lib, index}] = std::move(body); return index;
}
namespace kernel {
bool g_trace_hle = false;
std::uint64_t now() { return fixture::clock; }
std::uint64_t usec_to_cycles(std::uint64_t us) { return us; }
void register_job(std::uint32_t kind, JobHandler handler) { fixture::jobs[kind] = handler; }
std::vector<Job> scheduled_movie_reads() {
    std::vector<Job> result;
    for(const auto &entry:fixture::scheduled)
        if(entry.job.kind==kJobFsvRead && entry.job.d)result.push_back(entry.job);
    return result;
}
void schedule(std::uint64_t at, const Job &job) { fixture::scheduled.push_back({at, job}); }
bool in_interrupt() { return false; }
Thread *current() { return fixture::have_thread ? &fixture::waiter : nullptr; }
Thread *thread(int id) { return id == fixture::waiter.id ? &fixture::waiter : nullptr; }
void block(Cpu &, WaitKind kind, int id) {
    auto *t = current();
    fixture::check(t && !t->waiting() && kind == kWaitHle && id == kJobCdRead, "CDVD sync owns this wait");
    t->status = kWait;
    t->wait = kind;
    t->wait_id = id;
    ++fixture::blocks;
}
void wake(Thread &t, std::uint32_t result) {
    fixture::check(t.waiting(kWaitHle, kJobCdRead) && !result, "original waiter result");
    t.status = kReady;
    t.wait = kWaitNone;
    fixture::completed();
    ++fixture::wakes;
    reschedule();
}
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
    fixture::check(id == fixture::read_call, "owning RPC call ID"); fixture::completed(); ++fixture::completions;
}
}
namespace fixture {
void disc_clock_reply() {
    clear(); k::install_cdvd(); k::install_cdvdfsv();
    rtc=1798744862; // 2026-12-31 19:21:02 UTC -> 2027-01-01 04:21:02 JST
    constexpr auto mask=ps2::kRamSize-1;
    constexpr auto ret=0x80000000u | (mask-1);
    constexpr std::array<std::uint8_t,12> expected{1,0,0,0,0,0x02,0x21,0x04,0,0x01,0x01,0x27};

    check(call("cdvdman",24,{0x100u}).r[2]==1 &&
          std::equal(expected.begin()+4,expected.end(),iop::g_ram+0x100),
          "IOP clock encodes the JST calendar rollover and BCD fields");
    for (auto size:{std::size_t(7),expected.size()}) {
        for (unsigned i=0;i<expected.size()+1;++i) ps2::g_ram[(ret+i)&mask]=0xA5;
        check(servers.at(0x80000593u)(1,0,0,ret,size,read_call),"EE clock replies synchronously");
        for (unsigned i=0;i<expected.size()+1;++i)
            check(ps2::g_ram[(ret+i)&mask]==(i<size?expected[i]:0xA5),
                  "EE clock reply wraps through physical RAM and honors its buffer extent");
    }
    rtc=0;
}

void stream_checkpoint() {
    clear();k::install_cdvdfsv();
    const auto command=[](unsigned op,unsigned sectors=0,unsigned banks=0) {
        const unsigned args[]{sectors,banks,0,op};
        std::memcpy(ps2::g_ram+0x100,args,sizeof args);
        check(servers.at(0x80000595u)(9,0x100,sizeof args,0x200,4,read_call),"stream command");
        return ps2::load<std::uint32_t>(ps2::g_ram+0x200);
    };
    check(servers.at(0x80000595u)(8,0x100,16,0x200,4,read_call) && scheduled.empty() && !reads && !stores,
          "seek on an installed file completes without a read or a timer");
    command(5,128,4);command(1,42);
    const auto bytes=saved(true);
    command(5,64,2);
    check(command(6)==32,"changed stream buffer");
    ps2::state::Reader restore(bytes.data(),bytes.size());
    k::cdvdfsv_state(restore);restore.require_end();
    check(command(6)==96,"restored stream capacity and banks");
}

void file_search_observation() {
    clear();k::install_cdvdfsv();
    constexpr auto mask=ps2::kRamSize-1;
    constexpr unsigned args=ps2::kRamSize-0x2a,result=0x200;
    constexpr char path[]="cdrom0:DATA.BIN";
    constexpr unsigned start=(args+0x24)&mask,tail=(start+sizeof path)&mask;
    for(unsigned i=0;i<sizeof path;++i)ps2::g_ram[(start+i)&mask]=path[i];
    bool joined=false;
    ps2::publish_ram_probe(tail,1,[&](std::uint8_t *dst){*dst=123;joined=true;});
    check(servers.at(0x80000597u)(0,args,0x12cu,result,4,read_call),"wrapped path RPC resolves");
    const auto word=[](unsigned at) {
        unsigned value;
        std::memcpy(&value,ps2::ram_access_range(at,4),4);
        return value;
    };
    check(word(result)==1 && word(args)==31 && word(args+4)==iop::kRamSize+37,"exact wrapped path resolves expected file");
    check(!joined,"file lookup must not observe bytes after its terminator");
    check(*ps2::ram_access_range(tail,1)==123 && joined,"later real observer still gets the pending write");

    // A mirrored word may straddle the end of physical RAM, but the
    // service must not read or write beyond the backing allocation.
    check(servers.at(0x8000059au)(0,0,0,mask-1,4,read_call),"ready RPC publishes a wrapped word");
    check(ps2::g_ram[mask-1]==2 && !ps2::g_ram[mask] && !ps2::g_ram[0] && !ps2::g_ram[1],
          "ready status wraps across the physical boundary");
}

void ee_cache_publication() {
    clear();k::install_cdvd();k::install_cdvdfsv();
    namespace scene=ps2::scene_source;
    auto &resources=ps2::at1_geometry::world_resources;
    resources.clear();
    constexpr unsigned at=0x12000, offset=31*ps2::disc::kSector;
    std::fill_n(ps2::g_ram+at,256,0xa5);
    unsigned source_reads=0;
    const auto mesh=[&] {
        return resources.get(at,16,[&] {
            ++source_reads;return std::span<const std::uint8_t>(ps2::g_ram+at,16);
        },[](scene::WorldGeometry &value,std::span<const std::uint8_t> bytes) {
            value.count=1;value.topology=scene::WorldTopology::points;
            value.vertices[0].local={float(bytes[0]),0,0,1};return true;
        });
    };
    const auto material=[&] {
        return resources.get_material(at+64,16,[&] {
            ++source_reads;return std::span<const std::uint8_t>(ps2::g_ram+at+64,16);
        },[](scene::WorldMaterial &value,std::span<const std::uint8_t> bytes) {
            value.values.fields=scene::WorldMaterialValues::fog_color;value.values.fog_color_value=bytes[0];
        });
    };
    const auto old_mesh=mesh();const auto old_material=material();
    ee_staging_check=[&] {
        check(mesh()==old_mesh&&material()==old_material&&source_reads==2,
              "staging may not dirty live scene consumers");
    };
    ee_completion_check=[&] {
        check(mesh()->vertices[0].local[0]==float(pattern(offset)) &&
              material()->values.fog_color_value==pattern(offset+64),
              "original RPC ACK observes both new native scene consumers");
        check(source_reads==4,"each consumer re-reads exactly its published range");
    };
    const std::uint32_t args[4]={31,1,0x30012000u,0};
    std::memcpy(ps2::g_ram+0x100,args,sizeof args);
    check(!servers.at(0x80000595u)(1,0x100,sizeof args,0x200,4,read_call),"EE RPC remains pending until its due job");
    check(scheduled.size()==1&&source_reads==2&&!completions,"submission preserves cached source leases");
    const auto job=scheduled.front().job;
    fail=true;bool threw=false;
    try{jobs.at(job.kind)(job);}catch(const std::runtime_error&){threw=true;}
    check(threw&&!completions&&mesh()==old_mesh&&material()==old_material&&source_reads==2,
          "failed staging has no dirty/ACK side effects");
    fail=false;jobs.at(job.kind)(job);
    check(completions==1&&old_mesh->vertices[0].local[0]==165.f&&old_material->values.fog_color_value==0xa5,
          "successful publication preserves queued immutable leases");
    ee_staging_check={};ee_completion_check={};resources.clear();scene::world_write_observer.store(nullptr);
}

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
        check(!servers.at(0x80000595u)(0x0d, 0x100, sizeof args, 0x200, 4,read_call), "IOP RPC stays pending");
        check(ps2::load<std::uint32_t>(ps2::g_ram + 0x200) == 0, "original RPC return word");
    }
}
void asynchronous(bool fsv) {
    clear(); k::install_cdvd(); k::install_cdvdfsv();
    constexpr std::uint32_t dst = 0x803ffff1, sectors = 2, offset = 31u * ps2::disc::kSector;
    want(dst, offset, sectors * ps2::disc::kSector);
    if (!fsv) { call("cdvdman", 37, {0x12340, 0, 0, 0}); have_thread = true; waiter.id = 7; }
    start(fsv, dst, sectors);
    check(scheduled.size() == 1 && reads == 0 && stores == 0, "submission schedules one job without reading or publishing");
    const auto first = scheduled.front();
    check(first.at == clock, "both readers are eligible at the first dispatch");
    check(first.job.kind == (fsv ? k::kJobFsvIopRead : k::kJobCdRead) && first.job.a == 31 && first.job.b == sectors && first.job.c == dst &&
          first.job.rpc == (fsv ? read_call : 0), "original serialized job payload");
    if (!fsv) { call("cdvdman", 11); check(blocks == 1 && k::cd_busy(), "sync waiter blocks while busy"); }
    const auto state = saved(fsv);
    clock = first.at;
    scheduled.clear();
    fail = true;
    bool threw = false;
    try { jobs.at(first.job.kind)(first.job); } catch (const std::runtime_error &) { threw = true; }
    check(threw && reads == 1 && !stores && !callbacks && !completions && !wakes && scheduled.empty(),
          "failed staged job does not finish, dispatch or reschedule");
    check(std::equal(before_read.begin(), before_read.end(), iop::g_ram) && saved(fsv) == state, "failed staged job keeps RAM and saved state");
    // Explicit fixture re-invocation, not a newly invented production retry.
    fail = false; jobs.at(first.job.kind)(first.job); published(dst, offset, sectors * ps2::disc::kSector);
    check(reads == 2 && last_offset == offset && last_size == sectors * ps2::disc::kSector && scheduled.empty(), "one source read per attempt, no extra job");
    check(fsv ? completions == 1 && !callbacks && !wakes : callbacks == 1 && wakes == 1 && switches == 1 && !k::cd_busy(), "original completion/waiter ownership");
    for (const auto address : {0x801ffff1u, 0x007ffff1u, 0x1f800000u, 0x1f801c00u, 0xfffffff0u}) {
        clear(); k::install_cdvd(); k::install_cdvdfsv();
        iop::g_watch_hi = address == 0x801ffff1u ? 1 : 0;
        want(address, offset, ps2::disc::kSector);
        start(fsv, address, 1);
        const auto job = scheduled.back().job;
        scheduled.clear();
        if (address == 0x1f801c00u) {
            short_read = true;
            bool rejected = false;
            try { jobs.at(job.kind)(job); } catch (const std::runtime_error &) { rejected = true; }
            check(rejected && reads == 1 && !stores && routed.empty() && !completions && scheduled.empty(),
                  "short installed read never publishes, completes or retries a routed write");
            check(std::equal(before_read.begin(), before_read.end(), iop::g_ram), "short read leaves RAM intact");
            short_read = false;
        }
        const auto prior_reads = reads;
        jobs.at(job.kind)(job);
        published(address, offset, ps2::disc::kSector);
        check(reads == prior_reads + 1, "routed destination reads installed bytes exactly once per attempt");
    }
}
void overlapping_jobs() {
    auto &a = async_read;
    clear(); k::install_cdvd(); k::install_cdvdfsv();
    {
        std::lock_guard lock(a.mutex);
        a.owner = std::this_thread::get_id();
        a.enabled = true;
        a.entered = a.proceed = a.finished = a.fail = false;
    }
    constexpr auto offset = 31u * ps2::disc::kSector;
    constexpr auto slow_dst = 0x801ffff1u, fast_dst = 0x40001u;
    call("cdvdman", 37, {0x12340, 0, 0, 0});
    have_thread = true; waiter.id = 7;
    start(false, slow_dst, 2);
    call("cdvdman", 11);
    {
        std::unique_lock lock(a.mutex);
        check(a.cv.wait_for(lock, std::chrono::seconds(2), [&] { return a.entered; }), "first host read has the credit");
    }

    // Deliver FSV first to exercise independent ownership while CDVD is blocked.
    start(true, fast_dst, 1);
    check(scheduled.size() == 2 && scheduled[0].at == clock && scheduled[1].at == clock, "no size-based deadline for either request");
    want(fast_dst, offset, ps2::disc::kSector);
    clock = scheduled[1].at;
    jobs.at(scheduled[1].job.kind)(scheduled[1].job);
    published(fast_dst, offset, ps2::disc::kSector);
    check(reads == 1 && completions == 1 && !callbacks && !wakes && k::cd_busy(), "independent FSV only completes itself");

    before_read.assign(iop::g_ram, iop::g_ram + iop::kRamSize);
    want(slow_dst, offset, 2 * ps2::disc::kSector);
    {
        std::lock_guard lock(a.mutex);
        check(a.calls == 1 && !a.finished, "one host request remains in flight");
        a.proceed = true;
    }
    a.cv.notify_all();
    clock = scheduled[0].at;
    jobs.at(scheduled[0].job.kind)(scheduled[0].job);
    published(slow_dst, offset, 2 * ps2::disc::kSector);
    check(reads == 1 && completions == 1 && callbacks == 1 && wakes == 1 && switches == 1 && !k::cd_busy(),
          "original CDVD job alone publishes staged bytes and wakes its waiter and callback");
    a.enabled = false;
}

void host_overlap(bool remount, std::string_view route) {
    auto &a=async_read;
    a.owner=std::this_thread::get_id();
    constexpr std::uint32_t dst=0x801ffff1, ee=ps2::kRamSize-17, offset=31u*ps2::disc::kSector;
    const bool fsv=route!="cdvd", to_ee=route=="ee" || route=="stream";
    constexpr unsigned read_rpc=0x80000595u;
    for (unsigned mode=0; mode<3; ++mode) {
        clear(); k::install_cdvd(); k::install_cdvdfsv();
        std::fill_n(ps2::g_ram+ee-1,18,0xa5);
        {
            std::lock_guard lock(a.mutex);
            a.enabled=true;
            a.entered=a.proceed=a.finished=false;
            a.fail=mode==1;
        }
        iop::g_watch_hi=1; // preserve scheduled-owner wrapped/watched writes
        if (!to_ee) want(dst,offset,ps2::disc::kSector);
        const auto calls=a.calls;
        if (!to_ee) start(fsv,dst,1);
        else {
            auto issue=[&](unsigned method,unsigned command) {
                const std::uint32_t args[4]={31,1,ee,command};
                std::memcpy(ps2::g_ram+0x100,args,sizeof args);
                return servers.at(read_rpc)(method,0x100,sizeof args,0x200,4,read_call);
            };
            if (route=="stream") check(issue(9,1) && !issue(9,2),"original EE stream start/read contract");
            else check(!issue(1,0),"EE RPC stays pending");
        }
        check(scheduled.size()==1 && scheduled.front().at==clock && !reads && !stores,
              "worker must leave exact guest due job and untouched RAM");
        const auto edge=scheduled.front();
        {
            std::unique_lock lock(a.mutex);
            check(a.cv.wait_for(lock,std::chrono::seconds(2),[&] { return a.entered; }),
                  "host read did not start before the guest ran its due job");
            check(a.calls==calls+1 && !a.finished && std::equal(before_read.begin(),before_read.end(),iop::g_ram),
                  "worker published or altered guest memory");
        }
        check(std::all_of(ps2::g_ram+ee-1,ps2::g_ram+ee+17,[](auto value) {return value==0xa5;}),
              "even a clipped EE publication waits for the original job");
        if (mode==0) {
            auto unrelated=edge.job;++unrelated.c;
            check(!k::cdvd::Media::ahead.take(unrelated),"a different destination cannot steal the worker result");
            unrelated=edge.job;++unrelated.rpc;
            check(!k::cdvd::Media::ahead.take(unrelated),"a different RPC cannot steal the worker result");
            unrelated=edge.job;unrelated.kind=unrelated.kind==k::kJobCdRead?k::kJobFsvRead:k::kJobCdRead;
            check(!k::cdvd::Media::ahead.take(unrelated),"a different job kind cannot steal the worker result");
        }
        if (mode==2 && remount) ++a.mount;
        if (mode==2 && !remount) {
            const auto bytes=saved(false);
            ps2::state::Reader reader(bytes.data(),bytes.size());
            k::cdvd_state(reader); // guest queue separately restores the exact old job
        }
        // Prove stale ownership doesn't wait on the still-blocked worker.
        if (mode>=2) {
            clock=edge.at;
            jobs.at(edge.job.kind)(edge.job);
            check(reads==1 && !k::cd_busy(), "stale or restored job did not use original due reader");
        }
        {
            std::unique_lock lock(a.mutex);
            a.proceed=true;
            a.cv.notify_all();
            check(a.cv.wait_for(lock,std::chrono::seconds(2),[&] { return a.finished; }), "controlled host read stalled");
        }
        if (mode<2) {
            clock=edge.at;
            bool failed=false;
            try { jobs.at(edge.job.kind)(edge.job); } catch (const std::runtime_error &) { failed=true; }
            if (mode==1)
                check(failed && (fsv || k::cd_busy()) && !reads && !stores && !completions &&
                      std::equal(before_read.begin(),before_read.end(),iop::g_ram),
                      "failed worker read must reach original job with no RAM/callback side effects");
            else check(!failed && !reads && !k::cd_busy(), "ready worker bytes did not avoid due I/O");
        }
        if (mode!=1 && !to_ee) published(dst,offset,ps2::disc::kSector);
        if (to_ee) {
            check(ps2::g_ram[ee-1]==0xa5,"EE staged read corrupted its start guard");
            for (unsigned i=0;i<17;++i)
                check(ps2::g_ram[ee+i]==(mode==1?0xa5:pattern(offset+i)),"exact clipped EE payload");
        }
        if (fsv) check(completions==unsigned(mode!=1),"FSV completes exactly once after read success");
        // Put restore/remount last; the canceled worker may briefly retain
        // its one credit after delivery. Let it dispose before the next test.
        a.enabled=false;
    }
}

void named_movie_io() {
    using namespace ps2;
    namespace movie=ps2::at1_movie_read_source;
    clear(); k::install_cdvd(); k::install_cdvdfsv(); movie::reset();
    namespace file=ps2::at1_movie_file;
    using namespace std::chrono_literals;
    constexpr std::uint32_t request=0x8e8418, dst=0x1900000, sector=disc::kSector, path=0x101000;
    copy_to_ram(path,"TEST.SFD",9);
    const auto invoke=[](auto fn, unsigned handle, unsigned count=0, unsigned buffer=0) {
        ps2::Cpu cpu{};
        cpu.r[4].w[0]=handle;
        cpu.r[5].w[0]=count;
        cpu.r[6].w[0]=buffer;
        fn(cpu);
        return cpu.r[2].w[0];
    };
    const auto issue=[&](unsigned lsn,unsigned count,unsigned to,unsigned sender) {
        movie::select_request(sender);
        const std::uint32_t args[]={lsn,count,to,0};
        std::memcpy(ps2::g_ram+0x100,args,sizeof args);
        check(!servers.at(0x80000595u)(1,0x100,sizeof args,0x200,4,read_call),"source uses original asynchronous N01");
        check(scheduled.back().at==clock,"movie read is eligible at the first dispatch");
        return scheduled.back().job.d;
    };
    const auto dispatch=[] {
        const auto edge=scheduled.front();
        scheduled.erase(scheduled.begin());
        clock=edge.at;
        jobs.at(edge.job.kind)(edge.job);
    };
    const auto deliver=[&] {
        const auto acks=completions;
        const auto limit=std::chrono::steady_clock::now()+2s;
        do {
            check(!scheduled.empty() && std::chrono::steady_clock::now()<limit,"movie job lost or stuck");
            dispatch();
            if (completions==acks) std::this_thread::yield();
        } while (completions==acks);
        check(completions==acks+1,"movie command acknowledged more than once");
    };
    struct Gate {
        std::promise<void> entered, release;
        std::atomic_uint calls{};
    };
    auto gate=std::make_shared<Gate>();
    auto broken=std::make_shared<std::atomic<bool>>(false);
    named_movie={async_read.mount,4*sector,[broken,gate](std::uint64_t pos,void *out,std::size_t n) {
        if (++gate->calls==1) {
            gate->entered.set_value();
            if (gate->release.get_future().wait_for(5s)!=std::future_status::ready)
                throw std::runtime_error("owner blocked on cold movie read");
        }
        std::memset(out,0xf0+pos/disc::kSector,n);
        if(broken->load())throw std::runtime_error("short named file");
    }};
    const auto slot=invoke(file::open_source,path);
    check(slot && file::source_slot(slot),"retail movie descriptor was not admitted");
    std::memcpy(ps2::g_ram+slot+28,&request,sizeof request);
    const auto bind=[&](unsigned count) {
        const unsigned extent[]={101,count,dst};
        std::memcpy(ps2::g_ram+request+8,extent,sizeof extent);
        movie::bind(slot,request,"TEST.SFD",named_movie,100,101,count,dst);
    };
    // A held N01 must yield a slice with the original grant still in the
    // scheduler. Neither the retry nor serialization can consume the bytes.
    bind(1);
    ps2::g_ram[dst]=0x55;
    const auto held=issue(101,1,dst,request);
    check(gate->entered.get_future().wait_for(2s)==std::future_status::ready,"SFD worker did not start");
    for (unsigned i=0;i<2;++i) {
        dispatch();
        check(scheduled.size()==1 && scheduled.front().job.d==held && scheduled.front().at>clock &&
              movie::busy() && !completions && ps2::g_ram[dst]==0x55,"cold SFD did not yield intact");
    }
    state::Writer pending; movie::state(pending);
    gate->release.set_value();
    deliver();
    check(!movie::busy() && scheduled.empty() && gate->calls==1 && ps2::g_ram[dst]==0xf1,
          "SFD retry duplicated storage or missed publication");
    bind(2);
    const auto competing_slot = slot - 72;
    std::memcpy(ps2::g_ram+competing_slot+28,&request,sizeof request);
    bool second_owner_rejected = false;
    try { movie::bind(competing_slot,request,"TEST.SFD",named_movie,100,101,2,dst); }
    catch(const std::runtime_error &) { second_owner_rejected = true; }
    check(second_owner_rejected,"one retail CRI descriptor cannot be borrowed by two movie slots");
    movie::cancel(competing_slot);
    movie::discard(competing_slot);
    check(issue(101,1,dst,0)==0,"identical generic command cannot steal movie ownership");
    deliver();
    check(reads==1,"generic command uses ordinary disc");
    std::fill_n(ps2::g_ram+dst,2*sector,0xa5);
    check(issue(101,1,0x30000000u+dst,request)!=0,"authenticated command claims first subread");
    check(ps2::g_ram[dst]==0xa5,"staging never publishes EE bytes before device grant");
    deliver();
    check(ps2::g_ram[dst]==0xf1 && ps2::g_ram[dst+sector]==0xa5 && movie::busy(),
          "only issued bytes come from the named file-relative range");
    const auto token=issue(102,1,dst+sector,request);
    state::Writer saved_request;movie::state(saved_request);
    auto restore=[&] {state::Reader s(saved_request.out.data(),saved_request.out.size());movie::state(s);};
    const auto device=saved(false);
    state::Reader device_state(device.data(),device.size());k::cdvd_state(device_state);
    scheduled.front().job.d=token+1;
    bool rejected=false;
    try {restore();}catch(const std::runtime_error &){rejected=true;}
    check(rejected,"checkpoint rejects an orphaned or retargeted IOP job");
    scheduled.front().job.d=token;
    const std::string original="TEST.SFD", other="COPY.SFD";
    const auto name=std::search(saved_request.out.begin(),saved_request.out.end(),original.begin(),original.end());
    check(name!=saved_request.out.end(),"fixture serializes the expected file binding");
    std::copy(other.begin(),other.end(),name);
    rejected=false;
    try {restore();}catch(const std::runtime_error &){rejected=true;}
    check(rejected,"checkpoint cannot alias another named file at the same optical sector");
    check(!movie::busy(),"rejected checkpoint binding leaves no partial movie owner");
    std::copy(original.begin(),original.end(),name);
    restore();
    deliver();
    check(ps2::g_ram[dst+sector]==0xf2 && reads==1 && !movie::busy(),"restored job reads same named source at original due edge");

    // A stopped request can still be owned by the actual IOP queue when the
    // game reuses the same CRI node, destination and file slot for a new read.
    bind(1);
    const auto stale=issue(101,1,dst,request);
    movie::discard(slot);
    check(movie::busy(),"canceled IOP completion retains its identity");
    bind(1);
    check(issue(101,1,dst,request)!=stale,"reused slot and descriptor get a distinct command");
    state::Writer canceled;movie::state(canceled);
    state::Reader read_canceled(canceled.out.data(),canceled.out.size());movie::state(read_canceled);
    ps2::g_ram[dst]=0x11;
    const auto acks=completions;
    deliver();
    check(ps2::g_ram[dst]==0x11 && completions==acks+1,"canceled completion signals original RPC without touching reused RAM");
    deliver();
    check(ps2::g_ram[dst]==0xf1 && !movie::busy() && completions==acks+2,"new owner publishes exactly once");
    bind(1);
    movie::cancel(slot);
    check(issue(101,1,dst,request)!=0,"late N01 during the retail stop loop still has its canceled owner");
    ps2::g_ram[dst]=0x22;
    deliver();
    check(ps2::g_ram[dst]==0x22 && reads==1,"pre-launch cancellation never reads a generic LBA or publishes bytes");
    *broken=true;
    bind(1);issue(101,1,dst,request);
    ps2::g_ram[dst]=0x44;
    deliver();
    check(servers.at(0x80000593u)(4,0,0,0x200,4,read_call) && ps2::load<std::uint32_t>(ps2::g_ram+0x200)==0x30 &&
          ps2::g_ram[dst]==0x44 && !movie::busy() && reads==1,"failed named source reports original drive error without partial guest bytes");
    *broken=false;
    bind(1);issue(101,1,dst,request);++async_read.mount;deliver();
    check(ps2::g_ram[dst]==0x44 && reads==1 && !movie::busy() && k::disc_error()==0x30,
          "remount reports a drive error without substituting generic disc bytes");
    file::release_source(slot);

    // Check the direct DVCI transport too, without requiring a private SFD.
    auto direct=std::make_shared<Gate>();
    named_movie={async_read.mount,sector,[direct](std::uint64_t,void *out,std::size_t n) {
        direct->entered.set_value();
        if (direct->release.get_future().wait_for(5s)!=std::future_status::ready)
            throw std::runtime_error("DVCI pump joined the worker");
        std::memset(out,0x33,n);
    }};
    const auto handle=invoke(file::open,path);
    check(handle && invoke(file::read,handle,1,dst)==1,"direct read not accepted");
    check(direct->entered.get_future().wait_for(2s)==std::future_status::ready,"DVCI worker did not start");
    invoke(file::pump,0);
    check(file::has_pending_reads() && invoke(file::status,handle)==2 && !invoke(file::tell,handle) &&
          !invoke(file::completed_bytes,handle) && ps2::g_ram[dst]==0x44,"cold DVCI pump advanced the decoder");
    direct->release.set_value();
    const auto limit=std::chrono::steady_clock::now()+2s;
    while (file::has_pending_reads() && std::chrono::steady_clock::now()<limit) {
        invoke(file::pump,0);
        std::this_thread::yield();
    }
    check(invoke(file::status,handle)==1 && invoke(file::tell,handle)==1 &&
          invoke(file::completed_bytes,handle)==sector && ps2::g_ram[dst]==0x33,"missing direct completion");
    file::reset();
    named_movie={};
}
}
int main(int argc, char **argv) {
    try {
        // A remount cancels delivery, not the underlying read. Give the movie
        // cancellation case its own process: the next scenario requires an
        // unoccupied staging lane, not just an empty guest queue.
        if (argc==2 && std::string_view(argv[1])=="movie") {
            fixture::named_movie_io();
            std::cout << "{\"case\":\"movie-read-publication\",\"checks\":" << fixture::checks << "}\n";
            return 0;
        }
        fixture::boundaries(); fixture::ioman(); fixture::asynchronous(false); fixture::asynchronous(true);
        fixture::disc_clock_reply(); fixture::stream_checkpoint(); fixture::file_search_observation();
        fixture::ee_cache_publication();
        fixture::overlapping_jobs();
        fixture::host_overlap(argc>1 && std::string_view(argv[1])=="remount",argc>2?argv[2]:"cdvd");
        std::cout << "{\"case\":\"iop-read-publication\",\"consumers\":3,\"checks\":" << fixture::checks << "}\n";
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
