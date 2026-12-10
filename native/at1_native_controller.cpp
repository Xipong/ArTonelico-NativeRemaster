#include "at1_native_controller.hpp"
#include "ps2/memory.hpp"
#include "ps2/generated.hpp"

#include <algorithm>
#include <atomic>
#include <array>
#include <cstdint>
#include <span>

namespace ps2::at1_native_controller {
namespace {

std::array<Sample, 2> ports{Sample{.connected = true}, Sample{}};
std::array<std::atomic<std::uint16_t>, 2> motors{};

// This is the game's controller record, read by the authored input math and
// the alternate movie input loop. The former device handle is a registration
// flag. Keeping the record at the game boundary also preserves checkpoints.
constexpr std::uint32_t controller = 0xadeaa0;
constexpr auto opened = controller;
constexpr auto was_ready = controller + 4;
constexpr auto status = controller + 8;
constexpr auto report_size = controller + 12;
constexpr auto report = controller + 28;
constexpr auto actuators = controller + 46;
constexpr auto motor_packet = controller + 47;
constexpr std::uint32_t vibration_patterns = 0xa7d3c0;
constexpr std::uint32_t module_ids = 0xa7d440;
constexpr std::uint32_t controller_module = 3;
constexpr std::array<std::uint8_t, 18> neutral{0xff, 0xff, 128, 128, 128, 128};

void return_to_caller(Cpu &cpu, std::int32_t result) {
    cpu.r[2].sd[0] = result;
    cpu.pc = cpu.r[31].w[0];
}

void reset_report() {
    st32(was_ready, 0);
    st32(status, 0);
    st32(report_size, 0);
    copy_to_ram(report, neutral.data(), neutral.size());
    drive_motors(0, false, 0);
}

}

void publish(unsigned port, const Sample &value) {
    ports[port] = value;
    if (!value.connected) motors[port].store(0, std::memory_order_relaxed);
}

const Sample &sample(unsigned port) { return ports[port]; }

void neutralize_ports() {
    for (unsigned port = 0; port < ports.size(); ++port) {
        ports[port] = Sample{.connected = ports[port].connected};
        motors[port].store(0, std::memory_order_relaxed);
    }
}

bool drive_motors(unsigned port, bool small, std::uint8_t large) {
    if (port >= ports.size() || !ports[port].connected) return false;
    motors[port].store(static_cast<std::uint16_t>(small | (large << 8)), std::memory_order_relaxed);
    return true;
}

std::uint16_t rumble(unsigned port) {
    return port < motors.size() ? motors[port].load(std::memory_order_relaxed) : 0;
}

void open(Cpu &cpu) {
    st32(opened, 1);
    reset_report();
    st16(motor_packet, 0);
    st16(controller + 49, 0);
    st32(controller + 52, 0);
    for (unsigned index = 0; index != 4; ++index) {
        const auto pattern = vibration_patterns + index * 20;
        st32(pattern, UINT32_MAX);
        st32(pattern + 4, 0);
        st32(pattern + 8, 0);
        st32(pattern + 12, 0);
        st32(pattern + 16, UINT32_MAX);
    }
    return_to_caller(cpu, 0);
}

void close(Cpu &cpu) {
    st32(opened, 0);
    reset_report();
    return_to_caller(cpu, 0);
}

Update refresh() {
    if (!ld32(opened)) return Update::closed;
    const auto &pad = sample(0);
    const bool ready = ld32(was_ready) != 0;
    if (!pad.connected) {
        if (ready) reset_report();
        return Update::reset;
    }
    if (!ready) {
        st32(status, 1);
        st32(was_ready, 1);
        st8(actuators, 3);
        return Update::reset;
    }

    auto bytes = neutral;
    const auto active_low = static_cast<std::uint16_t>(~pad.buttons);
    bytes[0] = static_cast<std::uint8_t>(active_low);
    bytes[1] = static_cast<std::uint8_t>(active_low >> 8);
    std::ranges::copy(pad.axes, bytes.begin() + 2);
    for (unsigned i = 0; i < 12; ++i) bytes[6 + i] = pad.pressure(i);
    if (!std::ranges::equal(bytes, std::span{ram_access_range(report,bytes.size()), bytes.size()}))
        copy_to_ram(report, bytes.data(), bytes.size());
    if (!ld32(report_size)) st32(report_size, bytes.size());
    return Update::sample;
}

void set_motors(Cpu &cpu) {
    const unsigned packed = ld8(motor_packet) | (unsigned{ld8(motor_packet + 1)} << 8);
    const bool accepted = ld32(opened) && ld32(was_ready) && drive_motors(
        0, (packed & 1u) != 0, static_cast<std::uint8_t>(packed >> 1));
    cpu.r[2].sd[0] = accepted;
}

void complete_motor_request(Cpu &cpu) {
    set_motors(cpu);
    cpu.r[2].d[0] ^= 1u;
}

Update begin_tick(Cpu &cpu) {
    set32(cpu.r[29], cpu.r[29].w[0] - 16u);
    st64(cpu.r[29].w[0], cpu.r[31].d[0]);
    const auto update = refresh();
    cpu.r[4].d[0] = 0;
    return update;
}

void finish_tick(Cpu &cpu) {
    cpu.r[31].d[0] = ld64(cpu.r[29].w[0]);
    set32(cpu.r[29], cpu.r[29].w[0] + 16u);
    cpu.pc = cpu.r[31].w[0];
}

void omit_controller_module(Cpu &cpu) {
    st32(module_ids + controller_module * 4, UINT32_MAX);
    return_to_caller(cpu, 0);
}

}
