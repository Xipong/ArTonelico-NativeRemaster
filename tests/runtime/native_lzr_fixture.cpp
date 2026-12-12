// Original production AOT, controlled interrupts/preempt only. No game or GPU.
#include "../fixtures/ram_probe.hpp"
#include "at1_native_lzr.hpp"
#include "at1_native_strings.hpp"
#include "at1_guest_source_ram.hpp"
// Keep the real composed observer, not a no-op stand-in. Its unrelated compact
// header formatting is not part of this decoder's -Werror contract.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#include "at1_geometry.hpp"
#pragma GCC diagnostic pop
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace ps2;
static void require(bool ok, const std::string &what) { if (!ok) throw std::runtime_error(what); }
struct Calls { unsigned allocations{}, frees{}, preempts{}, diagnostics{}; };
static Calls calls;
static std::uint64_t native_tokens{}, native_bytes{}, checkpoints{}, cases{}, guard_cases{};
static std::string context;
static Cpu *running = nullptr;
struct Access {
    char kind;
    unsigned address, value;
    int budget;
    std::array<std::uint64_t,12> registers;
    bool operator==(const Access &) const = default;
};
static std::vector<Access> accesses;
static std::set<unsigned> resumed;
static unsigned routed_cases{}, diagnostic_cases{};
constexpr unsigned kMapped = 0x10000000, kMappedBytes = 65536;
static std::array<std::uint8_t,kMappedBytes> mapped{};
static unsigned side_effect_read = 0;
static bool yield_at_preempt = true;
static unsigned event_write_address = 0;
static void observe(char kind, unsigned address, unsigned value) {
    require(running, "memory event without active CPU");
    Access event{kind,address,value,running->budget,{}};
    unsigned index = 0;
    for (unsigned reg : {4u,7u,8u,9u,10u,11u,12u,13u,14u,15u,29u,31u})
        event.registers[index++] = running->r[reg].d[0];
    accesses.push_back(event);
}
template<class T> static T mapped_read(unsigned address) {
    require(address >= kMapped && address-kMapped <= mapped.size()-sizeof(T), "mapped read extent");
    T value; std::memcpy(&value,mapped.data()+address-kMapped,sizeof value);
    observe('r',address,static_cast<unsigned>(value));
    if (address == side_effect_read) ++mapped[address-kMapped];
    return value;
}
template<class T> static void mapped_write(unsigned address, T value) {
    require(address >= kMapped && address-kMapped <= mapped.size()-sizeof(T), "mapped write extent");
    observe('w',address,static_cast<unsigned>(value));
    std::memcpy(mapped.data()+address-kMapped,&value,sizeof value);
}
namespace ps2 {
Cpu g_cpu{};
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};

// The LZR fixture owns no room or stage allocations. The shared SDK free
// still reaches both typed retirement boundaries after instrumentation.
namespace at1_room_objects_source { void retire_allocation(unsigned) {} }
namespace at1_scene_lists::stage_environment { void retire_allocation(unsigned) {} }

#define SLOW(T,N) T slow_ld##N(std::uint32_t address){return mapped_read<T>(address);} \
    void slow_st##N(std::uint32_t address,T value){mapped_write(address,value);}
SLOW(std::uint8_t,8) SLOW(std::uint16_t,16) SLOW(std::uint32_t,32) SLOW(std::uint64_t,64)
void slow_ld128(std::uint32_t,Reg128&){throw std::runtime_error("slow128");}
void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("slow128");}
std::uint32_t mfc0(Cpu &c, unsigned reg, unsigned) { return c.cop0[reg]; }
void set_interrupts(Cpu &c, bool enabled) {
    if (enabled) c.cop0[12] |= 0x10000; else c.cop0[12] &= ~0x10000;
}
bool preempt(Cpu &c) {
    ++calls.preempts;observe('P',event_write_address,0);
    if(event_write_address)g_ram[event_write_address]^=0x11;
    if(yield_at_preempt)return true;
    c.budget=47; // a due event/refill can keep the same task running
    return false;
}
}
static void witness(unsigned pc) {
    if (pc == 0x100388) ++calls.allocations;
    if (pc == 0x1003c0) ++calls.frees;
}
static void report_diagnostic(Cpu &c) {
    ++calls.diagnostics;
    observe('D',c.r[4].w[0],0);
    c.pc = c.r[31].w[0];
}
static unsigned observe_native_tokens(Cpu &c, at1_native_lzr::Continuation from) {
    const auto before = c.r[7].w[0], output = c.r[11].w[0];
    const auto done = at1_native_lzr::run(c, from);
    native_tokens += c.r[7].w[0] - before;
    native_bytes += c.r[11].w[0] - output;
    return done;
}
#include "native_lzr_actual_aot.hpp"

