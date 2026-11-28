#pragma once
#include "ps2/cpu.hpp"

namespace ps2::at1_battle_particle_ingress {
// Existing simulation birth/update/clear boundaries own persistent instances.
void spawn(const Cpu &);
void advance(const Cpu &);
void clear_pool(const Cpu &);
void retain_position(const Cpu &);
void camera_model(const Cpu &);

// The complete 1622BC geometry owner: retain source state, let the original
// material/texture/CLUT callbacks run, then publish one resident world node.
void entry(const Cpu &);
void prepare(Cpu &);
bool flush(Cpu &,unsigned depth);
void complete(Cpu &);
} // namespace ps2::at1_battle_particle_ingress
