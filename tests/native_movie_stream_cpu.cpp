// Verify CRI's original request and pump boundary with the actual installed file.
#include "fixtures/ram_probe.hpp"
#include "at1_movie_file.hpp"
#include "at1_game_data_layout.hpp"
#include "iop/kernel.hpp"
#include "ps2/disc.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <semaphore>
#include <stdexcept>
#include <thread>
#include <vector>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace movie = ps2::at1_movie_file;
namespace disc = ps2::disc;

namespace ps2::at1_archive_io { void service_device() {} }

namespace ps2::iop::kernel {
std::uint64_t test_cycles = 0;
std::uint64_t now() { return test_cycles; }
std::uint64_t usec_to_cycles(std::uint64_t us) { return us * 36864 / 1000; }
}
namespace clock_source = ps2::iop::kernel;

#define AT1_FIXTURE_ABORT_MMIO
#include "fixtures/ee_ram_only.hpp"
namespace ps2 {
void sync_iop() {}
std::uint64_t rtc_seconds() { return 0; }
}

namespace {
constexpr std::uint32_t path_at = 0x1000, return_to = 0x1234, scratch = 0x180000;
constexpr std::uint32_t read_mode = 0x8e9dd4;
constexpr std::uint8_t blank = 0xa5;
std::atomic_bool watching{}, fail_read{};
std::atomic_uint opening_reads{};
std::atomic_uint gate_at_read{};
std::binary_semaphore worker_held{0}, release_worker{0};
std::atomic_bool watch_retiring_fd{};
std::atomic_int retiring_fd{-1};
std::binary_semaphore mount_retiring{0}, release_mount{0};
struct stat opening_file{};

std::uint32_t call(void (*function)(ps2::Cpu &), std::uint32_t a0, std::uint32_t a1 = 0,
                   std::uint32_t a2 = 0) {
    ps2::Cpu cpu{};
    cpu.r[4].w[0] = a0;
    cpu.r[5].w[0] = a1;
    cpu.r[6].w[0] = a2;
    cpu.r[31].w[0] = return_to;
    function(cpu);
    assert(cpu.pc == return_to);
    return cpu.r[2].w[0];
}

std::uint32_t path(const std::string &name) {
    ps2::copy_to_ram(path_at, name.c_str(), name.size() + 1);
    return path_at;
}

std::int32_t move(std::uint32_t file, std::int32_t offset, std::uint32_t origin = 0) {
    return static_cast<std::int32_t>(call(movie::seek, file, offset, origin));
}

void complete(std::uint32_t file, unsigned status) {
    clock_source::test_cycles += clock_source::cdvdfsv_read_cycles(ps2::kRamSize / disc::kSector);
    call(movie::pump, 0);
    assert(call(movie::status, file) == status);
}

void untouched(std::uint32_t at, std::size_t n) {
    assert(std::all_of(ps2::g_ram + at, ps2::g_ram + at + n, [](auto byte) { return byte == blank; }));
}

void check_admission(bool expected) {
    bool ready = true;
    try { disc::require_installed_game(); }
    catch (const std::runtime_error &) { ready = false; }
    assert(ready == expected);
    ready = true;
    try { assert(call(movie::require_game, 0) == 0); }
    catch (const std::runtime_error &) { ready = false; }
    assert(ready == expected);
}

void check_source_slots(std::uint32_t bytes) {
    constexpr std::uint32_t request = 0x8e8418;
    const auto first = call(movie::open_source, path_at);
    const auto second = call(movie::open_source, path_at);
    const auto sector = *disc::native_movie_sector("movie/AT_OP01.sfd");
    assert(first && second && first != second && movie::has_source_files());
    assert(movie::source_file(first, "movie/AT_OP01.sfd", sector).size == bytes);
    assert(ps2::ld8(first) == 1 && ps2::ld32(first + 8) == bytes / disc::kSector);
    assert(ps2::ld32(first + 32) == sector && ps2::ld32(first + 36) == bytes);
    ps2::Cpu cpu{};
    cpu.r[4].w[0] = second;
    cpu.r[5].w[0] = 1;
    cpu.r[6].w[0] = ps2::kRamSize - 1;
    assert(!movie::source_read(cpu) && ps2::ld8(second + 2) == 3);
    cpu.r[4].w[0] = first;
    cpu.r[6].w[0] = scratch;
    assert(movie::source_read(cpu) && !movie::has_pending_reads());
    ps2::st32(first + 28, request);
    ps2::st32(first + 16, 1);
    ps2::st32(first + 24, scratch);
    ps2::st32(request + 8, sector);
    ps2::st32(request + 12, 1);
    ps2::st32(request + 16, scratch);
    movie::bind_source_request(first, request);
    ps2::st8(first + 2, 2);
    cpu.r[6].w[0] = ps2::kRamSize - 1;
    assert(movie::source_read(cpu));
    assert(ps2::ld8(first + 2) == 2 && ps2::ld32(first + 28) == request);
    assert(ps2::ld32(first + 16) == 1 && ps2::ld32(first + 24) == scratch);
    bool rejected = false;
    try { movie::bind_source_request(second, request); }
    catch (const std::runtime_error &) { rejected = true; }
    assert(rejected);
    movie::cancel_source(first);
    movie::retire_source(first);
    ps2::state::Writer writer;
    movie::source_state(writer);
    movie::release_source(first);
    movie::release_source(second);
    assert(!movie::has_source_files());
    ps2::state::Reader reader(writer.out.data(), writer.out.size());
    movie::source_state(reader);
    assert(movie::source_slot(first) && movie::source_slot(second));
    assert(movie::source_file(second, "movie/AT_OP01.sfd", sector).size == bytes);
    movie::release_source(first);
    movie::release_source(second);
}

void check_service_boundary(std::uint32_t first, std::uint32_t second, bool late) {
    assert(move(first, 0) == 0 && move(second, 0) == 0);
    ps2::fill_ram(scratch, blank, 3 * disc::kSector);
    const auto start = clock_source::now();
    // The first future is certainly ready when the same worker reaches its
    // second pread. Alternatively, hold the first pread until its due service.
    gate_at_read = opening_reads + (late ? 1 : 2);
    assert(call(movie::read, first, 1, scratch) == 1);
    clock_source::test_cycles += 17;
    assert(call(movie::read, second, 2, scratch + disc::kSector) == 2);
    worker_held.acquire();
    assert(movie::has_pending_reads());
    const auto first_due = start + 14745 + 7372;
    const auto second_due = start + 17 + 14745 + 2 * 7372;
    clock_source::test_cycles = first_due - 1;
    call(movie::pump, 0);
    assert(call(movie::status, first) == 2 && call(movie::tell, first) == 0);
    assert(call(movie::completed_bytes, first) == 0 && call(movie::status, second) == 2);
    untouched(scratch, 3 * disc::kSector);
    clock_source::test_cycles = first_due;
    assert(call(movie::status, first) == 2);
    std::thread disk;
    if (late) disk = std::thread([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        release_worker.release();
    });
    call(movie::pump, 0);
    assert(clock_source::now() == first_due && call(movie::status, first) == 1);
    assert(call(movie::tell, first) == 1 && call(movie::completed_bytes, first) == disc::kSector);
    assert(ps2::ld32(scratch) == 0xba010000 && call(movie::status, second) == 2);
    untouched(scratch + disc::kSector, 2 * disc::kSector);
    if (late) disk.join();
    else release_worker.release();
    clock_source::test_cycles = second_due - 1;
    call(movie::pump, 0);
    assert(call(movie::status, second) == 2);
    clock_source::test_cycles = second_due;
    call(movie::pump, 0);
    assert(!movie::has_pending_reads() && call(movie::tell, second) == 2);
    assert(ps2::ld32(scratch + disc::kSector) == 0xba010000);
    gate_at_read = 0;
}

void check_overdue_restore(std::uint32_t file) {
    assert(move(file, 0) == 0);
    ps2::fill_ram(scratch, blank, disc::kSector);
    gate_at_read = opening_reads + 1;
    assert(call(movie::read, file, 1, scratch) == 1);
    worker_held.acquire();
    clock_source::test_cycles += clock_source::cdvdfsv_read_cycles(1) + 17;
    ps2::state::Writer checkpoint;
    movie::source_state(checkpoint);
    call(movie::stop, file);
    assert(!movie::has_pending_reads());
    ps2::state::Reader restore(checkpoint.out.data(), checkpoint.out.size());
    movie::source_state(restore);
    assert(movie::has_pending_reads() && call(movie::status, file) == 2);
    untouched(scratch, disc::kSector);
    release_worker.release();
    call(movie::pump, 0);
    assert(call(movie::status, file) == 1 && ps2::ld32(scratch) == 0xba010000);
    gate_at_read = 0;
}

void check_packet(std::uint32_t file, std::uint32_t offset, std::uint32_t sectors,
                  std::uint32_t dst, std::ifstream &oracle, bool restore) {
    assert(call(movie::tell, file) == offset);
    std::vector<std::uint8_t> expected(sectors * disc::kSector);
    assert(oracle.read(reinterpret_cast<char *>(expected.data()), expected.size()));
    ps2::fill_ram(dst - 1, blank, expected.size() + 2);
    const auto calls = opening_reads.load();
    assert(call(movie::read, file, sectors, dst) == sectors);
    assert(call(movie::status, file) == 2 && call(movie::completed_bytes, file) == 0);
    assert(call(movie::tell, file) == offset && call(movie::read, file, 1, scratch) == 0);
    untouched(dst - 1, expected.size() + 2);
    if (restore) {
        const auto duration = clock_source::cdvdfsv_read_cycles(sectors);
        clock_source::test_cycles += duration / 2;
        ps2::state::Writer checkpoint;
        movie::source_state(checkpoint);
        call(movie::stop, file);
        assert(!movie::has_pending_reads() && call(movie::status, file) == 0);
        auto reject = [&](std::size_t from_end, const auto &value) {
            auto damaged = checkpoint.out;
            std::memcpy(damaged.data() + damaged.size() - from_end, &value, sizeof value);
            ps2::state::Reader invalid(damaged.data(), damaged.size());
            bool refused = false;
            try { movie::source_state(invalid); }
            catch (const std::runtime_error &) { refused = true; }
            assert(refused && !movie::has_pending_reads());
        };
        // The only active file occupies the last slot. Its range and
        // remaining time are the final fields in this source section.
        reject(8, duration + 1);
        reject(12, std::uint32_t{0});
        reject(20, std::uint32_t{disc::kSector});
        ps2::fill_ram(dst, blank, expected.size());
        clock_source::test_cycles += 1000;
        ps2::state::Reader state(checkpoint.out.data(), checkpoint.out.size());
        movie::source_state(state);
        clock_source::test_cycles += duration - duration / 2 - 1;
        call(movie::pump, 0);
        assert(call(movie::status, file) == 2);
        untouched(dst - 1, expected.size() + 2);
        ++clock_source::test_cycles;
        call(movie::pump, 0);
        assert(call(movie::status, file) == 1);
    }
    complete(file, 1);
    assert(opening_reads >= calls + 1);
    assert(call(movie::tell, file) == offset + sectors);
    assert(call(movie::completed_bytes, file) == expected.size());
    assert(call(movie::control, file, 201) == expected.size());
    assert(std::equal(expected.begin(), expected.end(), ps2::g_ram + dst));
    untouched(dst - 1, 1);
    untouched(dst + expected.size(), 1);
}

void check_lifecycle(std::uint32_t file, std::uint32_t bytes) {
    const auto end = bytes / disc::kSector;
    assert(move(file, -1, 2) == static_cast<int>(end - 1));
    ps2::fill_ram(scratch, blank, 3 * disc::kSector);
    assert(call(movie::read, file, 3, scratch) == 1);
    complete(file, 1);
    assert(call(movie::completed_bytes, file) == disc::kSector);
    untouched(scratch + disc::kSector, 2 * disc::kSector);
    assert(call(movie::read, file, 0, scratch) == 0 && call(movie::completed_bytes, file) == disc::kSector);
    const auto calls = opening_reads.load();
    assert(call(movie::read, file, 3, scratch) == 0 && call(movie::status, file) == 2);
    complete(file, 1);
    assert(call(movie::completed_bytes, file) == 0 && opening_reads == calls);
    assert(move(file, -int(end) - 1, 1) == 0 && move(file, INT32_MAX) == static_cast<int>(end));
    assert(move(file, -1, 2) == static_cast<int>(end - 1));
    ps2::st32(read_mode, 1);
    // 0x3B3BF8 records the requested count at +20, 0x3B3C1C returns
    // the admitted count at +16; the two differ at EOF.
    assert(call(movie::read, file, 3, scratch) == 1 && call(movie::status, file) == 1);
    assert(call(movie::completed_bytes, file) == 3 * disc::kSector && call(movie::tell, file) == end);
    assert(call(movie::read, file, 3, scratch) == 0 && call(movie::status, file) == 1);
    assert(call(movie::completed_bytes, file) == 3 * disc::kSector && call(movie::tell, file) == end);
    ps2::st32(read_mode, 0);

    assert(move(file, 0) == 0);
    fail_read = true;
    ps2::fill_ram(scratch, blank, 2 * disc::kSector);
    assert(call(movie::read, file, 2, scratch) == 2);
    complete(file, 3);
    untouched(scratch, 2 * disc::kSector);
    assert(call(movie::completed_bytes, file) == 0 && call(movie::tell, file) == 0);
    fail_read = false;
    assert(call(movie::stop, file) == 0 && call(movie::status, file) == 0);
    assert(call(movie::read, file, 2, ps2::kRamSize - 1) == 0 && call(movie::status, file) == 3);
    assert(call(movie::read, file, 2, scratch) == 2);
    assert(call(movie::close, file) == 0 && call(movie::status, file) == 0);
    assert(call(movie::open, path("movie/AT_OP01.sfd")) == file);
    call(movie::pump, 0);
    assert(call(movie::status, file) == 0 && call(movie::tell, file) == 0);
    untouched(scratch, 2 * disc::kSector);
}

void check_admission_during_mount_retirement(const std::filesystem::path &root) {
    using namespace std::chrono_literals;
    const auto old = call(movie::open, path("movie/AT_OP01.sfd"));
    assert(old);
    ps2::fill_ram(scratch, blank, 2 * disc::kSector);
    watching = true;
    watch_retiring_fd = true;
    gate_at_read = opening_reads + 1;
    assert(call(movie::read, old, 1, scratch) == 1);
    assert(worker_held.try_acquire_for(5s));
    watch_retiring_fd = false;
    gate_at_read = 0;
    watching = false;
    // The executing read now owns the last reference to the old mount.
    assert(call(movie::close, old) == 0);
    assert(disc::open((root / "disc.at1layout").string()));
    const auto current = call(movie::open, path_at);
    assert(current == old); // prove reuse cannot publish the old buffer
    watching = true;
    release_worker.release();
    assert(mount_retiring.try_acquire_for(5s));
    std::promise<void> entered;
    auto peer = std::async(std::launch::async, [&] {
        entered.set_value();
        return call(movie::read, current, 1, scratch + disc::kSector);
    });
    entered.get_future().wait();
    const auto admission = peer.wait_for(1s);
    release_mount.release();
    assert(peer.get() == 1);
    assert(admission == std::future_status::ready &&
        "new movie read admission waited for retirement of an unrelated mount");
    complete(current, 1);
    untouched(scratch, disc::kSector);
    assert(ps2::ld32(scratch + disc::kSector) == 0xba010000);
    assert(call(movie::close, current) == 0);
    watching = false;
}
}

