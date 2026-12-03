#pragma once

namespace ps2 {
struct Cpu;
namespace state { class Stream; }
namespace at1_mono_audio {

bool start(Cpu &);
bool control(Cpu &);
bool volume(Cpu &);
bool prefetch(Cpu &);
void initialize();
void reset();
void heartbeat();
void source_state(state::Stream &);

}
}
