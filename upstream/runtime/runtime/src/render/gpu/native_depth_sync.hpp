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
        At1HalBindGroupLayout layout{};
        At1HalTextureView source{},before{},target{};
        At1HalBindGroup group{};
        CachedGroup()=default;
        CachedGroup(const CachedGroup &)=delete;
        CachedGroup &operator=(const CachedGroup &)=delete;
        ~CachedGroup(){reset();}
        void reset() {
            if(group)at1HalBindGroupRelease(std::exchange(group,nullptr));
            layout=nullptr;source=before=target=nullptr;
        }
    };
private:
    At1HalDevice device_{};
    At1HalBindGroupLayout depth_sync_layout_[3]{};
    At1HalComputePipeline depth_sync_pipeline_[3]{};
public:
    NativeDepthSync()=default;
    NativeDepthSync(const NativeDepthSync &)=delete;
    NativeDepthSync &operator=(const NativeDepthSync &)=delete;
    ~NativeDepthSync() {reset();}
    void reset() {discard_depth_sync(false);discard_depth_sync(true);discard_depth_sync(true,true);device_=nullptr;}
    bool initialize(At1HalDevice device) {
        if(device_!=device) {reset();device_=device;}
        return device_!=nullptr;
    }
    bool build_depth_sync(bool direct,bool derive=false) {
        const unsigned mode=derive ? 2u : unsigned(direct);
        if (depth_sync_pipeline_[mode]) return true;
        std::string source=R"WGSL(
@group(0) @binding(0) var source:texture_depth_2d;
)WGSL";
        source+=derive ? R"WGSL(
@group(0) @binding(2) var output_depth:texture_storage_2d<r32uint,write>;
fn export_depth(at:vec2<i32>,value:f32)->u32 {
    return u32(clamp(round(value*16777216.0),0.0,16777215.0));
}
)WGSL" : direct ? R"WGSL(
@group(0) @binding(2) var output_depth:texture_storage_2d<r32uint,read_write>;
fn old_depth(at:vec2<i32>)->u32 { return textureLoad(output_depth,at).x; }
)WGSL" : R"WGSL(
@group(0) @binding(1) var before:texture_2d<u32>;
@group(0) @binding(2) var output_depth:texture_storage_2d<r32uint,write>;
fn old_depth(at:vec2<i32>)->u32 { return textureLoad(before,at,0).x; }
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
        At1HalBindGroupLayoutEntry e[3];for(unsigned i=0;i<3;++i){e[i]=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;e[i].binding=i;e[i].visibility=At1HalShaderStage_Compute;}
        e[0].texture.sampleType=At1HalTextureSampleType_Depth;e[0].texture.viewDimension=At1HalTextureViewDimension_2D;
        e[1].texture.sampleType=At1HalTextureSampleType_Uint;e[1].texture.viewDimension=At1HalTextureViewDimension_2D;
        e[2].storageTexture.access=direct && !derive?At1HalStorageTextureAccess_ReadWrite:At1HalStorageTextureAccess_WriteOnly;
        e[2].storageTexture.format=At1HalTextureFormat_R32Uint;e[2].storageTexture.viewDimension=At1HalTextureViewDimension_2D;
        if(direct || derive) e[1]=e[2];
        auto ld=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;ld.entryCount=direct || derive?2:3;ld.entries=e;
        auto &binding=depth_sync_layout_[mode];
        binding=at1HalDeviceCreateBindGroupLayout(device_,&ld);
        if(!binding) return false;
        auto pd=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;pd.bindGroupLayoutCount=1;pd.bindGroupLayouts=&binding;
        const auto layout=at1HalDeviceCreatePipelineLayout(device_,&pd);
        auto md=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        md.code = {source.data(),source.size()};const auto module=at1HalCompileShader(device_,&md);
        if(layout && module) {
            auto cd=AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;cd.layout=layout;cd.compute.module=module;cd.compute.entryPoint={"main",4};
            cd.label=derive?At1HalStringView{"native depth export",AT1_HAL_STRLEN}:direct?At1HalStringView{"native authored depth in-place",AT1_HAL_STRLEN}:
                            At1HalStringView{"native authored depth snapshot",AT1_HAL_STRLEN};
            depth_sync_pipeline_[mode]=at1HalDeviceCreateComputePipeline(device_,&cd);
        }
        if(module) at1HalShaderModuleRelease(module);
        if(layout) at1HalPipelineLayoutRelease(layout);
        return depth_sync_pipeline_[mode]!=nullptr;
    }
    void discard_depth_sync(bool direct,bool derive=false) {
        const unsigned mode=derive ? 2u : unsigned(direct);
        if(depth_sync_pipeline_[mode]) at1HalComputePipelineRelease(depth_sync_pipeline_[mode]);
        if(depth_sync_layout_[mode]) at1HalBindGroupLayoutRelease(depth_sync_layout_[mode]);
        depth_sync_pipeline_[mode]=nullptr;
        depth_sync_layout_[mode]=nullptr;
    }
    bool direct_depth_sync() const { return depth_sync_pipeline_[true]!=nullptr; }
    // Authored HSE/model depth is separate from the exact-Z owner. Each
    // invocation alone owns its exact destination cell; in-place loads never
    // observe a second invocation's store. Unchanged saturated cells keep
    // the full raw integer value, including bits outside the 24-bit grid.
    void sync_authored_depth(At1HalEncoder encoder,At1HalTextureView source,At1HalTextureView before,
                             At1HalTextureView target,std::uint32_t width,std::uint32_t height,bool derive=false,
                             CachedGroup *cache=nullptr) {
        const bool direct=!before;
        const unsigned mode=derive ? 2u : unsigned(direct);
        if(!depth_sync_pipeline_[mode]) throw std::runtime_error("Native depth export unavailable");
        const auto layout=depth_sync_layout_[mode];
        At1HalBindGroup group=nullptr;
        if(cache && cache->group && cache->layout==layout && cache->source==source &&
           cache->before==before && cache->target==target)group=cache->group;
        if(!group) {
            At1HalBindGroupEntry e[3];for(unsigned i=0;i<3;++i){e[i]=AT1_HAL_BIND_GROUP_ENTRY_INIT;e[i].binding=i;}
            e[0].textureView=source;e[1].textureView=before;e[2].textureView=target;
            if(direct || derive)e[1]=e[2];
            auto gd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;gd.layout=layout;gd.entryCount=direct || derive?2:3;gd.entries=e;
            group=at1HalDeviceCreateBindGroup(device_,&gd);
            if(!group)throw std::runtime_error("Native depth export bindings unavailable");
            if(cache) {
                cache->reset();cache->layout=layout;cache->source=source;
                cache->before=before;cache->target=target;cache->group=group;
            }
        }
        auto desc=AT1_HAL_COMPUTE_PASS_DESCRIPTOR_INIT;desc.label=derive?At1HalStringView{"native depth export",AT1_HAL_STRLEN}:direct?At1HalStringView{"native authored depth in-place",AT1_HAL_STRLEN}:
                                                                    At1HalStringView{"native authored depth snapshot",AT1_HAL_STRLEN};
        const auto pass=at1HalEncoderBeginComputePass(encoder,&desc);
        at1HalComputePassSetPipeline(pass,depth_sync_pipeline_[mode]);at1HalComputePassSetBindGroup(pass,0,group,0,nullptr);
        at1HalComputePassDispatchWorkgroups(pass,(width+7)/8,(height+7)/8,1);
        at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        if(!cache)at1HalBindGroupRelease(group);
    }
};
}