constexpr unsigned kSource = 0x1100000, kSize = 0x1200000, kDestination = 0x1400000;
constexpr unsigned kFrame = 0x17fffc0, kReturn = 0xface000;
static std::vector<std::uint8_t> baseline(kRamSize), before_ram(kRamSize), expected_ram(kRamSize);
struct Stream {
    std::vector<std::uint8_t> modes, payload, expected;
    void literal(std::uint8_t value) { modes.push_back(0); payload.push_back(value); expected.push_back(value); }
    void run(unsigned count, unsigned seed = 0x31) {
        require(count <= 255, "literal run count"); modes.push_back(1); payload.push_back(count);
        for (unsigned i = 0; i < count; ++i) { const auto value = std::uint8_t(seed + i); payload.push_back(value); expected.push_back(value); }
    }
    void fill(unsigned count, std::uint8_t value = 0x87) {
        require(count <= 255, "fill count"); modes.push_back(2); payload.push_back(count); payload.push_back(value);
        expected.insert(expected.end(), count, value);
    }
    void reference(unsigned distance, unsigned count) {
        require(distance && distance <= expected.size() && distance <= 4095 && count <= 15, "reference input");
        modes.push_back(3); payload.push_back(distance >> 4); payload.push_back((distance << 4) | count);
        for (unsigned i = 0; i < count; ++i) expected.push_back(expected[expected.size() - distance]);
    }
    std::vector<std::uint8_t> encode() const {
        std::vector<std::uint8_t> bytes(16 + (modes.size() + 3) / 4);
        std::memcpy(bytes.data(), "LZR\0", 4);
        const unsigned fields[] = {unsigned(modes.size() * 2), unsigned(payload.size()), unsigned(expected.size())};
        for (unsigned f = 0; f < 3; ++f)
            for (unsigned b = 0; b < 4; ++b) bytes[4 + f * 4 + b] = fields[f] >> (8 * b);
        for (unsigned i = 0; i < modes.size(); ++i) bytes[16 + i / 4] |= modes[i] << (6 - 2 * (i & 3));
        bytes.insert(bytes.end(), payload.begin(), payload.end()); return bytes;
    }
};
static Cpu initial(const Stream &stream, int budget) {
    std::copy(baseline.begin(), baseline.end(), g_ram);
    std::fill_n(g_spr,kScratchpadSize,0);
    mapped.fill(0); side_effect_read=0;
    const auto encoded = stream.encode(); std::copy(encoded.begin(), encoded.end(), g_ram + kSource);
    Cpu c{};
    for (unsigned i = 0; i < 32; ++i) {
        c.r[i].d[0] = 0x1234000000000000ull + i; c.r[i].d[1] = 0xabcd000000000000ull + i;
    }
    c.r[0] = {}; c.r[4].d[0] = kSource; c.r[5].d[0] = kSize;
    c.r[28].d[0] = 0xa7ea70; c.r[29].d[0] = kFrame + 64;
    c.r[31].d[0] = kReturn; c.cop0[12] = 0x70010c01;
    c.pc = 0x1039c4; c.budget = budget;
    st32(kSize, 0xdeadbeef); return c;
}
static Cpu leaf(const Stream &stream, int budget, bool token_boundary = false) {
    auto c = initial(stream, budget);
    c.pc = 0x1037bc; c.r[4].d[0] = kFrame; c.r[29].d[0] = kFrame;
    c.r[31].d[0] = 0x103a80; c.r[16].d[0] = kSource;
    c.r[17].d[0] = kSize; c.r[18].d[0] = stream.expected.size();
    const auto payload = kSource + 16 + (stream.modes.size() + 3) / 4;
    st32(kFrame, kDestination); st32(kFrame + 4, 0xdeadbeef);
    st32(kFrame + 8, kSource + 16); st32(kFrame + 12, stream.modes.size() * 2);
    st32(kFrame + 16, payload); st32(kFrame + 20, stream.payload.size());
    if (token_boundary) {
        c.pc = 0x1037f0; c.r[29].d[0] -= 16; st64(kFrame - 16, c.r[31].d[0]);
        c.r[7].d[0] = 0; c.r[8].d[0] = kSource + 16; c.r[9].d[0] = 192;
        c.r[10].d[0] = payload; c.r[11].d[0] = kDestination;
        c.r[14].d[0] = 0; c.r[15].d[0] = g_ram[kSource + 16];
    }
    return c;
}
static void equal_cpu(const Cpu &expected, const Cpu &actual) {
    if (!std::memcmp(&expected, &actual, sizeof actual)) return;
    std::string why = context + " CPU pc=" + std::to_string(actual.pc) + " budget expected=" +
        std::to_string(expected.budget) + " actual=" + std::to_string(actual.budget);
    for (unsigned i = 0; i < 32; ++i) if (std::memcmp(&expected.r[i], &actual.r[i], sizeof(Reg128)))
        why += " r" + std::to_string(i) + "=" + std::to_string(expected.r[i].d[0]) + "/" + std::to_string(actual.r[i].d[0]);
    throw std::runtime_error(why);
}
static Calls paired(Cpu &c, unsigned stop = kReturn, unsigned depth = 0) {
    Calls total;
    for (unsigned turn = 0;; ++turn) {
        require(turn < 20000, context + " continuation loop");
        resumed.insert(c.pc);
        std::copy_n(g_ram, kRamSize, before_ram.begin());
        std::array<std::uint8_t,kScratchpadSize> before_scratch, expected_scratch;
        std::copy_n(g_spr,kScratchpadSize,before_scratch.begin());
        const auto before_mapped = mapped;
        Cpu expected = c; calls = {}; accesses.clear(); running=&expected;
        original::dispatch(expected, turn ? 0 : depth);
        const auto original_calls = calls;
        const auto original_accesses = accesses;
        const auto expected_mapped = mapped;
        std::copy_n(g_spr,kScratchpadSize,expected_scratch.begin());
        std::copy_n(g_ram, kRamSize, expected_ram.begin());
        std::copy(before_ram.begin(), before_ram.end(), g_ram);
        std::copy(before_scratch.begin(),before_scratch.end(),g_spr);
        mapped=before_mapped; calls = {}; accesses.clear(); running=&c;
        native::dispatch(c, turn ? 0 : depth);
        equal_cpu(expected, c);
        if (std::memcmp(g_ram, expected_ram.data(), kRamSize)) {
            const auto where = std::mismatch(expected_ram.begin(), expected_ram.end(), g_ram).first - expected_ram.begin();
            throw std::runtime_error(context + " full RAM mismatch " + std::to_string(where));
        }
        require(std::equal(expected_scratch.begin(),expected_scratch.end(),g_spr),context+" scratchpad mismatch");
        require(mapped==expected_mapped,context+" mapped destination mismatch");
        if (accesses != original_accesses) {
            std::size_t at=0;
            while(at<accesses.size() && at<original_accesses.size() && accesses[at]==original_accesses[at]) ++at;
            throw std::runtime_error(context+" ordered memory/callback mismatch at "+std::to_string(at));
        }
        require(!std::memcmp(&calls, &original_calls, sizeof calls), context + " boundary calls changed");
        total.allocations += calls.allocations; total.frees += calls.frees;
        total.preempts += calls.preempts;
        total.diagnostics += calls.diagnostics;
        checkpoints += calls.preempts;
        if (c.pc == stop) break;
        c.pc &= ~kUnwind;
        if (c.budget < 0) c.budget = 20000;
    }
    return total;
}
static void compare_leaf(const Stream &stream, int budget) {
    require(at1_native_lzr::decode(stream.encode(), stream.expected.size()) == stream.expected,
            "host-owned LZR output");
    auto c = leaf(stream, budget); paired(c, 0x103a80);
    require(ld32(kFrame + 4) == stream.expected.size(), context + " leaf output size");
    require(stream.expected.empty() || !std::memcmp(g_ram + kDestination, stream.expected.data(), stream.expected.size()), context + " independent output");
    ++cases;
}
static void compare_wrapper(const Stream &stream, int budget, unsigned depth) {
    auto c = initial(stream, budget); const auto before = c;
    const auto load = paired(c, kReturn, depth);
    require(load.allocations == 1 && !load.frees, "original allocator count");
    require(c.r[2].w[0] == 0xe00010 && ld32(kSize) == stream.expected.size(), "original allocation/out-size");
    require(stream.expected.empty() || !std::memcmp(g_ram + c.r[2].w[0], stream.expected.data(), stream.expected.size()), "wrapper independent output");
    for (unsigned i : {16u,17u,18u,29u,31u})
        require(!std::memcmp(&before.r[i], &c.r[i], sizeof(Reg128)), "wrapper callee-save128");
    c.r[4].d[0] = c.r[2].d[0]; c.r[31].d[0] = kReturn; c.pc = 0x1003c0;
    const auto release = paired(c);
    require(release.frees == 1 && !release.allocations, "original free count");
    require(ld32(0x8fb808) == 0xe00008 && ld32(0xe0000c) == 0x100001, "original free restored heap");
    ++cases;
}
static void literal_batches() {
    for (unsigned length : {65531u, 65532u, 65533u, 131073u}) {
        Stream stream;
        for (unsigned i = 0; i < length; ++i) stream.literal(i * 83);
        context = "large literal resource=" + std::to_string(length);
        compare_leaf(stream, 10000000);
    }
    for (unsigned phase = 0; phase < 4; ++phase) {
        Stream stream;
        stream.run(64);
        while ((stream.modes.size() & 3) != phase) stream.literal(0x9d);
        for (unsigned i = 0; i < 519; ++i) stream.literal(i * 31);
        stream.run(0); stream.fill(7); stream.reference(1, 15);
        for (int budget : {117, 118, 119, 235, 236, 237, 20000}) {
            context = "literal resource phase=" + std::to_string(phase) + " budget=" + std::to_string(budget);
            compare_leaf(stream, budget);
        }
    }
    Stream stream;
    for (unsigned i = 0; i < 64; ++i) stream.literal(i);
    for (bool short_payload : {false, true}) {
        auto c = leaf(stream, 100000, true);
        if (short_payload) {
            st32(kSource + 8, 63); st32(kFrame + 20, 63);
        } else {
            st32(kSource + 12, 63); c.r[18].d[0] = 63;
        }
        const auto before = c;
        std::copy_n(g_ram, kRamSize, before_ram.begin());
        require(!at1_native_lzr::decode_tokens(c), "short literal resource accepted");
        equal_cpu(before, c);
        require(!std::memcmp(before_ram.data(), g_ram, kRamSize), "short literal resource partially published");
        ++guard_cases;
    }
}

