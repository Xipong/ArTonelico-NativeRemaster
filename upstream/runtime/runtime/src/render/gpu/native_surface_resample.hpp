#pragma once

#include "ps2/at1_draw_trace.hpp"
#include "native_parameter_arena.hpp"
#include "at1_backdrop_layout.hpp"
#include "at1_hd_textures.hpp"
#include <at1/vulkan.h>
#include <array>
#include <bit>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace ps2::renderer::gpu::hw {
// Reproject owned attachments when the host changes drawable density/chart.
// Color, raw depth and raster depth keep independent native representations.
// No address layout, emulated memory or transfer format participates.
class SurfaceResampler {
    At1VkDevice device_{};
    At1VkShaderModule rgb_module_{};
    At1VkRenderPipeline pipeline_{}, color_resize_{}, depth_resize_{};
    At1VkDescriptorSetLayout layout_{}, color_layout_{}, depth_layout_{};
    At1VkRenderPipeline rgb_pipeline_{};
    At1VkDescriptorSetLayout rgb_layout_{};
    At1VkRenderPipeline capture_pipeline_{};
    At1VkDescriptorSetLayout capture_layout_{};
    At1VkRenderPipeline restore_pipeline_{},restore_depth_{};
    At1VkDescriptorSetLayout restore_layout_{},restore_depth_layout_{};
    std::uint64_t restore_buffer_limit_{};
    NativeParameterArena<12,At1VkBufferUsage_Uniform> parameters_{"native surface resize"};
    // The most recently used RGB binding owns its immutable source and full
    // projection header. Each encoded command retains its own descriptor.
    std::shared_ptr<const void> rgb_source_;
    std::array<std::uint32_t,8> rgb_header_{};
    At1VkDescriptorSet rgb_group_{};
    static constexpr char shader_[]=R"WGSL(
struct Charts { source:vec4f, destination:vec4f, depth:vec4f, }
@group(0) @binding(0) var source_color:texture_2d<f32>;
@group(0) @binding(1) var source_integer:texture_2d<u32>;
@group(0) @binding(2) var source_depth:texture_depth_2d;
@group(0) @binding(3) var<uniform> chart:Charts;
@vertex fn vertex(@builtin(vertex_index) i:u32)->@builtin(position) vec4f {
    let positions=array<vec2f,3>(vec2f(-1.0,-1.0),vec2f(3.0,-1.0),vec2f(-1.0,3.0));
    return vec4f(positions[i],0.0,1.0);
}
struct Planes { @location(0) color:vec4f, @location(1) integer:u32, @builtin(frag_depth) depth:f32, }
fn source_pixel(position:vec2f, plane:vec4f)->vec2i {
    let destination=position/chart.destination.xy;
    let canonical=(destination.x-0.5*(1.0-chart.destination.z))/chart.destination.z;
    let source=vec2f(plane.z*canonical+0.5*(1.0-plane.z),destination.y);
    return clamp(vec2i(floor(source*plane.xy)),vec2i(0),vec2i(plane.xy)-vec2i(1));
}
@fragment fn color_only(@builtin(position) position:vec4f)->@location(0) vec4f {
    return textureLoad(source_color,source_pixel(position.xy,chart.source),0);
}
struct DepthPlanes { @location(0) integer:u32, @builtin(frag_depth) depth:f32, }
@fragment fn depth_only(@builtin(position) position:vec4f)->DepthPlanes {
    let pixel=source_pixel(position.xy,chart.depth);
    return DepthPlanes(textureLoad(source_integer,pixel,0).x,textureLoad(source_depth,pixel,0));
}
@fragment fn fragment(@builtin(position) position:vec4f)->Planes {
    let color_pixel=source_pixel(position.xy,chart.source);
    let depth_pixel=source_pixel(position.xy,chart.depth);
    return Planes(textureLoad(source_color,color_pixel,0),textureLoad(source_integer,depth_pixel,0).x,
                  textureLoad(source_depth,depth_pixel,0));
}
)WGSL";
    static constexpr char restore_shader_[]=R"WGSL(
struct Snapshot { width:u32, top:u32, rows:u32, count:u32, samples:array<u32>, }
@group(0) @binding(0) var<storage,read> source:Snapshot;
@vertex fn vertex(@builtin(vertex_index) i:u32)->@builtin(position) vec4f {
    let positions=array<vec2f,3>(vec2f(-1.0,-1.0),vec2f(3.0,-1.0),vec2f(-1.0,3.0));
    return vec4f(positions[i],0.0,1.0);
}
struct Planes { @location(0) color:vec4f, @location(1) integer:u32, @builtin(frag_depth) depth:f32, }
@fragment fn fragment(@builtin(position) position:vec4f)->Planes {
    let pixel=vec2u(position.xy);
    let index=(pixel.y-source.top)*source.width+pixel.x;
    let color=source.samples[index];
    let rgba=vec4u(color,color>>8u,color>>16u,color>>24u)&vec4u(255u);
    return Planes(vec4f(rgba)/255.0,source.samples[source.count+index],
                  bitcast<f32>(source.samples[source.count*2u+index]));
}
struct DepthPlanes { @location(0) integer:u32, @builtin(frag_depth) depth:f32, }
@fragment fn depth_only(@builtin(position) position:vec4f)->DepthPlanes {
    let pixel=vec2u(position.xy);
    let index=(pixel.y-source.top)*source.width+pixel.x;
    return DepthPlanes(source.samples[index],bitcast<f32>(source.samples[source.count+index]));
}
)WGSL";
    static constexpr char rgb_shader_[]=R"WGSL(
