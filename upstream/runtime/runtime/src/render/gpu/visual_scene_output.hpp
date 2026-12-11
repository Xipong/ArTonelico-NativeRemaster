#pragma once

#include "visual_publication.hpp"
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
    using Reuse=::at1::vulkan_scene::VisualReuse;
    using Publication=VisualPublication;

    // The seal owns the native bank's reader, not just its Vulkan image.
    // A later source writer must detach while this image can still be sampled.
    struct SourceImage {
        At1VkTexture color{};
        std::shared_ptr<const void> seal;
        std::uint64_t generation{},color_serial{};
        bool requires_scene{};
        explicit operator bool() const noexcept { return color && seal && generation; }
    };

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
    void publish(SourceImage source,std::optional<Publication> publication) {
        Target::Lease source_recording;
        if (publication && publication->scene) {
            if (!publication->target) throw std::invalid_argument("incomplete visual scene publication");
            const bool direct=publication->can_present_source();
            scene_=std::move(publication->scene);
            layout_=publication->target->layout();
            depth_max_=publication->target->views().depth_max;
            x_scale_=publication->target->views().x_scale;
            fixed_time_=publication->fixed_sample_ns;
            // A continuous scene can borrow an existing physical paint only
            // after its recorder proves the requested sample has equal pixels.
            if (!direct)source_recording=std::move(publication->source_recording);
            if (!source || (!direct && !source_recording) || publication->target->color()!=source.color ||
                    publication->target->generation()!=source.generation) {
                source.seal.reset();
                source_recording.reset();
            }
        } else {
            if (publication) {
                if (!publication->source_pixels_current || !publication->target || !source ||
                    publication->target->color()!=source.color || publication->target->generation()!=source.generation)
                    throw std::runtime_error("Native physical surface publication does not match the selected image");
            } else if (source.requires_scene) {
                throw std::runtime_error("native world surface has no visual owner publication");
            }
            reset_scene();
        }
        if (!source || source.color!=source_.image.color)source_.group.reset();
        source_.image=std::move(source);
        source_.recording=std::move(source_recording);
        source_.content=publication ? publication->source_content : 0;
        // Publication owns the immutable reader and its source pixels, not
        // a request to record an output. A bank superseded before the next
        // actual visual turn never needs a sampling descriptor.
    }
    void reset() noexcept {
        reset_scene();source_={};
    }
    // A selected but superseded picture is not an immutable GPU reader.
    // Submitted recordings retain their own source seal/scene and slots.
    // Do not reset the slot epoch or touch their completion receipts here.
    void discard_selection() noexcept {
        source_={};
        scene_.reset();
        fixed_time_.reset();
    }
    bool has_selection() const noexcept { return has_source() || bool(scene_); }
    const Scene::Lease &scene() const noexcept { return scene_; }
    bool has_source() const noexcept { return bool(source_.image); }
    bool needs_sample() const noexcept { return scene_ && (!has_source() || source_.recording); }
    const std::optional<std::int64_t> &fixed_time() const noexcept { return fixed_time_; }
    std::int64_t sample_time(std::int64_t time) const noexcept { return fixed_time_.value_or(time); }
    std::uint64_t source_generation() const noexcept { return source_.image.generation; }
    std::uint64_t source_color_serial() const noexcept { return source_.image.color_serial; }

