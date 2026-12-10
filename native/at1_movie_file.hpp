#pragma once

#include <cstdint>
#include <string>

namespace ps2 { struct Cpu; struct NativeFile; }
namespace ps2::state { class Stream; }

namespace ps2::at1_movie_file {

void exists(Cpu &);
void size(Cpu &);
void open(Cpu &);
void open_source(Cpu &);
enum class SourceAction { close, seek, tell, stop, status, completed_bytes };
bool before_source(Cpu &, SourceAction);
void read_source_slot(Cpu &);
void require_game(Cpu &);
void no_catalog(Cpu &);
bool source_slot(std::uint32_t slot);
bool has_source_files();
bool source_current(std::uint32_t slot);
NativeFile source_file(std::uint32_t slot, const std::string &name, std::uint32_t first_sector);
bool source_read(Cpu &);
void bind_source_request(std::uint32_t slot, std::uint32_t request);
void bind_source_request(Cpu &);
void select_source_request(std::uint32_t request);
void select_source_request(Cpu &);
void cancel_source(std::uint32_t slot);
void retire_source(std::uint32_t slot);
void release_source(std::uint32_t slot);
bool service_source(Cpu &);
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
