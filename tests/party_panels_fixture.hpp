#pragma once
#include "packet_panel_fixture.hpp"
namespace ps2 { void slow_ld128(std::uint32_t, Reg128&) { throw std::runtime_error("unexpected IO128 read"); } }
void unit_0005(Cpu&c,unsigned e,unsigned d){if(e==24)caps(c,d);else if(e==30)sprite_wrapper(c,d);else if(e==39)fill(c,d);else if(e==88)fill_wrapper(c,d);else throw std::runtime_error("unknown leaf");}