// Reuse the production decoder and exact guest ABI above. Initialization and
// output checks are outside the timed interval. No game/frame-speed claim is
// inferred from these independently authored resource-loading workloads.
static void benchmark_literals() {
    std::cout << "[";
    for (unsigned workload = 0; workload < 3; ++workload) {
        Stream stream;
        for (unsigned block = 0; block < 1024; ++block) {
            if (workload == 2) {
                stream.run(255, block); stream.fill(255, block); stream.reference(17, 15);
            } else {
                for (unsigned i = 0; i < 512; ++i) stream.literal(i + block);
                if (workload) { stream.run(31); stream.fill(64); stream.reference(17, 15); }
            }
        }
        constexpr unsigned iterations = 48;
        const auto initial = leaf(stream, 20000, true);
        Cpu c;
        calls = {}; accesses.clear(); accesses.reserve(65536);
        const auto start = std::chrono::steady_clock::now();
        for (unsigned iteration = 0; iteration < iterations; ++iteration) {
            c = initial; running = &c;
            auto from = at1_native_lzr::Continuation::Token;
            for (;;) {
                const auto result = at1_native_lzr::decode(c, from);
                if (result == at1_native_lzr::Result::Complete) break;
                require(result == at1_native_lzr::Result::Suspended, "benchmark decoder diagnostic");
                from = static_cast<at1_native_lzr::Continuation>(c.pc & ~kUnwind);
                c.budget = 20000;
            }
        }
        const auto elapsed = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        require(std::equal(stream.expected.begin(), stream.expected.end(), g_ram + kDestination),
                "benchmark output differs from authored resource");
        if (workload) std::cout << ',';
        std::cout << "{\"workload\":\"" << (workload == 0 ? "literal" : workload == 1 ? "mixed" : "runs")
                  << "\",\"output_bytes\":" << stream.expected.size() << ",\"iterations\":" << iterations
                  << ",\"elapsed_ms\":" << elapsed << ",\"suspensions\":" << calls.preempts
                  << ",\"final_budget\":" << c.budget << "}";
    }
    std::cout << "]\n";
}
static void refuse_failed_allocation() {
    Stream stream;
    stream.run(64);
    auto c = initial(stream, 20000);
    const auto caller = c;
    // Let the real wrapper create its guest frame and suspend at the allocator
    // boundary. Complete that call with the same null result as an exhausted heap.
    native::dispatch(c, kMaxDepth);
    require(c.pc == 0x100388 && c.r[31].w[0] == 0x103a4c, "LZR wrapper did not request output");
    c.pc = c.r[31].w[0];
    c.r[2].d[0] = 0;
    std::copy_n(g_ram, kRamSize, before_ram.begin());
    accesses.clear();
    running = &c;
    native::dispatch(c, 0);
    require(c.pc == kReturn && c.r[2].w[0] == 0 &&
            c.r[29].d[0] == caller.r[29].d[0], "LZR allocation failure did not return to caller");
    require(std::equal(before_ram.begin(), before_ram.end(), g_ram), "LZR wrote after allocation failure");
}
static void guards() {
    Stream stream; stream.run(10); stream.reference(1, 4);
    for (unsigned test = 1; test < 28; ++test) {
        auto c = leaf(stream, 100000, true);
        const auto update_header = [&](unsigned field, unsigned value) {
            st32(kSource + field, value);
            if (field == 4) st32(kFrame + 12, value);
            if (field == 8) st32(kFrame + 20, value);
            if (field == 12) c.r[18].d[0] = value;
        };
        switch (test) {
        case 1: c.r[31].d[0] = 0x103a84; break;
        case 2: ++c.r[29].d[0]; break;
        case 3: c.r[29].d[0] = kRamSize - 16; break;
        case 4: g_ram[kSource] = 'X'; break;
        case 5: update_header(4, 3); break;
        case 6: update_header(4, 0xfffffff0); break;
        case 7: update_header(12, kRamSize); break;
        case 8: update_header(8, 0xffffffff); break;
        case 9: st32(kFrame + 8, kSource + 17); break;
        case 10: c.r[10].d[0] = kSource; break;
        case 11: --c.r[11].d[0]; break;
        case 12: c.r[9].d[0] = 48; break;
        case 13: c.r[15].d[0] ^= 1; break;
        case 14: c.budget = -1; break;
        case 15: c.budget = 1; break;
        case 16: st32(kFrame, kSource); c.r[11].d[0] = kSource; break;
        case 17: st32(kFrame, kFrame); c.r[11].d[0] = kFrame; break;
        case 18: c.r[17].d[0] = kDestination; break;
        case 19: st32(0x1037f0, 0); break;
        case 20: update_header(4, 0); break;
        case 21: c.r[7].d[0] = stream.modes.size(); break;
        case 22: c.r[4].d[0] |= 1ull << 32; break;
        case 23: g_ram[c.r[10].w[0] + 11] = 255; break;
        case 24: update_header(8, stream.payload.size() - 1); break;
        case 25: update_header(12, stream.expected.size() - 1); break;
        case 26: update_header(8, stream.payload.size() + 1); break;
        case 27: update_header(12, stream.expected.size() + 1); break;
        }
        const auto before = c; std::copy_n(g_ram, kRamSize, before_ram.begin());
        require(!at1_native_lzr::decode_tokens(c), "guard accepted " + std::to_string(test));
        equal_cpu(before, c);
        require(!std::memcmp(before_ram.data(), g_ram, kRamSize), "guard partially published " + std::to_string(test));
        ++guard_cases;
    }
}

