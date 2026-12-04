#pragma once

#include <array>
#include <cstdint>

namespace ps2 { struct Cpu; }

namespace ps2::at1_native_controller {

// The EE thread publishes complete tick samples. Both the game and the serial
// driver see the same sample until the next tick. SDL only reads the motors.
struct Sample {
    std::uint16_t buttons{};
    std::array<std::uint8_t, 4> axes{128, 128, 128, 128};
    std::uint8_t l2 = 255, r2 = 255;
    bool connected{};
    bool operator==(const Sample &) const = default;

    std::uint8_t pressure(unsigned index) const {
        constexpr std::array<unsigned, 12> order{5, 7, 4, 6, 12, 13, 14, 15, 10, 11, 8, 9};
        if (!(buttons & (1u << order[index]))) return 0;
        return index == 10 ? l2 : index == 11 ? r2 : 255;
    }
};

void publish(unsigned port, const Sample &);
const Sample &sample(unsigned port);
void neutralize_ports();
bool drive_motors(unsigned port, bool small, std::uint8_t large);
std::uint16_t rumble(unsigned port);

enum class Update { closed, reset, sample };

// These run at the original game input calls on the EE owner.
void open(Cpu &);
void close(Cpu &);
Update refresh();
void set_motors(Cpu &);
void omit_controller_module(Cpu &);

}
