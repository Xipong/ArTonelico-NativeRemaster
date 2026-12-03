#include "at1_native_controller.hpp"
#include "iop/sio2.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace ps2::at1_native_controller {
namespace {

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
    iop::sio2::set_controller_motors(0, false, 0);
}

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
    const auto sample = iop::sio2::controller_sample(0);
    const bool ready = ld32(was_ready) != 0;
    if (!sample.connected) {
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
    const auto active_low = static_cast<std::uint16_t>(~sample.buttons);
    bytes[0] = static_cast<std::uint8_t>(active_low);
    bytes[1] = static_cast<std::uint8_t>(active_low >> 8);
    std::ranges::copy(sample.axes, bytes.begin() + 2);
    std::ranges::copy(sample.pressure, bytes.begin() + 6);
    if (!std::ranges::equal(bytes, std::span{PS2_RAM + report, bytes.size()}))
        copy_to_ram(report, bytes.data(), bytes.size());
    if (!ld32(report_size)) st32(report_size, bytes.size());
    return Update::sample;
}

void set_motors(Cpu &cpu) {
    const unsigned packed = ld8(motor_packet) | (unsigned{ld8(motor_packet + 1)} << 8);
    const bool accepted = ld32(opened) && ld32(was_ready) && iop::sio2::set_controller_motors(
        0, (packed & 1u) != 0, static_cast<std::uint8_t>(packed >> 1));
    cpu.r[2].sd[0] = accepted;
}

void omit_controller_module(Cpu &cpu) {
    st32(module_ids + controller_module * 4, UINT32_MAX);
    return_to_caller(cpu, 0);
}

}