static void batch_publication() {
    Stream stream;
    for (unsigned i = 0; i != 256; ++i) stream.literal(i);
    auto c = leaf(stream, 100000, true);
    const auto destination = kDestination + 4090; // crosses two subscribed pages
    st32(kFrame, destination);
    c.r[11].d[0] = destination;
    const auto before = ram_revision::stamp(destination, stream.expected.size(), true);
    const auto neighbour = ram_revision::stamp(kDestination + 8192, 1, true);
    require(at1_native_lzr::decode_tokens(c), "validated publication did not complete");
    require(std::equal(stream.expected.begin(), stream.expected.end(), g_ram + destination),
            "batched publication changed payload bytes");
    require(ram_revision::stamp(destination, stream.expected.size(), false) > before &&
            ram_revision::stamp(destination, 1, false) > before &&
            ram_revision::stamp(destination + 255, 1, false) > before,
            "batched publication missed a touched proof page");
    require(ram_revision::stamp(kDestination + 8192, 1, false) == neighbour,
            "batched publication invalidated an untouched owner");

    c = leaf(stream, 100000, true);
    g_ram[c.r[10].w[0]] ^= 0x10; // a valid changed payload still publishes normally
    c.budget = 1; // no complete token can cross this scheduler boundary
    const auto suspended = ram_revision::stamp(kDestination, stream.expected.size(), true);
    require(!at1_native_lzr::decode_tokens(c) &&
            ram_revision::stamp(kDestination, stream.expected.size(), false) == suspended,
            "refused batch invalidated a resource before yielding");
}

