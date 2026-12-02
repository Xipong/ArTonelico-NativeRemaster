#pragma once
#include <at1/hal.h>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include "scene_snapshot_batch.hpp"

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
    At1HalBindGroupLayout snapshot_layout_{};
    At1HalRenderPipeline snapshot_pipeline_{};
    static constexpr char depth_quantization[] = R"WGSL(
fn quantize_depth(value:f32)->u32 {
    return u32(clamp(round(value*16777216.0),0.0,16777215.0));
}
)WGSL";
public:
    NativeDepthSync()=default;
    NativeDepthSync(const NativeDepthSync &)=delete;
    NativeDepthSync &operator=(const NativeDepthSync &)=delete;
    ~NativeDepthSync() {reset();}
    void reset() {
        discard_depth_sync(false);discard_depth_sync(true);discard_depth_sync(true,true);
        if(snapshot_pipeline_) at1HalRenderPipelineRelease(std::exchange(snapshot_pipeline_,nullptr));
        if(snapshot_layout_) at1HalBindGroupLayoutRelease(std::exchange(snapshot_layout_,nullptr));
        device_=nullptr;
    }
    bool initialize(At1HalDevice device) {
        if(device_!=device) {reset();device_=device;}
        return device_!=nullptr;
    }
    bool build_depth_sync(bool direct,bool derive=false) {
        const unsigned mode=derive ? 2u : unsigned(direct);
        if (depth_sync_pipeline_[mode]) return true;
        std::string source=depth_quantization;
        source+=R"WGSL(
@group(0) @binding(0) var source:texture_depth_2d;
)WGSL";
        source+=derive ? R"WGSL(
@group(0) @binding(2) var output_depth:texture_storage_2d<r32uint,write>;
fn export_depth(at:vec2<i32>,value:f32)->u32 {
    return quantize_depth(value);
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
    return select(quantize_depth(value),old,value==unchanged);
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

    bool build_depth_snapshot() {
        if (snapshot_pipeline_) return true;

        auto entry=AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entry.binding=0;
        entry.visibility=At1HalShaderStage_Fragment;
        entry.texture.sampleType=At1HalTextureSampleType_Depth;
        entry.texture.viewDimension=At1HalTextureViewDimension_2D;
        auto bindings=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        bindings.entryCount=1;
        bindings.entries=&entry;
        if (!snapshot_layout_) snapshot_layout_=at1HalDeviceCreateBindGroupLayout(device_,&bindings);
        if (!snapshot_layout_) return false;
        auto layout_desc=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        layout_desc.bindGroupLayoutCount=1;
        layout_desc.bindGroupLayouts=&snapshot_layout_;
        const auto layout=at1HalDeviceCreatePipelineLayout(device_,&layout_desc);

        std::string source=depth_quantization;
        source+=R"WGSL(
@group(0) @binding(0) var source:texture_depth_2d;
@vertex fn vs_main(@builtin(vertex_index) vertex:u32)->@builtin(position) vec4f {
    let xy=vec2f(f32((vertex<<1u)&2u),f32(vertex&2u));
    return vec4f(xy*2.0-1.0,0.0,1.0);
}
@fragment fn fs_main(@builtin(position) pixel:vec4f)->@location(0) u32 {
    return quantize_depth(textureLoad(source,vec2i(pixel.xy),0));
}
)WGSL";
        auto shader=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        shader.code={source.data(),source.size()};
        const auto module=at1HalCompileShader(device_,&shader);
        if (layout && module) {
            auto color=AT1_HAL_COLOR_TARGET_STATE_INIT;
            color.format=At1HalTextureFormat_R32Uint;
            color.writeMask=At1HalColorWriteMask_Red;
            auto fragment=AT1_HAL_FRAGMENT_STATE_INIT;
            fragment.module=module;
            fragment.entryPoint={"fs_main",7};
            fragment.targetCount=1;
            fragment.targets=&color;
            auto desc=AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
            desc.label={"native depth snapshot",AT1_HAL_STRLEN};
            desc.layout=layout;
            desc.vertex.module=module;
            desc.vertex.entryPoint={"vs_main",7};
            desc.primitive.topology=At1HalPrimitiveTopology_TriangleList;
            desc.fragment=&fragment;
            snapshot_pipeline_=at1HalDeviceCreateRenderPipeline(device_,&desc);
        }
        if (module) at1HalShaderModuleRelease(module);
        if (layout) at1HalPipelineLayoutRelease(layout);
        return snapshot_pipeline_!=nullptr;
    }

    // One snapshot group owns the regions it can sample. Its ordered D32
    // producer has finished recording, and the previous group's readers
    // are already encoded. The uint attachment is separate from D32.
    void derive_snapshot(At1HalEncoder encoder,At1HalTextureView source,At1HalTextureView target,
                         std::span<const scene_snapshot_batch::Rect> regions,
                         CachedGroup &cache,bool initialize) {
        if (!snapshot_pipeline_) throw std::runtime_error("Native depth snapshot unavailable");
        if (!cache.group || cache.layout!=snapshot_layout_ || cache.source!=source) {
            cache.reset();
            auto entry=AT1_HAL_BIND_GROUP_ENTRY_INIT;
            entry.binding=0;
            entry.textureView=source;
            auto bindings=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
            bindings.layout=snapshot_layout_;
            bindings.entryCount=1;
            bindings.entries=&entry;
            cache.group=at1HalDeviceCreateBindGroup(device_,&bindings);
            if (!cache.group) throw std::runtime_error("Native depth snapshot bindings unavailable");
            cache.layout=snapshot_layout_;
            cache.source=source;
        }
        auto color=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view=target;
        color.loadOp=initialize ? At1HalLoadOp_Clear : At1HalLoadOp_Load;
        color.storeOp=At1HalStoreOp_Store;
        auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        desc.label={"native depth snapshot",AT1_HAL_STRLEN};
        desc.colorAttachmentCount=1;
        desc.colorAttachments=&color;
        const auto pass=at1HalEncoderBeginRenderPass(encoder,&desc);
        if (!pass) throw std::runtime_error("Cannot record native depth snapshot");
        at1HalRenderPassSetPipeline(pass,snapshot_pipeline_);
        at1HalRenderPassSetBindGroup(pass,0,cache.group,0,nullptr);
        for (const auto &rect:regions) {
            at1HalRenderPassSetScissorRect(pass,rect.x,rect.y,rect.w,rect.h);
            at1HalRenderPassDraw(pass,3,1,0,0);
        }
        at1HalRenderPassEnd(pass);
        at1HalRenderPassRelease(pass);
    }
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
