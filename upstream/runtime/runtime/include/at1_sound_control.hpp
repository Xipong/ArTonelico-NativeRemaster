#pragma once

namespace ps2 {
struct Cpu;

namespace at1_sound_control {
void omit_sound_module(Cpu &);
void initialize_sound(Cpu &);
void clear_reverb_work(Cpu &);
void await_voice_transfers(Cpu &);
void begin_movie();
void end_movie();
}
}
