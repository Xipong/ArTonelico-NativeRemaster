#pragma once
#include "packet_panel_fixture.hpp"
void scaled_sprite(Cpu&,unsigned);void strip_init(Cpu&,unsigned);void geometry_strip(Cpu&,unsigned);
void unit_0008(Cpu&c,unsigned e,unsigned d){if(e==269)strip_init(c,d);else if(e==270)strip(c,d);else throw std::runtime_error("strip endpoint");}
void unit_0005(Cpu&c,unsigned e,unsigned d){if(e==24)caps(c,d);else if(e==30)sprite_wrapper(c,d);else if(e==39)fill(c,d);else if(e==88)fill_wrapper(c,d);else if(e==99)scaled_sprite(c,d);else throw std::runtime_error("unknown leaf");}
