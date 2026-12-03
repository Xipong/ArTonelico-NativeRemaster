#pragma once

namespace ps2 {
struct Cpu;
namespace state { class Stream; }

namespace at1_sequence_source {
void reset();
void source_state(ps2::state::Stream &);
void initialize();
void initialize_bgm(Cpu &);
void initialize_effects(Cpu &);
void load_effect_instruments(Cpu &);
void attach_effect_instruments(Cpu &);
void prepare_effect(Cpu &);
void play_effect(Cpu &);
void stop_effect(Cpu &);
void set_effect_parameters(Cpu &);
void preload_effect(Cpu &);
void preload_environment(Cpu &);
void attach_environment_music(Cpu &);
void omit_sequence_module(Cpu &);
void load_bgm_instruments(Cpu &);
void attach_bgm_instruments(Cpu &);
void prepare_bgm(Cpu &);
void play_bgm(Cpu &);
void bind_current_bgm(Cpu &);
void publish_movie_reverb();
void command(Cpu &);
}
}
