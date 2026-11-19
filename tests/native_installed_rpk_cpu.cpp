// Differential for the shipping installed_rpk::Bank (no game build required).
#include "at1_installed_rpk.hpp"

#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

namespace rpk = ps2::at1::installed_rpk;
namespace fs = std::filesystem;

void check(bool ok, const char *why) {
    if (!ok) throw std::runtime_error(why);
}

class Handle {
public:
    explicit Handle(int fd) : fd_(fd) { check(fd_ >= 0, "missing or unsafe fixture file"); }
    Handle(Handle &&other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    Handle &operator=(Handle &&other) noexcept { std::swap(fd_, other.fd_); return *this; }
    ~Handle() { if (fd_ >= 0) close(fd_); }
    int fd() const { return fd_; }
private:
    int fd_;
};

Handle open_member(int root, std::string_view path) {
    int at = root;
    for (auto dir = Handle(dup(root));;) {
        const auto slash = path.find('/');
        const std::string name(path.substr(0, slash));
        at = dir.fd();
        if (slash == path.npos)
            return Handle(openat(at, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
        dir = Handle(openat(at, name.c_str(), O_RDONLY | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC));
        path.remove_prefix(slash + 1);
    }
}

rpk::FileInfo inspect(const Handle &file) {
    struct stat info{};
    check(fstat(file.fd(), &info) == 0 && S_ISREG(info.st_mode) && info.st_size >= 0, "not a regular file");
    const auto stamp = [](timespec t) { return std::uint64_t(t.tv_sec) * 1'000'000'000 + t.tv_nsec; };
    return {static_cast<std::uint64_t>(info.st_size), info.st_dev, info.st_ino,
            stamp(info.st_mtim), stamp(info.st_ctim)};
}

void read_exact(const Handle &file, std::uint64_t at, char *out, std::size_t size) {
    while (size) {
        const auto got = pread(file.fd(), out, size, static_cast<off_t>(at));
        if (got < 0 && errno == EINTR) continue;
        check(got > 0, "short read");
        at += got;
        out += got;
        size -= got;
    }
}

void corrupt_read(const Handle &file, std::uint64_t at, char *out, std::size_t size) {
    read_exact(file, at, out, size);
    out[0] ^= 1;
}

template<class Run>
void refuses(Run run, const char *why) {
    try { run(); } catch (const std::runtime_error &) { return; }
    check(false, why);
}

int main(int argc, char **argv) try {
    check(argc == 4, "usage: native_installed_rpk_cpu original-rpk installed-rpk ranges.tsv");
    struct rlimit limit{};
    check(getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur >= 32, "need at least 32 file descriptors");
    limit.rlim_cur = 32;
    check(!setrlimit(RLIMIT_NOFILE, &limit), "cannot enforce the descriptor bound");
    const Handle original(open(argv[1], O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
    check(inspect(original).size == rpk::component_bytes, "wrong original RPK size");
    const Handle tree(open(argv[2], O_RDONLY | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC));
    std::size_t opens = 0;
    const auto opener = [&](std::string_view name) {
        ++opens;
        return open_member(tree.fd(), name);
    };
    refuses([&] { rpk::Bank<Handle> corrupt(opener, inspect, corrupt_read); }, "corrupt compatibility admitted");
    check(opens == 1, "member opened before compatibility was authenticated");
    rpk::Bank<Handle> bank(opener, inspect, read_exact);
    check(opens == rpk::member_count + 2, "not every member was validated at admission");

    constexpr auto block_bytes = 1u << 20;
    std::vector<char> actual(block_bytes), expected(block_bytes);
    const auto compare = [&](std::uint64_t at, std::size_t size) {
        check(bank.read(at, actual.data(), size) == size, "wrong native read count");
        read_exact(original, at, expected.data(), size);
        if (!std::equal(actual.begin(), actual.begin() + size, expected.begin()))
            throw std::runtime_error("native byte mismatch at RPK offset " + std::to_string(at));
    };
    for (std::uint64_t at = 0; at < rpk::component_bytes; at += block_bytes)
        compare(at, std::min<std::uint64_t>(block_bytes, rpk::component_bytes - at));

    // The source-authentication route must emit the same full RPK while
    // opening each member only once, even when a member spans many chunks.
    std::vector<std::uint8_t> scan_buffer(65536);
    const auto opens_before_scan = opens;
    std::uint64_t scanned = 0;
    bank.scan(scan_buffer, [&](std::span<const std::uint8_t> bytes) {
        check(!bytes.empty() && bytes.size() <= scan_buffer.size(), "unbounded scan chunk");
        read_exact(original, scanned, expected.data(), bytes.size());
        check(std::equal(bytes.begin(), bytes.end(), reinterpret_cast<const std::uint8_t *>(expected.data())),
              "scan differs from original RPK bytes");
        scanned += bytes.size();
    });
    check(scanned == rpk::component_bytes && opens - opens_before_scan == rpk::member_count,
          "incomplete scan or repeated member opens");

    std::ifstream file(argv[3]);
    check(file.good(), "missing independent range list");
    std::uint64_t at = 0, size = 0, last_size = 0;
    std::size_t boundaries = 0, members = 0;
    std::string name, last_name;
    while (file >> at >> size >> name) {
        for (const auto edge : {at, at + size}) {
            const auto lo = edge >= 31 ? edge - 31 : 0;
            const auto hi = std::min<std::uint64_t>(edge + 47, rpk::component_bytes);
            compare(lo, hi - lo);
            ++boundaries;
        }
        last_name = name;
        last_size = size;
        ++members;
    }
    check(file.eof() && members == rpk::member_count, "wrong range list geometry");
    check(!bank.read(rpk::component_bytes, nullptr, 0), "EOF empty read failed");
    refuses([&] { bank.read(rpk::component_bytes, actual.data(), 1); }, "accepted past EOF");
    refuses([&] { bank.read(0, nullptr, 1); }, "accepted null buffer");
    refuses([&] { bank.read(1, actual.data(), std::numeric_limits<std::size_t>::max()); }, "accepted overflow");

    // The mutation tests only touch the freshly split disposable fixture.
    const auto leaf = fs::path(argv[2]) / last_name;
    const auto saved = fs::path(leaf.string() + ".saved");
    fs::rename(leaf, saved);
    fs::create_symlink(saved.filename(), leaf);
    const auto tail = rpk::component_bytes - 1;
    refuses([&] { bank.read(tail, actual.data(), 1); }, "followed replaced member link");
    fs::remove(leaf);
    {
        std::ofstream replacement(leaf, std::ios::binary);
        replacement.seekp(last_size - 1);
        replacement.put('x');
        check(replacement.good(), "cannot create same-size replacement fixture");
    }
    refuses([&] { bank.read(tail, actual.data(), 1); }, "accepted same-size different inode");
    fs::resize_file(leaf, last_size - 1);
    refuses([&] { rpk::Bank<Handle> wrong_size(opener, inspect, read_exact); }, "accepted truncated member at admission");
    fs::remove(leaf);
    fs::rename(saved, leaf);
    const auto dir = leaf.parent_path(), saved_dir = fs::path(dir.string() + ".saved");
    fs::rename(dir, saved_dir);
    fs::create_directory_symlink(saved_dir.filename(), dir);
    refuses([&] { bank.read(tail, actual.data(), 1); }, "followed replaced parent link");
    std::cout << "RPK differential PASS bytes=" << rpk::component_bytes << " members=" << members
              << " unaligned_edge_reads=" << boundaries << " RLIMIT_NOFILE=" << limit.rlim_cur << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
