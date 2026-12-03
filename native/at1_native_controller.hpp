#pragma once

namespace ps2 { struct Cpu; }

namespace ps2::at1_native_controller {

enum class Update { closed, reset, sample };

// These run at the original game input calls on the EE owner.
void open(Cpu &);
void close(Cpu &);
Update refresh();
void set_motors(Cpu &);
void omit_controller_module(Cpu &);

}
