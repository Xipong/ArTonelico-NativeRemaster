#pragma once

#include "at1_backdrop_layout.hpp"
#include <at1/vulkan.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace ps2::renderer::gpu {

// The guest consumes RGB tiles at the authored resolution. Sample those tiles
// on the GPU before crossing the bus; the retained raster remains full density.
// One render owner uses this workspace and completes its producing submission before reuse.
class CaptureReadback {
    static constexpr unsigned width=at1::backdrop::width,height=at1::backdrop::height;
    static constexpr std::uint64_t bytes=at1::backdrop::rgb_bytes;
    At1VkDevice device_{};
    At1VkComputePipeline pipeline_{};
    At1VkDescriptorSetLayout layout_{};
    At1VkBuffer coordinates_{},pixels_{},staging_{};
    std::uint32_t *coordinates_host_{};
    static constexpr char shader_[]=R"WGSL(
@group(0) @binding(0) var source:texture_2d<f32>;
@group(0) @binding(1) var<storage,read> coordinates:array<u32>;
@group(0) @binding(2) var<storage,read_write> rgb:array<u32>;
fn sample_pixel(index:u32)->u32 {
    let tile=index/256u;
    let within=index%256u;
    let x=(tile%40u)*16u+within%16u;
    let y=(tile/40u)*16u+within/16u;
    return pack4x8unorm(textureLoad(source,vec2i(i32(coordinates[x]),i32(coordinates[640u+y])),0));
}
@compute @workgroup_size(64)
fn capture(@builtin(global_invocation_id) id:vec3u) {
    let first=id.x*4u;
    if(first>=640u*448u) { return; }
    let a=sample_pixel(first);
    let b=sample_pixel(first+1u);
    let c=sample_pixel(first+2u);
    let d=sample_pixel(first+3u);
    // Four RGB pixels occupy three words, with no row pitch or alpha padding.
    rgb[id.x*3u]=(a&0xffffffu)|((b&0xffu)<<24u);
    rgb[id.x*3u+1u]=((b>>8u)&0xffffu)|((c&0xffffu)<<16u);
    rgb[id.x*3u+2u]=((c>>16u)&0xffu)|(d<<8u);
}
)WGSL";

    At1VkBuffer buffer(std::uint64_t size,At1VkBufferUsage usage,At1VkMemory memory=At1VkMemory_Device) {
        auto descriptor=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        descriptor.size=size;descriptor.usage=usage;descriptor.memory=memory;
        const auto result=at1VkDeviceCreateBuffer(device_,&descriptor);
        if(!result)throw std::runtime_error("Cannot allocate native capture workspace");
        return result;
    }
