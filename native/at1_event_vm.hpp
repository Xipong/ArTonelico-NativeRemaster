#pragma once

namespace ps2 { struct Cpu; }
namespace ps2::at1_event_vm {
void substitute_variables(Cpu &);
void link_labels(Cpu &);
}
