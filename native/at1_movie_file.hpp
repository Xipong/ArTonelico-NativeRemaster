#pragma once

namespace ps2 { struct Cpu; }
namespace ps2::state { class Stream; }

namespace ps2::at1_movie_file {

void exists(Cpu &);
void size(Cpu &);
void open(Cpu &);
void close(Cpu &);
void seek(Cpu &);
void tell(Cpu &);
void read(Cpu &);
void pump(Cpu &);
void stop(Cpu &);
void status(Cpu &);
void completed_bytes(Cpu &);
void control(Cpu &);
void reset();
bool has_pending_reads();
void source_state(ps2::state::Stream &);

}
