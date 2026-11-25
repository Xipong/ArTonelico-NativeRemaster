#pragma once

#include "at1_native_model_ingress.hpp"
#include "at1/scene_transport.hpp"
#include "at1/wgpu_scene_playback.hpp"
#include <utility>

namespace ps2::gs::gpu::hw {
struct SealedModelPose {
    ::at1::scene_transport::Stamp stamp;
    at1_native_model_ingress::PoseWitness witness;
    std::int64_t time_ns;
    ::at1::effect_author::ClipTransform clip;
    ::at1::effect_author::Image image;
    ::at1::effect_author::MeshDraw draw;
};

// The ordered VBlank seals just the model witness. No WGPU work, source
// notification or ownership over color/depth is acquired on this path.
class ModelShadowMotion {
    using Stamp = ::at1::scene_transport::Stamp;
    using Witness = at1_native_model_ingress::PoseWitness;

public:
    bool stage(Stamp stamp,const Witness &witness,std::int64_t time_ns,
               const ::at1::effect_author::Group &group) noexcept {
        namespace author = ::at1::effect_author;
        if (poisoned_ || pending_ || !stamp || !witness.generation || !witness.timeline ||
            stamp.layout!=witness.layout || time_ns<0 || group.surfaces.size()!=1 ||
            group.images.size()!=1 || group.passes.size()!=1) return reject();
        const auto *draw=std::get_if<author::MeshDraw>(&group.passes.front());
        const auto &image=group.images.front();
        if (!draw || draw->target || draw->image!=image.ordinal || image.generation!=witness.generation ||
            image.sampling!=author::Image::Sampling::premultiplied ||
            !std::holds_alternative<author::Image::Rgba>(image.pixels) ||
            draw->material.blend!=author::Material::Blend::source_over || !draw->material.depth_write ||
            draw->material.alpha.compare!=author::Material::AlphaCompare::always) return reject();
        pending_.emplace(SealedModelPose{stamp,witness,time_ns,group.surfaces.front().clip,image,*draw});
        return true;
    }

    bool reject() noexcept {
        pending_.reset();
        poisoned_=true; // a later command in this source cannot replace the rejected one
        return false;
    }
    void reset() noexcept {
        pending_.reset();
        sealed_.reset();
        poisoned_=false;
    }

    void seal(Stamp stamp) noexcept {
        sealed_=(!poisoned_ && pending_ && pending_->stamp==stamp) ? std::move(pending_) : std::nullopt;
        pending_.reset();
        poisoned_=false;
    }

    [[nodiscard]] std::optional<SealedModelPose> take(Stamp stamp) noexcept {
        if (!sealed_ || sealed_->stamp!=stamp) return {};
        return std::exchange(sealed_,{});
    }
private:
    std::optional<SealedModelPose> pending_, sealed_;
    bool poisoned_{};
};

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
bool model_motion_enabled();
bool stage_model_motion(::at1::scene_transport::Stamp,const at1_native_model_ingress::PoseWitness &,
    std::int64_t,const ::at1::effect_author::Group &);
void reject_model_motion() noexcept;
void reset_model_motion() noexcept;
void seal_model_motion(::at1::scene_transport::Stamp) noexcept;
[[nodiscard]] std::optional<SealedModelPose> take_model_motion(::at1::scene_transport::Stamp) noexcept;
} // namespace ps2::gs::gpu::hw
