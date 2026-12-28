#pragma once
#include "ps2/cpu.hpp"

namespace ps2::kernel {
void validate_projected_strips();
void validate_dynamic_blends();
void retire_replaced_heap();
enum class GameAudioEvent { cinematic_device_ready, voice_transfer_complete };
void wait_for_game_audio(Cpu &c, GameAudioEvent event);
void wake_game_audio(GameAudioEvent event);
namespace adapter {
inline constexpr unsigned device_events = static_cast<unsigned>(GameAudioEvent::voice_transfer_complete) + 1;
}
}
