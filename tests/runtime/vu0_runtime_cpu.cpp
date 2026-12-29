// Real VIF upload/start and VU0 execution. Expected values are arithmetic,
// authored control flow and output bytes; no cache or decoder fields are read.
#include "ee/hw.hpp"
#include "vif.hpp"
#include "vu_micro.hpp"
#include "graphics_sync.hpp"
#include "ps2/system.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "ps2/vu_ops.hpp"
#include "vu0_arithmetic.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
alignas(64) std::uint8_t g_vu0_code[4096]{}, g_vu0_mem[4096]{};
Cpu g_cpu{};
Options g_options{};
bool halted() { return false; }
std::uint64_t frame_count() { return 0; }
namespace hw {
unsigned interrupts{};
void intc_raise(unsigned irq) {
    if (irq != 4 && irq != 5) throw std::runtime_error("unexpected interrupt");
    ++interrupts;
}
}
namespace dmac {
std::uint32_t read(std::uint32_t) { return 0; }
void resume(int) {}
}
}

namespace {
using namespace ps2;
using Pair = std::array<std::uint32_t, 2>;
constexpr Pair nop{0x8000033c, 0x000002ff};
constexpr unsigned end = 0x40000000;

void check(bool value, const char *why) { if (!value) throw std::runtime_error(why); }
unsigned bits(float value) { return std::bit_cast<unsigned>(value); }
unsigned add(unsigned dest, unsigned src, unsigned value) {
    return (8u << 25) | (dest << 16) | (src << 11) |
        ((value & 0x7800u) << 10) | (value & 0x7ffu);
}
unsigned branch(unsigned op, unsigned left, unsigned right, unsigned at, unsigned target) {
    return (op << 25) | (left << 11) | (right << 16) |
        (((target - at - 8u) / 8u) & 0x7ffu);
}
unsigned multiply_q(unsigned dest) { return (8u << 21) | (1u << 11) | (dest << 6) | 0x1cu; }
constexpr unsigned divide = (0x40u << 25) | (2u << 16) | (1u << 11) | (0xeu << 6) | 0x3cu;
constexpr unsigned waitq = (0x40u << 25) | (0xeu << 6) | 0x3fu;

void fresh() {
    vif::reset(); g_cpu = {}; g_cpu.vu0.vf[0].w[3] = bits(1);
    std::memset(g_vu0_mem, 0x65, sizeof g_vu0_mem);
    for (unsigned pc = 0; pc < sizeof g_vu0_code; pc += 8)
        std::memcpy(g_vu0_code + pc, nop.data(), 8);
    vu::code_changed();
}

void upload(unsigned address, std::span<const Pair> code, unsigned fragment = 0) {
    check(!code.empty() && code.size() <= 256, "invalid test program size");
    std::vector<unsigned> stream{0x4a000000u | ((unsigned(code.size()) & 255u) << 16) | (address / 8)};
    for (const auto &pair : code) stream.insert(stream.end(), pair.begin(), pair.end());
    if (fragment && fragment < stream.size()) {
        vif::transfer_words(0, stream.data(), fragment);
        vif::transfer_words(0, stream.data() + fragment, unsigned(stream.size()) - fragment);
    } else vif::transfer_words(0, stream.data(), unsigned(stream.size()));
}

void start(unsigned address = 0) {
    const unsigned command = 0x14000000u | (address / 8);
    vif::transfer_words(0, &command, 1);
}

void q_results() {
    for (unsigned address : {0u, 4088u}) {
        fresh();
        std::array<Pair, 5> code{{
            {divide, nop[1]}, {nop[0], multiply_q(3)}, {waitq, nop[1]},
            {nop[0], multiply_q(4) | end}, nop,
        }};
        const auto run = [&](float expected_after) {
            auto &r = vu::regs();
            r.q = bits(3); r.vf[1].w[0] = bits(4); r.vf[2].w[0] = bits(2);
            start(address);
            check(r.vf[3].w[0] == bits(12), "early multiplication lost the previous Q");
            check(r.vf[4].w[0] == bits(expected_after), "Q dependency did not observe the selected wait");
            check(r.q == bits(2), "completed divide result was not retired");
        };
        upload(address, code, 4); run(8); run(8);
        code[2] = nop; upload(address, code); run(12);
        code[2][0] = waitq; upload(address, code, 7); run(8);
    }
    // Both paths reach the same Q consumer; only one executes WAITQ.
    fresh();
    const std::array<Pair, 6> joined{{
        {divide, nop[1]}, {branch(0x28, 1, 0, 8, 32), nop[1]}, nop,
        {waitq, nop[1]}, {nop[0], multiply_q(3) | end}, nop,
    }};
    upload(0, joined);
    for (unsigned selector : {0u, 1u, 0u, 1u}) {
        auto &r = vu::regs(); r.vi[1] = selector;
        r.q = bits(3); r.vf[1].w[0] = bits(4); r.vf[2].w[0] = bits(2);
        start();
        check(r.vf[3].w[0] == bits(selector ? 8.f : 12.f), "branch join used a different path's Q");
    }
}

void branches() {
    for (unsigned op : {0x28u, 0x29u, 0x2cu, 0x2du, 0x2eu, 0x2fu})
    for (unsigned initial : {0u, 1u, 0x7ffcu, 0x8000u, 0xfffcu, 0xffffu})
    for (unsigned count = 0; count <= 8; ++count)
    for (bool exempt : {false, true}) {
        fresh();
        std::vector<Pair> code{nop};
        for (unsigned n = 0; n < count; ++n) code.push_back({add(5, 5, 1), nop[1]});
        if (exempt) code.push_back({(0x1bu << 25) | (5u << 16) | (1u << 11), nop[1]});
        const auto at = unsigned(code.size()) * 8;
        code.push_back({branch(op, 5, 1, at, at + 32), nop[1]}); code.push_back(nop);
        code.push_back({add(7, 0, 0x111), nop[1] | end}); code.push_back(nop);
        code.push_back({add(7, 0, 0x222), nop[1] | end}); code.push_back(nop);
        upload(0, code);
        auto &r = vu::regs(); r.vi[5] = initial; r.vi[1] = 1;
        const auto observed = std::uint16_t(exempt ? 1u : initial + (count > 4 ? count - 4 : 0));
        const auto signed_value = static_cast<std::int16_t>(observed);
        const bool taken = op == 0x28 ? observed == 1 : op == 0x29 ? observed != 1 :
            op == 0x2c ? signed_value < 0 : op == 0x2d ? signed_value > 0 :
            op == 0x2e ? signed_value <= 0 : signed_value >= 0;
        start();
        check(r.vi[7] == (taken ? 0x222 : 0x111), "integer branch delay changed the executed path");
        check(r.vi[5] == std::uint16_t(exempt ? 1 : initial + count), "branch lost an integer write");
        check(r.vi[0] == 0, "zero register changed");
    }
}

void replacement() {
    for (unsigned address : {0u, 504u, 4088u}) {
        fresh();
        const auto program = [](unsigned value) {
            return std::array<Pair, 3>{{{add(3, 0, value), nop[1]},
                {(5u << 25) | (8u << 21) | (3u << 16) | 31u, nop[1] | end}, nop}};
        };
        const auto expect = [&](unsigned value) {
            start(address);
            unsigned stored{}; std::memcpy(&stored, g_vu0_mem + 31 * 16, 4);
            check(vu::regs().vi[3] == value && stored == value, "uploaded program did not produce its result");
            check(g_vu0_mem[31 * 16 - 1] == 0x65 && g_vu0_mem[31 * 16 + 4] == 0x65,
                  "program store overwrote neighbouring bytes");
        };
        upload(address, program(7)); expect(7);
        upload(address, program(7), 2); expect(7);
        state::Writer checkpoint; vu::state(checkpoint);
        upload(address, program(13), 4); expect(13);
        const Pair other{add(4, 0, 99), nop[1] | end};
        upload(2048, std::span(&other, 1)); expect(13);
        state::Reader restore(checkpoint.out.data(), checkpoint.out.size()); vu::state(restore);
        expect(7);
    }
}

void unpack_results() {
    // The oracle addresses each output by its transfer-group index. The
    // production VIF consumes the complete stream, including configuration,
    // fragmented payloads and the following MARK, through its public API.
    std::mt19937 random(0x415431);
    std::array<unsigned, 1024> expected;
    for (unsigned attempt = 0; attempt < 18000; ++attempt) {
        vif::reset();
        for (auto &word : expected) word = random();
        std::memcpy(g_vu0_mem, expected.data(), sizeof g_vu0_mem);
        const unsigned mode = attempt % 5 == 0 ? random() % 4 : 0;
        unsigned cycle = (random() & 255) * 257;
        if (attempt % 27 == 0) cycle = 0;
        else if (attempt % 5 == 0) cycle = random() & 65535;
        else if (attempt % 5 == 1 || attempt % 5 == 2) {
            const unsigned write = 1 + random() % 32;
            cycle = (write << 8) | (write + 1 + random() % (255 - write));
        }
        const unsigned write = cycle >> 8 ? cycle >> 8 : 256;
        const unsigned read = cycle ? cycle & 255 : 256;
        const unsigned count_field = random() & 255;
        const unsigned count = count_field ? count_field : 256;
        const unsigned address = attempt % 4 == 0 ? 255 : random() & 1023;
        const bool masked = attempt % 5 == 0 && (random() & 1);
        const unsigned mask = random();
        std::array<unsigned, 4> row, column;
        for (auto &word : row) word = random();
        for (auto &word : column) word = random();
        auto expected_row = row;
        const unsigned source_count = read >= write ? count :
            (count / write) * read + std::min(count % write, read);
        std::vector<std::array<unsigned, 4>> source(source_count);
        for (auto &quadword : source) for (auto &word : quadword) word = random();
        for (unsigned output = 0; output < count; ++output) {
            const unsigned group = output / write, slot = output % write;
            const unsigned dest = (address + output + group * (read > write ? read - write : 0)) % 256;
            const bool supplied = read >= write || slot < read;
            const unsigned source_index = read >= write ? output : group * read + slot;
            for (unsigned lane = 0; lane < 4; ++lane) {
                const unsigned selector = masked ? (mask >> (8 * std::min(slot, 3u) + 2 * lane)) & 3 : 0;
                unsigned &target = expected[dest * 4 + lane];
                if (selector == 3) continue;
                if (selector == 2) { target = column[std::min(slot, 3u)]; continue; }
                if (selector == 1 || !supplied) { target = expected_row[lane]; continue; }
                target = source[source_index][lane];
                if (mode == 1 || mode == 2) target += expected_row[lane];
                if (mode == 2 || mode == 3) expected_row[lane] = target;
            }
        }
        std::vector<unsigned> stream{0x01000000u | cycle, 0x05000000u | mode, 0x20000000u, mask,
            0x30000000u, row[0], row[1], row[2], row[3], 0x31000000u,
            column[0], column[1], column[2], column[3]};
        stream.push_back((masked ? 0x7c000000u : 0x6c000000u) | (count_field << 16) |
            (random() & 0xc000u) | address);
        for (const auto &quadword : source) stream.insert(stream.end(), quadword.begin(), quadword.end());
        stream.push_back(0x07004321u);
        const unsigned split = 1 + random() % (unsigned(stream.size()) - 1);
        vif::transfer_words(0, stream.data(), split);
        if (attempt % 17 == 0) {
            state::Writer checkpoint; vif::state(checkpoint);
            vif::reset();
            state::Reader restore(checkpoint.out.data(), checkpoint.out.size()); vif::state(restore);
        }
        check(vif::read(0, 0x40) == cycle, "STCYCL readback changed across fragmented upload");
        vif::transfer_words(0, stream.data() + split, unsigned(stream.size()) - split);
        check(!std::memcmp(g_vu0_mem, expected.data(), sizeof g_vu0_mem), "VIF0 upload changed bytes or write positions");
        for (unsigned lane = 0; lane < 4; ++lane)
            check(vif::read(0, 0x100 + lane * 16) == expected_row[lane], "VIF0 upload lost row feedback");
        check(vif::read(0, 0x60) == 0 && vif::read(0, 0x30) == 0x4321,
            "VIF0 upload consumed the following command as payload");
    }
}

void control() {
    fresh(); graphics_sync::reset(); hw::interrupts = 0;
    const std::array<unsigned, 4> stream{0x06008000, 0x87001234, 0x06000000, 0x07005678};
    vif::transfer_words(1, stream.data(), 2);
    check(graphics_sync::read(0x20)==2 && vif::read(1,0x30)==0x1234 && hw::interrupts==1,
          "VIF1 lost EE mask or MARK interrupt");
    vif::transfer_words(1, stream.data()+2, 2);
    check(graphics_sync::read(0x20)==0 && vif::read(1,0x30)==0x5678,
          "VIF1 controls did not remain in source order");
    for (unsigned command : {0x14000000u, 0x15000000u, 0x17000000u, 0x4a010000u,
                             0x6c010000u, 0x7c010000u, 0x50000000u, 0x51000001u}) {
        vif::reset();
        const auto regs = vu::regs(); bool refused = false;
        try { vif::transfer_words(1, &command, 1); }
        catch (const std::runtime_error &) { refused = true; }
        check(refused, "retired graphics command was consumed");
        check(!std::memcmp(&regs, &vu::regs(), sizeof regs), "retired graphics command executed on VU0");
    }

}
}

static void arithmetic() {
    for (const auto &c : tc::cases()) {
        check(c.pairs.size() <= sizeof g_vu0_code / 8, "program too large");
        std::memset(g_vu0_code, 0, sizeof g_vu0_code);
        for (unsigned i = 0; i < c.pairs.size(); ++i)
            std::memcpy(g_vu0_code + 8 * i, c.pairs[i].data(), 8);
        vu::code_changed();
        std::memset(g_vu0_mem, 0, sizeof g_vu0_mem);
        auto &r = vu::regs();
        tc::init(r, c.vi1);
        vu::run(0);
        check(r.vi[c.check] == c.want && (c.mac == tc::kAny || r.mac == c.mac) &&
              (c.status == tc::kAny || r.status == c.status), c.name);
    }
}

int main(int argc, char **argv) {
    try {
        check(argc == 2, "scenario required"); const std::string_view scenario = argv[1];
        if (scenario == "arithmetic") arithmetic();
        else if (scenario == "q") q_results();
        else if (scenario == "branch") branches();
        else if (scenario == "replacement") replacement();
        else if (scenario == "unpack") unpack_results();
        else if (scenario == "control") control();
        else throw std::runtime_error("unknown scenario");
        std::cout << scenario << " PASS\n";
    } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
