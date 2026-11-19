// The production sequential traversal on disposable real files and small ranges.
#include "at1_installed_rpk.hpp"
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace rpk = ps2::at1::installed_rpk;
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;
using Sink = std::function<void(std::span<const std::uint8_t>)>;
std::size_t opens = 0, live = 0, peak = 0, reads = 0;
bool fail_read = false, fail_inspect = false;
void check(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
struct Handle {
    int fd;
    explicit Handle(const fs::path &path) : fd(open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)) {
        check(fd >= 0, "cannot open regular fixture"); ++opens; ++live; peak = std::max(peak, live);
    }
    Handle(Handle &&other) noexcept : fd(std::exchange(other.fd, -1)) {}
    Handle(const Handle &) = delete;
    ~Handle() { if (fd >= 0) { close(fd); --live; } }
};
rpk::FileInfo inspect(const Handle &file) {
    if (fail_inspect) throw std::runtime_error("injected inspect failure");
    struct stat s{};
    check(fstat(file.fd, &s) == 0 && S_ISREG(s.st_mode), "not a regular file");
    const auto stamp = [](timespec t) { return std::uint64_t(t.tv_sec) * 1000000000 + t.tv_nsec; };
    return {std::uint64_t(s.st_size), s.st_dev, s.st_ino, stamp(s.st_mtim), stamp(s.st_ctim)};
}
void read_exact(const Handle &file, std::uint64_t at, char *out, std::size_t n) {
    if (fail_read) throw std::runtime_error("injected read failure");
    ++reads;
    while (n) {
        const auto got = pread(file.fd, out, n, static_cast<off_t>(at));
        if (got < 0 && errno == EINTR) continue;
        check(got > 0, "short read"); at += got; out += got; n -= std::size_t(got);
    }
}
struct Member {
    std::uint32_t offset, end, gap_end;
    std::string path;
    rpk::FileInfo info;
};
void write(const fs::path &path, std::span<const std::uint8_t> bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    check(bool(file), "fixture write failed");
}
void mutate(const fs::path &path) {
    std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
    file.put('\x7f'); file.flush(); check(bool(file), "fixture mutation failed");
    // Ensure this is observable even on a filesystem with coarse write stamps.
    fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(2));
}
int main(int argc, char **argv) try {
    check(argc == 3, "MODE TEMP-DIRECTORY required");
    const std::string mode = argv[1]; const fs::path root = argv[2];
    const std::array<std::uint32_t, 4> lengths{23, 131071, (4u << 20) + 17, (1u << 20) + 4093};
    std::vector<Member> members;
    std::uint32_t end = 0;
    for (unsigned i = 0; i < lengths.size(); ++i) {
        const auto offset = ((end + 2047) & ~2047u) + 2048;
        members.push_back({offset, offset + lengths[i], 0, "member-" + std::to_string(i), {}});
        end = offset + lengths[i];
    }
    Bytes expected(end + 317);
    for (std::size_t i = 0; i < expected.size(); ++i) expected[i] = std::uint8_t((i * 17 + i / 503) % 251);
    Bytes compatibility(29, 0xab); end = 0;
    for (auto &m : members) {
        compatibility.insert(compatibility.end(), expected.begin() + end, expected.begin() + m.offset);
        m.gap_end = compatibility.size(); end = m.end;
        write(root / m.path, std::span(expected).subspan(m.offset, m.end - m.offset));
        m.info = inspect(Handle(root / m.path));
    }
    compatibility.insert(compatibility.end(), expected.begin() + end, expected.end());
    opens = peak = reads = 0;
    Bytes buffer(65536), actual;
    actual.reserve(expected.size());
    std::size_t received = 0;
    const auto opener = [&](std::string_view path) { return Handle(root / path); };
    bool injected = false;
    Sink sink = [&](std::span<const std::uint8_t> bytes) {
        check(!bytes.empty() && bytes.size() <= buffer.size(), "unbounded or empty chunk");
        actual.insert(actual.end(), bytes.begin(), bytes.end()); received += bytes.size();
        if (!injected && live && (mode == "throw-sink" || mode == "changed-during" ||
                (mode == "changed-last" && received == members.back().end))) {
            injected = true;
            if (mode == "throw-sink") throw std::runtime_error("injected sink failure");
            mutate(root / (mode == "changed-last" ? members.back().path : members.front().path));
        }
    };
    if (mode == "changed-before") mutate(root / members.front().path);
    if (mode == "replaced" || mode == "link") {
        const auto path = root / members.front().path;
        fs::rename(path, root / "replaced-old");
        if (mode == "link") fs::create_symlink("replaced-old", path);
        else write(path, std::span(expected).subspan(members.front().offset, lengths.front()));
    }
    fail_read = mode == "throw-read"; fail_inspect = mode == "throw-inspect";
    bool refused = false;
    try { rpk::detail::scan_members(members, compatibility, expected.size(), buffer, sink, opener, inspect, read_exact); }
    catch (const std::runtime_error &) { refused = true; }
    check(!live && peak <= 1, "scan leaked or retained multiple member handles");
    if (mode != "scan") { check(refused, "mutation/failure was accepted"); std::cout << mode << " refused; live=0\n"; return 0; }
    check(!refused && actual == expected, "scan differs from original bytes including gaps");
    check(opens == members.size(), "scan reopened a member for every chunk");
    const auto first_opens = opens, first_reads = reads;
    actual.clear(); received = 0;
    rpk::detail::scan_members(members, compatibility, expected.size(), buffer, sink, opener, inspect, read_exact);
    check(actual == expected && opens == 2 * members.size() && !live, "next scan reused stale handles or bytes");
    const Sink absent;
    for (bool empty_buffer : {false, true}) {
        bool bad = false;
        try { rpk::detail::scan_members(members, compatibility, expected.size(), empty_buffer ? std::span<std::uint8_t>{} : std::span(buffer), empty_buffer ? sink : absent, opener, inspect, read_exact); }
        catch (const std::runtime_error &) { bad = true; }
        check(bad && !live, "empty buffer/sink accepted");
    }
    std::cout << "scan PASS bytes=" << expected.size() << " opens=" << first_opens
              << " read_chunks=" << first_reads << " peak_handles=" << peak << " repeat_opens=" << opens - first_opens << '\n';
    return 0;
} catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
