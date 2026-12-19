#pragma once

#include "ps2/cpu.hpp"

#include <cstdint>
#include <functional>
#include <stdexcept>

namespace ps2::state {
class Stream;
}

namespace ps2::kernel {

// This is the only checkpoint failure that a later EE frame may resolve.
struct CheckpointBusy final : std::runtime_error {
    CheckpointBusy() : std::runtime_error("the EE is inside an interrupt handler") {}
};

void state(ps2::state::Stream &s);
void validate_projected_strips();
void validate_dynamic_blends();
std::function<void()> alarm_action(int id);

void reset();
void retire_replaced_heap();
void start_main_thread(std::uint32_t entry, std::uint32_t gp, std::uint32_t argc, std::uint32_t argv);
void handle_syscall(Cpu &c, std::uint32_t pc);
void service(Cpu &c);
bool must_unwind();
bool in_handler();
bool interruptible();
int current_thread();
enum class GameAudioEvent { cinematic_device_ready, voice_transfer_complete };
void wait_for_game_audio(Cpu &c, GameAudioEvent event);
void wake_game_audio(GameAudioEvent event);
// Host-only incarnation; does not serialize or reuse guest thread slots.
struct Incarnation { std::uint64_t machine{}, thread{}; };
Incarnation current_incarnation() noexcept;
void on_vblank_start();
void wake_idle();
void dump();

// Diagnostic display-buffer change counts. Neither call changes the native
// simulation clock or suspends game threads.
void pace_picture();
void pace_report();

}
