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
    explicit SceneMotionOutput(WGPUDevice device) : device_(device), presenter_(device) {}
    bool publish(const Source &source, ::at1::wgpu_scene::MotionReplay::Lease replay) {
        if (!presenter_.publish(source,std::move(replay))) { reset(); return false; }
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
    bool defer_right_deadline(std::int64_t deadline) noexcept {
        if (!presenter_.defer_right_deadline(deadline)) return false;
        right_.deadline_ns=deadline;
        return true;
    }
    bool spare_banks(Fence completed, auto &&make_group) {
        if (!right_.target) return false;
        const auto layout=right_.target->layout();
        const auto views=right_.target->views();
        bool ready=true;
        for (auto &bank:banks_) {
            if (bank.compatible(*right_.target)) continue;
            if (!bank.reusable(completed)) { ready=false; continue; }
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
            if (!bank.group) { bank.clear(); ready=false; }
        }
        return ready;
    }
    bool can_record(const Slot &slot) const noexcept {
        if (!slot.ordinal || slot.ordinal>banks_.size() || !slot.spare || !right_.target ||
            !slot.held || *slot.held!=right_ || !paired() ||
            !left_.sealed.reached_by(slot.completed) || !right_.sealed.reached_by(slot.completed) ||
            slot.shown_token!=left_.token || slot.shown_ns<left_.deadline_ns || slot.shown_ns>=slot.deadline_ns ||
            slot.now_ns<slot.shown_ns || slot.deadline_ns>=slot.expires_ns || slot.now_ns>=slot.expires_ns ||
            slot.expires_ns>right_.deadline_ns || (slot.now_ns<slot.deadline_ns &&
                slot.deadline_ns-slot.now_ns>std::min(slot.lead_ns,slot.expires_ns-slot.deadline_ns))) return false;
        const auto i=slot.ordinal-1;
        return !attempted_[i] && banks_[i].compatible(*right_.target) &&
            banks_[i].reusable(slot.completed);
    }
    bool record(const Slot &slot, const Renderer &renderer, auto &&submit) {
        if (!can_record(slot)) return false;
        const auto i=slot.ordinal-1;
        attempted_[i]=true;
        auto &bank=banks_[i];
        const auto encoder=wgpuDeviceCreateCommandEncoder(device_,nullptr);
        if (!encoder) return false;
        const auto recording=presenter_.try_record(slot,renderer,encoder,bank.target);
        if (recording) {
            const auto command=wgpuCommandEncoderFinish(encoder,nullptr);
            Fence queued{};
            if (command) {
                queued=submit(command);
                if (queued.index) bank.used=queued;
                wgpuCommandBufferRelease(command);
            }
            const bool receipt=presenter_.submitted(recording,queued);
            wgpuCommandEncoderRelease(encoder);
            return receipt;
        }
        wgpuCommandEncoderRelease(encoder);
        return false;
    }
    Target::Lease claim(const Slot &slot) noexcept { return presenter_.take_ready(slot); }
    bool eligible(const Slot &slot) const noexcept { return presenter_.eligible(slot); }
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
    std::array<Bank,3> banks_{};
    std::array<bool,3> attempted_{};
    std::uint64_t next_generation_=std::numeric_limits<std::uint64_t>::max();
};
} // namespace ps2::gs::gpu
