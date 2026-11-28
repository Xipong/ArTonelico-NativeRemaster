#pragma once

#include "at1/motion_presenter.hpp"
#include <algorithm>
#include <limits>

namespace ps2::gs::gpu {
// Render-owner consumer of the exact, already submitted native seals. A bank
// remains exclusive until both MotionPresenter and the GPU reader release it.
// Neither publish, prepare, nor claim operates on a surface or pointer ACK.
class SceneMotionOutput {
    using Target = ::at1::wgpu_scene::HeldSceneTarget;
    using Fence = ::at1::wgpu_scene::MotionFence;
    using Source = ::at1::wgpu_scene::MotionSource;
    using Slot = ::at1::wgpu_scene::MotionSlot;
    using Layout = ::at1::wgpu_scene::PoseTarget;
    using Renderer = ::at1::wgpu_scene::EffectRenderer;
public:
    using Encoder = std::unique_ptr<std::remove_pointer_t<WGPUCommandEncoder>,decltype(&wgpuCommandEncoderRelease)>;
    using Commands = std::unique_ptr<std::remove_pointer_t<WGPUCommandBuffer>,decltype(&wgpuCommandBufferRelease)>;
    using Receipt = ::at1::wgpu_scene::MotionRecording;
    struct Recording {
        Encoder encoder{nullptr,wgpuCommandEncoderRelease};
        Receipt receipt;
        explicit operator bool() const noexcept { return bool(receipt); }
    };
    explicit SceneMotionOutput(WGPUDevice device) : device_(device), presenter_(device) {}
    bool publish(const Source &source, ::at1::wgpu_scene::MotionScene::Lease scene, bool link_previous=true) {
        if (!presenter_.publish(source,std::move(scene),link_previous)) { reset(); return false; }
        left_=std::move(right_);
        right_=source;
        attempted_={};
        return true;
    }
    bool publish(const Source &source, const Renderer &renderer,
                 const ::at1::wgpu_scene::AuthoredPose &pose, const ::at1::effect_author::Group &group,
                 ::at1::hse_source::Opacity opacity) {
        if (!presenter_.publish(source,renderer,pose,group,opacity)) { reset(); return false; }
        left_=std::move(right_);
        right_=source;
        attempted_={};
        return true;
    }
    void reset() noexcept {
        presenter_.reset();
        left_=right_={};
        attempted_={};
        // Keep the bounded bank pool and its exact last-reader fences across
        // cuts. Destroying/reallocating all banks every cut is not a budget.
    }
    const Source &left() const noexcept { return left_; }
    const Source &right() const noexcept { return right_; }
    bool paired() const noexcept { return presenter_.paired(); }
    bool arm_midpoint(std::int64_t ready,std::int64_t due,std::int64_t expires) noexcept {
        return presenter_.arm_midpoint(ready,due,expires);
    }
    // Output banks are optional scratch. Failing or retaining one must not
    // revoke the current endpoints or a different ordinal's usable bank.
    void warm_banks(unsigned ordinals, Fence completed, auto &&make_group) {
        if (!right_.target) return;
        const auto layout=right_.target->layout();
        const auto views=right_.target->views();
        for (unsigned i=0; i<banks_.size(); ++i) {
            if (!(ordinals & (1u<<i))) continue;
            auto &bank=banks_[i];
            if (bank.compatible(*right_.target) || !bank.reusable(completed)) continue;
            bank.clear();
            auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;
            desc.dimension=WGPUTextureDimension_2D;
            desc.size={layout.width,layout.height,1};
            desc.mipLevelCount=desc.sampleCount=1;
            desc.format=::at1::wgpu_scene::Painter::color_format;
            desc.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopySrc|
                WGPUTextureUsage_CopyDst|WGPUTextureUsage_StorageBinding;
            const auto color=wgpuDeviceCreateTexture(device_,&desc);
            desc.format=::at1::wgpu_scene::Painter::depth_format;
            desc.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_TextureBinding|WGPUTextureUsage_CopyDst;
            const auto depth=wgpuDeviceCreateTexture(device_,&desc);
            if (color && depth && next_generation_) {
                bank.target=Target::retain(layout,next_generation_--,color,depth,views.depth_max,views.x_scale);
                if (bank.target) bank.group=make_group(bank.target->views().color);
            }
            if (depth) wgpuTextureRelease(depth);
            if (color) wgpuTextureRelease(color);
            if (!bank.group) bank.clear();
        }
    }
    bool can_record(const Slot &slot) const noexcept {
        if (!presenter_.can_prepare(slot)) return false;
        const auto i=slot.ordinal-1;
        return !attempted_[i] && banks_[i].compatible(*right_.target) &&
            banks_[i].reusable(slot.completed);
    }
    Recording prepare(const Slot &slot, const Renderer &renderer) {
        if (!can_record(slot)) return {};
        const auto i=slot.ordinal-1;
        attempted_[i]=true;
        Recording recording;
        recording.encoder.reset(wgpuDeviceCreateCommandEncoder(device_,nullptr));
        if (recording.encoder)
            recording.receipt=presenter_.try_record(slot,renderer,recording.encoder.get(),banks_[i].target);
        return recording;
    }
    bool submitted(unsigned ordinal,Receipt receipt,Fence queued) {
        if (queued.index) banks_[ordinal-1].used=queued;
        return presenter_.submitted(receipt,queued);
    }
    bool record(const Slot &slot, const Renderer &renderer, auto &&submit) {
        const auto recording=prepare(slot,renderer);
        if (!recording) return false;
        const Commands commands{wgpuCommandEncoderFinish(recording.encoder.get(),nullptr),wgpuCommandBufferRelease};
        return submitted(slot.ordinal,recording.receipt,commands ? submit(commands.get()) : Fence{});
    }
    Target::Lease claim(const Slot &slot) noexcept { return presenter_.take_ready(slot); }
    Target::Lease claim_ordered(const Slot &slot, Fence exact_tail) noexcept {
        return presenter_.take_ordered(slot,exact_tail);
    }
    std::optional<::at1::wgpu_scene::MotionCamera> claimed_camera(const Slot &slot) const noexcept {
        return presenter_.claimed_camera(slot);
    }
    std::optional<::at1::scene_motion::Sample> claimed_sample(const Slot &slot) const noexcept {
        return presenter_.claimed_sample(slot);
    }
    Fence queued_draw(const Slot &slot) const noexcept { return presenter_.queued_draw(slot); }
    bool eligible(const Slot &slot) const noexcept { return presenter_.eligible(slot); }
    bool ready(const Slot &slot) const noexcept { return presenter_.ready(slot); }
    WGPUBindGroup group(unsigned ordinal) const noexcept { return banks_[ordinal-1].group; }
    void consumed(unsigned ordinal,Fence exact_reader) noexcept { banks_[ordinal-1].used=exact_reader; }
private:
    struct Bank {
        Target::Lease target;
        Fence used;
        WGPUBindGroup group{};
        ~Bank() { clear(); }
        void clear() noexcept {
            if (group) wgpuBindGroupRelease(group);
            group=nullptr;
            target.reset();
            used={};
        }
        bool reusable(Fence completed) const noexcept {
            return (!target || target.use_count()==1) && (!used.index || used.reached_by(completed));
        }
        bool compatible(const Target &source) const noexcept {
            return target && target->layout()==source.layout() && target->views().depth_max==source.views().depth_max &&
                target->views().x_scale==source.views().x_scale;
        }
    };
    WGPUDevice device_;
    ::at1::wgpu_scene::MotionPresenter presenter_;
    Source left_,right_;
    std::array<Bank,::at1::scene_motion::max_interior_slots> banks_{};
    std::array<bool,::at1::scene_motion::max_interior_slots> attempted_{};
    std::uint64_t next_generation_=std::numeric_limits<std::uint64_t>::max();
};
} // namespace ps2::gs::gpu
