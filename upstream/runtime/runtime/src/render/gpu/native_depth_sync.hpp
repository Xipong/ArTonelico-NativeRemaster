#pragma once
#include "native_parameter_arena.hpp"
#include "scene_snapshot_batch.hpp"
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
        At1VkDescriptorSetLayout layout{};
        At1VkTexture source{},target{};
        At1VkBuffer regions{};
        At1VkDescriptorSet group{};
        CachedGroup()=default;
        CachedGroup(const CachedGroup &)=delete;
        CachedGroup &operator=(const CachedGroup &)=delete;
        ~CachedGroup(){reset();}
        void reset() {
            if(group)at1VkDescriptorSetRelease(std::exchange(group,nullptr));
            layout=nullptr;source=target=nullptr;regions=nullptr;
        }
    };
private:
    NativeParameterArena<8,At1VkBufferUsage_Uniform> regions_{"depth export regions"};
    At1VkDevice device_{};
    At1VkDescriptorSetLayout depth_sync_layout_[2]{};
    At1VkComputePipeline depth_sync_pipeline_[2]{};
public:
    NativeDepthSync()=default;
    NativeDepthSync(const NativeDepthSync &)=delete;
    NativeDepthSync &operator=(const NativeDepthSync &)=delete;
    ~NativeDepthSync() {reset();}
    void reset() {
        for(auto &pipeline:depth_sync_pipeline_)if(pipeline)at1VkComputePipelineRelease(std::exchange(pipeline,nullptr));
        for(auto &layout:depth_sync_layout_)if(layout)at1VkDescriptorSetLayoutRelease(std::exchange(layout,nullptr));
        regions_.reset();device_=nullptr;
    }
    bool initialize(At1VkDevice device) {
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
struct Export { region:vec4u, preserve_float:u32, }
@group(0) @binding(1) var<uniform> params:Export;
)WGSL";
        source+=derive ? R"WGSL(
@group(0) @binding(2) var output_depth:texture_storage_2d<r32uint,write>;
fn export_depth(at:vec2<i32>,value:f32)->u32 {
    if (params.preserve_float!=0u) { return bitcast<u32>(value); }
    return u32(clamp(round(value*16777216.0),0.0,16777215.0));
}
)WGSL" : R"WGSL(
@group(0) @binding(2) var output_depth:texture_storage_2d<r32uint,read_write>;
fn export_depth(at:vec2<i32>,value:f32)->u32 {
    // Only the D32 ceiling represents more than one exact integer.
    if (value==16777215.0/16777216.0) {
        return max(0xffffffu,textureLoad(output_depth,at).x);
    }
    return u32(clamp(round(value*16777216.0),0.0,16777215.0));
}
)WGSL";
        source+=R"WGSL(
@compute @workgroup_size(8,8)
fn main(@builtin(global_invocation_id) id:vec3<u32>) {
    if(any(id.xy>=params.region.zw)) {return;}
    let at=vec2<i32>(params.region.xy+id.xy);
    textureStore(output_depth,at,vec4<u32>(export_depth(at,textureLoad(source,at,0)),0u,0u,0u));
}
)WGSL";
        At1VkDescriptorSetLayoutEntry e[3]={AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,
                                           AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
        e[0].visibility=e[1].visibility=e[2].visibility=At1VkShaderStage_Compute;
        e[0].type=At1VkDescriptor_SampledImage;
        e[1].binding=1;e[1].type=At1VkDescriptor_DynamicUniformBuffer;
        e[2].binding=2;e[2].type=At1VkDescriptor_StorageImage;
        auto ld=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;ld.entryCount=std::size(e);ld.entries=e;
        auto &binding=depth_sync_layout_[mode];
        binding=at1VkDeviceCreateDescriptorSetLayout(device_,&ld);
        if(!binding) return false;
        auto pd=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;pd.descriptorSetLayoutCount=1;pd.descriptorSetLayouts=&binding;
        const auto layout=at1VkDeviceCreatePipelineLayout(device_,&pd);
        auto md=AT1_VK_SHADER_MODULE_DESCRIPTOR_INIT;
        md.code = {source.data(),source.size()};const auto module=at1VkCompileShader(device_,&md);
        if(layout && module) {
            auto cd=AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;cd.layout=layout;cd.compute.module=module;cd.compute.entryPoint={"main",4};
            cd.label=derive?At1VkStringView{"native depth export",AT1_VK_STRLEN}:
                            At1VkStringView{"native authored depth",AT1_VK_STRLEN};
            depth_sync_pipeline_[mode]=at1VkDeviceCreateComputePipeline(device_,&cd);
        }
        if(module) at1VkShaderModuleRelease(module);
        if(layout) at1VkPipelineLayoutRelease(layout);
        return depth_sync_pipeline_[mode]!=nullptr;
    }
public:
    // Authored HSE/model depth is separate from the exact-Z owner. Each
    // invocation alone owns its exact destination cell; in-place loads never
    // observe a second invocation's store. Unchanged saturated cells keep
    // the full raw integer value, including bits outside the 24-bit grid.
    void sync_authored_depth(At1VkEncoder encoder,At1VkTexture source,At1VkTexture target,
                             scene_snapshot_batch::Rect box,bool derive,CachedGroup &cache,bool preserve_float=false) {
        const unsigned mode=unsigned(derive);
        if(!depth_sync_pipeline_[mode]) throw std::runtime_error("Native depth export unavailable");
        const auto layout=depth_sync_layout_[mode];
        const auto region=regions_.upload(device_,{box.x,box.y,box.w,box.h,unsigned(preserve_float)});
        regions_.flush();
        if(!cache.group || cache.layout!=layout || cache.source!=source || cache.target!=target || cache.regions!=region.buffer) {
            At1VkDescriptorSetEntry e[3]={AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,
                                         AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
            e[0].textureView=source;
            e[1].binding=1;e[1].buffer=region.buffer;e[1].size=region.size;
            e[2].binding=2;e[2].textureView=target;
            auto gd=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;gd.layout=layout;gd.entryCount=std::size(e);gd.entries=e;
            const auto group=at1VkDeviceCreateDescriptorSet(device_,&gd);
            if(!group)throw std::runtime_error("Native depth export bindings unavailable");
            cache.reset();cache.layout=layout;cache.source=source;
            cache.target=target;cache.regions=region.buffer;cache.group=group;
        }
        At1VkComputeDispatch dispatch{};
        const auto offset=static_cast<std::uint32_t>(region.offset);
        dispatch.pipeline=depth_sync_pipeline_[mode];dispatch.sets[0]={cache.group,1,&offset};
        dispatch.workgroups[0]=(box.w+7)/8;
        dispatch.workgroups[1]=(box.h+7)/8;
        dispatch.workgroups[2]=1;
        const At1VkComputeUse uses[]{
            {.image=source}, {.image=target,.writable=true}, {.buffer=region.buffer}};
        at1VkEncoderDispatch(encoder,&dispatch,1,uses,std::size(uses));

    }
};
}
