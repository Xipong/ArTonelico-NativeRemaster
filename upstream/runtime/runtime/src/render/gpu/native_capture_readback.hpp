#pragma once

#include "at1_backdrop_layout.hpp"
#include <at1/hal.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace ps2::renderer::gpu {

// The guest consumes RGB tiles at the authored resolution. Sample those tiles
// on the GPU before crossing the bus; the retained raster remains full density.
// One render owner uses this workspace, and completes its map before reusing it.
class CaptureReadback {
    static constexpr unsigned width=at1::backdrop::width,height=at1::backdrop::height;
    static constexpr std::uint64_t bytes=at1::backdrop::rgb_bytes;
    At1HalDevice device_{};
    At1HalComputePipeline pipeline_{};
    At1HalBindGroupLayout layout_{};
    At1HalBuffer coordinates_{},pixels_{},staging_{};
    std::uint32_t *coordinates_host_{};
    std::atomic<bool> map_done_{};
    bool map_ok_{};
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

    At1HalBuffer buffer(std::uint64_t size,At1HalBufferUsage usage,At1HalMemory memory=At1HalMemory_Device) {
        auto descriptor=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        descriptor.size=size;descriptor.usage=usage;descriptor.memory=memory;
        const auto result=at1HalDeviceCreateBuffer(device_,&descriptor);
        if(!result)throw std::runtime_error("Cannot allocate native capture workspace");
        return result;
    }
public:
    CaptureReadback()=default;
    CaptureReadback(const CaptureReadback &)=delete;
    CaptureReadback &operator=(const CaptureReadback &)=delete;
    ~CaptureReadback() { reset(); }

    void reset() noexcept {
        if(staging_)at1HalBufferRelease(staging_);
        if(pixels_)at1HalBufferRelease(pixels_);
        if(coordinates_)at1HalBufferRelease(coordinates_);
        if(layout_)at1HalBindGroupLayoutRelease(layout_);
        if(pipeline_)at1HalComputePipelineRelease(pipeline_);
        device_=nullptr;pipeline_=nullptr;layout_=nullptr;
        coordinates_=pixels_=staging_=nullptr;
        coordinates_host_=nullptr;
    }

    // Called at renderer startup, before a menu can demand its first capture.
    void prepare(At1HalDevice device) {
        if(device_==device && pipeline_)return;
        reset();device_=device;
        auto module_descriptor=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        module_descriptor.code={shader_,sizeof(shader_)-1};
        const auto module=at1HalCompileShader(device_,&module_descriptor);
        if(!module)throw std::runtime_error("Cannot compile native capture program");
        At1HalPipelineLayout pipeline_layout{};
        try {
            std::array<At1HalBindGroupLayoutEntry,3> bindings{};
            for(unsigned i=0;i<bindings.size();++i) {
                bindings[i]=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
                bindings[i].binding=i;bindings[i].visibility=At1HalShaderStage_Compute;
            }
            bindings[0].texture.sampleType=At1HalTextureSampleType_Float;
            bindings[0].texture.viewDimension=At1HalTextureViewDimension_2D;
            bindings[1].buffer.type=At1HalBufferBindingType_ReadOnlyStorage;
            bindings[2].buffer.type=At1HalBufferBindingType_Storage;
            auto group_descriptor=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
            group_descriptor.entryCount=bindings.size();group_descriptor.entries=bindings.data();
            layout_=at1HalDeviceCreateBindGroupLayout(device_,&group_descriptor);
            if(!layout_)throw std::runtime_error("Cannot create native capture layout");
            auto layout_descriptor=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
            layout_descriptor.bindGroupLayoutCount=1;layout_descriptor.bindGroupLayouts=&layout_;
            pipeline_layout=at1HalDeviceCreatePipelineLayout(device_,&layout_descriptor);
            if(!pipeline_layout)throw std::runtime_error("Cannot create native capture pipeline layout");
            auto descriptor=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            descriptor.layout=pipeline_layout;
            descriptor.compute.module=module;descriptor.compute.entryPoint={"capture",7};
            pipeline_=at1HalDeviceCreateComputePipeline(device_,&descriptor);
            if(!pipeline_)throw std::runtime_error("Cannot create native capture pipeline");
            coordinates_=buffer((width+height)*sizeof(std::uint32_t),
                At1HalBufferUsage_Storage,At1HalMemory_Upload);
            coordinates_host_=static_cast<std::uint32_t *>(at1HalBufferHostPointer(coordinates_));
            if(!coordinates_host_)throw std::runtime_error("Native capture coordinates are not host visible");
            pixels_=buffer(bytes,At1HalBufferUsage_Storage|At1HalBufferUsage_CopySrc);
            staging_=buffer(bytes,At1HalBufferUsage_MapRead|At1HalBufferUsage_CopyDst,At1HalMemory_Readback);
        } catch(...) {
            if(pipeline_layout)at1HalPipelineLayoutRelease(pipeline_layout);
            at1HalShaderModuleRelease(module);reset();throw;
        }
        at1HalPipelineLayoutRelease(pipeline_layout);
        at1HalShaderModuleRelease(module);
    }

    void encode(At1HalEncoder encoder,At1HalTextureView source,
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
        if(!at1HalBufferFlush(coordinates_,0,coordinate_bytes))
            throw std::runtime_error("Cannot publish native capture coordinates");
        std::array<At1HalBindGroupEntry,3> entries;
        for(unsigned i=0;i<entries.size();++i) {entries[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;entries[i].binding=i;}
        entries[0].textureView=source;
        entries[1].buffer=coordinates_;entries[1].size=coordinate_bytes;
        entries[2].buffer=pixels_;entries[2].size=bytes;
        auto descriptor=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        descriptor.layout=layout_;descriptor.entryCount=entries.size();descriptor.entries=entries.data();
        const auto group=at1HalDeviceCreateBindGroup(device_,&descriptor);
        if(!group)throw std::runtime_error("Cannot bind native capture source");
        const auto pass=at1HalEncoderBeginComputePass(encoder,nullptr);
        if(!pass) {at1HalBindGroupRelease(group);throw std::runtime_error("Cannot begin native capture");}
        at1HalComputePassSetPipeline(pass,pipeline_);
        at1HalComputePassSetBindGroup(pass,0,group,0,nullptr);
        at1HalComputePassDispatchWorkgroups(pass,(width*height+255u)/256u,1,1);
        at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);at1HalBindGroupRelease(group);
        at1HalEncoderCopyBufferToBuffer(encoder,pixels_,0,staging_,0,bytes);
    }

    template<class Pump> bool read(std::vector<std::uint8_t> &output,Pump &&pump) {
        map_ok_=false;map_done_.store(false,std::memory_order_relaxed);
        auto callback=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        callback.callback=[](At1HalMapAsyncStatus status,At1HalStringView,void *context) {
            auto &owner=*static_cast<CaptureReadback *>(context);
            owner.map_ok_=status==At1HalMapAsyncStatus_Success;
            owner.map_done_.store(true,std::memory_order_release);
        };
        callback.userdata1=this;
        at1HalBufferMapAsync(staging_,At1HalMapMode_Read,0,bytes,callback);
        while(!map_done_.load(std::memory_order_acquire))pump();
        if(!map_ok_)return false;
        struct Unmap {At1HalBuffer buffer;~Unmap(){at1HalBufferUnmap(buffer);}} unmap{staging_};
        const auto *pixels=at1HalBufferGetConstMappedRange(staging_,0,bytes);
        if(!pixels)return false;
        output.resize(bytes);
        std::memcpy(output.data(),pixels,bytes);
        return true;
    }
};
}
