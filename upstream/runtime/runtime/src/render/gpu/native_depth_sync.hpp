#pragma once
#include "vulkan_descriptors.hpp"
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
    At1VkDescriptorSetLayout depth_sync_layout_{};
    At1VkComputePipeline depth_sync_pipeline_[2]{};
    At1VkDescriptorSetLayout depth_import_layout_{};
    At1VkRenderPipeline depth_import_pipeline_{};
public:
    NativeDepthSync()=default;
    NativeDepthSync(const NativeDepthSync &)=delete;
    NativeDepthSync &operator=(const NativeDepthSync &)=delete;
    ~NativeDepthSync() {reset();}
    void reset() {
        for(auto &pipeline:depth_sync_pipeline_)if(pipeline)at1VkComputePipelineRelease(std::exchange(pipeline,nullptr));
        if(depth_sync_layout_)at1VkDescriptorSetLayoutRelease(std::exchange(depth_sync_layout_,nullptr));
        if(depth_import_pipeline_)at1VkRenderPipelineRelease(std::exchange(depth_import_pipeline_,nullptr));
        if(depth_import_layout_)at1VkDescriptorSetLayoutRelease(std::exchange(depth_import_layout_,nullptr));
        regions_.reset();device_=nullptr;
    }
    bool initialize(At1VkDevice device) {
        if(device_==device && depth_sync_pipeline_[0] && depth_sync_pipeline_[1])return true;
        reset();
        device_=device;
        if(device_ && build_depth_sync())return true;
        reset();
        return false;
    }
private:
    bool build_depth_sync() {
        // Both shaders use the same three descriptors. Switching between
        // preserving and deriving depth does not invalidate a cached group.
        depth_sync_layout_=descriptors::layout(device_,{
            {0,At1VkShaderStage_Compute,At1VkDescriptor_SampledImage},
            {1,At1VkShaderStage_Compute,At1VkDescriptor_DynamicUniformBuffer},
            {2,At1VkShaderStage_Compute,At1VkDescriptor_StorageImage},
        });
        if(!depth_sync_layout_)return false;
        const auto layout=descriptors::single_set(device_,depth_sync_layout_);
        if(!layout)return false;
        for(bool derive:{false,true}) {
            const auto program=derive ? At1VkShaderProgram_DepthExport : At1VkShaderProgram_DepthPreserve;
            descriptors::Shader module(at1VkLoadShaderProgram(device_,program),at1VkShaderModuleRelease);
            if(!module)return false;
            auto &pipeline=depth_sync_pipeline_[unsigned(derive)];
            pipeline=descriptors::compute(device_,layout.get(),module.get(),{"main",4},
                {derive ? "native depth export" : "native authored depth",AT1_VK_STRLEN});
            if(!pipeline)return false;
        }
        return true;
    }
    bool build_depth_import() {
        if(depth_import_pipeline_)return true;
        if(!depth_import_layout_)depth_import_layout_=descriptors::layout(device_,{
            {0,At1VkShaderStage_Fragment,At1VkDescriptor_SampledImage}});
        if(!depth_import_layout_)return false;
        const auto layout=descriptors::single_set(device_,depth_import_layout_);
        descriptors::Shader module(at1VkLoadShaderProgram(device_,At1VkShaderProgram_DepthImport),at1VkShaderModuleRelease);
        if(layout && module) {
            auto depth=AT1_VK_DEPTH_STENCIL_STATE_INIT;
            depth.format=At1VkTextureFormat_Depth32Float;
            depth.depthWriteEnabled=AT1_VK_TRUE;depth.depthCompare=At1VkCompareFunction_Always;
            auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
            fragment.module=module.get();fragment.entryPoint={"fs_depth_import",AT1_VK_STRLEN};
            auto desc=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
            desc.label={"native interlock depth publication",AT1_VK_STRLEN};
            desc.layout=layout.get();desc.vertex.module=module.get();desc.vertex.entryPoint={"vs_depth_import",AT1_VK_STRLEN};
            desc.primitive.topology=At1VkPrimitiveTopology_TriangleList;
            desc.primitive.cullMode=At1VkCullMode_None;desc.primitive.frontFace=At1VkFrontFace_CCW;
            desc.fragment=&fragment;desc.depthStencil=&depth;
            depth_import_pipeline_=at1VkDeviceTryCreateRenderPipeline(device_,&desc);
        }
        return depth_import_pipeline_!=nullptr;
    }
