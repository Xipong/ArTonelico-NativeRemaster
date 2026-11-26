#include "authored_scene.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/system.hpp"
#include <chrono>
#include <cstdio>

namespace ps2::at1_native_model_ingress {
std::uint64_t lifetime() noexcept {
    return gs::authored_scene::layout.load(std::memory_order_acquire);
}
#ifdef AT1_NATIVE_MODEL_SHADOW
void publish(const PoseWitness &pose, ::at1::effect_author::Group &&group) noexcept {
    const auto stamp=gs::authored_scene::source_stamp(frame_count());
    const auto now=std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const bool offered=gs::authored_scene::offer_model_shadow(stamp,pose,now,std::move(group));
    if (tail_trace::includes(stamp.scene))
        std::fprintf(stderr,"[hip-model-shadow] source=%llu layout=%llu generation=%llu queued=%u\n",
            (unsigned long long)stamp.scene,(unsigned long long)stamp.layout,
            (unsigned long long)pose.generation,unsigned(offered));
}
#endif
}
