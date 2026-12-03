#pragma once

namespace ps2 {
struct Cpu;
namespace state { class Stream; }
namespace at1_archive_io {
void lookup(Cpu &);
void transfer(Cpu &);
bool busy();
bool poll();
void wait();
void reset();
void source_state(state::Stream &);
}
}
