#pragma once

#include "at1/motion_presenter.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <functional>
#include <cstdio>
#include <exception>

namespace ps2::renderer::gpu {
// Render-owner consumer of the exact, already submitted native seals. A bank
// remains exclusive until both MotionPresenter and the GPU reader release it.
// Neither publish, prepare, nor claim operates on a surface or pointer ACK.
class SceneMotionOutput {
    using Target = ::at1::wgpu_scene::HeldSceneTarget;
    using Fence = ::at1::wgpu_scene::MotionFence;
    using Source = ::at1::wgpu_scene::MotionSource;
    using Slot = ::at1::wgpu_scene::MotionSlot;
    using Renderer = ::at1::wgpu_scene::EffectRenderer;
    struct ReleaseEncoder { void operator()(At1HalEncoder e) const { at1HalEncoderRelease(e); } };
    struct ReleaseCommands { void operator()(At1HalCommandBuffer c) const { at1HalCommandBufferRelease(c); } };
public:
    static constexpr unsigned max_chunks=::at1::wgpu_scene::MotionScene::max_encoder_count;
    using Encoder = std::unique_ptr<std::remove_pointer_t<At1HalEncoder>,ReleaseEncoder>;
    using Commands = std::unique_ptr<std::remove_pointer_t<At1HalCommandBuffer>,ReleaseCommands>;
    using Receipt = ::at1::wgpu_scene::MotionRecording;
    using Lease = Target::Lease;
    struct Recording {
        Lease target; // outlives the unsubmitted encoder
        std::array<Encoder,max_chunks> encoders;
        Receipt receipt;
        unsigned count{};
        explicit operator bool() const noexcept { return bool(receipt); }
    };
    explicit SceneMotionOutput(At1HalDevice device) : device_(device), presenter_(device) {}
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
    // Warm a physical pool for the available logical windows. An output
    // allocation or fence miss cannot revoke either exact source endpoint.
    void warm_banks(unsigned ordinals, Fence completed, auto &&make_group,
                    bool (*guard)(const std::function<bool()> &)=nullptr) {
        if (!right_.target) return;
        const auto layout=right_.target->layout();
        const auto views=right_.target->views();
        auto needed=std::min<unsigned>(std::popcount(ordinals),banks_.size());
        for (const auto &bank:banks_)
            if (needed && bank.compatible(*right_.target) && bank.reusable(completed)) --needed;
        for (auto &bank:banks_) {
            if (!needed) break;
            if (bank.compatible(*right_.target) || !bank.reusable(completed)) continue;
            bank.clear();
            auto desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
            desc.size={layout.width,layout.height,1};
            desc.mipLevelCount=desc.sampleCount=1;
            desc.format=::at1::wgpu_scene::Painter::color_format;
            desc.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopySrc|
                At1HalTextureUsage_CopyDst|At1HalTextureUsage_StorageBinding;
            using Texture=std::unique_ptr<std::remove_pointer_t<At1HalTexture>,decltype(&at1HalTextureRelease)>;
            Texture color(nullptr,at1HalTextureRelease),depth(nullptr,at1HalTextureRelease);
            const auto create=[&] {
                color.reset(at1HalDeviceCreateTexture(device_,&desc));
                desc.format=::at1::wgpu_scene::Painter::depth_format;
                desc.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopyDst;
                depth.reset(at1HalDeviceCreateTexture(device_,&desc));
                return bool(color) && bool(depth);
            };
            // Check non-null WGPU error handles before querying properties.
            if (!(guard ? guard(create) : create())) break;
            const auto bind=[&] {
                if (!next_generation_) return false;
                bank.target=Target::retain(layout,next_generation_--,color.get(),depth.get(),views.depth_max,views.x_scale);
                if (bank.target) bank.group=make_group(bank.target->views().color);
                return bank.group!=nullptr;
            };
            if (!(guard ? guard(bind) : bind())) { bank.clear(); break; }
            --needed;
        }
    }
    bool can_record(const Slot &slot) const noexcept { return available(slot)!=nullptr; }
    Recording prepare(const Slot &slot, const Renderer &renderer,unsigned max_encoders=1) try {
        const auto *bank=available(slot);
        if (!bank) return {};
        attempted_[slot.ordinal-1]=true;
        Recording recording;
        recording.target=bank->target;
        std::array<At1HalEncoder,max_chunks> handles{};
        unsigned available=0;
        for (;available<std::min(max_encoders,max_chunks);++available) {
            const auto encoder=at1HalBeginEncoding(device_,nullptr);
            if (!encoder) break;
            recording.encoders[available].reset(encoder);
            handles[available]=encoder;
        }
        if (available)
            recording.receipt=presenter_.try_record(slot,renderer,std::span(handles).first(available),
                                                   recording.target,recording.count);
        for (unsigned i=recording.count;i<available;++i) recording.encoders[i].reset();
        return recording;
    } catch (const std::exception &error) {
        std::fprintf(stderr,"[motion-output] optional recording refused: %s\n",error.what());
        return {};
    }
    bool submitted(const Lease &target,Receipt receipt,Fence queued) {
        // Account for any command that actually reached the GPU, even if its
        // logical window expired. The command owner pins the exact bank.
        consumed(target,queued);
        return presenter_.submitted(receipt,queued);
    }
    bool record(const Slot &slot, const Renderer &renderer, auto &&submit) {
        const auto recording=prepare(slot,renderer);
        if (!recording) return false;
        const Commands commands{at1HalEncoderFinish(recording.encoders.front().get(),nullptr)};
        return submitted(recording.target,recording.receipt,commands ? submit(commands.get()) : Fence{});
    }
    Target::Lease claim(const Slot &slot) noexcept { return presenter_.take_ready(slot); }
    Target::Lease claim_recorded(const Slot &slot, Receipt receipt) noexcept {
        return presenter_.take_recorded(slot,receipt);
    }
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
    void release_claim(const Slot &slot) noexcept { presenter_.release_claim(slot); }
    void expire(std::int64_t now_ns) noexcept { presenter_.expire_outputs(now_ns); }
    At1HalBindGroup group(const Lease &target) const noexcept {
        for (const auto &bank:banks_) if (target && bank.target==target) return bank.group;
        return nullptr;
    }
    void consumed(const Lease &target,Fence exact_use) noexcept {
        for (auto &bank:banks_) if (target && bank.target==target) {
            if (exact_use.index && exact_use.epoch &&
                (!bank.used.index || (bank.used.epoch==exact_use.epoch && exact_use.index>=bank.used.index)))
                bank.used=exact_use;
            return;
        }
    }
private:
    struct Bank {
        Target::Lease target;
        Fence used;
        At1HalBindGroup group{};
        ~Bank() { clear(); }
        void clear() noexcept {
            if (group) at1HalBindGroupRelease(group);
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
    const Bank *available(const Slot &slot) const noexcept {
        if (!presenter_.can_prepare(slot) || attempted_[slot.ordinal-1]) return nullptr;
        for (const auto &bank:banks_)
            if (bank.compatible(*right_.target) && bank.reusable(slot.completed)) return &bank;
        return nullptr;
    }
    At1HalDevice device_;
    ::at1::wgpu_scene::MotionPresenter presenter_;
    Source left_,right_;
    // Last visible, outstanding GPU reader, and the next optional draw.
    std::array<Bank,3> banks_{};
    std::array<bool,::at1::scene_motion::max_interior_slots> attempted_{};
    std::uint64_t next_generation_=std::numeric_limits<std::uint64_t>::max();
};
} // namespace ps2::renderer::gpu