extern "C" int __real_close(int);
extern "C" int __wrap_close(int fd) {
    auto expected = fd;
    if (fd >= 0 && retiring_fd.compare_exchange_strong(expected, -1)) {
        mount_retiring.release();
        release_mount.acquire();
    }
    return __real_close(fd);
}

extern "C" ssize_t __real_pread(int, void *, size_t, off_t);
extern "C" ssize_t __wrap_pread(int fd, void *out, size_t size, off_t at) {
    if (watching) {
        struct stat st{};
        assert(::fstat(fd, &st) == 0 && (::fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY);
        assert(st.st_dev == opening_file.st_dev && st.st_ino == opening_file.st_ino);
        if (++opening_reads == gate_at_read) {
            if (watch_retiring_fd) retiring_fd = fd;
            worker_held.release();
            release_worker.acquire();
        }
        if (fail_read) return 0;
    }
    return __real_pread(fd, out, size, at);
}

extern "C" std::size_t __real__ZN3ps23at14data6Layout4readEmPvm(
    ps2::at1::data::Layout *, std::uint64_t, void *, std::size_t);
extern "C" std::size_t __wrap__ZN3ps23at14data6Layout4readEmPvm(
    ps2::at1::data::Layout *layout, std::uint64_t offset, void *out, std::size_t bytes) {
    assert(!watching && "movie used a logical disc read");
    return __real__ZN3ps23at14data6Layout4readEmPvm(layout, offset, out, bytes);
}

int main(int argc, char **argv) {
    assert(argc == 4);
    const std::filesystem::path root(argv[1]);
    check_admission(false);
    assert(call(movie::no_catalog, 0) == 0);
    for (auto action : {movie::SourceAction::close, movie::SourceAction::seek, movie::SourceAction::tell,
                        movie::SourceAction::stop, movie::SourceAction::status, movie::SourceAction::completed_bytes}) {
        ps2::Cpu cpu{};
        cpu.r[4].w[0] = cpu.r[16].w[0] = ps2::kRamSize + 4;
        cpu.r[31].w[0] = return_to;
        assert(movie::before_source(cpu, action) && cpu.pc == return_to && !cpu.r[2].w[0]);
        movie::read_source_slot(cpu); // absent slots must never issue an invalid guest read
        assert(!cpu.r[2].w[0]);
    }
    assert(disc::open((root / "disc.at1layout").string()));
    std::ifstream plan(argv[2]), oracle(argv[3], std::ios::binary);
    assert(plan && oracle);
    path("RPK.BIN");
    assert(call(movie::exists, path_at) == 0 && call(movie::size, path_at) == 0);
    assert(call(movie::open, path_at) == 0);
    unsigned names;
    assert(plan >> names);
    for (unsigned i = 0; i < names; ++i) {
        std::string name;
        std::uint32_t sector, bytes;
        assert(plan >> name >> sector >> bytes);
        path(name);
        assert(call(movie::exists, path_at) == unsigned(bytes != 0));
        assert(call(movie::size, path_at) == bytes && call(movie::control, path_at, 203) == sector);
        const auto after_name=path_at+static_cast<unsigned>(name.size()+1);
        bool joined=false;
        if(!i)ps2::publish_ram_probe(after_name,1,[&](std::uint8_t *dst){*dst=123;joined=true;});
        const auto opened = call(movie::open, path_at);
        assert(bool(opened) == bool(bytes));
        if(!i) {
            assert(!joined);
            assert(*ps2::ram_access_range(after_name,1)==123 && joined);
        }
        if (opened) assert(call(movie::close, opened) == 0);
    }
    std::uint32_t sectors, offset, dst;
    unsigned packets = 0;
    if (plan >> offset >> sectors >> dst) {
        check_admission(true);
        assert(::stat((root / "movies/AT_OP01.SFD").c_str(), &opening_file) == 0);
        watching = true;
        const auto file = call(movie::open, path("movie/AT_OP01.sfd"));
        const auto bytes = call(movie::size, path_at);
        assert(bytes == 67063808 && file && call(movie::status, file) == 0);
        check_source_slots(bytes);
        assert(call(movie::open, path_at, 0, 1) == 0);
        assert(move(file, 0, 2) == static_cast<int>(bytes / disc::kSector));
        assert(move(file, 0) == 0);
        const auto other = call(movie::open, path_at);
        assert(other && other != file);
        check_service_boundary(file, other, false);
        check_service_boundary(file, other, true);
        check_overdue_restore(file);
        assert(move(file, 0) == 0 && move(other, 0) == 0);
        ps2::fill_ram(other, blank, 72);
        ps2::fill_ram(scratch, blank, 2 * disc::kSector);
        assert(call(movie::read, file, 1, scratch) == 1);
        assert(call(movie::read, other, 1, scratch + disc::kSector) == 1);
        assert(call(movie::status, file) == 2 && call(movie::status, other) == 2);
        untouched(scratch, 2 * disc::kSector);
        complete(file, 1);
        complete(other, 1);
        assert(std::equal(ps2::g_ram + scratch, ps2::g_ram + scratch + disc::kSector,
                          ps2::g_ram + scratch + disc::kSector));
        untouched(other, 72);
        assert(call(movie::close, other) == 0 && move(file, 0) == 0);
        do {
            check_packet(file, offset, sectors, dst, oracle, packets == 2);
            ++packets;
        } while (plan >> offset >> sectors >> dst);
        assert(oracle.peek() == std::ifstream::traits_type::eof());
        check_lifecycle(file, bytes);
        ps2::fill_ram(scratch, blank, disc::kSector);
        assert(call(movie::read, file, 1, scratch) == 1);
        disc::close();
        check_admission(false);
        assert(call(movie::status, file) == 3 && call(movie::open, path_at) == 0);
        call(movie::pump, 0);
        untouched(scratch, disc::kSector);
        watching = false;
        assert(disc::open((root / "disc.at1layout").string()));
        check_admission(true);
        call(movie::pump, 0);
        assert(call(movie::status, file) == 3 && call(movie::completed_bytes, file) == 0);
        assert(call(movie::read, file, 1, scratch) == 0);
        untouched(scratch, disc::kSector);
        assert(call(movie::close, file) == 0);
        movie::reset();
        const auto reopened = call(movie::open, path_at);
        assert(reopened == file && call(movie::tell, reopened) == 0 && call(movie::status, reopened) == 0);
        watching = true;
        assert(call(movie::read, reopened, 1, scratch) == 1);
        complete(reopened, 1);
        assert(call(movie::close, reopened) == 0);
        watching = false;
        check_admission_during_mount_retirement(root);
    } else {
        check_admission(false);
    }
    assert(plan.eof());
    movie::reset();
    disc::close();
    std::cout << names << " names and " << packets << " captured movie packets checked\n";
}
