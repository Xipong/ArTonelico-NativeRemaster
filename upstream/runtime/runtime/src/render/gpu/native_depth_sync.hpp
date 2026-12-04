#pragma once
#include <at1/hal.h>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>

namespace ps2::renderer::gpu::hw {
// Export canonical scene depth only for an explicit integer consumer. No
// source-memory addressing or transfer layout participates in this operation.
class NativeDepthSync {
public:
    // A native depth owner may cache its own immutable view tuple. The
    // pipeline owner must not retain retired full-screen depth surfaces.
    struct CachedGroup {
        At1HalDescriptorSetLayout layout{};
        At1HalTextureView source{},target{};
        At1HalDescriptorSet group{};
        CachedGroup()=default;
        CachedGroup(const CachedGroup &)=delete;
        CachedGroup &operator=(const CachedGroup &)=delete;
        ~CachedGroup(){reset();}
        void reset() {
            if(group)at1HalDescriptorSetRelease(std::exchange(group,nullptr));
            layout=nullptr;source=target=nullptr;
        }
    };
private:
    At1HalDevice device_{};
    At1HalDescriptorSetLayout depth_sync_layout_[2]{};
    At1HalComputePipeline depth_sync_pipeline_[2]{};
public:
    NativeDepthSync()=default;
    NativeDepthSync(const NativeDepthSync &)=delete;
    NativeDepthSync &operator=(const NativeDepthSync &)=delete;
    ~NativeDepthSync() {reset();}
    void reset() {
        for(auto &pipeline:depth_sync_pipeline_)if(pipeline)at1HalComputePipelineRelease(std::exchange(pipeline,nullptr));
        for(auto &layout:depth_sync_layout_)if(layout)at1HalDescriptorSetLayoutRelease(std::exchange(layout,nullptr));
        device_=nullptr;
    }
    bool initialize(At1HalDevice device) {
        if(device_!=device) {reset();device_=device;}
        if(device_ && build_depth_sync(false) && build_depth_sync(true))return true;
        reset();return false;
    }
private:
    bool build_depth_sync(bool derive) {
        const unsigned mode=unsigned(derive);
        if (depth_sync_pipeline_[mode]) return true;
        std::string source=R"WGSL(
@group(0) @binding(0) var source:texture_depth_2d;
)WGSL";
        source+=derive ? R"WGSL(
@group(0) @binding(2) var output_depth:texture_storage_2d<r32uint,write>;
fn export_depth(at:vec2<i32>,value:f32)->u32 {
    return u32(clamp(round(value*16777216.0),0.0,16777215.0));
}
)WGSL" : R"WGSL(
@group(0) @binding(2) var output_depth:texture_storage_2d<r32uint,read_write>;
fn old_depth(at:vec2<i32>)->u32 { return textureLoad(output_depth,at).x; }
)WGSL";
        if (!derive) source+=R"WGSL(
fn export_depth(at:vec2<i32>,value:f32)->u32 {
    let old=old_depth(at);
    let unchanged=f32(min(old,0xffffffu))/16777216.0;
    return select(u32(clamp(round(value*16777216.0),0.0,16777215.0)),old,value==unchanged);
}
)WGSL";
        source+=R"WGSL(
@compute @workgroup_size(8,8)
fn main(@builtin(global_invocation_id) id:vec3<u32>) {
    if(any(id.xy>=textureDimensions(output_depth))) {return;}
    let at=vec2<i32>(id.xy);
    textureStore(output_depth,at,vec4<u32>(export_depth(at,textureLoad(source,at,0)),0u,0u,0u));
}
)WGSL";
        At1HalDescriptorSetLayoutEntry e[2]={AT1_HAL_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,AT1_HAL_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
        e[0].visibility=e[1].visibility=At1HalShaderStage_Compute;e[1].binding=2;
        e[0].texture.sampleType=At1HalTextureSampleType_Depth;e[0].texture.viewDimension=At1HalTextureViewDimension_2D;
        e[1].storageTexture.access=derive?At1HalStorageTextureAccess_WriteOnly:At1HalStorageTextureAccess_ReadWrite;
        e[1].storageTexture.format=At1HalTextureFormat_R32Uint;e[1].storageTexture.viewDimension=At1HalTextureViewDimension_2D;
        auto ld=AT1_HAL_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;ld.entryCount=2;ld.entries=e;
        auto &binding=depth_sync_layout_[mode];
        binding=at1HalDeviceCreateDescriptorSetLayout(device_,&ld);
        if(!binding) return false;
        auto pd=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;pd.descriptorSetLayoutCount=1;pd.descriptorSetLayouts=&binding;
        const auto layout=at1HalDeviceCreatePipelineLayout(device_,&pd);
        auto md=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        md.code = {source.data(),source.size()};const auto module=at1HalCompileShader(device_,&md);
        if(layout && module) {
            auto cd=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;cd.layout=layout;cd.compute.module=module;cd.compute.entryPoint={"main",4};
            cd.label=derive?At1HalStringView{"native depth export",AT1_HAL_STRLEN}:
                            At1HalStringView{"native authored depth",AT1_HAL_STRLEN};
            depth_sync_pipeline_[mode]=at1HalDeviceCreateComputePipeline(device_,&cd);
        }
        if(module) at1HalShaderModuleRelease(module);
        if(layout) at1HalPipelineLayoutRelease(layout);
        return depth_sync_pipeline_[mode]!=nullptr;
    }
public:
    // Authored HSE/model depth is separate from the exact-Z owner. Each
    // invocation alone owns its exact destination cell; in-place loads never
    // observe a second invocation's store. Unchanged saturated cells keep
    // the full raw integer value, including bits outside the 24-bit grid.
    void sync_authored_depth(At1HalEncoder encoder,At1HalTextureView source,At1HalTextureView target,
                             std::uint32_t width,std::uint32_t height,bool derive=false,CachedGroup *cache=nullptr) {
        const unsigned mode=unsigned(derive);
        if(!depth_sync_pipeline_[mode]) throw std::runtime_error("Native depth export unavailable");
        const auto layout=depth_sync_layout_[mode];
        At1HalDescriptorSet group=nullptr;
        if(cache && cache->group && cache->layout==layout && cache->source==source &&
           cache->target==target)group=cache->group;
        if(!group) {
            At1HalDescriptorSetEntry e[2]={AT1_HAL_DESCRIPTOR_SET_ENTRY_INIT,AT1_HAL_DESCRIPTOR_SET_ENTRY_INIT};
            e[0].textureView=source;e[1].binding=2;e[1].textureView=target;
            auto gd=AT1_HAL_DESCRIPTOR_SET_DESCRIPTOR_INIT;gd.layout=layout;gd.entryCount=2;gd.entries=e;
            group=at1HalDeviceCreateDescriptorSet(device_,&gd);
            if(!group)throw std::runtime_error("Native depth export bindings unavailable");
            if(cache) {
                cache->reset();cache->layout=layout;cache->source=source;
                cache->target=target;cache->group=group;
            }
        }
        At1HalComputeDispatch dispatch{};
        dispatch.pipeline=depth_sync_pipeline_[mode];dispatch.sets[0]={group,0,nullptr};
        dispatch.workgroups[0]=(width+7)/8;
        dispatch.workgroups[1]=(height+7)/8;
        dispatch.workgroups[2]=1;
        at1HalEncoderDispatch(encoder,&dispatch,1);

        if(!cache)at1HalDescriptorSetRelease(group);
    }
};
}