private:
    struct Cached {
        Slot *slot{};
        Reuse sample;
    };

    std::optional<Cached> reuse(Fence completed,const Scene::Sample &observation) {
        if (!scene_)return {};
        const auto cached=[&](Slot &slot) -> std::optional<Cached> {
            if (!slot.recording || slot.submitted.epoch!=completed.epoch || !matches(slot))return {};
            if (auto sample=observation.reuse_recording(*slot.recording,*slot.target))
                return Cached{&slot,std::move(*sample)};
            return {};
        };
        if (last_slot_)if (auto latest=cached(*last_slot_))return latest;
        for (auto &slot:slots_) {
            if (&slot!=last_slot_)if (auto other=cached(slot))return other;
        }
        return {};
    }

    void record(Slot &slot,Fence completed,const Scene::Sample &observation,At1VkEncoder encoder,bool incremental) const {
        if (!scene_ || !matches(slot)) throw std::logic_error("Visual output slot does not own the published chart");
        const bool over_previous=incremental && slot.recording && slot.submitted.reached_by(completed);
        const bool recorded=over_previous ? observation.record_over(*slot.recording,encoder,*slot.target) :
            observation.record_at(encoder,*slot.target);
        if (!recorded) throw std::runtime_error("Visual recorder returned without completing target generation "+
            std::to_string(slot.target->generation())+" for layout "+std::to_string(layout_.generation));
    }

