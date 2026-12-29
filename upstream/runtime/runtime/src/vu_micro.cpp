#include "vu_micro.hpp"
#include "ee/vu0_micro.inl"

namespace ps2::vu {

void state(ps2::state::Stream &s) {
    s.tag("vu0");
    serialize_vu0_memory(s);
}

}
