#pragma once

#include "ps2/at1_draw_trace.hpp"
#include "native_parameter_arena.hpp"
#include "at1_backdrop_layout.hpp"
#include <at1/vulkan.h>
#include <array>
#include <bit>
#include <algorithm>
#include <cmath>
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
    At1VkRenderPipeline rgb_words_pipeline_{};
    At1VkDescriptorSetLayout rgb_words_layout_{};
    At1VkRenderPipeline restore_pipeline_{},restore_depth_{};
    At1VkDescriptorSetLayout restore_layout_{},restore_depth_layout_{};
    std::uint64_t restore_buffer_limit_{};
    NativeParameterArena<12,At1VkBufferUsage_Uniform|At1VkBufferUsage_Storage> parameters_{"native surface resize"};
    // Each projection owns only two axes. Captured rasters and canonical
    // backdrops can alternate without rebuilding each other's coordinates.
    struct ProjectionKey {
        unsigned width{},height{},source_width{},source_height{};
        float source_scale{},target_scale{};
        bool operator==(const ProjectionKey &) const = default;
    };
    struct Projection {
        ProjectionKey key{};
        NativeBufferSlice slice{};
        unsigned first{},end{};
    };
    std::array<Projection,3> projections_{}; // native, centered native, captured
    NativeBufferSlice rgb_projection_{};
    At1VkTexture rgb_image_{};
    At1VkBuffer rgb_words_{};
    At1VkDescriptorSet rgb_group_{};
    static void record_rgb(At1VkEncoder encoder,At1VkTexture destination,
                           At1VkRenderPipeline pipeline,At1VkDescriptorSet group,
                           unsigned first,unsigned end,unsigned height,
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
        if(end>first) {
            at1VkRenderPassSetScissorRect(pass,first,0,end-first,height);
            draw_trace::direct_draw();
            at1VkRenderPassDraw(pass,3,1,0,0);
        }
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
        if(device_!=device || !pipeline_ || !rgb_pipeline_ || !rgb_words_pipeline_ || !restore_pipeline_)
            throw std::logic_error("native surface programs must be prepared before recording");
    }
    void initialize_rgb(At1VkDevice device,At1VkRenderPipeline &pipeline,At1VkDescriptorSetLayout &layout,
                        At1VkStringView entry_point,At1VkDescriptorType source_type) {
        if(device_!=device) {reset();device_=device;}
        if(pipeline && layout)return;
        if(!rgb_module_)rgb_module_=at1VkLoadShaderProgram(device,At1VkShaderProgram_SurfaceRgb);
        const auto module=rgb_module_;
        if(!module)throw std::runtime_error("Cannot load native RGB surface upload");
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
        entries[0].binding=1;
        entries[0].type=source_type;
        entries[1].binding=2;entries[1].type=At1VkDescriptor_StorageBuffer;
        entries[1].visibility|=At1VkShaderStage_Vertex;
        pipeline=create_pipeline(descriptor,entries,layout);

    }
    void initialize(At1VkDevice device) {
        if(device_!=device) {reset();device_=device;}
        if(pipeline_)return;
        const auto module=at1VkLoadShaderProgram(device,At1VkShaderProgram_SurfaceResize);
        if(!module)throw std::runtime_error("Cannot load native surface resize");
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
        const auto module=at1VkLoadShaderProgram(device,At1VkShaderProgram_SurfaceRestore);
        if(!module)throw std::runtime_error("Cannot load native surface restore");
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
    struct RgbSource {
        std::uint32_t width{},height{};
        At1VkBuffer words{};
        At1VkTexture image{};
    };
    ~SurfaceResampler(){reset();}
    void prepare(At1VkDevice device) {
        if(device_==device && pipeline_ && rgb_pipeline_ && rgb_words_pipeline_ && restore_pipeline_)return;
        reset();device_=device;
        try {
            initialize(device);
            initialize_rgb(device,rgb_pipeline_,rgb_layout_,{"fragment",8},At1VkDescriptor_SampledImage);
            initialize_rgb(device,rgb_words_pipeline_,rgb_words_layout_,{"words",5},At1VkDescriptor_StorageBuffer);
            initialize_restore(device);
        } catch(...) {reset();throw;}
    }
    void reset() {
        parameters_.reset();
        if(rgb_group_)at1VkDescriptorSetRelease(std::exchange(rgb_group_,nullptr));
        rgb_image_=nullptr;rgb_words_=nullptr;rgb_projection_={};
        for(auto &projection:projections_) {
            if(projection.slice.buffer)at1VkBufferRelease(projection.slice.buffer);
            projection={};
        }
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
        if(rgb_words_layout_)at1VkDescriptorSetLayoutRelease(rgb_words_layout_);
        if(rgb_words_pipeline_)at1VkRenderPipelineRelease(rgb_words_pipeline_);
        layout_=nullptr;pipeline_=nullptr;device_=nullptr;
        restore_layout_=nullptr;restore_pipeline_=nullptr;restore_buffer_limit_=0;
        rgb_layout_=nullptr;rgb_pipeline_=nullptr;
        rgb_words_layout_=nullptr;rgb_words_pipeline_=nullptr;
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
            color.loadOp=At1VkLoadOp_Undefined;color.storeOp=At1VkStoreOp_Store;
        }
        colors[0].view=destination.color;colors[1].view=destination.integer;
        auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        depth.view=destination.depth;depth.depthLoadOp=At1VkLoadOp_Undefined;depth.depthStoreOp=At1VkStoreOp_Store;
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
    // The decoder owns the published texels. A resize or a surround change
    // updates the sampling chart without republishing the image.
    void rgb24(At1VkDevice device,At1VkEncoder encoder,At1VkTexture destination,
               Chart target,RgbSource source,bool surround=false,
               std::optional<std::array<std::uint8_t,4>> clear={}) {
        if(!device || !encoder || !destination || (bool(source.image)==bool(source.words)) ||
           !source.width || !source.height || !target.width || !target.height ||
           !(target.x_scale>0.f && target.x_scale<=1.f))
            throw std::invalid_argument("Invalid native RGB surface");
        require_ready(device);
        const auto &map=projection(device,{target.width,target.height,source.width,source.height,
            0.f,target.x_scale});
        record_projected(device,encoder,destination,source,map,surround,clear);
    }
private:
    // Find an affine fixed-point map whose *clamped, rounded* results match
    // the original float projection at every pixel. Each observation constrains
    // the bias to an interval; the intersection is also an overflow proof.
    using Axis=std::array<std::int32_t,4>;
    template<class Sample> static Axis project_axis(unsigned count,double slope,int minimum,int maximum,
                                                   Sample sample,int table_offset) {
        const double span=slope*count;
        if(std::isfinite(span) && span<=std::numeric_limits<int>::max()) {
            int exponent{};
            std::frexp(span,&exponent);
            const int shift=std::clamp(30-exponent,0,24);
            const auto step=std::llround(std::ldexp(slope,shift));
            const auto distance=step*(count-1);
            if(step<=std::numeric_limits<int>::max() && distance<=std::numeric_limits<int>::max()) {
                const auto unit=1ll<<shift;
                long long lo=std::numeric_limits<int>::min()+1ll,hi=std::numeric_limits<int>::max()-distance;
                for(unsigned i=0;i<count && lo<=hi;++i) {
                    const long long at=sample(i);
                    if(at>minimum)lo=std::max(lo,at*unit-step*i);
                    if(at<maximum)hi=std::min(hi,(at+1)*unit-1-step*i);
                }
                if(lo<=hi)return {int(step),int(lo+(hi-lo)/2),shift,0};
            }
        }
        return {0,0,-1,table_offset};
    }
    Projection &projection(At1VkDevice device,ProjectionKey key) {
        const bool captured=key.source_scale!=0.f;
        auto &cached=projections_[captured ? 2 : unsigned(key.target_scale!=1.f)];
        if(cached.slice.buffer && cached.key==key)return cached;
        constexpr auto fade=::at1::backdrop::surround_fade;
        constexpr auto color=::at1::backdrop::surround_color;
        const auto x_coordinate=[&](unsigned x) {
            const float dest=(float(x)+.5f)/float(key.width);
            return captured ? (dest-.5f)*(key.source_scale/key.target_scale)+.5f :
                (dest-.5f*(1.f-key.target_scale))/key.target_scale;
        };
        const auto sx=[&](unsigned x) {
            const float u=x_coordinate(x);
            const float raw=std::floor(u*float(key.source_width));
            if(captured || (u>=0.f && u<1.f))
                return int(std::clamp(raw,0.f,float(key.source_width-1)));
            return int(std::clamp(raw,-float(1+fade),float(key.source_width+fade)));
        };
        const auto sy=[&](unsigned y) {
            const float v=(float(y)+.5f)/float(key.height);
            return int(std::min(unsigned(v*float(key.source_height)),key.source_height-1));
        };
        const double ratio=captured ? double(key.source_scale)/key.target_scale : 1./key.target_scale;
        const int xmin=captured ? 0 : -int(1+fade);
        const int xmax=captured ? int(key.source_width)-1 : int(key.source_width+fade);
        const Axis ax=project_axis(key.width,key.source_width*ratio/key.width,xmin,xmax,sx,0);
        const unsigned x_words=ax[2]<0 ? key.width : 0;
        const Axis ay=project_axis(key.height,double(key.source_height)/key.height,0,int(key.source_height)-1,sy,x_words);
        std::array<std::uint32_t,12> header{};
        std::memcpy(header.data(),ax.data(),sizeof(ax));std::memcpy(header.data()+4,ay.data(),sizeof(ay));
        header[8]=key.source_width;header[9]=key.source_height;header[10]=captured ? 0 : fade;
        header[11]=color[0]|(color[1]<<8)|(color[2]<<16);
        NativeBufferSlice slice{};
        if(!x_words && ay[2]>=0) {
            // Two affine axes fit in the same parameter page as resize charts.
            slice=parameters_.upload(device,header);
            parameters_.flush();
            at1VkBufferAddRef(slice.buffer);
        } else {
            auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
            desc.label={"native RGB coordinate table",27};
            desc.usage=At1VkBufferUsage_Storage;desc.memory=At1VkMemory_Upload;
            desc.size=(12ull+x_words+(ay[2]<0 ? key.height : 0))*sizeof(std::uint32_t);
            using Buffer=std::unique_ptr<std::remove_pointer_t<At1VkBuffer>,decltype(&at1VkBufferRelease)>;
            Buffer buffer(at1VkDeviceCreateBuffer(device,&desc),at1VkBufferRelease);
            auto *words=buffer ? static_cast<std::uint32_t *>(at1VkBufferHostPointer(buffer.get())) : nullptr;
            if(!words)throw std::runtime_error("Cannot map native RGB projection");
            std::memcpy(words,header.data(),sizeof(header));
            if(x_words)for(unsigned x=0;x<key.width;++x)words[12+x]=sx(x);
            if(ay[2]<0)for(unsigned y=0;y<key.height;++y)words[12+x_words+y]=sy(y);
            if(!at1VkBufferFlush(buffer.get(),0,desc.size))throw std::runtime_error("Cannot publish native RGB projection");
            slice={buffer.release(),0,desc.size};
        }
        const auto boundary=[&](float u) {
            unsigned lo=0,hi=key.width;
            while(lo<hi) {
                const unsigned mid=lo+(hi-lo)/2;
                if(x_coordinate(mid)<u)lo=mid+1;
                else hi=mid;
            }
            return lo;
        };
        if(cached.slice.buffer)at1VkBufferRelease(cached.slice.buffer);
        cached={key,slice,captured ? 0u : boundary(0.f),captured ? key.width : boundary(1.f)};
        return cached;
    }
    void record_projected(At1VkDevice device,At1VkEncoder encoder,At1VkTexture destination,
            RgbSource source,const Projection &map,bool surround,
            std::optional<std::array<std::uint8_t,4>> clear) {
        if(source.image!=rgb_image_ || source.words!=rgb_words_ || map.slice.buffer!=rgb_projection_.buffer ||
           map.slice.offset!=rgb_projection_.offset) {
            const auto group=bind_rgb(device,source.words ? rgb_words_layout_ : rgb_layout_,source,map);
            if(rgb_group_)at1VkDescriptorSetRelease(rgb_group_);
            rgb_group_=group;
            rgb_image_=source.image;rgb_words_=source.words;rgb_projection_=map.slice;
        }
        at1VkDescriptorSetAddRef(rgb_group_);
        record_rgb(encoder,destination,source.words ? rgb_words_pipeline_ : rgb_pipeline_,rgb_group_,
            surround ? 0 : map.first,surround ? map.key.width : map.end,map.key.height,clear);
    }
    At1VkDescriptorSet bind_rgb(At1VkDevice device,At1VkDescriptorSetLayout layout,
                                RgbSource source,const Projection &map) {
        std::array<At1VkDescriptorSetEntry,2> entries{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].binding=1;entries[0].textureView=source.image;entries[0].buffer=source.words;
        if(source.words)entries[0].size=std::uint64_t(source.width)*source.height*4;
        entries[1].binding=2;map.slice.bind(entries[1]);
        auto descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        descriptor.layout=layout;descriptor.entryCount=entries.size();descriptor.entries=entries.data();
        const auto group=at1VkDeviceCreateDescriptorSet(device,&descriptor);
        if(!group)throw std::runtime_error("Cannot bind native RGB surface");
        return group;
    }
public:
    // Sample the held raster at the destination's pixel centers. The RGB
    // attachment mask preserves the target's alpha, with no depth attachment.
    void copy_rgb(At1VkDevice device,At1VkEncoder encoder,At1VkTexture source,
                  float source_scale,At1VkTexture destination,Chart target,
                  std::optional<std::array<std::uint8_t,4>> clear={}) {
        require_ready(device);
        const auto width=at1VkTextureGetWidth(source),height=at1VkTextureGetHeight(source);
        if(!width || !height || !target.width || !target.height || !(source_scale>0.f && target.x_scale>0.f) || !std::isfinite(source_scale/target.x_scale))
            throw std::invalid_argument("Invalid captured RGB projection");
        const auto &map=projection(device,{target.width,target.height,width,height,source_scale,target.x_scale});
        // The capture lease ends with this recorded use. Only its geometry
        // can survive in the resampler after the capture is retired.
        const auto group=bind_rgb(device,rgb_layout_,{width,height,nullptr,source},map);
        record_rgb(encoder,destination,rgb_pipeline_,group,0,target.width,target.height,clear);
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
