#include "authored_scene.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/system.hpp"
#include <cstdio>

namespace ps2::at1_native_model_ingress {
std::uint64_t lifetime() noexcept {
    return gs::authored_scene::layout.load(std::memory_order_acquire);
}
void publish(std::uint64_t generation, ::at1::effect_author::Group &&group) noexcept {
    const auto stamp=gs::authored_scene::source_stamp(frame_count());
    const bool offered=gs::authored_scene::offer_model_shadow(stamp,generation,std::move(group));
    if (tail_trace::includes(stamp.scene))
        std::fprintf(stderr,"[hip-model-shadow] source=%llu layout=%llu generation=%llu queued=%u\n",
            (unsigned long long)stamp.scene,(unsigned long long)stamp.layout,
            (unsigned long long)generation,unsigned(offered));
}
}
