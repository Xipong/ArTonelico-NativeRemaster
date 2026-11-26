#pragma once

#include "at1_native_model_ingress.hpp"
#include "at1/scene_transport.hpp"
#include <optional>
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

struct PictureModelPose {
    std::uint64_t picture{}, bank{};
    SealedModelPose interval;
};

// A private interval witness, not coverage or a GPU receipt. The ordered
// kPresent seals it before scanout selection; VBlank only retires the interval.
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
        const auto *rgba=std::get_if<author::Image::Rgba>(&image.pixels);
        if (!draw || draw->target || !draw->geometry || !draw->count || draw->count%3 ||
            draw->first>draw->geometry->indices.size() ||
            draw->count>draw->geometry->indices.size()-draw->first ||
            !image.ordinal || draw->image!=image.ordinal || image.generation!=witness.generation ||
            image.sampling!=author::Image::Sampling::premultiplied ||
            !rgba || !*rgba ||
            draw->material.blend!=author::Material::Blend::source_over || !draw->material.depth_write ||
            draw->material.alpha.compare!=author::Material::AlphaCompare::always) return reject();
        pending_.emplace(SealedModelPose{stamp,witness,time_ns,group.surfaces.front().clip,image,*draw});
        return true;
    }

    bool reject() noexcept {
        pending_.reset();
        finish_picture();
        poisoned_=true; // a later command in this source cannot replace the rejected one
        return false;
    }
    void reset() noexcept {
        pending_.reset();
        finish_picture();
        poisoned_=false;
    }

    void seal(Stamp stamp,std::uint64_t picture) noexcept {
        finish_picture();
        if (picture && !poisoned_ && pending_ && pending_->stamp==stamp) {
            sealed_=std::move(pending_);
            picture_=picture;
        }
        pending_.reset();
        // kPresent is the end of the interval, even when the picture is
        // refused or a second marker is malformed. Only VBlank reopens it.
        poisoned_=true;
    }

    void finish_picture() noexcept {
        sealed_.reset();
        picture_=0;
    }

    [[nodiscard]] std::optional<PictureModelPose> take(std::uint64_t picture,
            std::uint64_t layout,std::uint64_t current_bank) noexcept {
        if (!sealed_ || !current_bank || picture_!=picture || sealed_->stamp.layout!=layout) return {};
        auto result=PictureModelPose{picture,current_bank,std::move(*sealed_)};
        finish_picture();
        return result;
    }
private:
    std::optional<SealedModelPose> pending_, sealed_;
    std::uint64_t picture_{};
    bool poisoned_{};
};

bool model_motion_enabled();
bool stage_model_motion(::at1::scene_transport::Stamp,const at1_native_model_ingress::PoseWitness &,
    std::int64_t,const ::at1::effect_author::Group &);
void reject_model_motion() noexcept;
void reset_model_motion() noexcept;
void seal_model_motion(::at1::scene_transport::Stamp,std::uint64_t picture) noexcept;
void finish_model_picture() noexcept;
[[nodiscard]] std::optional<PictureModelPose> take_model_motion(
    std::uint64_t picture,std::uint64_t layout,std::uint64_t current_bank) noexcept;
} // namespace ps2::gs::gpu::hw