static void deferred_batch_operands() {
    Stream stream;
    stream.literal(0x33);
    stream.run(37);
    stream.reference(16, 5);
    auto c = leaf(stream, 100000, true);
    constexpr unsigned pixel = 0x1900100;
    bool touched = false;
    publish_ram_probe(pixel, 1, [&](std::uint8_t *bytes) { *bytes = 0x71; touched = true; });
    require(at1_native_lzr::decode_tokens(c) && !touched &&
            std::equal(stream.expected.begin(), stream.expected.end(), g_ram + kDestination),
            "LZR batch forced unrelated RGB24 write");
    require(ld8(pixel) == 0x71 && touched, "unrelated deferred byte was lost");

    for (const auto operand : {kSource + 20, kDestination + 1}) {
        c = leaf(stream, 100000, true);
        const auto expected = c;
        touched = false;
        const auto original = g_ram[operand];
        publish_ram_probe(operand, 1, [&, original](std::uint8_t *bytes) { *bytes = original; touched = true; });
        require(!at1_native_lzr::decode_tokens(c) && !touched,
                "speculative batch observed a pending operand");
        equal_cpu(expected, c);
        require(at1_native_lzr::decode(c, at1_native_lzr::Continuation::Token) ==
                    at1_native_lzr::Result::Complete &&
                std::equal(stream.expected.begin(), stream.expected.end(), g_ram + kDestination),
                "exact token engine returned the wrong decoded bytes");
        require(touched == (operand == kSource + 20) && !deferred_ram::pending.load(),
                "LZR must read the source and supersede the destination without reading it");
    }
}

