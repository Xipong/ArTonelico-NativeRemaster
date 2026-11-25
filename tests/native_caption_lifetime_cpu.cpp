#include "at1_caption_transport.hpp"
#include "at1_q38_source.hpp"
#include "at1_scene_capture.hpp"
#include "dma_fixture_boundaries.hpp"
#include "gs/gif.hpp"
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace at1::model_transport {
struct Sender {
    bool running() const { return false; }
    int payload(std::uint32_t, std::span<const std::uint8_t>) {
        throw std::runtime_error("unexpected model diagnostic");
    }
} sender;
}

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on=false;
bool g_halted = false, g_state_request = false;
std::atomic<int> g_state_operation{0};
unsigned event_calls{}, refill_calls{};
std::optional<unsigned> event_scratch_write;

void run_due_events() {
    ++event_calls;
    // Rewriting identical bytes still invalidates their previous ownership.
    if (event_scratch_write) scratch_revision::written(*event_scratch_write, 1);
}
void refill(Cpu &c) { ++refill_calls; c.budget = 80; }

namespace kernel {
bool pending_unwind = false;
bool must_unwind() { return pending_unwind; }
}

#include "actual_preempt.inc"

namespace ee::live {
bool loaded = false;
bool has_loaded_libraries() { return loaded; }
}

namespace at1_hse_dma_hooks {
bool active = false;
void observe_dma(std::uint32_t, std::span<const std::uint8_t>, bool, bool) {
    throw std::runtime_error("unexpected HSE diagnostic");
}
}

namespace vif {
void transfer(int, const std::uint8_t *, unsigned) {
    throw std::runtime_error("unexpected VIF transfer");
}
}

namespace gif {
std::vector<std::uint8_t> bytes;
std::optional<at1::native_packets::Message> native;
unsigned deliveries;
void transfer(int path, const std::uint8_t *data, unsigned qwc) {
    if (path != 3) throw std::runtime_error("unexpected GIF path");
    ++deliveries;
    native.reset();
    bytes.assign(data, data + qwc * 16);
}
void transfer_hse(const std::uint8_t *data,unsigned qwc,std::span<const at1_scene_capture::hse_gif::Claim>) {
    transfer(3,data,qwc); // controlled GIF boundary; the real consumer has its own regression
}
void transfer_native(const at1::native_packets::Message &message) {
    transfer(3, message.packet.data(), message.qwc);
    native = message;
}
void transfer_scene(const at1_scene_provenance::Message &) {
    throw std::runtime_error("unexpected scene transfer");
}
void transfer_atlas(const atlas_dma::Message &) {
    throw std::runtime_error("unexpected atlas transfer");
}
void transfer_q38(const std::uint8_t *, unsigned, const q38_source::Receipt &) {
    throw std::runtime_error("unexpected Q38 transfer");
}
}

namespace dmac {
struct Channel { unsigned sadr = 0, chcr = 0; };
Channel g_ch[10];
const std::uint8_t *source(std::uint32_t address) {
    return address & 0x80000000u ? g_spr + (address & (kScratchpadSize - 1))
                                 : g_ram + (address & (kRamSize - 16));
}
void model_marker(int) { throw std::runtime_error("unexpected model marker"); }

#include "actual_dma.inc"
}
}

namespace {
using Packet = std::array<std::uint8_t, 80>;
constexpr unsigned bank_size = at1::native_packets::kBankBytes;
constexpr std::uint32_t scratch_address = 0x80000000u;

void require(bool condition, const char *why) {
    if (!condition) throw std::runtime_error(why);
}

Packet stage(unsigned offset, std::uint8_t seed) {
    Packet packet{};
    packet.fill(seed);
    constexpr std::uint64_t shape[] = {0x8400000000008001ull, 0xf5353160ull, 0x156};
    std::memcpy(packet.data(), shape, sizeof shape);
    ps2::scratch_revision::written(offset, packet.size());
    std::memcpy(ps2::g_spr + offset, packet.data(), packet.size());
    at1::native_ui::Canvas canvas;
    canvas.width = canvas.height = 1;
    canvas.rgba = {0x80ffffff};
    canvas.textured_state = true;
    auto &tail = canvas.texture_tail;
    tail.rgbaq = 0x80ffffff;
    tail.xyz0 = (1824u * 16u << 16) | (1728u * 16u);
    tail.xyz1 = ((1824u + 1u) * 16u << 16) | ((1728u + 1u) * 16u);
    require(at1::native_packets::stage(offset, packet, std::move(canvas)), "could not stage test claim");
    return packet;
}

void deliver(std::uint32_t address, std::span<const std::uint8_t> original, bool claims, const char *reason) {
    const auto count = ps2::gif::deliveries;
    ps2::dmac::deliver(2, address, original.size() / 16);
    require(ps2::gif::deliveries == count + 1, "DMA transfer must reach GIF once");
    require(std::ranges::equal(ps2::gif::bytes, original), "DMA modified the original packet bytes");
    require(bool(ps2::gif::native) == claims, reason);
    if (!claims) return;
    const auto &message = *ps2::gif::native;
    require(message.claim_count == 1 && message.claims.front().offset == 0, "incorrect source claim");
    at1::native_ui::Canvas canvas;
    const auto token = message.claims.front().token;
    const auto packet = std::span<const std::uint8_t, 80>(message.packet.data(), 80);
    require(at1::native_packets::take(token, packet, canvas), "sidecar could not be consumed");
    require(!at1::native_packets::take(token, packet, canvas), "retired claim could be consumed twice");
}

void reset() {
    at1::native_packets::reset();
    ps2::scratch_revision::invalidate();
    ps2::g_halted = ps2::g_state_request = ps2::kernel::pending_unwind = ps2::ee::live::loaded = false;
    ps2::g_state_operation = 0;
    ps2::event_calls = ps2::refill_calls = 0;
    ps2::event_scratch_write.reset();
}
}

