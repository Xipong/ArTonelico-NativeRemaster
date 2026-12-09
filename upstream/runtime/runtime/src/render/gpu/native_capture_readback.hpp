#pragma once

#include "at1_native_capture.hpp"
#include "graphics_release_queue.hpp"
#include "ps2/at1_hitch_history.hpp"
#include <at1/vulkan.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace ps2::renderer::gpu {

// The guest consumes RGB tiles at the authored resolution. Sample those tiles
// on the GPU before crossing the bus; the retained raster remains full density.
// Queue commands and CPU readers retain the particular resources they use.
class CaptureReadback {
    static constexpr unsigned width=at1::backdrop::width,height=at1::backdrop::height;
    static constexpr std::uint64_t bytes=at1::backdrop::rgb_bytes;
    At1VkDevice device_{};
    const std::atomic<bool> *lost_{};
    At1VkComputePipeline pipeline_{};
    At1VkDescriptorSetLayout layout_{};
    using Chart=at1::backdrop::CaptureChart;
    Chart chart_{};
    using Buffer=std::shared_ptr<std::remove_pointer_t<At1VkBuffer>>;
    GraphicsReleaseQueue releases_;
    Buffer coordinates_;
    // One normal resident mapping per display bank. A held tile view keeps
    // its allocation alive even if a later capture needs both slots.
    std::array<Buffer,2> outputs_;

    Buffer buffer(std::uint64_t size,At1VkBufferUsage usage,At1VkMemory memory=At1VkMemory_Device) {
        auto descriptor=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        descriptor.size=size;descriptor.usage=usage;descriptor.memory=memory;
        const auto result=at1VkDeviceCreateBuffer(device_,&descriptor);
        if(!result)throw std::runtime_error("Cannot allocate native capture workspace");
        return releases_.adopt(std::unique_ptr<std::remove_pointer_t<At1VkBuffer>,
            decltype(&at1VkBufferRelease)>(result,at1VkBufferRelease));
    }
    Buffer output(std::size_t required) {
        for(auto &slot:outputs_) {
            if(!slot)slot=buffer(bytes,At1VkBufferUsage_Storage,At1VkMemory_Readback);
            if(slot.use_count()==1)return slot;
        }
        // Previous snapshots still have consumers. They release their own
        // mappings after the last read, independently of the render owner.
        return buffer(required,At1VkBufferUsage_Storage,At1VkMemory_Readback);
    }
public:
    struct Result final : at1::display_resources::CapturePixels {
        At1VkDevice device;
        const std::atomic<bool> &lost;
        Buffer buffer;
        std::promise<At1VkSubmissionIndex> submitted;
        const std::shared_future<At1VkSubmissionIndex> receipt=submitted.get_future().share();
        std::uint64_t frame;
        std::size_t size;
        mutable std::atomic<bool> mapped{},requested{};
        mutable std::mutex mapping;
        Result(At1VkDevice d,const std::atomic<bool> &device_lost,Buffer b,std::uint64_t f,std::size_t bytes_written)
            :device(d),lost(device_lost),buffer(std::move(b)),frame(f),size(bytes_written) {}
        bool cpu_ready() const noexcept {return mapped.load(std::memory_order_acquire);}
        bool completion_requested() const noexcept {return requested.load(std::memory_order_acquire);}
        bool readable() const override {
            if(cpu_ready())return true;
            if(lost.load(std::memory_order_acquire))throw std::runtime_error("Native capture device lost");
            // Optional EE observers must not enter the Vulkan driver or
            // invalidate a mapping. The graphics/submission owner completes
            // this request when the producing fence is observed.
            requested.store(true,std::memory_order_release);
            return false;
        }
        // Called only with the producing fence already known to be complete.
        // A mandatory observer may own the mapping at the same time.
        bool publish_completed() const {
            if(cpu_ready())return true;
            std::unique_lock lock(mapping,std::try_to_lock);
            if(!lock.owns_lock())return false;
            make_readable();
            return true;
        }
        std::span<const std::uint8_t> read() const override {
            if(!mapped.load(std::memory_order_acquire)) {
                if(lost.load(std::memory_order_acquire))throw std::runtime_error("Native capture device lost");
                const hitch_history::Scope wait("capture-readback-wait","capture",frame,size);
                const auto producing=receipt.get();
                // The exact guest observation needs the producing fence,
                // never ownership of the renderer's retirement ledger.
                if(!producing || !at1VkDeviceWaitSubmitted(device,producing))
                    throw std::runtime_error("Cannot read completed native capture");
                std::lock_guard lock(mapping);
                make_readable();
            }
            const auto data=static_cast<const std::uint8_t *>(at1VkBufferHostPointer(buffer.get()));
            if(!data)throw std::runtime_error("Cannot map completed native capture");
            return {data,size};
        }
    private:
        void make_readable() const {
            if(mapped.load(std::memory_order_relaxed))return;
            if(!at1VkBufferInvalidate(buffer.get(),0,size))throw std::runtime_error("Cannot map completed native capture");
            mapped.store(true,std::memory_order_release);
        }
    };
    CaptureReadback()=default;
    CaptureReadback(const CaptureReadback &)=delete;
    CaptureReadback &operator=(const CaptureReadback &)=delete;
    ~CaptureReadback() { reset(); }

    template<class T,class... Args> std::shared_ptr<T> retain_raster(Args &&...args) {
        return releases_.make<T>(std::forward<Args>(args)...);
    }
    void retire_released() noexcept {releases_.drain();}
    void close_releases() noexcept {releases_.close();}

