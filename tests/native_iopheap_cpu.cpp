// Execute the production IOPHEAP method body and RAM publication owner. The
// unchanged RPC scheduler is outside this CPU fixture; unused functions are
// discarded by the linker, not replaced with a second transfer implementation.
#include "iop/sif.cpp"
#include "ps2/os.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize];
alignas(64) std::uint8_t g_spr[kScratchpadSize];
namespace iop {
alignas(64) std::uint8_t g_ram[kRamSize];
namespace kernel { bool g_trace_hle = false; }
}
}

namespace {
namespace io = ps2::iop::io;
namespace iop = ps2::iop;
namespace disc = ps2::disc;
unsigned checks = 0;
constexpr std::uint32_t chunk = 64u << 10;
constexpr char member[] = "cdrom0:\\DATA.BIN;1";

void check(bool ok, const char *why) {
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
std::vector<std::uint8_t> read_file(const char *path) {
    std::ifstream input(ps2::os::path(path), std::ios::binary);
    check(bool(input), "open expected bytes");
    return {std::istreambuf_iterator<char>(input), {}};
}
void request(std::uint32_t args, std::uint32_t address, const std::string &path, bool terminated = true) {
    std::memcpy(ps2::g_ram + (args & (ps2::kRamSize - 1)), &address, sizeof address);
    for (std::size_t i = 0; i < path.size() + (terminated ? 1 : 0); ++i)
        ps2::g_ram[(args + 4 + i) & (ps2::kRamSize - 1)] = static_cast<std::uint8_t>(i < path.size() ? path[i] : 0);
}
std::vector<std::uint8_t> reference(std::uint32_t address, const std::vector<std::uint8_t> &bytes, std::size_t size) {
    std::vector<std::uint8_t> result(iop::kRamSize, 0xa5);
    for (std::size_t i = 0; i < size; ++i)
        result[(address + static_cast<std::uint32_t>(i)) & (iop::kRamSize - 1)] = bytes[i];
    return result;
}
void same_ram(const std::vector<std::uint8_t> &expected) {
    check(std::equal(expected.begin(), expected.end(), iop::g_ram), "exact guest RAM publication including untouched bytes");
}
void descriptor_closed() {
    const int fd = io::open(member, 1);
    check(fd == 3, "IOPHEAP released its file descriptor");
    check(io::close(fd) == 0, "close descriptor probe");
}
void begin(const char *image, bool native) {
    io::reset();
    check(disc::open(image), "open production disc");
    check(disc::is_native_data() == native, "actual native or compatibility reader");
}

void transfer(const char *image, const std::vector<std::uint8_t> &expected, bool native) {
    begin(image, native);
    for (auto address : {0x40123u, iop::kRamSize - 17, 0x9ff00032u, 0xffffffe0u}) {
        // The second request starts its path four bytes before the end of EE
        // RAM. Parsing must wrap, just like the existing FILEIO path helper.
        for (auto args : {0x1000u, ps2::kRamSize - 8}) {
            for (const char *path : {member, "cdrom0:/data.bin;1"}) {
                std::memset(iop::g_ram, 0xa5, iop::kRamSize);
                request(args, address, path);
                check(ps2::sif::load_iop_heap_file(args) == 0, "IOPHEAP success return");
                same_ram(reference(address, expected, expected.size()));
                descriptor_closed();
            }
        }
    }
    const auto empty = reference(0, expected, 0);
    for (const char *path : {"cdrom0:\\EMPTY.BIN;1", "cdrom0:\\MISSING.BIN;1"}) {
        std::memset(iop::g_ram, 0xa5, iop::kRamSize);
        request(0x1000, 0x40000, path);
        const int want = std::string(path).find("EMPTY") != std::string::npos ? 0 : -2;
        check(ps2::sif::load_iop_heap_file(0x1000) == want, "empty/missing return preserved");
        same_ram(empty);
        descriptor_closed();
    }
    // An unterminated filename is bounded by the same 4096-byte reader used
    // by FILEIO. A valid ordinary path and its slash/semicolon rules are intact.
    request(ps2::kRamSize - 8, 0x40000, std::string(4096, 'x'), false);
    check(ps2::sif::load_iop_heap_file(ps2::kRamSize - 8) == -2, "bounded unterminated guest path");
    same_ram(empty);
    descriptor_closed();

    std::vector<int> open_files;
    for (int fd; (fd = io::open(member, 1)) >= 0;) open_files.push_back(fd);
    request(0x1000, 0x40000, member);
    check(open_files.size() == 61, "fill existing descriptor table");
    check(ps2::sif::load_iop_heap_file(0x1000) == -24, "descriptor exhaustion return preserved");
    same_ram(empty);
    for (int fd : open_files) check(io::close(fd) == 0, "close existing descriptors");
    descriptor_closed();
}

void failure(const char *image, const std::vector<std::uint8_t> &expected, bool truncate) {
    begin(image, true);
    const auto entry = *disc::find(member);
    if (truncate) std::filesystem::resize_file(ps2::os::path(image), std::filesystem::file_size(ps2::os::path(image)) - 1);
    // Fixture data starts at sector 31. CRC corruption is in block 4; the
    // truncated physical tail belongs to block 6. Count only entire successful
    // file reads before that block, not the good prefix of the failing read.
    const auto good = ((std::uint64_t(truncate ? 6 : 4) * chunk - std::uint64_t(entry.sector) * disc::kSector) / chunk) * chunk;
    check(good > chunk && good < expected.size(), "fixture fails after published chunks");
    constexpr std::uint32_t address = iop::kRamSize - 17;
    request(0x1000, address, member);
    for (int retry = 0; retry < 3; ++retry) {
        std::memset(iop::g_ram, 0xa5, iop::kRamSize);
        bool threw = false;
        try { ps2::sif::load_iop_heap_file(0x1000); }
        catch (const std::runtime_error &) { threw = true; }
        check(threw, "failed native read propagates");
        same_ram(reference(address, expected, good));
        descriptor_closed();
    }
}

// The old consumer's exact byte publication loop, kept only as the measurement
// reference. This is not used to read files or implement the tested consumer.
[[gnu::noinline]] void old_publish(std::uint32_t address, const void *data, std::size_t size) {
    const auto *bytes = static_cast<const std::uint8_t *>(data);
    for (std::size_t i = 0; i < size; ++i) *iop::ram_ptr(address + static_cast<std::uint32_t>(i)) = bytes[i];
}
[[gnu::noinline]] void bulk_publish(std::uint32_t address, const void *data, std::size_t size) {
    iop::put_ram("IOPHEAP measurement", address, data, size);
}
void measure() {
    std::vector<std::uint8_t> data(chunk);
    for (std::size_t i = 0; i < data.size(); ++i) data[i] = static_cast<std::uint8_t>((i * 31) ^ (i >> 8));
    constexpr unsigned iterations = 1024, samples = 9;
    std::array<double, samples> old{}, bulk{};
    const auto time = [&](auto publish) {
        const auto start = std::chrono::steady_clock::now();
        for (unsigned i = 0; i < iterations; ++i) publish(0x40000, data.data(), data.size());
        const auto ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
        check(std::equal(data.begin(), data.end(), iop::g_ram + 0x40000), "measured publication bytes");
        return ns / iterations;
    };
    old_publish(0x40000, data.data(), data.size());
    bulk_publish(0x40000, data.data(), data.size());
    for (unsigned i = 0; i < samples; ++i) {
        if (i % 2) { bulk[i] = time(bulk_publish); old[i] = time(old_publish); }
        else { old[i] = time(old_publish); bulk[i] = time(bulk_publish); }
    }
    std::sort(old.begin(), old.end()); std::sort(bulk.begin(), bulk.end());
    std::cout << ",\"copy_bytes\":" << chunk << ",\"copies_per_sample\":" << iterations
              << ",\"samples\":" << samples << ",\"old_median_ns\":" << old[samples / 2]
              << ",\"bulk_median_ns\":" << bulk[samples / 2];
}
}

int main(int argc, char **argv) {
    try {
        check(argc == 4, "case image expected required");
        const std::string mode = argv[1];
        const auto expected = read_file(argv[3]);
        if (mode == "iopheap-native" || mode == "iopheap-legacy") transfer(argv[2], expected, mode == "iopheap-native");
        else if (mode == "iopheap-crc" || mode == "iopheap-truncated") failure(argv[2], expected, mode == "iopheap-truncated");
        else check(mode == "iopheap-copy", "known mode");
        std::cout << "{\"case\":\"" << mode << "\"";
        if (mode == "iopheap-copy") measure();
        std::cout << ",\"checks\":" << checks << "}\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
