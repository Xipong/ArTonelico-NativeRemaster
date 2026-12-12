#pragma once

#include "at1_effect_graph_cut.hpp"
#include "ps2/state.hpp"

namespace ps2::at1_effect_graph_cut {
// The fence publishes the source prefix before a checkpoint. Only guest state
// resumes. A host receipt can never be restored or suppress a second draw.
// Keep the exact v62 reserved bytes until the next format revision.
inline void checkpoint(state::Stream &s) {
    s.tag("effect-continuation");
    bool active=false;
    std::uint32_t root{},owner{},pc{},sp{},route{},return_pc{};
    std::uint64_t caller{},ra{};
    std::int32_t guest=-1;
    s.fields(active,root,owner,caller,guest,pc,sp,ra,route,return_pc);
    if(s.loading()) {
        cancel();
        if(active || root || owner || caller || guest!=-1 || pc || sp || ra || route || return_pc)
            throw std::runtime_error("Unexpected saved effect continuation");
    }
}
} // namespace ps2::at1_effect_graph_cut