static void routed(Cpu &c, unsigned depth=0) {
    paired(c,0x103a80,depth);
    ++routed_cases; ++cases;
}

static void general_engine() {
    // Every flag phase and token kind must preserve exact output and callbacks,
    // including a yield in the middle of the final token's copy/fill run.
    for (unsigned phase=0;phase<4;++phase) for (unsigned kind=0;kind<4;++kind) {
        Stream stream; stream.run(16);
        while ((stream.modes.size()&3)!=phase) stream.literal(0x52);
        if (kind==0) stream.literal(0x93);
        if (kind==1) stream.run(11,0x61);
        if (kind==2) stream.fill(11,0xa5);
        if (kind==3) stream.reference(3,11);
        stream.literal(0x29);
        for (int budget:{0,20000}) {
            auto c=leaf(stream,budget);

            context="phase="+std::to_string(phase)+" kind="+std::to_string(kind);
            routed(c);
        }
    }

    {
        Stream stream;stream.run(31);stream.fill(31);stream.reference(3,15);stream.literal(0x51);
        auto c=leaf(stream,0);
        yield_at_preempt=false;event_write_address=kSource+18;

        context="due-event mutation and refill without unwind";routed(c);
        yield_at_preempt=true;event_write_address=0;
    }

    Stream stream; stream.run(16,0x41);stream.fill(7,0x96);stream.reference(3,7);stream.literal(0x5a);
    const auto encoded=stream.encode();
    // Keep the same descriptor contract with scratchpad-backed source/output.
    {
        auto c=leaf(stream,0);
        std::copy(encoded.begin(),encoded.end(),g_spr+0x100);
        c.r[16].d[0]=kScratchpadBase+0x100;
        st32(kFrame,kScratchpadBase+0x800);
        st32(kFrame+8,kScratchpadBase+0x110);
        st32(kFrame+16,kScratchpadBase+0x110+(stream.modes.size()+3)/4);

        context="scratchpad source/output";routed(c);
        require(std::equal(stream.expected.begin(),stream.expected.end(),g_spr+0x800),"scratchpad independent output");
    }
    // Mapped handlers represent observable I/O. Compare the complete ordered
    // read/write log, including CPU scratch/cursors/budget at each callback.
    for (unsigned route=0;route<3;++route) for (int budget:{0,20000}) {
        auto c=leaf(stream,budget);
        if(route!=1) {
            std::copy(encoded.begin(),encoded.end(),mapped.begin()+0x100);
            c.r[16].d[0]=kMapped+0x100;
            st32(kFrame+8,kMapped+0x110);
            st32(kFrame+16,kMapped+0x110+(stream.modes.size()+3)/4);
        }
        if(route!=0)st32(kFrame,kMapped+0x1000);
        if(route==2) {
            std::memcpy(mapped.data()+0x4000,g_ram+kFrame,24);
            c.r[4].d[0]=kMapped+0x4000;
        }
        context="mapped source/output/descriptor route="+std::to_string(route);routed(c);
        const auto *output=route==0?g_ram+kDestination:mapped.data()+0x1000;
        require(std::equal(stream.expected.begin(),stream.expected.end(),output),"mapped independent output");
    }
    {
        Stream changing;changing.run(16,0x41);changing.reference(1,7);
        auto c=leaf(changing,0);
        const auto bytes=changing.encode();
        std::copy(bytes.begin(),bytes.end(),mapped.begin()+0x100);
        c.r[16].d[0]=kMapped+0x100;
        st32(kFrame+8,kMapped+0x110);
        st32(kFrame+16,kMapped+0x111);
        side_effect_read=kMapped+0x100+bytes.size()-1;
        context="backreference low byte changes between its two mapped reads";routed(c);
        require(ld32(kFrame+4)==24,"side-effecting second read selects eight copies");
        side_effect_read=0;
    }
    // A literal run's next input can be overwritten by its previous output.
    {
        Stream overlap;overlap.run(8,0x41);
        auto c=leaf(overlap,0);
        const auto payload=kSource+17;
        st32(kFrame,payload+2);
        context="forward overlapping literal input/output";routed(c);
        require(std::all_of(g_ram+payload+2,g_ram+payload+10,[](auto b){return b==0x41;}),"overlapping run is byte ordered");
    }
    // Output changes the next flag in-place: the next token becomes a run.
    {
        Stream alias;alias.modes={0,0};alias.payload={0x10,2,'A','B'};alias.expected.resize(3);
        auto c=leaf(alias,0);st32(kFrame,kSource+16);
        context="output aliases reloaded flags";routed(c);
        require(ld32(kFrame+4)==3 && g_ram[kSource+16]==0x10 && g_ram[kSource+17]=='A' && g_ram[kSource+18]=='B',"flag alias changes next token");
    }
    // The loop reads its descriptor each time. The first output extends the
    // token count from one to two; the second leaves that count unchanged.
    {
        Stream alias;alias.modes={0};alias.payload={4,0};alias.expected.resize(2);
        auto c=leaf(alias,0);st32(kFrame,kFrame+12);
        context="output extends descriptor token count";routed(c);
        require(ld32(kFrame+4)==2 && ld32(kFrame+12)==4,"descriptor reload after alias");
    }
    for(unsigned distance:{0u,4u}) {
        Stream odd;odd.modes={3};odd.payload={std::uint8_t(distance>>4),std::uint8_t((distance<<4)|7)};odd.expected.resize(7);
        auto c=leaf(odd,0);
        for(unsigned i=0;i<16;++i)g_ram[kDestination-4+i]=std::uint8_t(0x61+i);
        context="zero/before-output backreference distance="+std::to_string(distance);routed(c);
    }
    {
        Stream unusual;unusual.run(9);unusual.fill(9);unusual.reference(2,7);
        auto c=leaf(unusual,0);
        c.r[16].d[0]=0xf0000000; // not the wrapper ABI: leaf consumes descriptor
        c.r[17].d[0]=0xf0000000;c.r[18].d[0]=0;
        std::memcpy(g_ram+kSource,"BAD!",4);
        st32(0x1037f0,0); // original compiled code does not execute patched RAM
        context="non-wrapper caller and non-LZR header";routed(c);
    }
    for(unsigned bits:{0u,3u,0xffffffffu,0x80000000u}) {
        Stream odd;odd.literal(0x72);
        auto c=leaf(odd,0);st32(kFrame+12,bits);
        context="zero/odd/negative descriptor bit count="+std::to_string(bits);routed(c);
    }
    // Direct dispatch to the first fill store is a real exported AOT entry,
    // distinct from the saved continuation after an already published byte.
    {
        Stream fill;fill.fill(7,0x67);
        auto c=leaf(fill,0,true);c.pc=0x103900;c.r[10].d[0]+=2;
        c.r[12].d[0]=7;c.r[13].d[0]=0;c.r[14].d[0]=0x67;c.r[15].d[0]=1;
        context="direct fill entry";routed(c);
    }
    // Invalid masks still call the original diagnostic through its original
    // depth/unwind edge. They do not throw or silently become a valid token.
    constexpr std::uint64_t invalid[]{5,6,7,9,10,11,13,17,31,33,47,49,65,127,129,193,0xffffffffu,1ull<<63};
    for(auto flag:invalid) for(unsigned depth:{0u,kMaxDepth}) {
        Stream odd;odd.literal(0x72);
        auto c=leaf(odd,0,true);c.r[9].d[0]=c.r[15].d[0]=flag;
        context="diagnostic mask="+std::to_string(flag);
        const auto result=paired(c,0x103a80,depth);
        require(result.diagnostics==1,"exact diagnostic callback count");
        ++diagnostic_cases;++cases;
    }
    for(unsigned pc:{0x1037f0u,0x1038c8u,0x103900u,0x103904u,0x10394cu,0x103974u})
        require(resumed.contains(pc),"missing original serialized continuation "+std::to_string(pc));
}

