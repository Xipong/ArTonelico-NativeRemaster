#include "vu_micro.hpp"
#include "ee/vu0_micro.inl"

namespace ps2::vu {

void state(ps2::state::Stream &s) {
    s.tag("vu0");
    s.bytes(g_vu0_code, sizeof g_vu0_code);
    s.bytes(g_vu0_mem, sizeof g_vu0_mem);
    if (s.loading()) code_changed();
}

}
