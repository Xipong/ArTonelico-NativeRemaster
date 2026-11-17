#include "at1_game_data_pak.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <new>
#include <stdexcept>

namespace allocation {
bool enabled = false;
std::size_t fail_after = 0, calls = 0, largest = 0;
}
void *operator new(std::size_t size) {
    if (allocation::enabled) {
        allocation::largest = std::max(allocation::largest, size);
        if (allocation::calls++ == allocation::fail_after) throw std::bad_alloc();
    }
    if (auto *p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

namespace {
using Pak = ps2::at1::data::Pak;
unsigned checks = 0;
void check(bool condition, const char *why) { ++checks; if (!condition) throw std::runtime_error(why); }
std::vector<std::uint8_t> bytes(const std::filesystem::path &path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    check(bool(f), "open expected source");
    std::vector<std::uint8_t> data(static_cast<std::size_t>(f.tellg()));
    f.seekg(0); f.read(reinterpret_cast<char *>(data.data()), data.size());
    check(bool(f), "read expected source"); return data;
}
void open(Pak &pak, const std::filesystem::path &path) {
    std::string why; check(pak.open(path, why), why.c_str());
}
void compare(Pak &pak, const std::vector<std::uint8_t> &expected, std::size_t start, std::size_t count) {
    std::size_t delivered = 0;
    check(pak.read_spans(start, count, [&](std::size_t at, const std::uint8_t *p, std::size_t n) {
        check(at == delivered && n && n <= Pak::block_bytes, "ordered bounded spans");
        check(n <= count - at && std::equal(p, p + n, expected.data() + start + at), "verified span bytes");
        delivered += n;
    }) == count, "exact span return");
    check(delivered == count, "all source bytes delivered");
}
void success(const std::filesystem::path &path, const std::vector<std::uint8_t> &expected) {
    Pak pak; open(pak, path);
    compare(pak, expected, 0, expected.size());
    compare(pak, expected, 13, expected.size() - 30);
    for (std::size_t n : {0u, 1u, 17u, 65535u, 65536u, 65537u})
        for (std::size_t at : {0u, 1u, 65535u, 65536u, 196601u}) compare(pak, expected, at, n);
    check(pak.read_spans(expected.size(), 0, {}) == 0, "empty EOF accepts no sink");
    for (const auto &q : {std::pair{std::uint64_t(expected.size()), std::size_t(1)},
                          std::pair{UINT64_MAX, std::size_t(0)},
                          std::pair{std::uint64_t(0), std::size_t(-1)}}) {
        unsigned called = 0; bool threw = false;
        try { pak.read_spans(q.first, q.second, [&](auto, auto, auto) { ++called; }); }
        catch (const std::runtime_error &) { threw = true; }
        check(threw && !called, "invalid spans never deliver");
    }
    bool missing = false;
    try { pak.read_spans(0, 1, {}); } catch (const std::runtime_error &) { missing = true; }
    check(missing, "nonempty request needs a sink");
    // Cache eviction, close, and reopen during the callback cannot invalidate
    // any byte of the already verified transaction; callbacks run unlocked.
    std::size_t seen = 0;
    pak.read_spans(17, expected.size() - 34, [&](std::size_t at, const std::uint8_t *p, std::size_t n) {
        if (!at) {
            std::string why; check(!pak.open(path.string() + ".absent", why), "reentrant failed open");
            open(pak, path);
            std::array<std::uint8_t, 23> scratch{};
            for (unsigned i = 0; i < 8; ++i) pak.read(std::size_t(i) * Pak::block_bytes + 7, scratch.data(), scratch.size());
        }
        check(std::equal(p, p + n, expected.data() + 17 + at), "pinned snapshot survives replacement and eviction");
        seen += n;
    });
    check(seen == expected.size() - 34, "reentrant transfer complete");
    compare(pak, expected, 0, 17);
    // A warmed, short transfer uses neither a staging allocation nor plan heap.
    std::array<std::uint8_t, 17> small{};
    Pak::Sink sink = [&](std::size_t at, const std::uint8_t *p, std::size_t n) { std::memcpy(small.data() + at, p, n); };
    allocation::calls = 0; allocation::fail_after = 0; allocation::enabled = true;
    pak.read_spans(0, small.size(), sink);
    allocation::enabled = false;
    check(allocation::calls == 0 && std::equal(small.begin(), small.end(), expected.begin()), "cached transfer allocates zero times");
}
unsigned allocation_failures(const std::filesystem::path &path, const std::vector<std::uint8_t> &expected) {
    unsigned failures = 0;
    for (unsigned point = 0; point < 64; ++point) {
        Pak pak; open(pak, path);
        std::vector<std::uint8_t> out(expected.size(), 0xa5);
        unsigned published = 0;
        Pak::Sink sink = [&](std::size_t at, const std::uint8_t *p, std::size_t n) {
            ++published; std::memcpy(out.data() + at, p, n);
        };
        allocation::calls = allocation::largest = 0; allocation::fail_after = point; allocation::enabled = true;
        bool failed = false;
        try { pak.read_spans(0, out.size(), sink); } catch (const std::bad_alloc &) { failed = true; }
        allocation::enabled = false;
        check(allocation::largest < expected.size() / 2, "no whole-request staging allocation");
        if (!failed) { check(out == expected && published > Pak::cache_blocks, "successful allocation sweep endpoint"); break; }
        ++failures;
        check(!published && std::all_of(out.begin(), out.end(), [](auto v) { return v == 0xa5; }), "allocation refusal publishes nothing");
        compare(pak, expected, 0, expected.size());
    }
    check(failures > Pak::cache_blocks, "allocation sweep exercised pinned cache replacements");
    return failures;
}
void failure(const std::filesystem::path &path, const std::vector<std::uint8_t> &expected, bool truncate) {
    Pak pak; open(pak, path);
    if (truncate) std::filesystem::resize_file(path, std::filesystem::file_size(path) - Pak::block_bytes);
    unsigned called = 0; bool threw = false;
    try { pak.read_spans(0, expected.size(), [&](auto, auto, auto) { ++called; }); }
    catch (const std::runtime_error &) { threw = true; }
    check(threw && !called, "late source failure cannot publish any span");
    // Earlier verified cached blocks remain usable after the rejected request.
    compare(pak, expected, 0, 17);
}
}
int main(int argc, char **argv) {
    try {
        check(argc == 4, "mode pack expected arguments");
        const auto path = std::filesystem::path(argv[2]);
        const auto expected = bytes(argv[3]);
        unsigned failures = 0;
        if (std::string(argv[1]) == "spans") { success(path, expected); failures = allocation_failures(path, expected); }
        else failure(path, expected, std::string(argv[1]) == "truncated");
        std::cout << "{\"case\":\"" << argv[1] << "\",\"checks\":" << checks << ",\"allocation_refusals\":" << failures << "}\n";
    } catch (const std::exception &e) { allocation::enabled = false; std::cerr << e.what() << '\n'; return 1; }
}
