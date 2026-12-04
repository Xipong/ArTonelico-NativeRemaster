#include "ps2/state.hpp"

#include <array>
#include <cassert>
#include <cstdint>
#include <deque>
#include <limits>
#include <string>
#include <vector>

using namespace ps2::state;

template<class F> void truncated(F action) {
    bool rejected = false;
    try { action(); }
    catch (const std::runtime_error &error) {
        rejected = std::string(error.what()) == "state file is truncated";
    }
    assert(rejected);
}

int main() {
    // A length-only corrupt state must fail before resizing live destinations.
    // Keep the fixture small: the same ordering bug also admits uint32-max sizes.
    const std::array<std::uint8_t, 4> header{0, 16, 0, 0}; // 4096 elements
    {
        Reader reader(header.data(), header.size());
        std::string value = "unchanged";
        truncated([&] { reader.str(value); });
        assert(value == "unchanged");
    }
    {
        Reader reader(header.data(), header.size());
        std::vector<std::uint64_t> value{17, 23};
        truncated([&] { reader.vec(value); });
        assert((value == std::vector<std::uint64_t>{17, 23}));
    }
    {
        Reader reader(header.data(), header.size());
        std::deque<std::uint64_t> value{17, 23};
        truncated([&] { reader.deque(value); });
        assert((value == std::deque<std::uint64_t>{17, 23}));
    }

    // Variable-size records must be read before they are admitted. A truncated
    // packet list must not first default-construct thousands of empty packets.
    {
        Reader reader(header.data(), header.size());
        std::vector<std::vector<std::uint8_t>> value{{17, 23}};
        unsigned attempts = 0;
        truncated([&] { reader.vec(value, [&](auto &item) { ++attempts; reader.vec(item); }); });
        assert(attempts == 1 && value.size() == 1 && value[0].size() == 2);
    }
    {
        Reader reader(header.data(), header.size());
        std::deque<std::vector<std::uint8_t>> value{{17, 23}};
        unsigned attempts = 0;
        truncated([&] { reader.deque(value, [&](auto &item) { ++attempts; reader.vec(item); }); });
        assert(attempts == 1 && value.size() == 1 && value[0].size() == 2);
    }

    // Existing count/payload bytes stay unchanged, including nested packets.
    std::string text = "hello";
    std::vector<std::uint32_t> numbers{0x12345678, 0x90abcdef};
    std::deque<std::uint16_t> queue{0x1234, 0xabcd};
    std::vector<std::vector<std::uint8_t>> packets{{1, 2, 3}, {}, {4}};
    Writer writer;
    writer.str(text); writer.vec(numbers); writer.deque(queue);
    writer.vec(packets, [&](auto &item) { writer.vec(item); });
    const std::vector<std::uint8_t> expected{
        5,0,0,0,'h','e','l','l','o',
        2,0,0,0,0x78,0x56,0x34,0x12,0xef,0xcd,0xab,0x90,
        2,0,0,0,0x34,0x12,0xcd,0xab,
        3,0,0,0,3,0,0,0,1,2,3,0,0,0,0,1,0,0,0,4};
    assert(writer.out == expected);
    Reader reader(expected.data(), expected.size());
    std::string restored_text;
    std::vector<std::uint32_t> restored_numbers;
    std::deque<std::uint16_t> restored_queue;
    std::vector<std::vector<std::uint8_t>> restored_packets;
    reader.str(restored_text); reader.vec(restored_numbers); reader.deque(restored_queue);
    reader.vec(restored_packets, [&](auto &item) { reader.vec(item); });
    assert(restored_text == text && restored_numbers == numbers && restored_queue == queue);
    assert(restored_packets == packets);

    // Old checkpoints encode string keys as a 32-bit length followed by bytes.
    // A bad second record must leave the live IOP library table intact.
    const std::vector<std::uint8_t> library_bytes{
        2,0,0,0, 1,0,0,0,'a',17,0,0,0, 1,0,0,0,'b',23,0,0,0};
    std::map<std::string, std::uint32_t> libraries{{"a",17}, {"b",23}};
    Writer library_writer;
    library_writer.map(libraries);
    assert(library_writer.out == library_bytes);
    libraries.clear();
    Reader library_reader(library_bytes.data(), library_bytes.size());
    library_reader.map(libraries);
    assert(libraries.at("a") == 17 && libraries.at("b") == 23);
    libraries = {{"live", 42}};
    const auto live_libraries = libraries;
    Reader short_library(library_bytes.data(), library_bytes.size() - 1);
    truncated([&] { short_library.map(libraries); });
    assert(libraries == live_libraries);
    auto duplicate = library_bytes;
    duplicate[17] = 'a';
    Reader duplicate_library(duplicate.data(), duplicate.size());
    try { duplicate_library.map(libraries); assert(false); } catch (const std::runtime_error &) {}
    assert(libraries == live_libraries);

    // Duplicate heap addresses in a checkpoint cannot replace a live allocation set.
    std::set<std::uint32_t> allocations{99};
    const std::vector<std::uint8_t> duplicate_addresses{2,0,0,0, 8,0,0,0, 8,0,0,0};
    Reader duplicate_heap(duplicate_addresses.data(), duplicate_addresses.size());
    try { duplicate_heap.set(allocations); assert(false); } catch (const std::runtime_error &) {}
    assert(allocations == std::set<std::uint32_t>{99});

    Reader empty(nullptr, 0);
    empty.bytes(nullptr, 0);
    std::uint8_t byte{};
    truncated([&] { empty.pod(byte); });

    // Never install a noncanonical bool representation into live state.
    // Valid legacy files still use one byte for each standalone flag.
    for (const std::uint8_t encoded : {0, 1, 2, 255}) {
        Reader flag_reader(&encoded, 1);
        bool flag = true, rejected = false;
        try { flag_reader.pod(flag); }
        catch (const std::runtime_error &) { rejected = true; }
        assert(rejected == (encoded > 1));
        assert(flag == (encoded != 0)); // failed admission preserves the old flag
    }
    Writer flags;
    bool off = false, on = true;
    flags.pod(off); flags.pod(on);
    assert((flags.out == std::vector<std::uint8_t>{0, 1}));

    if constexpr (sizeof(std::size_t) > sizeof(std::uint32_t)) {
        Writer oversized;
        bool rejected = false;
        try { oversized.count(std::size_t{std::numeric_limits<std::uint32_t>::max()} + 1); }
        catch (const std::runtime_error &) { rejected = true; }
        assert(rejected && oversized.out.empty());
    }
}
