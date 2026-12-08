// Verify CRI's original request and pump boundary with the actual installed file.
#include "at1_movie_file.hpp"
#include "at1_game_data_layout.hpp"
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
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace movie = ps2::at1_movie_file;
namespace disc = ps2::disc;

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize], g_spr[kScratchpadSize];
std::uint64_t rtc_seconds() { return 0; }
std::uint8_t slow_ld8(std::uint32_t) { std::abort(); }
std::uint32_t slow_ld32(std::uint32_t) { std::abort(); }
void slow_st8(std::uint32_t, std::uint8_t) { std::abort(); }
}

namespace {
constexpr std::uint32_t path_at = 0x1000, return_to = 0x1234, scratch = 0x180000;
constexpr std::uint32_t read_mode = 0x8e9dd4;
constexpr std::uint8_t blank = 0xa5;
std::atomic_bool watching{}, fail_read{};
std::atomic_uint opening_reads{};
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
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (call(movie::status, file) == 2 && std::chrono::steady_clock::now() < deadline) {
        call(movie::pump, 0);
        std::this_thread::yield();
    }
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
        ps2::state::Writer checkpoint;
        movie::source_state(checkpoint);
        call(movie::stop, file);
        assert(call(movie::status, file) == 0);
        ps2::state::Reader state(checkpoint.out.data(), checkpoint.out.size());
        movie::source_state(state);
        assert(call(movie::status, file) == 2);
        untouched(dst - 1, expected.size() + 2);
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
    assert(call(movie::read, file, 3, scratch) == 3 && call(movie::status, file) == 1);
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
}

extern "C" ssize_t __real_pread(int, void *, size_t, off_t);
extern "C" ssize_t __wrap_pread(int fd, void *out, size_t size, off_t at) {
    if (watching) {
        struct stat st{};
        assert(::fstat(fd, &st) == 0 && (::fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY);
        assert(st.st_dev == opening_file.st_dev && st.st_ino == opening_file.st_ino);
        ++opening_reads;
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
        if(!i)ps2::defer_ram_write(after_name,1,[&](std::uint8_t *dst){*dst=123;joined=true;});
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
        assert(call(movie::open, path_at, 0, 1) == 0);
        assert(move(file, 0, 2) == static_cast<int>(bytes / disc::kSector));
        assert(move(file, 0) == 0);
        const auto other = call(movie::open, path_at);
        assert(other && other != file);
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
    } else {
        check_admission(false);
    }
    assert(plan.eof());
    movie::reset();
    disc::close();
    std::cout << names << " names and " << packets << " captured movie packets checked\n";
}