struct Image { size:vec4u, chart:vec4u, samples:array<u32>, }
@group(0) @binding(0) var<storage,read> source:Image;
@group(0) @binding(1) var captured_color:texture_2d<f32>;
@group(0) @binding(2) var<uniform> capture_chart:vec4f;
@vertex fn vertex(@builtin(vertex_index) i:u32)->@builtin(position) vec4f {
    let positions=array<vec2f,3>(vec2f(-1.0,-1.0),vec2f(3.0,-1.0),vec2f(-1.0,3.0));
    return vec4f(positions[i],0.0,1.0);
}
@fragment fn fragment(@builtin(position) position:vec4f)->@location(0) vec4f {
    let normalized=position.xy/vec2f(source.size.zw);
    let scale=bitcast<f32>(source.chart.x);
    let canonical=vec2f((normalized.x-0.5*(1.0-scale))/scale,normalized.y);
    let outside_x=canonical.x<0.0 || canonical.x>=1.0;
    let fade=source.chart.y;
    if(canonical.y<0.0 || canonical.y>=1.0 || (outside_x && fade==0u)) { discard; }
    let source_x=floor(canonical.x*f32(source.size.x));
    let column=u32(clamp(source_x,0.0,f32(source.size.x-1u)));
    let row=min(u32(canonical.y*f32(source.size.y)),source.size.y-1u);
    let value=source.samples[row*source.size.x+column];
    var rgb=vec3u(value,value>>8u,value>>16u)&vec3u(255u);
    if(outside_x) {
        let color=source.chart.z;
        let surround=vec3u(color,color>>8u,color>>16u)&vec3u(255u);
        let distance=max(-source_x-1.0,source_x-f32(source.size.x));
        let weight=u32(min(distance,f32(fade)));
        rgb=(rgb*(fade-weight)+surround*weight)/fade;
    }
    return vec4f(vec3f(rgb)/255.0,0.0);
}
@fragment fn captured(@builtin(position) position:vec4f)->@location(0) vec4f {
    let dest=position.xy/capture_chart.xy;
    let x=(dest.x-0.5)*(capture_chart.z/capture_chart.w)+0.5;
    let size=vec2i(textureDimensions(captured_color));
    let pixel=clamp(vec2i(floor(vec2f(x,dest.y)*vec2f(size))),vec2i(0),size-vec2i(1));
    return textureLoad(captured_color,pixel,0);
}
)WGSL";
    static void record_rgb(At1VkEncoder encoder,At1VkTexture destination,
                           At1VkRenderPipeline pipeline,At1VkDescriptorSet group,
                           std::optional<std::array<std::uint8_t,4>> clear) {
        auto color=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view=destination;color.storeOp=At1VkStoreOp_Store;
        color.loadOp=clear ? At1VkLoadOp_Clear : At1VkLoadOp_Load;
        if (clear) {
            const auto &c=*clear;
            color.clearValue={c[0]/255.,c[1]/255.,c[2]/255.,c[3]/255.};
        }
        auto descriptor=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        descriptor.label={"native RGB surface update",25};
        descriptor.colorAttachmentCount=1;descriptor.colorAttachments=&color;
        const auto pass=at1VkEncoderBeginRenderPass(encoder,&descriptor);
        if(!pass) {
            at1VkDescriptorSetRelease(group);
            throw std::runtime_error("Cannot begin native RGB surface update");
        }
        at1VkRenderPassSetPipeline(pass,pipeline);
        at1VkRenderPassSetDescriptorSet(pass,0,group,0,nullptr);
        draw_trace::direct_draw();
        at1VkRenderPassDraw(pass,3,1,0,0);
        at1VkRenderPassEnd(pass);at1VkDescriptorSetRelease(group);
    }
    At1VkRenderPipeline create_pipeline(At1VkRenderPipelineDescriptor &descriptor,
            std::span<const At1VkDescriptorSetLayoutEntry> entries,At1VkDescriptorSetLayout &bindings) {
        auto set=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
        set.entryCount=entries.size();set.entries=entries.data();
        bindings=at1VkDeviceCreateDescriptorSetLayout(device_,&set);
        if(!bindings)throw std::runtime_error("Cannot create native surface descriptors");
        auto layout=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        layout.descriptorSetLayoutCount=1;layout.descriptorSetLayouts=&bindings;
        descriptor.layout=at1VkDeviceCreatePipelineLayout(device_,&layout);
        if(!descriptor.layout)throw std::runtime_error("Cannot create native surface pipeline layout");
        const auto result=at1VkDeviceCreateRenderPipeline(device_,&descriptor);
        at1VkPipelineLayoutRelease(descriptor.layout);
        if(!result)throw std::runtime_error("Cannot create native surface program");
        return result;
    }
    static void upload_plane(At1VkDevice device, At1VkEncoder encoder, At1VkTexture target,
                             At1VkTextureAspect aspect, At1VkExtent3D extent,
                             std::span<const std::uint32_t> samples,std::uint32_t top=0) {
        auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        desc.label={"native plane restore",20};
        desc.size=samples.size_bytes();
        desc.usage=At1VkBufferUsage_CopySrc;
        desc.memory=At1VkMemory_Upload;
        using Buffer=std::unique_ptr<std::remove_pointer_t<At1VkBuffer>,decltype(&at1VkBufferRelease)>;
        Buffer buffer(at1VkDeviceCreateBuffer(device,&desc),at1VkBufferRelease);
        auto *mapped=buffer ? at1VkBufferHostPointer(buffer.get()) : nullptr;
        if (!mapped) throw std::runtime_error("Cannot map native restore plane");
        if constexpr(std::endian::native==std::endian::little)
            std::memcpy(mapped,samples.data(),samples.size_bytes());
        else {
            auto *bytes=static_cast<std::uint8_t *>(mapped);
            for(auto word:samples)for(unsigned shift=0;shift<32;shift+=8)*bytes++=std::uint8_t(word>>shift);
        }
        auto from=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
        from.buffer=buffer.get();
        auto to=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
        to.texture=target;to.aspect=aspect;to.origin.y=top;
        if (!at1VkBufferFlush(buffer.get(),0,desc.size) ||
            !at1VkEncoderCopyBufferToTexture(encoder,&from,&to,&extent))
            throw std::runtime_error("Cannot record native plane restore");
    }
    static bool uniform_plane(std::span<const std::uint32_t> samples) {
        return std::memcmp(samples.data(),samples.data()+1,samples.size_bytes()-sizeof(std::uint32_t))==0;
    }
    static void clear_saved_planes(At1VkEncoder encoder,At1VkTexture color,At1VkTexture integer,
                                   At1VkTexture depth,std::uint32_t rgba,std::uint32_t raw,float floating) {
        std::array<At1VkRenderPassColorAttachment,2> colors{};
        unsigned n=0;
        if (color) {
            auto &attachment=colors[n++];
            attachment=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            attachment.view=color;
            attachment.loadOp=At1VkLoadOp_Clear;attachment.storeOp=At1VkStoreOp_Store;
            attachment.clearValue={double(rgba&255u)/255,double((rgba>>8)&255u)/255,
                                   double((rgba>>16)&255u)/255,double(rgba>>24)/255};
        }
        auto &exact=colors[n++];
        exact=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        exact.view=integer;exact.loadOp=At1VkLoadOp_Clear;exact.storeOp=At1VkStoreOp_Store;
        exact.clearValue.r=raw;
        auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        z.view=depth;z.depthLoadOp=At1VkLoadOp_Clear;z.depthStoreOp=At1VkStoreOp_Store;
        z.depthClearValue=floating;
        auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        desc.colorAttachments=colors.data();desc.colorAttachmentCount=n;desc.depthStencilAttachment=&z;
        const auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);
        if (!pass) throw std::runtime_error("Cannot clear constant saved surface planes");
        at1VkRenderPassEnd(pass);
    }
    void require_ready(At1VkDevice device) const {
        if(device_!=device || !pipeline_ || !rgb_pipeline_ || !capture_pipeline_ || !restore_pipeline_)
            throw std::logic_error("native surface programs must be prepared before recording");
    }
    void initialize_rgb(At1VkDevice device,At1VkRenderPipeline &pipeline,At1VkDescriptorSetLayout &layout,
                        At1VkStringView entry_point) {
        if(device_!=device) {reset();device_=device;}
        if(pipeline && layout)return;
        auto module_desc=AT1_VK_SHADER_MODULE_DESCRIPTOR_INIT;
        module_desc.code={rgb_shader_,sizeof(rgb_shader_)-1};
        if(!rgb_module_)rgb_module_=at1VkCompileShader(device,&module_desc);
        const auto module=rgb_module_;
        if(!module)throw std::runtime_error("Cannot compile native RGB surface upload");
        auto descriptor=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
        descriptor.vertex.module=module;descriptor.vertex.entryPoint={"vertex",6};
        auto target=AT1_VK_COLOR_TARGET_STATE_INIT;
        target.format=At1VkTextureFormat_RGBA8Unorm;
        target.writeMask=At1VkColorWriteMask_Red|At1VkColorWriteMask_Green|At1VkColorWriteMask_Blue;
        auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
        fragment.module=module;fragment.entryPoint=entry_point;
        fragment.targetCount=1;fragment.targets=&target;descriptor.fragment=&fragment;
        std::array<At1VkDescriptorSetLayoutEntry,2> entries{
            AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
        for(auto &entry:entries)entry.visibility=At1VkShaderStage_Fragment;
        const bool capture=&pipeline==&capture_pipeline_;
        if(capture) {
            entries[0].binding=1;entries[0].type=At1VkDescriptor_SampledImage;
            entries[1].binding=2;entries[1].type=At1VkDescriptor_UniformBuffer;
        } else entries[0].type=At1VkDescriptor_StorageBuffer;
        pipeline=create_pipeline(descriptor,std::span(entries).first(capture?2:1),layout);

    }
    void initialize(At1VkDevice device) {
        if(device_!=device) {reset();device_=device;}
        if(pipeline_)return;
        auto module_desc=AT1_VK_SHADER_MODULE_DESCRIPTOR_INIT;
        module_desc.code={shader_,sizeof(shader_)-1};
        const auto module=at1VkCompileShader(device,&module_desc);
        if(!module)throw std::runtime_error("Cannot compile native surface resize");
        auto descriptor=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
        descriptor.vertex.module=module;descriptor.vertex.entryPoint={"vertex",6};
        std::array<At1VkColorTargetState,2> targets{AT1_VK_COLOR_TARGET_STATE_INIT,AT1_VK_COLOR_TARGET_STATE_INIT};
        targets[0].format=At1VkTextureFormat_RGBA8Unorm;targets[1].format=At1VkTextureFormat_R32Uint;
        auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
        fragment.module=module;fragment.entryPoint={"fragment",8};
        fragment.targetCount=targets.size();fragment.targets=targets.data();descriptor.fragment=&fragment;
        auto depth=AT1_VK_DEPTH_STENCIL_STATE_INIT;
        depth.format=At1VkTextureFormat_Depth32Float;depth.depthWriteEnabled=AT1_VK_TRUE;
        depth.depthCompare=At1VkCompareFunction_Always;descriptor.depthStencil=&depth;
        std::array<At1VkDescriptorSetLayoutEntry,4> entries;
        for(unsigned i=0;i<entries.size();++i) {
            entries[i]=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
            entries[i].binding=i;entries[i].visibility=At1VkShaderStage_Fragment;
        }
        entries[0].type=At1VkDescriptor_SampledImage;
        entries[1].type=At1VkDescriptor_SampledImage;
        entries[2].type=At1VkDescriptor_SampledImage;
        entries[3].type=At1VkDescriptor_UniformBuffer;
        pipeline_=create_pipeline(descriptor,entries,layout_);
        descriptor.depthStencil=nullptr;
        fragment.entryPoint={"color_only",10};
        fragment.targetCount=1;
        const std::array color_entries{entries[0],entries[3]};
        color_resize_=create_pipeline(descriptor,color_entries,color_layout_);
        descriptor.depthStencil=&depth;
        fragment.entryPoint={"depth_only",10};
        fragment.targets=&targets[1];
        depth_resize_=create_pipeline(descriptor,std::span(entries).subspan(1),depth_layout_);
        at1VkShaderModuleRelease(module);

    }
    void initialize_restore(At1VkDevice device) {
        if(device_!=device) {reset();device_=device;}
        if(restore_pipeline_ && restore_layout_)return;
        auto limits=AT1_VK_LIMITS_INIT;
        if(at1VkDeviceGetLimits(device,&limits)!=At1VkStatus_Success)
            throw std::runtime_error("Cannot query native surface restore limits");
        restore_buffer_limit_=std::min(limits.maxBufferSize,limits.maxStorageBufferBindingSize);
        auto module_desc=AT1_VK_SHADER_MODULE_DESCRIPTOR_INIT;
        module_desc.code={restore_shader_,sizeof(restore_shader_)-1};
        const auto module=at1VkCompileShader(device,&module_desc);
        if(!module)throw std::runtime_error("Cannot compile native surface restore");
        auto descriptor=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
        descriptor.vertex.module=module;descriptor.vertex.entryPoint={"vertex",6};
        std::array<At1VkColorTargetState,2> targets{AT1_VK_COLOR_TARGET_STATE_INIT,AT1_VK_COLOR_TARGET_STATE_INIT};
        targets[0].format=At1VkTextureFormat_RGBA8Unorm;targets[1].format=At1VkTextureFormat_R32Uint;
        auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
        fragment.module=module;fragment.entryPoint={"fragment",8};
        fragment.targetCount=targets.size();fragment.targets=targets.data();descriptor.fragment=&fragment;
        auto depth=AT1_VK_DEPTH_STENCIL_STATE_INIT;
        depth.format=At1VkTextureFormat_Depth32Float;depth.depthWriteEnabled=AT1_VK_TRUE;
        depth.depthCompare=At1VkCompareFunction_Always;descriptor.depthStencil=&depth;
        auto entry=AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
        entry.visibility=At1VkShaderStage_Fragment;entry.type=At1VkDescriptor_StorageBuffer;
        restore_pipeline_=create_pipeline(descriptor,std::span(&entry,1),restore_layout_);
        fragment.targetCount=1;fragment.targets=&targets[1];
        fragment.entryPoint={"depth_only",10};
        restore_depth_=create_pipeline(descriptor,std::span(&entry,1),restore_depth_layout_);
        at1VkShaderModuleRelease(module);

    }
public:
    struct Attachments {At1VkTexture color{},integer{},depth{};};
    struct Chart {std::uint32_t width{},height{};float x_scale{1};};
    ~SurfaceResampler(){reset();}
    void prepare(At1VkDevice device) {
        if(device_==device && pipeline_ && rgb_pipeline_ && capture_pipeline_ && restore_pipeline_)return;
        reset();device_=device;
        try {
            initialize(device);
            initialize_rgb(device,rgb_pipeline_,rgb_layout_,{"fragment",8});
            initialize_rgb(device,capture_pipeline_,capture_layout_,{"captured",8});
            initialize_restore(device);
        } catch(...) {reset();throw;}
    }
    void reset() {
        parameters_.reset();
        if(rgb_group_)at1VkDescriptorSetRelease(std::exchange(rgb_group_,nullptr));
        rgb_source_.reset();
        if(rgb_module_)at1VkShaderModuleRelease(std::exchange(rgb_module_,nullptr));
        if(depth_layout_)at1VkDescriptorSetLayoutRelease(std::exchange(depth_layout_,nullptr));
        if(depth_resize_)at1VkRenderPipelineRelease(std::exchange(depth_resize_,nullptr));
        if(color_layout_)at1VkDescriptorSetLayoutRelease(std::exchange(color_layout_,nullptr));
        if(color_resize_)at1VkRenderPipelineRelease(std::exchange(color_resize_,nullptr));
        if(layout_)at1VkDescriptorSetLayoutRelease(layout_);
        if(pipeline_)at1VkRenderPipelineRelease(pipeline_);
        if(restore_depth_layout_)at1VkDescriptorSetLayoutRelease(std::exchange(restore_depth_layout_,nullptr));
        if(restore_depth_)at1VkRenderPipelineRelease(std::exchange(restore_depth_,nullptr));
        if(restore_layout_)at1VkDescriptorSetLayoutRelease(restore_layout_);
        if(restore_pipeline_)at1VkRenderPipelineRelease(restore_pipeline_);
        if(rgb_layout_)at1VkDescriptorSetLayoutRelease(rgb_layout_);
        if(rgb_pipeline_)at1VkRenderPipelineRelease(rgb_pipeline_);
        if(capture_layout_)at1VkDescriptorSetLayoutRelease(capture_layout_);
        if(capture_pipeline_)at1VkRenderPipelineRelease(capture_pipeline_);
        layout_=nullptr;pipeline_=nullptr;device_=nullptr;
        restore_layout_=nullptr;restore_pipeline_=nullptr;restore_buffer_limit_=0;
        rgb_layout_=nullptr;rgb_pipeline_=nullptr;
        capture_layout_=nullptr;capture_pipeline_=nullptr;
    }
    void draw(At1VkDevice device,At1VkEncoder encoder,
              Attachments source,Chart from,Attachments destination,Chart to,std::optional<Chart> depth_chart={}) {
        const auto depth_from=depth_chart.value_or(from);
        require_ready(device);
        const std::array<std::uint32_t,12> values{
            std::bit_cast<std::uint32_t>(float(from.width)),std::bit_cast<std::uint32_t>(float(from.height)),
            std::bit_cast<std::uint32_t>(from.x_scale),0,
            std::bit_cast<std::uint32_t>(float(to.width)),std::bit_cast<std::uint32_t>(float(to.height)),
            std::bit_cast<std::uint32_t>(to.x_scale),0,
            std::bit_cast<std::uint32_t>(float(depth_from.width)),std::bit_cast<std::uint32_t>(float(depth_from.height)),
            std::bit_cast<std::uint32_t>(depth_from.x_scale),0};
        std::array<At1VkDescriptorSetEntry,4> entries;
        for(unsigned i=0;i<entries.size();++i) {entries[i]=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entries[i].binding=i;}
        entries[0].textureView=source.color;entries[1].textureView=source.integer;entries[2].textureView=source.depth;
        parameters_.upload(device,values).bind(entries[3]);
        parameters_.flush();
        auto descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        const bool depth_write=destination.depth!=nullptr;
        const std::array color_entries{entries[0],entries[3]};
        const bool color_write=destination.color!=nullptr;
        auto bindings=std::span<const At1VkDescriptorSetEntry>{entries};
        descriptor.layout=layout_;
        auto pipeline=pipeline_;
        if(!depth_write) {
            bindings=color_entries;descriptor.layout=color_layout_;pipeline=color_resize_;
        } else if(!color_write) {
            bindings=bindings.subspan(1);descriptor.layout=depth_layout_;pipeline=depth_resize_;
        }
        descriptor.entryCount=bindings.size();descriptor.entries=bindings.data();
        const auto group=at1VkDeviceCreateDescriptorSet(device,&descriptor);
        if(!group)throw std::runtime_error("Cannot bind native surface resize");
        std::array<At1VkRenderPassColorAttachment,2> colors;
        for(auto &color:colors) {
            color=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            color.loadOp=At1VkLoadOp_Clear;color.storeOp=At1VkStoreOp_Store;
        }
        colors[0].view=destination.color;colors[1].view=destination.integer;
        auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=destination.depth;depth.depthLoadOp=At1VkLoadOp_Clear;depth.depthStoreOp=At1VkStoreOp_Store;
        depth.depthClearValue=0;
        auto pass_descriptor=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        pass_descriptor.label={"native surface resize",21};
        pass_descriptor.colorAttachmentCount=unsigned(color_write)+unsigned(depth_write);
        pass_descriptor.colorAttachments=color_write ? colors.data() : &colors[1];
        pass_descriptor.depthStencilAttachment=depth_write ? &depth : nullptr;
        const auto pass=at1VkEncoderBeginRenderPass(encoder,&pass_descriptor);
        if(!pass) {
            at1VkDescriptorSetRelease(group);
            throw std::runtime_error("Cannot begin native surface resize");
        }
        at1VkRenderPassSetPipeline(pass,pipeline);
        at1VkRenderPassSetDescriptorSet(pass,0,group,0,nullptr);
        draw_trace::direct_draw();
        at1VkRenderPassDraw(pass,3,1,0,0);
        at1VkRenderPassEnd(pass);at1VkDescriptorSetRelease(group);
    }
    // A logical image overwrites only RGB in its native projection. Source
    // storage is immutable and independent of the destination attachment.
    void rgb24(At1VkDevice device,At1VkEncoder encoder,At1VkTexture destination,
               Chart target,std::uint32_t width,std::uint32_t height,const ::at1::hd::BlockPayload &pixels,
               bool surround=false,std::optional<std::array<std::uint8_t,4>> clear={}) {
        record_image(device,encoder,destination,target,width,height,{pixels.data(),pixels.size()},
                     surround,pixels.storage_identity().lock(),clear);
    }
    void rgb24(At1VkDevice device,At1VkEncoder encoder,At1VkTexture destination,
               Chart target,std::uint32_t width,std::uint32_t height,std::span<const std::uint32_t> pixels,
               bool surround=false,std::optional<std::array<std::uint8_t,4>> clear={}) {
        record_image(device,encoder,destination,target,width,height,pixels,surround,{},clear);
    }
private:
    void record_image(At1VkDevice device,At1VkEncoder encoder,At1VkTexture destination,
                      Chart target,std::uint32_t width,std::uint32_t height,std::span<const std::uint32_t> pixels,
                      bool surround,std::shared_ptr<const void> owner,std::optional<std::array<std::uint8_t,4>> clear) {
        if(!device || !encoder || !destination || !width || !height || !target.width || !target.height ||
           !(target.x_scale>0.f && target.x_scale<=1.f) || pixels.size()!=std::uint64_t(width)*height)
            throw std::invalid_argument("Invalid native RGB surface upload");
        require_ready(device);
        constexpr auto header_words=8u;
        constexpr auto surround_color=::at1::backdrop::surround_color;
        constexpr auto packed_color=surround_color[0]|(surround_color[1]<<8)|(surround_color[2]<<16);
        const std::array<std::uint32_t,header_words> header{
            width,height,target.width,target.height,std::bit_cast<std::uint32_t>(target.x_scale),
            surround?::at1::backdrop::surround_fade:0u,packed_color,0};
        if(owner && rgb_source_==owner && rgb_header_==header) {
            at1VkDescriptorSetAddRef(rgb_group_);
            record_rgb(encoder,destination,rgb_pipeline_,rgb_group_,clear);
            return;
        }
        const auto bytes=(header_words+pixels.size())*sizeof(std::uint32_t);
        auto descriptor=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        descriptor.label={"native RGB surface image",24};descriptor.size=bytes;
        descriptor.usage=At1VkBufferUsage_Storage;descriptor.memory=At1VkMemory_Upload;
        const auto buffer=at1VkDeviceCreateBuffer(device,&descriptor);
        if(!buffer)throw std::runtime_error("Cannot allocate native RGB surface image");
        auto *mapped=static_cast<std::uint32_t *>(at1VkBufferHostPointer(buffer));
        if(!mapped) {
            at1VkBufferRelease(buffer);
            throw std::runtime_error("Cannot map native RGB surface image");
        }
        std::memcpy(mapped,header.data(),sizeof(header));
        std::memcpy(mapped+header_words,pixels.data(),pixels.size_bytes());
        if(!at1VkBufferFlush(buffer,0,bytes)) {
            at1VkBufferRelease(buffer);
            throw std::runtime_error("Cannot publish native RGB surface image");
        }
        auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entry.buffer=buffer;entry.size=bytes;
        auto binding=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        binding.layout=rgb_layout_;binding.entryCount=1;binding.entries=&entry;
        const auto group=at1VkDeviceCreateDescriptorSet(device,&binding);
        at1VkBufferRelease(buffer);
        if(!group)throw std::runtime_error("Cannot bind native RGB surface image");
        if(owner) {
            at1VkDescriptorSetAddRef(group);
            if(rgb_group_)at1VkDescriptorSetRelease(rgb_group_);
            rgb_group_=group;
            rgb_source_=std::move(owner);
            rgb_header_=header;
        }
        record_rgb(encoder,destination,rgb_pipeline_,group,clear);
    }
public:
    // Sample the held raster at the destination's pixel centers. The RGB
    // attachment mask preserves the target's alpha, with no depth attachment.
    void copy_rgb(At1VkDevice device,At1VkEncoder encoder,At1VkTexture source,
                  float source_scale,At1VkTexture destination,Chart target,
                  std::optional<std::array<std::uint8_t,4>> clear={}) {
        require_ready(device);
        const std::array<std::uint32_t,12> chart{
            std::bit_cast<std::uint32_t>(float(target.width)),std::bit_cast<std::uint32_t>(float(target.height)),
            std::bit_cast<std::uint32_t>(source_scale),std::bit_cast<std::uint32_t>(target.x_scale)};
        std::array<At1VkDescriptorSetEntry,2> entries{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].binding=1;entries[0].textureView=source;
        entries[1].binding=2;parameters_.upload(device,chart).bind(entries[1]);
        parameters_.flush();
        auto descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        descriptor.layout=capture_layout_;descriptor.entryCount=entries.size();descriptor.entries=entries.data();
        const auto group=at1VkDeviceCreateDescriptorSet(device,&descriptor);
        if(!group)throw std::runtime_error("Cannot bind captured menu color");
        record_rgb(encoder,destination,capture_pipeline_,group,clear);
    }
    // Recorded work retains immutable upload buffers. In particular, restoring
    // another surface before submission cannot replace the first one's data.
    // Large attachments are split into full rows at the device binding limit.
    void restore(At1VkDevice device,At1VkEncoder encoder,
                 Attachments destination,std::uint32_t width,std::uint32_t height,
                 std::span<const std::uint32_t> color,
                 std::span<const std::uint32_t> raw_depth,
                 std::span<const std::uint32_t> float_depth_bits) {
        const auto count=std::uint64_t(width)*height;
        const bool with_color=destination.color!=nullptr,with_depth=destination.depth!=nullptr;
        if(!device || !encoder || (!with_color && !with_depth) || with_depth!=bool(destination.integer) ||
           !width || !height || (with_color && count!=color.size()) ||
           (with_depth && (count!=raw_depth.size() || count!=float_depth_bits.size())))
            throw std::invalid_argument("Invalid native surface restore planes");
        require_ready(device);
        if(!with_depth) {
            // Native color banks always permit transfer destinations. An alias
            // already owns both Z representations; this upload never binds Z.
            const auto rows=std::min<std::uint64_t>(height,restore_buffer_limit_/(4ull*width));
            if(!rows)throw std::runtime_error("Native color restore row exceeds buffer limit");
            for(std::uint32_t top=0;top<height;) {
                const auto n=std::min<std::uint32_t>(rows,height-top);
                upload_plane(device,encoder,destination.color,At1VkTextureAspect_All,{width,n,1},
                    color.subspan(std::size_t(top)*width,std::size_t(n)*width),top);
                top+=n;
            }
            return;
        }
        // Saved words already have the native attachment formats. Keep each
        // transfer at its exact place between other writes in this encoder.
        // The fragment fallback also handles targets without transfer usage
        // and noncanonical depth words that need the raster depth clamp.
        if (std::endian::native==std::endian::little && raw_depth.size_bytes()<=restore_buffer_limit_ &&
            (!with_color || (at1VkTextureGetUsage(destination.color)&At1VkTextureUsage_CopyDst)) &&
            (at1VkTextureGetUsage(destination.integer)&At1VkTextureUsage_CopyDst) &&
            (at1VkTextureGetUsage(destination.depth)&At1VkTextureUsage_CopyDst)) {
            const At1VkExtent3D extent{width,height,1};
            if (float_depth_bits.front()<=0x3f800000u && uniform_plane(raw_depth) && uniform_plane(float_depth_bits)) {
                const bool solid=with_color && uniform_plane(color);
                if (with_color && !solid) upload_plane(device,encoder,destination.color,At1VkTextureAspect_All,extent,color);
                clear_saved_planes(encoder,solid ? destination.color : nullptr,destination.integer,destination.depth,
                                   with_color ? color.front() : 0,raw_depth.front(),std::bit_cast<float>(float_depth_bits.front()));
                return;
            }
            if (std::ranges::all_of(float_depth_bits,[](auto bits){return bits<=0x3f800000u;})) {
                if(with_color)upload_plane(device,encoder,destination.color,At1VkTextureAspect_All,extent,color);
                upload_plane(device,encoder,destination.integer,At1VkTextureAspect_All,extent,raw_depth);
                upload_plane(device,encoder,destination.depth,At1VkTextureAspect_DepthOnly,extent,float_depth_bits);
                return;
            }
        }
        constexpr auto header_bytes=4*sizeof(std::uint32_t);
        if(restore_buffer_limit_<=header_bytes)
            throw std::runtime_error("Native surface restore exceeds storage binding limit");
        const auto planes=with_color ? 3u : 2u;
        const auto max_samples=std::min<std::uint64_t>(
            (restore_buffer_limit_-header_bytes)/(planes*sizeof(std::uint32_t)),
            std::numeric_limits<std::uint32_t>::max()/planes);
        const auto rows=std::uint32_t(std::min<std::uint64_t>(height,max_samples/width));
        if(!rows)throw std::runtime_error("Native surface restore row exceeds storage binding limit");
        struct Bindings {
            std::vector<At1VkDescriptorSet> groups;
            ~Bindings() {for(const auto group:groups)at1VkDescriptorSetRelease(group);}
        } bindings;
        bindings.groups.reserve((std::uint64_t(height)+rows-1)/rows);
        for(std::uint32_t top=0;top<height;) {
            const auto used_rows=std::min(rows,height-top);
            const auto samples=std::size_t(width)*used_rows;
            const auto offset=std::size_t(width)*top;
            const auto bytes=header_bytes+planes*samples*sizeof(std::uint32_t);
            auto buffer_desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
            buffer_desc.label={"native surface restore",22};
            buffer_desc.size=bytes;buffer_desc.usage=At1VkBufferUsage_Storage;
            buffer_desc.memory=At1VkMemory_Upload;
            const auto buffer=at1VkDeviceCreateBuffer(device,&buffer_desc);
            if(!buffer)throw std::runtime_error("Cannot allocate native surface restore planes");
            const auto mapped=static_cast<std::uint32_t *>(at1VkBufferHostPointer(buffer));
            if(!mapped) {
                at1VkBufferRelease(buffer);
                throw std::runtime_error("Cannot map native surface restore planes");
            }
            const std::array<std::uint32_t,4> header{width,top,used_rows,std::uint32_t(samples)};
            std::memcpy(mapped,header.data(),header_bytes);
            auto *words=mapped+4;
            if(with_color) {
                std::memcpy(words,color.data()+offset,samples*sizeof(std::uint32_t));
                words+=samples;
            }
            std::memcpy(words,raw_depth.data()+offset,samples*sizeof(std::uint32_t));
            std::memcpy(words+samples,float_depth_bits.data()+offset,samples*sizeof(std::uint32_t));
            if(!at1VkBufferFlush(buffer,0,bytes))throw std::runtime_error("Cannot publish native surface restore");
            auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
            entry.binding=0;entry.buffer=buffer;entry.size=bytes;
            auto descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
            descriptor.layout=with_color ? restore_layout_ : restore_depth_layout_;descriptor.entryCount=1;descriptor.entries=&entry;
            const auto group=at1VkDeviceCreateDescriptorSet(device,&descriptor);
            at1VkBufferRelease(buffer);
            if(!group)throw std::runtime_error("Cannot bind native surface restore planes");
            bindings.groups.push_back(group);
            top+=used_rows;
        }
        std::array<At1VkRenderPassColorAttachment,2> colors;
        for(auto &attachment:colors) {
            attachment=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            attachment.loadOp=At1VkLoadOp_Clear;attachment.storeOp=At1VkStoreOp_Store;
        }
        colors[0].view=destination.color;colors[1].view=destination.integer;
        auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=destination.depth;depth.depthLoadOp=At1VkLoadOp_Clear;depth.depthStoreOp=At1VkStoreOp_Store;
        depth.depthClearValue=0;
        auto pass_descriptor=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        pass_descriptor.label={"native surface restore",22};
        pass_descriptor.colorAttachmentCount=with_color ? 2 : 1;
        pass_descriptor.colorAttachments=with_color ? colors.data() : &colors[1];
        pass_descriptor.depthStencilAttachment=&depth;
        const auto pass=at1VkEncoderBeginRenderPass(encoder,&pass_descriptor);
        if(!pass)throw std::runtime_error("Cannot begin native surface restore");
        at1VkRenderPassSetPipeline(pass,with_color ? restore_pipeline_ : restore_depth_);
        std::uint32_t top=0;
        for(const auto group:bindings.groups) {
            const auto used_rows=std::min(rows,height-top);
            at1VkRenderPassSetScissorRect(pass,0,top,width,used_rows);
            at1VkRenderPassSetDescriptorSet(pass,0,group,0,nullptr);
            draw_trace::direct_draw();
        at1VkRenderPassDraw(pass,3,1,0,0);
            top+=used_rows;
        }
        at1VkRenderPassEnd(pass);
    }
};
}
