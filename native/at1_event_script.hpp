#pragma once

namespace ps2 { struct Cpu; }
namespace ps2::at1_event {
void size(Cpu &);
bool load(Cpu &);
unsigned load_source(Cpu &);
}
