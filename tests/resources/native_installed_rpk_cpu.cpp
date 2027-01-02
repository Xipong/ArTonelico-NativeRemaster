// Differential for the shipping installed_rpk::Bank (no game build required).
#include "at1_installed_rpk.hpp"

#include <atomic>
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
    check(argc == 5, "usage: native_installed_rpk_cpu original-rpk installed-rpk ranges.tsv resources.at1index");
    struct rlimit limit{};
    check(getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur >= 32, "need at least 32 file descriptors");
    limit.rlim_cur = 32;
    check(!setrlimit(RLIMIT_NOFILE, &limit), "cannot enforce the descriptor bound");
    const Handle original(open(argv[1], O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
    check(inspect(original).size == rpk::component_bytes, "wrong original RPK size");
    const Handle index(open(argv[4], O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
    const Handle tree(open(argv[2], O_RDONLY | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC));
    std::atomic<std::size_t> opens{0};
    const auto opener = [&](std::string_view name, rpk::FileInfo &identity) {
        ++opens;
        auto file = open_member(tree.fd(), name);
        identity = inspect(file);
        return file;
    };
    refuses([&] { rpk::Bank<Handle> corrupt(index, opener, inspect, corrupt_read, 4); }, "corrupt catalog admitted");
    const auto extended = [](const Handle &file) {
        auto info = inspect(file);
        ++info.size;
        return info;
    };
    refuses([&] { rpk::Bank<Handle> extra(index, opener, extended, read_exact, 4); }, "catalog with trailing data admitted");
    check(opens == 0, "member opened before catalog was authenticated");
    rpk::Bank<Handle> bank(index, opener, inspect, read_exact, 4);
    check(opens == rpk::member_count, "not every member was validated at admission");

    constexpr auto block_bytes = 1u << 20;
    std::vector<char> actual(block_bytes), expected(block_bytes);
    std::ifstream file(argv[3]);
    check(file.good(), "missing independent range list");
    std::uint64_t at = 0, size = 0, last_size = 0;
    std::size_t members = 0;
    std::string name, last_name;
    while (file >> at >> size >> name) {
        const auto member = bank.find(name);
        check(member && member->ordinal == members && member->bytes == size, "bad member identity");
        for (std::uint64_t cursor = 0; cursor < size; cursor += block_bytes) {
            const auto n = std::min<std::uint64_t>(block_bytes, size - cursor);
            bank.read_member(member->ordinal, cursor, actual.data(), n);
            read_exact(original, at + cursor, expected.data(), n);
            check(std::equal(actual.begin(), actual.begin() + n, expected.begin()), "named member differs");
        }
        last_name = name;
        last_size = size;
        ++members;
    }
    check(file.eof() && members == rpk::member_count, "wrong range list geometry");
    const auto last = static_cast<std::uint32_t>(members - 1);
    bank.read_member(last, last_size, nullptr, 0);
    refuses([&] { bank.read_member(last, last_size, actual.data(), 1); }, "accepted past EOF");
    refuses([&] { bank.read_member(last, 0, nullptr, 1); }, "accepted null buffer");

    // The mutation tests only touch the freshly split disposable fixture.
    const auto leaf = fs::path(argv[2]) / last_name;
    const auto saved = fs::path(leaf.string() + ".saved");
    fs::rename(leaf, saved);
    fs::create_symlink(saved.filename(), leaf);
    refuses([&] { bank.read_member(last, last_size - 1, actual.data(), 1); }, "followed replaced member link");
    fs::remove(leaf);
    {
        std::ofstream replacement(leaf, std::ios::binary);
        replacement.seekp(last_size - 1);
        replacement.put('x');
        check(replacement.good(), "cannot create same-size replacement fixture");
    }
    refuses([&] { bank.read_member(last, last_size - 1, actual.data(), 1); }, "accepted same-size different inode");
    fs::resize_file(leaf, last_size - 1);
    refuses([&] { rpk::Bank<Handle> wrong_size(index, opener, inspect, read_exact, 4); }, "accepted truncated member at admission");
    fs::remove(leaf);
    fs::rename(saved, leaf);
    const auto dir = leaf.parent_path(), saved_dir = fs::path(dir.string() + ".saved");
    fs::rename(dir, saved_dir);
    fs::create_directory_symlink(saved_dir.filename(), dir);
    refuses([&] { bank.read_member(last, last_size - 1, actual.data(), 1); }, "followed replaced parent link");
    std::cout << "Compared every byte of " << members << " installed named resources\n";
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