public:
    // FIFO publication may select another scene before Vulkan admits this
    // recording. Retain the exact owner, including across a display reset.
    struct Submission {
        Slot *slot{};
        Scene::Lease scene;
        std::shared_ptr<const void> source_seal;
        std::uint64_t reset_epoch{};
        bool reused{};
    };
    void submitted(const Submission &recording,Fence fence) {
        if (!recording.slot)return;
        auto &slot=*recording.slot;
        slot.submitted=fence;
        if (recording.reset_epoch!=reset_epoch_) return;
        last_slot_=&slot;
        if (recording.reused) return;
        recording.scene->recording_submitted(*slot.target);
        slot.recording=recording.scene->reusable_recording(*slot.target) ? recording.scene : nullptr;
    }

    // Live sampling chooses its image only after the presentation clock is
    // read. A fixed authored sample can prove a read-only route beforehand.
    struct Reservation {
        Slot *target{};
        Fence completed{};
        std::optional<std::int64_t> checked_time{};
        std::optional<Reuse> source_sample{};
        std::optional<Cached> cached{};
        Scene::Lease sampled_scene{};
        std::shared_ptr<Scene::Sample> observation{};
    };
    std::optional<Reservation> reserve(Fence completed,auto &&make_group,bool allow_fixed_reuse=false) {
        if (!scene_ && !has_source())return {};
        Reservation reservation{nullptr,completed};
        if (needs_sample()) {
            if (allow_fixed_reuse && fixed_time_) {
                // Authored-only sampling excludes live owner observations.
                // Reuse reads immutable pixels in FIFO queue order, so it
                // needs neither a writable image nor a completed paint fence.
                reservation.checked_time=fixed_time_;
                reservation.sampled_scene=scene_;
                reservation.observation=scene_->sample_at(*fixed_time_);
                if (source_.recording)
                    reservation.source_sample=reservation.observation->reuse_recording(*scene_,*source_.recording);
                if (!reservation.source_sample)
                    reservation.cached=reuse(completed,*reservation.observation);
            }
            if (!reservation.source_sample && !reservation.cached) {
                reservation.target=prepare(completed,make_group);
                if (!reservation.target)return {};
            }
        }
        // Repeated samples of the same physical bank reuse the descriptor.
        if (has_source() && !source_.group) {
            source_.group.reset(make_group(source_.image.color));
            if (!source_.group)throw std::runtime_error("cannot sample sealed native surface");
        }
        return reservation;
    }
    struct SampledImage {
        At1VkDescriptorSet group{};
        Reuse sample;
        std::uint64_t generation{},paint_serial{},base_paint_serial{};
        std::uint32_t width{},height{};
        std::optional<std::array<std::uint32_t,4>> black_bounds,changed_pixels;
        std::optional<std::int64_t> time_ns;
        bool source_pixels{},source_submitted{},reused{};
        Submission recording;
        Scene::Sample::Work sampling{};
    };
    SampledImage sample(Reservation reservation,Fence completed,std::int64_t time,bool allow_reuse,
                        At1VkEncoder encoder,std::uint64_t paint_serial) {
        // Reservation may have observed the native timeline without retiring
        // the queue ledger. Preserve that proof for incremental recording;
        // never carry it across a device/queue epoch.
        if (reservation.completed.epoch==completed.epoch && reservation.completed.index>completed.index)
            completed=reservation.completed;
        const bool fixed_checked=allow_reuse && reservation.checked_time==std::optional{time} &&
            reservation.completed.epoch==completed.epoch && reservation.sampled_scene==scene_;
        auto live_observation=!fixed_checked && scene_ && needs_sample() ? scene_->sample_at(time) : nullptr;
        auto *observation=fixed_checked ? reservation.observation.get() : live_observation.get();
        std::optional<Reuse> source_sample;
        if (fixed_checked) source_sample=std::move(reservation.source_sample);
        else if (allow_reuse && scene_ && source_.recording)
            source_sample=observation->reuse_recording(*scene_,*source_.recording);
        if (has_source() && (!source_.recording || source_sample)) {
            if (!source_.group)throw std::logic_error("source sampled without a reserved descriptor");
            // A new recipe need not write the physical color plane. Use its
            // actual Vulkan paint, or the immutable seal before admission.
            const auto submitted=at1VkTextureDisplayPaint(source_.image.color);
            SampledImage image;
            image.group=source_.group.get();
            image.sample=source_sample.value_or(Reuse{source_.content,{}});
            image.generation=source_.image.generation;
            image.paint_serial=submitted ? submitted : source_.image.color_serial;
            image.source_pixels=true;image.source_submitted=bool(submitted);image.reused=bool(source_sample);
            if (source_sample || fixed_time_)image.time_ns=time;
            image.recording.source_seal=source_.image.seal;
            if(observation)image.sampling=observation->work();
            return image;
        }
        auto *slot=reservation.target;
        const auto previous=fixed_checked ? std::move(reservation.cached) :
            allow_reuse ? reuse(completed,*observation) : std::nullopt;
        if (previous)slot=previous->slot;
        else {
            if (!slot)throw std::logic_error("visual presentation has no reserved output image");
            record(*slot,completed,*observation,encoder,allow_reuse);
            slot->base_paint_serial=slot->paint_serial;
            slot->paint_serial=paint_serial;
            slot->changed_pixels=scene_->changed_bounds(*slot->target);
        }
        const auto extent=slot->target->layout();
        const auto &painted_by=previous ? slot->recording : scene_;
        return {slot->group,previous ? previous->sample : scene_->recorded_sample(*slot->target,time),
            slot->target->generation(),slot->paint_serial,slot->base_paint_serial,extent.width,extent.height,
            painted_by->black_content_bounds(*slot->target),slot->changed_pixels,time,
            false,false,bool(previous),{slot,scene_,{},reset_epoch_,bool(previous)},observation->work()};
    }

private:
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

    void reset_scene() noexcept {
        ++reset_epoch_;
        for (auto &slot:slots_) {
            slot.recording.reset();
            if (slot.target)slot.target->recording.reset();
        }
        last_slot_=nullptr;scene_.reset();fixed_time_.reset();
    }
    struct ReleaseDescriptor {
        void operator()(At1VkDescriptorSet group) const noexcept { at1VkDescriptorSetRelease(group); }
    };
    struct SourcePaint {
        SourceImage image;
        Target::Lease recording;
        std::uint64_t content{};
        std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,ReleaseDescriptor> group;
    } source_;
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
    std::optional<std::int64_t> fixed_time_;
    Slot *last_slot_{};
    std::uint64_t reset_epoch_{};
    ::at1::vulkan_scene::VisualLayout layout_{};
    std::uint32_t depth_max_{};
    float x_scale_{};
    std::vector<Slot> slots_;
    std::uint64_t next_generation_=std::numeric_limits<std::uint64_t>::max();
};
} // namespace ps2::renderer::gpu
