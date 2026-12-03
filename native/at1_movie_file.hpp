#pragma once

namespace ps2 { struct Cpu; }
namespace ps2::state { class Stream; }

namespace ps2::at1_movie_file {

bool exists(Cpu &);
bool size(Cpu &);
bool open(Cpu &);
bool close(Cpu &);
bool seek(Cpu &);
bool tell(Cpu &);
bool read(Cpu &);
bool pump(Cpu &);
bool stop(Cpu &);
bool status(Cpu &);
bool completed_bytes(Cpu &);
bool control(Cpu &);
void reset();
void source_state(ps2::state::Stream &);

}