public:
    bool prepare_interlock() {return device_ && build_depth_import();}
    // Interlock owns canonical R32 throughout one contiguous material run.
    // Its read-only D32 attachment is a conservative early-Z lower bound.
    // Publish the final depth once when that run hands off to another owner.
    // The caller certifies an exact Z16 pair before starting the run, so an
    // unchanged raw sample also restores the original floating-point value.
    void sync_raster_depth_regions(At1VkEncoder encoder,At1VkTexture raw,At1VkTexture floating,
                                   std::span<const scene_snapshot_batch::Rect> regions,CachedGroup &cache) {
        scene_snapshot_batch::Rect box{};
        for(const auto region:regions)box=scene_snapshot_batch::unite(box,region);
        if(!box.area())return;
        if(!device_ || !build_depth_import())throw std::runtime_error("Native interlock depth publication unavailable");
        if(!cache.group || cache.layout!=depth_import_layout_ || cache.source!=raw) {
            auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entry.textureView=raw;
            auto desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
            desc.layout=depth_import_layout_;desc.entryCount=1;desc.entries=&entry;
            const auto group=at1VkDeviceCreateDescriptorSet(device_,&desc);
            if(!group)throw std::runtime_error("Native interlock depth publication bindings unavailable");
            cache.reset();cache.layout=depth_import_layout_;cache.source=raw;cache.group=group;
        }
        auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=floating;depth.depthLoadOp=At1VkLoadOp_Load;depth.depthStoreOp=At1VkStoreOp_Store;
        auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        desc.label={"native interlock depth publication",AT1_VK_STRLEN};desc.depthStencilAttachment=&depth;
        desc.renderArea[0]=box.x;desc.renderArea[1]=box.y;desc.renderArea[2]=box.w;desc.renderArea[3]=box.h;
        const auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);
        if(!pass)throw std::runtime_error("Cannot begin native interlock depth publication");
        At1VkRenderDrawState state{};
        state.pipeline=depth_import_pipeline_;state.setPipeline=true;
        state.setMask=1;state.sets[0].set=cache.group;
        state.setScissor=true;
        // The attachment scope covers the run, but only admitted write
        // regions fetch R32 and export D32. Gaps retain their original bits.
        for(const auto region:regions) {
            if(!region.area())continue;
            state.scissor[0]=region.x;state.scissor[1]=region.y;
            state.scissor[2]=region.w;state.scissor[3]=region.h;
            at1VkRenderPassDrawWithState(pass,&state,3,1,0,0);
            state.setPipeline=false;state.setMask=0;
        }
        at1VkRenderPassEnd(pass);
    }
    void sync_raster_depth(At1VkEncoder encoder,At1VkTexture raw,At1VkTexture floating,
                           scene_snapshot_batch::Rect box,CachedGroup &cache) {
        sync_raster_depth_regions(encoder,raw,floating,{&box,1},cache);
    }
    // Authored HSE/model depth is separate from the exact-Z owner. Each
    // invocation alone owns its exact destination cell; in-place loads never
    // observe a second invocation's store. Unchanged saturated cells keep
    // the full raw integer value, including bits outside the 24-bit grid.
    void sync_authored_depth(At1VkEncoder encoder,At1VkTexture source,At1VkTexture target,
                             scene_snapshot_batch::Rect box,bool derive,CachedGroup &cache,bool preserve_float=false) {
        const unsigned mode=unsigned(derive);
        if(!depth_sync_pipeline_[mode]) throw std::runtime_error("Native depth export unavailable");
        const auto layout=depth_sync_layout_;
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
