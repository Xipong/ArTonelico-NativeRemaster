#pragma once
#include "at1_hip_game_pose.hpp"

namespace ps2::hip_pose {
// Synthetic inputs arrive as dense vectors without a guest Joint owner.
// Build the authored comparison here so tests can also pass sparse edits
// from the production owner and compare both outputs.
inline auto fixture_pose(std::shared_ptr<const SkeletonTopology> topology,
        std::vector<LocalJoint> source,std::vector<JointTransform> exact,
        Matrix parent,unsigned order,AnimationClock clock,scene_source::VisualTime end,
        const VisualSkeletonTimeline *prior=nullptr,std::optional<ParentMotion> motion={},
        std::vector<LocalJoint> previous={},
        scene_source::VisualTime begin={},std::span<const LocalJoint> authored={},
        std::optional<VisualChannelOwnership> ownership={}) {
    if(!ownership) {
        ownership.emplace();
        if(clock.clip) {
            std::vector<LocalJoint> sampled;
            if(authored.empty()) {
                sampled=source;
                clock.clip->sample(clock.frame,sampled);
                authored=sampled;
            }
            for(const auto joint:clock.clip->destinations)
                ownership->record(*clock.clip,joint,source[joint],authored[joint]);
            ownership->finish();
        }
    }
    LocalPose current=std::make_shared<const std::vector<LocalJoint>>(std::move(source));
    LocalPose before=current;
    if(previous.empty())begin=end;
    else before=std::make_shared<const std::vector<LocalJoint>>(std::move(previous));
    return std::make_shared<const VisualSkeletonTimeline>(VisualSkeletonPose{
        std::move(topology),std::move(current),std::make_shared<const ExactClipPose>(std::move(exact)),
        std::move(*ownership),std::move(before),begin,end,motion.value_or(ParentMotion{end,end,parent,parent}),
        std::move(clock),order},prior);
}
} // namespace ps2::hip_pose