int main(int argc, char **argv) {
    try {
        require(argc == 2, "one scenario required");
        const std::string_view scenario = argv[1];
        reset();
        if (scenario == "refill") {
            for (unsigned offset : {0u, bank_size}) {
                const auto packet = stage(offset, 0x13);
                ps2::Cpu cpu{};
                cpu.budget = -1;
                require(!ps2::preempt(cpu), "ordinary budget refill requested an unwind");
                require(cpu.budget == 80 && ps2::event_calls == ps2::refill_calls, "original scheduler calls changed");
                deliver(scratch_address + offset, packet, true, "ordinary budget refill lost a live scratch claim");
                deliver(scratch_address + offset, packet, false, "bank retirement revived its old claim");
            }
            require(ps2::event_calls == 2, "due events were skipped");
        } else if (scenario == "ram" || scenario == "empty-bank") {
            for (unsigned offset : {0u, bank_size}) {
                const auto packet = stage(offset, 0x24);
                Packet unrelated{};
                unrelated.fill(0x36);
                const auto other = bank_size - offset;
                const auto address = scenario == "ram" ? 0x420u : scratch_address + other;
                std::memcpy(scenario == "ram" ? ps2::g_ram + address : ps2::g_spr + other, unrelated.data(), unrelated.size());
                deliver(address, unrelated, false, "unrelated transfer gained a claim");
                deliver(scratch_address + offset, packet, true, "unrelated DMA discarded the pending bank");
            }
        } else if (scenario == "both-banks" || scenario == "short-dma") {
            for (unsigned first : {0u, bank_size}) {
                const auto other = bank_size - first;
                const auto one = stage(first, 0x37), two = stage(other, 0x48);
                if (scenario == "short-dma") {
                    deliver(scratch_address + first, std::span(one).first(16), false, "sub-packet DMA gained a claim");
                    deliver(scratch_address + first, one, false, "terminal short DMA left its same-bank claim live");
                } else {
                    deliver(scratch_address + first, one, true, "first bank lost its claim");
                }
                deliver(scratch_address + other, two, true, "first bank retired a claim from its peer");
            }
        } else if (scenario == "range") {
            for (unsigned offset : {bank_size - 16, 2 * bank_size - 16}) {
                const auto first = stage(0, 0x59), second = stage(bank_size, 0x62);
                std::array<std::uint8_t, 32> crossed{};
                for (unsigned i = 0; i < crossed.size(); ++i)
                    crossed[i] = ps2::g_spr[(offset + i) % (2 * bank_size)];
                deliver(scratch_address + offset, crossed, false, "cross-bank or wrapping DMA gained a claim");
                deliver(scratch_address, first, false, "cross-bank or wrap left a stale first claim");
                deliver(scratch_address + bank_size, second, false, "cross-bank or wrap left a stale second claim");
            }
        } else if (scenario == "unwind" || scenario == "loaded-library") {
            for (unsigned reason = 0; reason < (scenario == "unwind" ? 4 : 1); ++reason) {
                reset();
                const auto first = stage(0, 0x73), second = stage(bank_size, 0x87);
                if (scenario == "unwind") {
                    ps2::g_halted = reason == 0;
                    ps2::g_state_request = reason == 1;
                    ps2::g_state_operation = reason == 2 ? 1 : 0;
                    ps2::kernel::pending_unwind = reason == 3;
                    ps2::Cpu cpu{};
                    require(ps2::preempt(cpu), "terminal scheduler state did not request an unwind");
                } else {
                    ps2::ee::live::loaded = true;
                    deliver(scratch_address, first, false, "loaded library activated native caption ownership");
                    ps2::ee::live::loaded = false;
                }
                deliver(scratch_address, first, false, "unsafe state left the first claim live");
                deliver(scratch_address + bank_size, second, false, "unsafe state left the second claim live");
            }
        } else if (scenario == "event-aba") {
            const auto first = stage(0, 0x91), second = stage(bank_size, 0xa3);
            ps2::event_scratch_write = 0;
            ps2::Cpu cpu{};
            require(!ps2::preempt(cpu), "nonterminal due event requested an unwind");
            deliver(scratch_address, first, false, "ABA rewrite revived the first claim");
            deliver(scratch_address + bank_size, second, true, "ABA rewrite lost the unaffected peer bank");
        } else {
            throw std::runtime_error("unknown test scenario");
        }
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