    void reset() noexcept {
        outputs_={};coordinates_.reset();chart_={};
        releases_.drain();
        if(layout_)at1VkDescriptorSetLayoutRelease(layout_);
        if(pipeline_)at1VkComputePipelineRelease(pipeline_);
        device_=nullptr;lost_=nullptr;pipeline_=nullptr;layout_=nullptr;
    }

    // Called at renderer startup, before a menu can demand its first capture.
    void prepare(At1VkDevice device,const std::atomic<bool> &device_lost) {
        if(device_==device && pipeline_)return;
        reset();releases_.reopen();device_=device;lost_=&device_lost;
        const auto module=at1VkLoadShaderProgram(device_,At1VkShaderProgram_CaptureRgb);
        if(!module)throw std::runtime_error("Cannot load native capture program");
        At1VkPipelineLayout pipeline_layout{};
        try {
            std::array<At1VkDescriptorSetLayoutEntry,3> bindings{};
            for(unsigned i=0;i<bindings.size();++i) {
                bindings[i]=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
                bindings[i].binding=i;bindings[i].visibility=At1VkShaderStage_Compute;
            }
            bindings[0].type=At1VkDescriptor_SampledImage;
            bindings[1].type=At1VkDescriptor_StorageBuffer;
            bindings[2].type=At1VkDescriptor_StorageBuffer;
            auto group_descriptor=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
            group_descriptor.entryCount=bindings.size();group_descriptor.entries=bindings.data();
            layout_=at1VkDeviceCreateDescriptorSetLayout(device_,&group_descriptor);
            if(!layout_)throw std::runtime_error("Cannot create native capture layout");
            auto layout_descriptor=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
            layout_descriptor.descriptorSetLayoutCount=1;layout_descriptor.descriptorSetLayouts=&layout_;
            pipeline_layout=at1VkDeviceCreatePipelineLayout(device_,&layout_descriptor);
            if(!pipeline_layout)throw std::runtime_error("Cannot create native capture pipeline layout");
            auto descriptor=AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            descriptor.layout=pipeline_layout;
            descriptor.compute.module=module;descriptor.compute.entryPoint={"capture",7};
            pipeline_=at1VkDeviceCreateComputePipeline(device_,&descriptor);
            if(!pipeline_)throw std::runtime_error("Cannot create native capture pipeline");
            outputs_[0]=buffer(bytes,At1VkBufferUsage_Storage,At1VkMemory_Readback);
        } catch(...) {
            if(pipeline_layout)at1VkPipelineLayoutRelease(pipeline_layout);
            at1VkShaderModuleRelease(module);reset();throw;
        }
        at1VkPipelineLayoutRelease(pipeline_layout);
        at1VkShaderModuleRelease(module);
    }

private:
    void project(Chart next) {
        if(chart_==next)return;
        constexpr auto coordinate_bytes=(width+height)*sizeof(std::uint32_t);
        auto coordinates=buffer(coordinate_bytes,At1VkBufferUsage_Storage,At1VkMemory_Upload);
        auto *host=static_cast<std::uint32_t *>(at1VkBufferHostPointer(coordinates.get()));
        if(!host)throw std::runtime_error("Native capture coordinates are not host visible");
        // Keep the existing sample-zero arithmetic on the CPU. Integer lookup
        // coordinates make GPU contraction/rounding unable to change a texel.
        for(unsigned x=0;x<width;++x)host[x]=next.sample_x(x);
        for(unsigned y=0;y<height;++y)host[width+y]=next.sample_y(y);
        if(!at1VkBufferFlush(coordinates.get(),0,coordinate_bytes))
            throw std::runtime_error("Cannot publish native capture coordinates");
        coordinates_=std::move(coordinates);
        chart_=next;
    }
public:
    std::shared_ptr<Result> encode(At1VkEncoder encoder,At1VkTexture source,
            unsigned physical_width,unsigned physical_height,unsigned scale,float x_scale,std::uint64_t frame,unsigned first_tile) {
        if(!pipeline_ || !encoder || !source || !physical_width || !physical_height ||
           first_tile>=at1::backdrop::tile_count || !scale || !std::isfinite(x_scale) || x_scale<=0)
            throw std::logic_error("invalid native capture readback");
        project({physical_width,physical_height,scale,x_scale});
        const unsigned tiles=at1::backdrop::tile_count-first_tile;
        const auto required=tiles*at1::backdrop::tile_bytes;
        auto result=std::make_shared<Result>(device_,*lost_,output(required),frame,required);
        std::array<At1VkDescriptorSetEntry,3> entries;
        for(unsigned i=0;i<entries.size();++i) {entries[i]=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entries[i].binding=i;}
        entries[0].textureView=source;
        entries[1].buffer=coordinates_.get();entries[1].size=(width+height)*sizeof(std::uint32_t);
        entries[2].buffer=result->buffer.get();entries[2].size=result->size;
        auto descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        descriptor.layout=layout_;descriptor.entryCount=entries.size();descriptor.entries=entries.data();
        const auto group=at1VkDeviceCreateDescriptorSet(device_,&descriptor);
        if(!group)throw std::runtime_error("Cannot bind native capture source");
        At1VkComputeDispatch dispatch{};
        dispatch.pipeline=pipeline_;
        dispatch.sets[0]={group,0,nullptr};
        // One workgroup packs one tile. The shader derives its first source
        // tile from the suffix length and writes it at byte zero.
        dispatch.workgroups[0]=tiles;
        dispatch.workgroups[1]=1;
        dispatch.workgroups[2]=1;
        const At1VkComputeUse uses[]{
            {.image=source}, {.buffer=coordinates_.get()}, {.buffer=result->buffer.get(),.writable=true}};
        at1VkEncoderDispatch(encoder,&dispatch,1,uses,std::size(uses));
        at1VkDescriptorSetRelease(group);
        return result;
    }
};
}
