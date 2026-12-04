#pragma once

#include "at1/visual_scene.hpp"
#include "ps2/at1_draw_trace.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <limits>
#include <span>

namespace ps2::renderer::gpu {

// One display renderer. Buffers belong to ordinary queue completion; there
// are no special credits, intermediate deadlines or old/new scene pairs.
class VisualSceneOutput {
    using Target=::at1::vulkan_scene::VisualTarget;
    struct ReleaseEncoder { void operator()(At1HalEncoder e) const { draw_trace::release(e); } };
public:
    using Fence=::at1::vulkan_scene::VisualFence;
    using Lease=Target::Lease;
    using Scene=::at1::vulkan_scene::VisualScene;
    using Encoder=std::unique_ptr<std::remove_pointer_t<At1HalEncoder>,ReleaseEncoder>;
    struct Recording {
        Lease target;
        Scene::Lease scene; // resource lifetime through finish/submit
        Encoder encoder;
        std::int64_t time_ns{};
        explicit operator bool() const noexcept { return bool(encoder); }
    };
    explicit VisualSceneOutput(At1HalDevice device,unsigned bank_count=3)
        :device_(device),bank_count_(std::clamp(bank_count,1u,4u)) {}
    bool publish(Scene::Lease scene,Lease target) noexcept {
        if (!scene || !target) { reset(); return false; }
        scene_=std::move(scene);target_=std::move(target);return true;
    }
    void reset() noexcept { scene_.reset();target_.reset(); }
    bool available() const noexcept { return bool(scene_); }
    void ensure_banks(Fence completed, auto &&make_group) {
        if (!target_) return;
        const auto layout=target_->layout();
        const auto views=target_->views();
        auto needed=bank_count_;
        for (const auto &bank:banks())
            if (needed && bank.compatible(*target_) && bank.reusable(completed)) --needed;
        for (auto &bank:banks()) {
            if (!needed) break;
            if (bank.compatible(*target_) || !bank.reusable(completed)) continue;
            bank.clear();
            auto desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
            desc.size={layout.width,layout.height,1};
            desc.mipLevelCount=desc.sampleCount=1;
            desc.format=::at1::vulkan_scene::Painter::color_format;
            desc.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopySrc|
                At1HalTextureUsage_CopyDst|At1HalTextureUsage_StorageBinding;
            using Texture=std::unique_ptr<std::remove_pointer_t<At1HalTexture>,decltype(&at1HalTextureRelease)>;
            Texture color(nullptr,at1HalTextureRelease),depth(nullptr,at1HalTextureRelease);
            const auto create=[&] {
                color.reset(at1HalDeviceCreateTexture(device_,&desc));
                desc.format=::at1::vulkan_scene::Painter::depth_format;
                desc.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_TextureBinding|At1HalTextureUsage_CopyDst;
                depth.reset(at1HalDeviceCreateTexture(device_,&desc));
                return bool(color) && bool(depth);
            };
            // Check native allocation handles before querying properties.
            if (!create()) throw std::runtime_error("Cannot allocate visual render target");
            const auto bind=[&] {
                if (!next_generation_) return false;
                bank.target=Target::retain(layout,next_generation_--,color.get(),depth.get(),views.depth_max,views.x_scale);
                if (bank.target) bank.group=make_group(bank.target->views().color);
                return bank.group!=nullptr;
            };
            if (!bind()) { bank.clear(); throw std::runtime_error("Cannot bind visual render target"); }
            --needed;
        }
    }

    Recording record_at(std::int64_t game_time_ns,Fence completed) {
        if (!scene_ || !target_ || game_time_ns<0) return {};
        for (auto &bank:banks()) {
            if (!bank.compatible(*target_) || !bank.reusable(completed)) continue;
            Recording recording{bank.target,scene_,Encoder{at1HalBeginEncoding(device_)},game_time_ns};
            if (!recording.encoder || !recording.scene->record_at(game_time_ns,recording.encoder.get(),*recording.target))
                throw std::runtime_error("Cannot record current visual scene");
            return recording;
        }
        return {};
    }
    std::optional<::at1::vulkan_scene::VisualCamera> camera_at(std::int64_t time_ns) const noexcept {
        return scene_ ? scene_->camera_at(time_ns) : std::nullopt;
    }
    std::uint64_t content_key() const noexcept { return scene_ ? scene_->content_key() : 0; }
    At1HalDescriptorSet group(const Lease &target) const noexcept {
        for (const auto &bank:banks()) if (target && bank.target==target) return bank.group;
        return nullptr;
    }
    void consumed(const Lease &target,Fence fence) noexcept {
        for (auto &bank:banks()) if (target && bank.target==target) {
            if (fence.epoch && fence.index && (!bank.used.index ||
                (bank.used.epoch==fence.epoch && fence.index>=bank.used.index))) bank.used=fence;
            return;
        }
    }
private:
    struct Bank {
        Lease target;
        Fence used;
        At1HalDescriptorSet group{};
        ~Bank() { clear(); }
        void clear() noexcept {
            if(group)at1HalDescriptorSetRelease(group);
            group=nullptr;target.reset();used={};
        }
        bool reusable(Fence completed) const noexcept {
            return (!target || target.use_count()==1) && (!used.index || used.reached_by(completed));
        }
        bool compatible(const Target &source) const noexcept {
            return target && target->layout()==source.layout() && target->views().depth_max==source.views().depth_max &&
                target->views().x_scale==source.views().x_scale;
        }
    };
    At1HalDevice device_;
    Scene::Lease scene_;
    Lease target_;
    unsigned bank_count_;
    std::array<Bank,4> banks_{};
    std::span<Bank> banks() noexcept { return std::span(banks_).first(bank_count_); }
    std::span<const Bank> banks() const noexcept { return std::span(banks_).first(bank_count_); }
    std::uint64_t next_generation_=std::numeric_limits<std::uint64_t>::max();
};
} // namespace ps2::renderer::gpu