public:
    CaptureReadback()=default;
    CaptureReadback(const CaptureReadback &)=delete;
    CaptureReadback &operator=(const CaptureReadback &)=delete;
    ~CaptureReadback() { reset(); }

    void reset() noexcept {
        if(staging_)at1VkBufferRelease(staging_);
        if(pixels_)at1VkBufferRelease(pixels_);
        if(coordinates_)at1VkBufferRelease(coordinates_);
        if(layout_)at1VkDescriptorSetLayoutRelease(layout_);
        if(pipeline_)at1VkComputePipelineRelease(pipeline_);
        device_=nullptr;pipeline_=nullptr;layout_=nullptr;
        coordinates_=pixels_=staging_=nullptr;
        coordinates_host_=nullptr;
    }

    // Called at renderer startup, before a menu can demand its first capture.
    void prepare(At1VkDevice device) {
        if(device_==device && pipeline_)return;
        reset();device_=device;
        auto module_descriptor=AT1_VK_SHADER_MODULE_DESCRIPTOR_INIT;
        module_descriptor.code={shader_,sizeof(shader_)-1};
        const auto module=at1VkCompileShader(device_,&module_descriptor);
        if(!module)throw std::runtime_error("Cannot compile native capture program");
        At1VkPipelineLayout pipeline_layout{};
        try {
            std::array<At1VkDescriptorSetLayoutEntry,3> bindings{};
            for(unsigned i=0;i<bindings.size();++i) {
                bindings[i]=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
                bindings[i].binding=i;bindings[i].visibility=At1VkShaderStage_Compute;
            }
            bindings[0].kind=At1VkBinding_FloatImage;
            bindings[0].viewDimension=At1VkTextureViewDimension_2D;
            bindings[1].kind=At1VkBinding_ReadOnlyStorageBuffer;
            bindings[2].kind=At1VkBinding_StorageBuffer;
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
            coordinates_=buffer((width+height)*sizeof(std::uint32_t),
                At1VkBufferUsage_Storage,At1VkMemory_Upload);
            coordinates_host_=static_cast<std::uint32_t *>(at1VkBufferHostPointer(coordinates_));
            if(!coordinates_host_)throw std::runtime_error("Native capture coordinates are not host visible");
            pixels_=buffer(bytes,At1VkBufferUsage_Storage|At1VkBufferUsage_CopySrc);
            staging_=buffer(bytes,At1VkBufferUsage_CopyDst,At1VkMemory_Readback);
        } catch(...) {
            if(pipeline_layout)at1VkPipelineLayoutRelease(pipeline_layout);
            at1VkShaderModuleRelease(module);reset();throw;
        }
        at1VkPipelineLayoutRelease(pipeline_layout);
        at1VkShaderModuleRelease(module);
    }

    void encode(At1VkEncoder encoder,At1VkTexture source,
                unsigned physical_width,unsigned physical_height,unsigned scale,float x_scale) {
        if(!pipeline_ || !staging_ || !encoder || !source || !physical_width || !physical_height ||
           !scale || !std::isfinite(x_scale) || x_scale<=0)
            throw std::logic_error("invalid native capture readback");
        // Keep the existing sample-zero arithmetic on the CPU. Integer lookup
        // coordinates make GPU contraction/rounding unable to change a texel.
        for(unsigned x=0;x<width;++x) {
            const float px=(float(x*scale)+.5f)/float(scale);
            const float projected=x_scale*px+.5f*(1.f-x_scale)*float(width);
            coordinates_host_[x]=std::min(std::uint32_t(projected*float(physical_width)/float(width)),physical_width-1);
        }
        for(unsigned y=0;y<height;++y) {
            const float py=(float(y*scale)+.5f)/float(scale);
            coordinates_host_[width+y]=std::min(std::uint32_t(py*float(physical_height)/float(height)),physical_height-1);
        }
        constexpr auto coordinate_bytes=(width+height)*sizeof(std::uint32_t);
        if(!at1VkBufferFlush(coordinates_,0,coordinate_bytes))
            throw std::runtime_error("Cannot publish native capture coordinates");
        std::array<At1VkDescriptorSetEntry,3> entries;
        for(unsigned i=0;i<entries.size();++i) {entries[i]=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entries[i].binding=i;}
        entries[0].textureView=source;
        entries[1].buffer=coordinates_;entries[1].size=coordinate_bytes;
        entries[2].buffer=pixels_;entries[2].size=bytes;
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
            {.image=source}, {.buffer=coordinates_}, {.buffer=pixels_,.writable=true}};
        at1VkEncoderDispatch(encoder,&dispatch,1,uses,std::size(uses));
        at1VkDescriptorSetRelease(group);
        at1VkEncoderCopyBufferToBuffer(encoder,pixels_,0,staging_,0,bytes);
    }

    template<class Pump> bool read(At1VkSubmissionIndex producing,
                                   std::vector<std::uint8_t> &output,Pump &&pump) {
        if(!producing)throw std::logic_error("native capture has no producing submission");
        while(at1VkDeviceGetCompletedSubmissionIndex(device_)<producing)pump();
        if(!at1VkBufferInvalidate(staging_,0,bytes))return false;
        const auto *pixels=at1VkBufferHostPointer(staging_);
        if(!pixels)return false;
        output.resize(bytes);
        std::memcpy(output.data(),pixels,bytes);
        return true;
    }
};
}
