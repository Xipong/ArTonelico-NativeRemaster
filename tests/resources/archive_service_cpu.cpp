#include "at1_archive_io.hpp"
#include "iop/read_deadline.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"
#include "ps2/state.hpp"

#include "at1_pack_members.hpp"
#include <fstream>
#include <map>
#include <array>
#include <chrono>
#include <utility>
#include <atomic>
#include <future>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ps2;
constexpr std::string_view name = "fpack/fixture.fp";
std::vector<std::uint8_t> payload{4,5,6,7,8,9,10};
constexpr unsigned ordinal = 17, row = 0xacd688, base_field = 0xacd664;
constexpr unsigned scratch_name = 0x1201000, alt_name = 0x1201100, stack = 0x1300000;
constexpr unsigned bytes_out = 0x1500000, destination = 0x1601000, ret = 0x1025a0;
constexpr unsigned ready = 0x10000;
std::atomic<unsigned> reads{};
std::uint64_t device_time{};
constexpr std::uint32_t gp=0xa7ea70;
std::uint64_t mount{1};
bool transfer_needed = true, read_error{};
std::shared_future<void> storage_gate;
std::shared_ptr<void> source_owner;

void check(bool condition, const char *why) {
    if (!condition) throw std::runtime_error(why);
}
}

namespace ps2 {
void sync_iop() {}
namespace iop::kernel {
std::uint64_t now() { return device_time; }
std::uint64_t usec_to_cycles(std::uint64_t us) { return us; }
}
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
#define LOAD(T,N) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected MMIO read"); }
LOAD(std::uint8_t,8) LOAD(std::uint16_t,16) LOAD(std::uint32_t,32) LOAD(std::uint64_t,64)
#undef LOAD
#define STORE(T,N) void slow_st##N(std::uint32_t,T) { throw std::runtime_error("unexpected MMIO write"); }
STORE(std::uint16_t,16) STORE(std::uint32_t,32) STORE(std::uint64_t,64)
#undef STORE
bool preempt(Cpu &) { throw std::runtime_error("unexpected scheduler in fixture"); }
std::optional<disc::ArchiveMember> disc::archive_member(std::string_view requested) {
    if (requested != name) return {};
    return ArchiveMember{ordinal, static_cast<std::uint32_t>(payload.size())};
}
bool disc::native_read_current(std::uint64_t generation) { return generation == mount; }
disc::ArchiveRead disc::prepare_archive_read(ArchiveMember member) {
    check(member.ordinal == ordinal && member.bytes == payload.size(), "incorrect named resource selection");
    return {mount, [gate = storage_gate, fail = read_error, pin = std::exchange(source_owner, {})] {
        ++reads;
        if (gate.valid()) gate.wait();
        if (fail) throw std::runtime_error("simulated named archive read failure");
        return std::make_shared<const std::vector<std::uint8_t>>(payload.begin(), payload.end());
    }};
}
}

namespace gen {
using namespace ps2;
void unit_0001(Cpu &c, std::uint32_t entry, std::uint32_t) {
    if (entry == 104) {
        st32(c.r[5].w[0], transfer_needed);
        c.r[2].d[0] = destination;
    } else if (entry == 135) {
        c.r[2].d[0] = 0;
    } else throw std::runtime_error("named request reached guest device/cache completion");
    c.pc = c.r[31].w[0];
}
void unit_00A8(Cpu &c, std::uint32_t entry, std::uint32_t) {
    check(entry == 34, "unexpected stock update call");
    c.pc = c.r[31].w[0];
}
void unit_00A7(Cpu &, std::uint32_t, std::uint32_t) { throw std::runtime_error("named request reached FILEIO"); }
void unit_0090(Cpu &, std::uint32_t, std::uint32_t) { throw std::runtime_error("named request flushed virtual cache"); }
#include "archive_service_aot.inc"
}

namespace {
Cpu caller(bool async = false) {
    Cpu cpu{};
    cpu.budget = 50000;
    set32(cpu.r[4], scratch_name);
    set32(cpu.r[5], bytes_out);
    set32(cpu.r[6], async);
    set32(cpu.r[28], gp);
    set32(cpu.r[29], stack);
    set32(cpu.r[31], ret);
    return cpu;
}

unsigned cache_sectors() { return (payload.size()+disc::kSector-1)/disc::kSector; }

void reset_cache() {
    std::memcpy(g_ram + scratch_name, name.data(), name.size());
    st32(0x3e6d88 + 12 * ordinal + 8, payload.size());
    st32(row, scratch_name);
    st16(row + 10, 0);
    st32(row + 12, cache_sectors());
    st32(row + 20, payload.size());
    st32(base_field, destination);
    fill_ram(destination, 0xa5, payload.size()+1);
    st32(gp-32464,1);
    transfer_needed = true;
}

void request(bool async = false) {
    auto cpu = caller(async);
    gen::unit_0000(cpu, 384, 0);
    check(cpu.pc == ret && cpu.r[2].d[0] == destination && ld32(bytes_out) == payload.size(),
          "cached-member caller did not receive its allocated destination and size");
}

void check_published() {
    check(ld32(row + 12) == (ready | cache_sectors()) && std::memcmp(g_ram + destination, payload.data(), payload.size()) == 0 &&
          ld8(destination + payload.size()) == 0xa5, "ready state or resource extent changed");
}
}

