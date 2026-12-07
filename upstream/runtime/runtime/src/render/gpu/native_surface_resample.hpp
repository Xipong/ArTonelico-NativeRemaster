#pragma once

#include "ps2/at1_draw_trace.hpp"
#include "native_parameter_arena.hpp"
#include "native_rgb_binding.hpp"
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
    At1VkRenderPipeline rgb_words_pipeline_{},band_pipeline_{};
    At1VkDescriptorSetLayout band_layout_{};
    At1VkDescriptorSetLayout rgb_words_layout_{};
    std::uint64_t restore_buffer_limit_{};
    NativeParameterArena<12,At1VkBufferUsage_Uniform|At1VkBufferUsage_Storage> parameters_{"native surface resize"};
    // Each projection owns only two axes. Captured rasters and canonical
    // backdrops can alternate without rebuilding each other's coordinates.
    struct ProjectionKey {
        unsigned width{},height{},source_width{},source_height{};
        float source_scale{},target_scale{};
        ::at1::backdrop::CaptureChart guest_capture{};
        bool band{};
        unsigned top{},padding{},texa{};
        bool operator==(const ProjectionKey &) const = default;
    };
    struct Projection {
        ProjectionKey key{};
        NativeBufferSlice slice{};
        unsigned first{},end{};
    };
    std::array<Projection,4+::at1::backdrop::height/::at1::backdrop::band_height> projections_{}; // Four surface charts, then one guest chart per band.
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
        if(!pass)throw std::runtime_error("Cannot begin native RGB surface update");
        at1VkRenderPassSetPipeline(pass,pipeline);
        at1VkRenderPassSetDescriptorSet(pass,0,group,0,nullptr);
        if(end>first) {
            at1VkRenderPassSetScissorRect(pass,first,0,end-first,height);
            draw_trace::direct_draw();
            at1VkRenderPassDraw(pass,3,1,0,0);
        }
        at1VkRenderPassEnd(pass);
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
    static std::uint32_t raster_depth_bits(std::uint32_t word) {
        const float z=std::bit_cast<float>(word);
        if (!(z>0.f))return 0;
        return z>=1.f ? std::bit_cast<std::uint32_t>(1.f) : word;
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
        if constexpr(std::endian::native==std::endian::little) {
            if(aspect==At1VkTextureAspect_DepthOnly)
                std::ranges::transform(samples,static_cast<std::uint32_t *>(mapped),raster_depth_bits);
            else
                std::memcpy(mapped,samples.data(),samples.size_bytes());
        } else {
            auto *bytes=static_cast<std::uint8_t *>(mapped);
            for(auto word:samples) {
                if(aspect==At1VkTextureAspect_DepthOnly)word=raster_depth_bits(word);
                for(unsigned shift=0;shift<32;shift+=8)*bytes++=std::uint8_t(word>>shift);
            }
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
        if(integer) {
            auto &exact=colors[n++];
            exact=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            exact.view=integer;exact.loadOp=At1VkLoadOp_Clear;exact.storeOp=At1VkStoreOp_Store;
            exact.clearValue.r=raw;
        }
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
        if(device_!=device || !pipeline_ || !rgb_pipeline_ || !rgb_words_pipeline_ || !band_pipeline_)
            throw std::logic_error("native surface programs must be prepared before recording");
    }
    void initialize_rgb(At1VkDevice device,At1VkRenderPipeline &pipeline,At1VkDescriptorSetLayout &layout,
                        At1VkStringView entry_point,At1VkDescriptorType source_type,bool alpha=false) {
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
        if(alpha)target.writeMask=At1VkColorWriteMask_All;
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
public:
    struct Attachments {At1VkTexture color{},integer{},depth{};};
    struct Chart {std::uint32_t width{},height{};float x_scale{1};};
    struct RgbSource {
        std::uint32_t width{},height{};
        At1VkBuffer words{};
        At1VkTexture image{};
        // The decoded publication owns this binding; a caller must not silently
        // substitute a last-source cache shared by unrelated images.
        NativeRgbBinding &binding;
    };
    ~SurfaceResampler(){reset();}
    void prepare(At1VkDevice device) {
        if(device_==device && pipeline_ && rgb_pipeline_ && rgb_words_pipeline_ && band_pipeline_)return;
        reset();device_=device;
        try {
            initialize(device);
            initialize_rgb(device,rgb_pipeline_,rgb_layout_,{"fragment",8},At1VkDescriptor_SampledImage);
            initialize_rgb(device,band_pipeline_,band_layout_,{"fragment",8},At1VkDescriptor_SampledImage,true);
            initialize_rgb(device,rgb_words_pipeline_,rgb_words_layout_,{"words",5},At1VkDescriptor_StorageBuffer);
            auto limits=AT1_VK_LIMITS_INIT;
            if(at1VkDeviceGetLimits(device,&limits)!=At1VkStatus_Success)
                throw std::runtime_error("Cannot query native surface restore limits");
            restore_buffer_limit_=limits.maxBufferSize;
        } catch(...) {reset();throw;}
    }
    void reset() {
        parameters_.reset();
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
        if(rgb_layout_)at1VkDescriptorSetLayoutRelease(rgb_layout_);
        if(rgb_pipeline_)at1VkRenderPipelineRelease(rgb_pipeline_);
        if(rgb_words_layout_)at1VkDescriptorSetLayoutRelease(rgb_words_layout_);
        if(rgb_words_pipeline_)at1VkRenderPipelineRelease(rgb_words_pipeline_);
        if(band_pipeline_)at1VkRenderPipelineRelease(std::exchange(band_pipeline_,nullptr));
        if(band_layout_)at1VkDescriptorSetLayoutRelease(std::exchange(band_layout_,nullptr));
        layout_=nullptr;pipeline_=nullptr;device_=nullptr;
        restore_buffer_limit_=0;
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
               std::optional<std::array<std::uint8_t,4>> clear={},::at1::backdrop::CaptureChart capture={}) {
        if(!device || !encoder || !destination || (bool(source.image)==bool(source.words)) ||
           !source.width || !source.height || !target.width || !target.height ||
           !(target.x_scale>0.f && target.x_scale<=1.f))
            throw std::invalid_argument("Invalid native RGB surface");
        if(capture.scale && (!source.image || source.width!=::at1::backdrop::width || source.height!=::at1::backdrop::height ||
           capture.physical_width!=at1VkTextureGetWidth(source.image) || capture.physical_height!=at1VkTextureGetHeight(source.image) ||
           !std::isfinite(capture.x_scale) || capture.x_scale<=0.f))
            throw std::invalid_argument("Invalid RGB24 capture chart");
        require_ready(device);
        const auto &map=projection(device,{target.width,target.height,source.width,source.height,
            0.f,target.x_scale,capture});
        record_projected(device,encoder,destination,source,map,surround,clear);
    }
    // The immutable RGB24 texture consumed by an ordinary GS sprite. Keep
    // wrap, point/linear filtering and TEXA-before-interpolation in its usual
    // decoded image sampler.
    void band(At1VkDevice device,At1VkEncoder encoder,At1VkTexture destination,
              RgbSource source,::at1::backdrop::CaptureChart capture,unsigned width,
              unsigned top,unsigned padding,unsigned texa) {
        const auto &map=projection(device,{width,::at1::backdrop::band_height,source.width,source.height,
            0.f,1.f,capture,true,top,padding,texa});
        const auto group=source.binding.get(source.image,map.slice.buffer,map.slice.offset,[&] {
            return bind_rgb(device,band_layout_,nullptr,source.image,map);
        });
        record_rgb(encoder,destination,band_pipeline_,group,0,width,map.key.height,
            std::array<std::uint8_t,4>{});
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
        const bool guest=key.guest_capture.scale!=0;
        auto &cached=projections_[key.band ? 4+key.top/::at1::backdrop::band_height : guest ? 3 : captured ? 2 : unsigned(key.target_scale!=1.f)];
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
        const unsigned sample_words=guest ? key.source_width+key.source_height : 0;
        const Axis ax=key.band ? Axis{1,-int(key.padding),0,0} : project_axis(key.width,key.source_width*ratio/key.width,xmin,xmax,sx,sample_words);
        const unsigned x_words=ax[2]<0 ? key.width : 0;
        const Axis ay=key.band ? Axis{1,int(key.top),0,0} : project_axis(key.height,double(key.source_height)/key.height,0,int(key.source_height)-1,sy,sample_words+x_words);
        std::array<std::uint32_t,12> header{};
        std::memcpy(header.data(),ax.data(),sizeof(ax));std::memcpy(header.data()+4,ay.data(),sizeof(ay));
        header[8]=key.source_width;header[9]=key.source_height;header[10]=(captured ? 0 : fade) | (guest ? 0x80000000u : 0u);
        if(key.band)header[10]=0xc0000000u | (key.texa<<8) | (key.padding ? fade : 0u);
        header[11]=color[0]|(color[1]<<8)|(color[2]<<16);
        NativeBufferSlice slice{};
        if(!sample_words && !x_words && ay[2]>=0) {
            // Two affine axes fit in the same parameter page as resize charts.
            slice=parameters_.upload(device,header);
            parameters_.flush();
            at1VkBufferAddRef(slice.buffer);
        } else {
            auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
            desc.label={"native RGB coordinate table",27};
            desc.usage=At1VkBufferUsage_Storage;desc.memory=At1VkMemory_Upload;
            desc.size=(12ull+sample_words+x_words+(ay[2]<0 ? key.height : 0))*sizeof(std::uint32_t);
            using Buffer=std::unique_ptr<std::remove_pointer_t<At1VkBuffer>,decltype(&at1VkBufferRelease)>;
            Buffer buffer(at1VkDeviceCreateBuffer(device,&desc),at1VkBufferRelease);
            auto *words=buffer ? static_cast<std::uint32_t *>(at1VkBufferHostPointer(buffer.get())) : nullptr;
            if(!words)throw std::runtime_error("Cannot map native RGB projection");
            std::memcpy(words,header.data(),sizeof(header));
            auto *table=words+12;
            if(guest) {
                for(unsigned x=0;x<key.source_width;++x)table[x]=key.guest_capture.sample_x(x);
                for(unsigned y=0;y<key.source_height;++y)table[key.source_width+y]=key.guest_capture.sample_y(y);
            }
            if(x_words)for(unsigned x=0;x<key.width;++x)table[sample_words+x]=sx(x);
            if(ay[2]<0)for(unsigned y=0;y<key.height;++y)table[sample_words+x_words+y]=sy(y);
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
        const void *resource=source.image ? static_cast<const void *>(source.image) : static_cast<const void *>(source.words);
        const auto group=source.binding.get(resource,map.slice.buffer,map.slice.offset,[&] {
            return bind_rgb(device,source.words ? rgb_words_layout_ : rgb_layout_,source.words,source.image,map);
        });
        record_rgb(encoder,destination,source.words ? rgb_words_pipeline_ : rgb_pipeline_,group,
            surround ? 0 : map.first,surround ? map.key.width : map.end,map.key.height,clear);
    }
    At1VkDescriptorSet bind_rgb(At1VkDevice device,At1VkDescriptorSetLayout layout,
                                At1VkBuffer words,At1VkTexture image,const Projection &map) {
        std::array<At1VkDescriptorSetEntry,2> entries{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        entries[0].binding=1;entries[0].textureView=image;entries[0].buffer=words;
        if(words)entries[0].size=std::uint64_t(map.key.source_width)*map.key.source_height*4;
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
                  float source_scale,NativeRgbBinding &binding,At1VkTexture destination,Chart target,
                  std::optional<std::array<std::uint8_t,4>> clear={}) {
        require_ready(device);
        const auto width=at1VkTextureGetWidth(source),height=at1VkTextureGetHeight(source);
        if(!width || !height || !target.width || !target.height || !(source_scale>0.f && target.x_scale>0.f) || !std::isfinite(source_scale/target.x_scale))
            throw std::invalid_argument("Invalid captured RGB projection");
        const auto &map=projection(device,{target.width,target.height,width,height,source_scale,target.x_scale});
        record_projected(device,encoder,destination,{width,height,nullptr,source,binding},map,false,clear);
    }
    // Recorded work retains immutable upload buffers. In particular, restoring
    // another surface before submission cannot replace the first one's data.
    // Large attachments are split into full rows at the device buffer limit.
    void restore(At1VkDevice device,At1VkEncoder encoder,
                 Attachments destination,std::uint32_t width,std::uint32_t height,
                 std::span<const std::uint32_t> color,
                 std::span<const std::uint32_t> raw_depth,
                 std::span<const std::uint32_t> float_depth_bits) {
        const auto count=std::uint64_t(width)*height;
        const bool with_color=destination.color!=nullptr,with_depth=destination.depth!=nullptr;
        const bool with_raw=destination.integer!=nullptr;
        if(!device || !encoder || (!with_color && !with_depth) || (with_raw && !with_depth) ||
           !width || !height || (with_color && count!=color.size()) ||
           (with_raw ? count!=raw_depth.size() : !raw_depth.empty()) ||
           (with_depth && count!=float_depth_bits.size()))
            throw std::invalid_argument("Invalid native surface restore planes");
        require_ready(device);
        const auto rows=std::min<std::uint64_t>(height,restore_buffer_limit_/(4ull*width));
        if(!rows)throw std::runtime_error("Native surface restore row exceeds buffer limit");
        const bool clear_depth=with_depth && (!with_raw || uniform_plane(raw_depth)) && uniform_plane(float_depth_bits);
        const bool clear_color=clear_depth && with_color && uniform_plane(color);
        if(clear_depth)
            clear_saved_planes(encoder,clear_color ? destination.color : nullptr,destination.integer,destination.depth,
                clear_color ? color.front() : 0,with_raw ? raw_depth.front() : 0,std::bit_cast<float>(raster_depth_bits(float_depth_bits.front())));
        if(clear_depth && (!with_color || clear_color))return;
        for(std::uint32_t top=0;top<height;) {
            const auto n=std::min<std::uint32_t>(rows,height-top);
            const At1VkExtent3D extent{width,n,1};
            const auto offset=std::size_t(top)*width,length=std::size_t(n)*width;
            if(with_color)
                upload_plane(device,encoder,destination.color,At1VkTextureAspect_All,extent,color.subspan(offset,length),top);
            if(with_depth && !clear_depth) {
                if(with_raw)
                    upload_plane(device,encoder,destination.integer,At1VkTextureAspect_All,extent,raw_depth.subspan(offset,length),top);
                upload_plane(device,encoder,destination.depth,At1VkTextureAspect_DepthOnly,extent,float_depth_bits.subspan(offset,length),top);
            }
            top+=n;
        }
    }
};
}
