#pragma once

#include "model_picture_evidence.hpp"
#include "at1/wgpu_scene_playback.hpp"

namespace ps2::gs::gpu::hw {
// The scene owner must identify the matching draw interval and exact model
// ordinal in the complete authored recipe for the *actual* picture token.
// Never derive this join by adding one to a frame number or from equal extents.
class OrderedModelMotion {
    using Stamp=::at1::scene_transport::Stamp;
public:
    explicit OrderedModelMotion(WGPUDevice device) : admission_(device) {}
    ::at1::wgpu_scene::AuthoredMotion &admission() noexcept { return admission_; }
    void reset() noexcept { admission_.reset(); previous_={}; witness_={}; }

    [[nodiscard]] ::at1::wgpu_scene::ScenePlayback::SourceTicket publish(const SealedModelPose &model,
        Stamp ordered_interval, const ::at1::wgpu_scene::MotionSource &source,
        const ::at1::wgpu_scene::EffectRenderer &renderer, ::at1::wgpu_scene::AuthoredPose pose,
        const ::at1::effect_author::Group &group, std::size_t model_pass) {
        const auto cut=[this]() -> ::at1::wgpu_scene::ScenePlayback::SourceTicket { reset(); return {}; };
        if (!ordered_interval || ordered_interval!=model.stamp || ordered_interval.layout!=model.witness.layout ||
            group.surfaces.size()!=1 || group.surfaces.front().clip!=model.clip ||
            !model_pass || model_pass>=group.passes.size() || model_pass>pose.parts.size() ||
            pose.parts[model_pass-1].lifetime!=model.witness.generation) return cut();
        const auto *draw=std::get_if<::at1::effect_author::MeshDraw>(&group.passes[model_pass]);
        if (!draw || draw->target!=model.draw.target || draw->geometry!=model.draw.geometry ||
            draw->first!=model.draw.first || draw->count!=model.draw.count ||
            draw->scissor!=model.draw.scissor || draw->material!=model.draw.material) return cut();
        bool found=false;
        for (const auto &image:group.images) if (image.ordinal==draw->image) {
            if (found || image.generation!=model.image.generation || image.sampling!=model.image.sampling ||
                image.linear!=model.image.linear || image.pixels!=model.image.pixels) return cut();
            found=true;
        }
        if (!found) return cut();
        if (previous_ && ordered_interval.scene<=previous_.scene) return cut();
        if (!previous_ || ordered_interval.scene-previous_.scene!=1 || witness_!=model.witness) admission_.reset();
        pose.time_ns=model.time_ns;
        auto ticket=admission_.publish(source,renderer,pose,group,{0,255,255});
        if (!ticket) return cut();
        previous_=ordered_interval;
        witness_=model.witness;
        return ticket;
    }

private:
    ::at1::wgpu_scene::AuthoredMotion admission_;
    Stamp previous_{};
    at1_native_model_ingress::PoseWitness witness_{};
};
} // namespace ps2::gs::gpu::hw