int main(int argc, char **argv) { try {
    require(argc == 2 || (argc == 3 && std::string(argv[2]) == "--benchmark"), "ELF argument [--benchmark]");
    std::ifstream file(argv[1], std::ios::binary | std::ios::ate);
    require(bool(file) && file.tellg() == 9974324, "ELF size");
    file.seekg(0x1000); file.read(reinterpret_cast<char*>(g_ram + 0x100000), 9938616);
    require(bool(file), "ELF read");
    for (unsigned i = 0; i < 128; ++i) {
        const auto p = 0x8fb800 + i * 8; st32(p + 8, p); st32(p + 12, p);
    }
    st32(0x8fb7f8, 0x8fb7f0); st32(0x8fb804, 0); st32(0x8fb808, 0xe00008);
    st32(0xe0000c, 0x100001); st64(0x8fbc08, 0xfffffff0ull);
    st32(0x8fbc58, 0); st32(0x8fbc5c, 0);
    std::copy_n(g_ram, kRamSize, baseline.begin());
    if (argc == 3) { benchmark_literals(); return 0; }
    // Literal-only streams must leave the original unrelated r12/r13 values
    // intact, including their noncanonical low halves and poisoned high lanes.
    for (unsigned length : {1u, 2u, 3u, 4u, 5u, 15u, 16u, 17u, 256u, 1025u}) {
        Stream literals;
        for (unsigned i = 0; i < length; ++i) literals.literal(i);
        context = "literal-only=" + std::to_string(length);
        compare_leaf(literals, 1000000); compare_leaf(literals, 28);
    }
    for (unsigned phase = 0; phase < 4; ++phase) for (unsigned mode = 0; mode < 4; ++mode)
        for (unsigned count : {0u, 1u, 2u, 15u, 255u}) {
            if ((!mode && count != 1) || (mode == 3 && count > 15)) continue;
            for (bool suffix : {false, true}) {
                Stream stream; stream.run(64);
                while ((stream.modes.size() & 3) != phase) stream.literal(0x51);
                if (!mode) stream.literal(0xd3);
                if (mode == 1) stream.run(count);
                if (mode == 2) stream.fill(count);
                if (mode == 3) stream.reference(count & 1 ? 1 : 17, count);
                if (suffix) stream.literal(0xe9);
                context = "mode=" + std::to_string(mode) + " phase=" + std::to_string(phase) + " count=" + std::to_string(count);
                compare_leaf(stream, 1000000);
                if (suffix && (count == 255 || (mode == 3 && count == 15)))
                    for (int budget : {-1, 0, 12, 13, 28, 29, 30, 255, 512, 1023, 2047, 2048, 2049})
                        compare_leaf(stream, budget);
            }
        }
    std::mt19937 random(0x25604);
    for (unsigned sample = 0; sample < 48; ++sample) {
        Stream stream; stream.run(64);
        for (unsigned token = 0; token < 100; ++token) {
            switch (random() % 4) {
            case 0: stream.literal(random()); break;
            case 1: stream.run(random() % 256, random()); break;
            case 2: stream.fill(random() % 256, random()); break;
            case 3: stream.reference(1 + random() % std::min<std::size_t>(4095, stream.expected.size()), random() % 16); break;
            }
        }
        context = "random=" + std::to_string(sample); compare_leaf(stream, sample * 43);
        if (sample < 4) for (unsigned depth : {0u, kMaxDepth}) for (int budget : {0, 20000})
            compare_wrapper(stream, budget, depth);
    }
    Stream large;
    for (unsigned i = 0; i < 6000; ++i) large.fill(16, i);
    context = "large batches"; compare_leaf(large, 10000000); compare_wrapper(large, 20000, kMaxDepth);
    Stream distance;
    for (unsigned i = 0; i < 17; ++i) distance.run(255, i);
    for (unsigned i = 0; i < 4; ++i) distance.reference(4095, 15);
    context = "maximum distance"; compare_wrapper(distance, 20000, 0);
    // Exhaust the format's short references against both the original AOT
    // and Stream's byte-forward oracle: zero, disjoint and repeating spans.
    Stream references;
    for (unsigned i = 0; i < 17; ++i) references.run(255, i * 83);
    for (unsigned back = 1; back <= 4095; ++back)
        for (unsigned count = 0; count <= 15; ++count) references.reference(back, count);
    context = "all short backreferences"; compare_leaf(references, 10000000);
    Stream empty; context = "empty"; compare_leaf(empty, 0);
    // Valid streams may consist entirely of zero-count runs. The real guest
    // allocator still owns the zero-size allocation and its eventual free.
    for (unsigned phase = 0; phase < 4; ++phase) {
        Stream zero;
        for (unsigned i = 0; i <= phase; ++i) { zero.run(0); zero.fill(0); }
        context = "zero-output=" + std::to_string(phase);
        compare_leaf(zero, 1000000); compare_wrapper(zero, 20000, kMaxDepth);
    }
    context = "transactional guards"; guards();
    literal_batches();
    context = "batched resource publication"; batch_publication();
    deferred_batch_operands();
    refuse_failed_allocation();
    general_engine();
    std::cout << "{\"cases\":" << cases << ",\"guard_cases\":" << guard_cases
              << ",\"backreference_combinations\":" << 4095 * 16
              << ",\"native_tokens\":" << native_tokens << ",\"native_bytes\":" << native_bytes
              << ",\"preemption_checkpoints\":" << checkpoints
              << ",\"routed_cases\":" << routed_cases << ",\"diagnostic_cases\":" << diagnostic_cases
              << ",\"ordered_memory_and_callbacks_equal\":true,\"serialized_continuations_equal\":true"
              << ",\"full_cpu_and_ram_equal\":true,\"original_allocator_and_free\":true,\"game_launched\":false}\n";
    return 0;
} catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; } }
