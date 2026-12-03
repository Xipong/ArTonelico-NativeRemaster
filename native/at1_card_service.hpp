#pragma once

#include <cstdint>

namespace ps2 { struct Cpu; }
namespace ps2::state { class Stream; }

namespace ps2::at1_card_service {

enum class Operation : std::uint32_t {
    idle, info = 2, format, unformat, create = 7, erase, list = 10, mkdir,
    set_mode = 13, stat, read = 32, write,
};

void start(Cpu &);
void reset();
void open(Cpu &);
void close(Cpu &);
void stop(Cpu &);
void submit(Cpu &, Operation);
void poll(Cpu &);
void omit_module(Cpu &);
void state(ps2::state::Stream &);

}