int main(int argc, char **argv) try {
    check(argc == 3, "retail load segment and address required");
    std::ifstream segment(argv[1], std::ios::binary | std::ios::ate);
    const auto size = segment.tellg();
    const auto base = std::stoul(argv[2]);
    check(size > 0 && base < kRamSize && std::uint64_t(size) <= kRamSize - base, "retail segment bounds");
    segment.seekg(0);
    check(bool(segment.read(reinterpret_cast<char *>(g_ram + base), size)), "retail segment read");
    constexpr unsigned pending_pixel = 0x1700000;
    bool materialized = false;
    defer_ram_write(pending_pixel, 1, [&](std::uint8_t *bytes) {
        bytes[0] = 0x53;
        materialized = true;
    });
    const auto resolved = at1_archive_io::resolve({}, scratch_name);
    check(resolved.root_name == scratch_name && !materialized,
          "archive filename lookup joined an unrelated framebuffer write");
    check(ld8(pending_pixel) == 0x53 && materialized, "pending framebuffer byte was not observable");
    std::map<std::string_view, std::pair<unsigned, unsigned>> first;
    unsigned records = 0;
    for (unsigned pack = 0; pack < 671; ++pack) {
        const auto descriptor = 0x409da8 + 12 * pack;
        const auto table = ld32(descriptor + 4);
        for (unsigned i = 0; i < ld32(descriptor + 8); ++i) {
            const auto entry = table + 12 * i, address = ld32(entry);
            const auto [expected, inserted] = first.try_emplace(
                reinterpret_cast<const char *>(g_ram + address), entry, pack);
            auto cpu = caller();
            set32(cpu.r[4], address);
            gen::unit_0000(cpu, 345, 0);
            check(cpu.r[2].w[0] == expected->second.first && ld32(bytes_out) == expected->second.second &&
                  cpu.pc == ret && cpu.r[29].w[0] == stack, "retail FP lookup or duplicate ordering");
            ++records;
        }
    }
    check(records == 9030 && first.size() == 8021, "incomplete retail FP directory");
    auto miss = caller();
    st32(bytes_out, 0xfeed);
    gen::unit_0000(miss, 345, 0);
    check(!miss.r[2].w[0] && ld32(bytes_out) == 0xfeed && miss.pc == ret, "missing FP lookup changed output");
    reset_cache();
    auto c = caller();
    gen::unit_0000(c, 342, 0);
    check(c.pc == ret && c.r[2].d[0] == 0x3e6d88 + 12 * ordinal && reads == 0,
          "lookup did not preserve the current guest descriptor contract");
    c = caller();
    set32(c.r[4], alt_name);
    gen::unit_0000(c, 384, 0);
    check(c.pc == ret && c.r[2].d[0] == 0 && ld32(bytes_out) == 0 && reads == 0,
          "missing archive member allocated or exposed a result");
    request();
    check_published();
    transfer_needed = false;
    request();
    check(reads == 1, "resident borrower triggered an unnecessary read");

    // Destruction of the previous mounted source may close files and free
    // resident members. A new request can enter the existing slot before
    // that teardown finishes; its transfer still waits for the real worker.
    reset_cache();
    std::promise<void> retiring, resume;
    auto gate = resume.get_future();
    source_owner = std::shared_ptr<void>(nullptr, [&](void *) {
        retiring.set_value();
        gate.wait();
    });
    request(true);
    at1_archive_io::wait();
    check_published();
    retiring.get_future().get();
    reset_cache();
    auto next = std::async(std::launch::async, [] { request(true); });
    const auto admitted = next.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
    resume.set_value();
    next.get();
    at1_archive_io::wait();
    check_published();
    check(admitted, "new RPK admission waited for retirement of a completed mount");

    reset_cache();
    std::promise<void> blocked;
    storage_gate = blocked.get_future().share();
    request(true);
    c = caller();
    gen::unit_0000(c, 363, 0);
    check(c.pc == ret && c.r[2].d[0] == 1 && ld32(row + 12) == 1 && ld8(destination) == 0xa5,
          "async update did not report the real wait without exposing partial data");
    ++device_time;
    at1_archive_io::service_device();
    state::Writer checkpoint;
    at1_archive_io::source_state(checkpoint);
    check(checkpoint.out.size() == 34, "unexpected archive checkpoint extent");
    at1_archive_io::reset();
    ++mount;
    blocked.set_value();
    storage_gate = {};
    state::Reader restored(checkpoint.out.data(), checkpoint.out.size());
    at1_archive_io::source_state(restored);
    device_time+=599;
    check(at1_archive_io::poll() && ld8(destination)==0xa5,"restored read completed before its original deadline");
    ++device_time;
    check(at1_archive_io::poll(),"archive poll took over the device service");
    at1_archive_io::service_device();
    check(!at1_archive_io::poll(),"restore did not grant at the saved guest deadline");
    c = caller();
    gen::unit_0000(c, 381, 0);
    check(c.pc == ret && !at1_archive_io::busy(), "cache barrier did not finish the reissued named read");
    check_published();

    reset_cache();
    request(true);
    st32(row, alt_name);
    c = caller();
    gen::unit_0000(c, 363, 0);
    check(c.pc == ret && c.r[2].d[0] == 0 && ld8(destination) == 0xa5 && ld32(row + 12) == 1,
          "retired borrower received a stale completion");

    // A CRI member spans three physical commands. Even with the whole host
    // payload resident the guest observes each 512-sector grant in order.
    payload.resize((1024+18)*disc::kSector-17,0x35);
    reset_cache();
    std::promise<void> resident;
    source_owner=std::shared_ptr<void>(nullptr,[&](void *){ resident.set_value(); });
    request(true);
    resident.get_future().get();
    check(at1_archive_io::poll(),"archive poll submitted a sector command");
    at1_archive_io::service_device();
    const auto full_chunk=iop::kernel::cdvdfsv_read_cycles(512);
    device_time+=full_chunk-1;
    at1_archive_io::service_device();
    check(at1_archive_io::poll() && ld8(destination)==0xa5,"resident member published ahead of first chunk");
    ++device_time;
    at1_archive_io::service_device();
    check(at1_archive_io::poll(),"second CRI chunk missing");
    state::Writer middle;
    at1_archive_io::source_state(middle);
    at1_archive_io::reset();
    device_time+=8000;
    state::Reader load_middle(middle.out.data(),middle.out.size());
    at1_archive_io::source_state(load_middle);
    device_time+=full_chunk;
    at1_archive_io::service_device();
    check(at1_archive_io::poll(),"restored CRI lost the final chunk");
    device_time+=iop::kernel::cdvdfsv_read_cycles(18);
    at1_archive_io::service_device();
    check(!at1_archive_io::poll(),"final CRI grant missing");
    check_published();

    // A direct 0x101FE0 command admits the full extent before source return.
    // At its due time a late host read may delay wall time only.
    reset_cache();
    st32(gp-32464,0);
    std::promise<void> slow;
    storage_gate=slow.get_future().share();
    request(true);
    device_time+=iop::kernel::cdvdfsv_read_cycles(cache_sectors())-1;
    check(at1_archive_io::poll() && ld8(destination)==0xa5,"direct read admitted early");
    ++device_time;
    auto observing=std::async(std::launch::async,[] { return at1_archive_io::poll(); });
    const auto waiting=observing.wait_for(std::chrono::milliseconds(20));
    slow.set_value();
    check(!observing.get() && waiting==std::future_status::timeout,"host delay changed guest completion");
    check_published();
    storage_gate={};

    // v59 may contain an active movie followed by the original RPK section.
    // A v59 RPK reader consumes no appended fields and grants on first pump.
    payload.resize(7);
    reset_cache();
    request(true);
    state::Writer old;
    old.format_version=59;
    at1_archive_io::source_state(old);
    check(old.out.size()==21,"changed active v59 RPK layout");
    at1_archive_io::reset();
    state::Reader load_old(old.out.data(),old.out.size());
    load_old.format_version=59;
    at1_archive_io::source_state(load_old);
    check(!at1_archive_io::poll(),"legacy pending archive was restarted at a new device deadline");
    check_published();

    reset_cache();
    read_error = true;
    request(true);
    try { at1_archive_io::wait(); }
    catch (const std::runtime_error &) {
        check(!at1_archive_io::busy() && ld8(destination) == 0xa5 && ld32(row + 12) == 1,
              "failed archive read published a partial result");
        std::cout << "Named archive AOT lookup, sync/cache hit, async wait, restore, retirement and error verified\n";
        return 0;
    }
    throw std::runtime_error("archive read failure was lost");
} catch (const std::exception &error) {
    at1_archive_io::reset();
    std::cerr << error.what() << '\n';
    return 1;
}
