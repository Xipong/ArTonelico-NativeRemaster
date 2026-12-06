#pragma once

#include "at1/visual_scene.hpp"
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace ps2::renderer::gpu {

class VisualSceneOutput {
    using Target=::at1::vulkan_scene::VisualTarget;
public:
    using Scene=::at1::vulkan_scene::VisualScene;
    using Fence=::at1::vulkan_scene::VisualFence;

    struct Slot {
        Target::Lease target;
        Scene::Lease recording;
        Fence submitted;
        std::uint64_t paint_serial{},base_paint_serial{};
        std::optional<std::array<std::uint32_t,4>> changed_pixels;
        At1VkDescriptorSet group{};
        Slot() = default;
        Slot(const Slot &) = delete;
        Slot &operator=(const Slot &) = delete;
        ~Slot() { if (group) at1VkDescriptorSetRelease(group); }
    };

    VisualSceneOutput(At1VkDevice device,unsigned submission_limit)
        :device_(device),slots_(submission_limit) {}
    void publish(Scene::Lease scene,const Target::Lease &source) {
        if (!scene || !source) throw std::invalid_argument("incomplete visual scene publication");
        scene_=std::move(scene);
        layout_=source->layout();
        depth_max_=source->views().depth_max;
        x_scale_=source->views().x_scale;
    }
    void reset() noexcept {
        ++reset_epoch_;
        for (auto &slot:slots_) {
            slot.recording.reset();
            if (slot.target)slot.target->recording.reset();
        }
        last_slot_=nullptr;scene_.reset();
    }
    const Scene::Lease &scene() const noexcept { return scene_; }

    using Reuse=::at1::vulkan_scene::VisualReuse;
    struct Cached {
        Slot *slot{};
        Reuse sample;
    };

    std::optional<Cached> reuse(Fence completed,std::int64_t time_ns) {
        if (!scene_)return {};
        const auto cached=[&](Slot &slot) -> std::optional<Cached> {
            if (!slot.recording || slot.submitted.epoch!=completed.epoch || !matches(slot))return {};
            if (auto sample=scene_->reuse_recording(*slot.recording,*slot.target,time_ns))
                return Cached{&slot,std::move(*sample)};
            return {};
        };
        if (last_slot_)if (auto latest=cached(*last_slot_))return latest;
        for (auto &slot:slots_) {
            if (&slot!=last_slot_)if (auto other=cached(slot))return other;
        }
        return {};
    }

    std::optional<std::array<std::uint32_t,4>> black_content_bounds(const Slot &slot,bool reused,
            std::uint32_t width,std::uint32_t height) const noexcept {
        const auto &owner=reused ? slot.recording : scene_;
        if (!owner || !slot.target || slot.target->layout().width!=width || slot.target->layout().height!=height)
            return {};
        return owner->black_content_bounds(*slot.target);
    }

    void record(Slot &slot,Fence completed,std::int64_t time,At1VkEncoder encoder,bool incremental) const {
        if (!scene_ || !matches(slot)) throw std::logic_error("Visual output slot does not own the published chart");
        const bool over_previous=incremental && slot.recording && slot.submitted.reached_by(completed);
        const bool recorded=over_previous ? scene_->record_over(*slot.recording,time,encoder,*slot.target) :
            scene_->record_at(time,encoder,*slot.target);
        if (!recorded) throw std::runtime_error("Visual recorder returned without completing target generation "+
            std::to_string(slot.target->generation())+" for layout "+std::to_string(layout_.generation));
    }

    // FIFO publication may select another scene before Vulkan admits this
    // recording. Retain the exact owner, including across a display reset.
    struct Submission {
        Slot *slot{};
        Scene::Lease scene;
        std::uint64_t reset_epoch{};
        bool reused{};
    };
    Submission submission(Slot &slot,bool reused) const {
        return {&slot,scene_,reset_epoch_,reused};
    }
    void submitted(const Submission &recording,Fence fence) {
        auto &slot=*recording.slot;
        slot.submitted=fence;
        if (recording.reset_epoch!=reset_epoch_) return;
        last_slot_=&slot;
        if (recording.reused) return;
        recording.scene->recording_submitted(*slot.target);
        slot.recording=recording.scene->reusable_recording(*slot.target) ? recording.scene : nullptr;
    }

    void submitted(Slot &slot,Fence fence,bool reused) {
        submitted(submission(slot,reused),fence);
    }

    // The render owner selects a slot before acquiring a drawable. It owns
    // this pointer through the matching submission, including the FIFO wait.
    Slot *prepare(Fence completed, auto &&make_group) {
        if (!scene_) return nullptr;
        const auto layout=layout_;
        if (last_slot_ && last_slot_->submitted.reached_by(completed) && matches(*last_slot_))
            return last_slot_;
        Slot *free_slot=nullptr;
        Slot *same_extent=nullptr;
        for (auto &slot:slots_) {
            if (slot.submitted.index && !slot.submitted.reached_by(completed)) continue;
            if (matches(slot))
                return &slot;
            if (!free_slot) free_slot=&slot;
            if (slot.target && slot.target->layout().width==layout.width &&
                slot.target->layout().height==layout.height) same_extent=&slot;
        }
        if (!free_slot) return nullptr;

        // All slots have the same device, formats and usages. A new chart
        // needs its own recording identity, but can keep these completed
        // attachments and the descriptor that samples their color image.
        if (same_extent) {
            auto target=Target::retain(layout,next_generation_,same_extent->target->color(),
                same_extent->target->depth(),depth_max_,x_scale_);
            replace_target(*same_extent,std::move(target));
            return same_extent;
        }

        auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
        desc.size={layout.width,layout.height,1};
        desc.format=::at1::vulkan_scene::Painter::color_format;
        desc.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopySrc|
            At1VkTextureUsage_CopyDst|At1VkTextureUsage_StorageBinding;
        using Texture=std::unique_ptr<std::remove_pointer_t<At1VkTexture>,decltype(&at1VkTextureRelease)>;
        if (at1VkDeviceHasFeature(device_,At1VkFeatureName_OrderedColorAttachmentRead)) desc.usage|=At1VkTextureUsage_InputAttachment;
        Texture color(at1VkDeviceCreateTexture(device_,&desc),at1VkTextureRelease);
        desc.format=::at1::vulkan_scene::Painter::depth_format;
        desc.usage=At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopyDst|At1VkTextureUsage_CopySrc;
        Texture depth(at1VkDeviceCreateTexture(device_,&desc),at1VkTextureRelease);
        if (!color || !depth) throw std::runtime_error("cannot allocate visual color/depth images");
        auto target=Target::retain(layout,next_generation_,color.get(),depth.get(),depth_max_,x_scale_);
        auto group=make_group(target->views().color);
        if (!group) throw std::runtime_error("cannot sample visual color image");
        if (free_slot->group) at1VkDescriptorSetRelease(free_slot->group);
        free_slot->group=group;
        replace_target(*free_slot,std::move(target));
        return free_slot;
    }

private:
    void replace_target(Slot &slot,Target::Lease target) noexcept {
        slot.recording.reset();
        if (slot.target)slot.target->recording.reset();
        slot.paint_serial=slot.base_paint_serial=0;
        slot.changed_pixels.reset();
        slot.target=std::move(target);
        slot.submitted={};
        --next_generation_;
    }

    bool matches(const Slot &slot) const noexcept {
        return slot.target && slot.target->layout()==layout_ &&
            slot.target->views().depth_max==depth_max_ &&
            slot.target->views().x_scale==x_scale_;
    }
    At1VkDevice device_;
    Scene::Lease scene_;
    Slot *last_slot_{};
    std::uint64_t reset_epoch_{};
    ::at1::vulkan_scene::VisualLayout layout_{};
    std::uint32_t depth_max_{};
    float x_scale_{};
    std::vector<Slot> slots_;
    std::uint64_t next_generation_=std::numeric_limits<std::uint64_t>::max();
};
} // namespace ps2::renderer::gpu
