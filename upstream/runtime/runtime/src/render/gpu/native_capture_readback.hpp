#pragma once

#include "at1_native_capture.hpp"
#include "ps2/at1_hitch_history.hpp"
#include <at1/vulkan.h>
#include <algorithm>
#include <array>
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
    At1VkComputePipeline pipeline_{};
    At1VkDescriptorSetLayout layout_{};
    struct Chart {
        unsigned width,height,scale;
        float x_scale;
        bool operator==(const Chart &) const=default;
    };
    Chart chart_{};
    using Buffer=std::shared_ptr<std::remove_pointer_t<At1VkBuffer>>;
    Buffer coordinates_;
    // One normal resident mapping per display bank. A held tile view keeps
    // its allocation alive even if a later capture needs both slots.
    std::array<Buffer,2> outputs_;

    Buffer buffer(std::uint64_t size,At1VkBufferUsage usage,At1VkMemory memory=At1VkMemory_Device) {
        auto descriptor=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        descriptor.size=size;descriptor.usage=usage;descriptor.memory=memory;
        const auto result=at1VkDeviceCreateBuffer(device_,&descriptor);
        if(!result)throw std::runtime_error("Cannot allocate native capture workspace");
        return Buffer(result,at1VkBufferRelease);
    }
    Buffer output() {
        for(auto &slot:outputs_) {
            if(!slot)slot=buffer(bytes,At1VkBufferUsage_Storage,At1VkMemory_Readback);
            if(slot.use_count()==1)return slot;
        }
        // Previous snapshots still have consumers. They release their own
        // mappings after the last read, independently of the render owner.
        return buffer(bytes,At1VkBufferUsage_Storage,At1VkMemory_Readback);
    }
public:
    struct Result final : at1::display_resources::CapturePixels {
        At1VkDevice device;
        Buffer buffer;
        std::promise<At1VkSubmissionIndex> submitted;
        const std::shared_future<At1VkSubmissionIndex> receipt=submitted.get_future().share();
        std::uint64_t frame;
        mutable std::once_flag ready;
        Result(At1VkDevice d,Buffer b,std::uint64_t f):device(d),buffer(std::move(b)),frame(f) {}
        std::span<const std::uint8_t> read() const override {
            std::call_once(ready,[this] {
                const hitch_history::Scope wait("capture-readback-wait","capture",frame,bytes);
                const auto producing=receipt.get();
                if(!producing || (at1VkDeviceGetCompletedSubmissionIndex(device)<producing &&
                   !at1VkDevicePoll(device,true,&producing)) || !at1VkBufferInvalidate(buffer.get(),0,bytes))
                    throw std::runtime_error("Cannot read completed native capture");
            });
            const auto data=static_cast<const std::uint8_t *>(at1VkBufferHostPointer(buffer.get()));
            if(!data)throw std::runtime_error("Cannot map completed native capture");
            return {data,bytes};
        }
    };
    CaptureReadback()=default;
    CaptureReadback(const CaptureReadback &)=delete;
    CaptureReadback &operator=(const CaptureReadback &)=delete;
    ~CaptureReadback() { reset(); }

    void reset() noexcept {
        outputs_={};coordinates_.reset();chart_={};
        if(layout_)at1VkDescriptorSetLayoutRelease(layout_);
        if(pipeline_)at1VkComputePipelineRelease(pipeline_);
        device_=nullptr;pipeline_=nullptr;layout_=nullptr;
    }

    // Called at renderer startup, before a menu can demand its first capture.
    void prepare(At1VkDevice device) {
        if(device_==device && pipeline_)return;
        reset();device_=device;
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
        const auto [physical_width,physical_height,scale,x_scale]=next;
        constexpr auto coordinate_bytes=(width+height)*sizeof(std::uint32_t);
        auto coordinates=buffer(coordinate_bytes,At1VkBufferUsage_Storage,At1VkMemory_Upload);
        auto *host=static_cast<std::uint32_t *>(at1VkBufferHostPointer(coordinates.get()));
        if(!host)throw std::runtime_error("Native capture coordinates are not host visible");
        // Keep the existing sample-zero arithmetic on the CPU. Integer lookup
        // coordinates make GPU contraction/rounding unable to change a texel.
        for(unsigned x=0;x<width;++x) {
            const float px=(float(x*scale)+.5f)/float(scale);
            const float projected=x_scale*px+.5f*(1.f-x_scale)*float(width);
            host[x]=std::min(std::uint32_t(projected*float(physical_width)/float(width)),physical_width-1);
        }
        for(unsigned y=0;y<height;++y) {
            const float py=(float(y*scale)+.5f)/float(scale);
            host[width+y]=std::min(std::uint32_t(py*float(physical_height)/float(height)),physical_height-1);
        }
        if(!at1VkBufferFlush(coordinates.get(),0,coordinate_bytes))
            throw std::runtime_error("Cannot publish native capture coordinates");
        coordinates_=std::move(coordinates);
        chart_=next;
    }
public:
    std::shared_ptr<Result> encode(At1VkEncoder encoder,At1VkTexture source,
            unsigned physical_width,unsigned physical_height,unsigned scale,float x_scale,std::uint64_t frame) {
        if(!pipeline_ || !encoder || !source || !physical_width || !physical_height ||
           !scale || !std::isfinite(x_scale) || x_scale<=0)
            throw std::logic_error("invalid native capture readback");
        project({physical_width,physical_height,scale,x_scale});
        auto result=std::make_shared<Result>(device_,output(),frame);
        std::array<At1VkDescriptorSetEntry,3> entries;
        for(unsigned i=0;i<entries.size();++i) {entries[i]=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entries[i].binding=i;}
        entries[0].textureView=source;
        entries[1].buffer=coordinates_.get();entries[1].size=(width+height)*sizeof(std::uint32_t);
        entries[2].buffer=result->buffer.get();entries[2].size=bytes;
        auto descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        descriptor.layout=layout_;descriptor.entryCount=entries.size();descriptor.entries=entries.data();
        const auto group=at1VkDeviceCreateDescriptorSet(device_,&descriptor);
        if(!group)throw std::runtime_error("Cannot bind native capture source");
        At1VkComputeDispatch dispatch{};
        dispatch.pipeline=pipeline_;
        dispatch.sets[0]={group,0,nullptr};
        dispatch.workgroups[0]=(width*height+255u)/256u;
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
