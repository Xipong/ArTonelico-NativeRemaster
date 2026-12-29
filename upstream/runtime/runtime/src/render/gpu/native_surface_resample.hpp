#pragma once
#include "surface_resize.hpp"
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
// RGB24 sources and authored backdrop bands share the attachment owner's
// device and parameter arena. Their projection rules belong to this adapter.
class SurfaceResampler : private SurfaceResize {
    At1VkRenderPipeline rgb_pipeline_{};
    At1VkDescriptorSetLayout rgb_layout_{};
    At1VkRenderPipeline rgb_words_pipeline_{},band_pipeline_{};
    At1VkDescriptorSetLayout band_layout_{};
    At1VkDescriptorSetLayout rgb_words_layout_{};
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
            ::at1::vulkan_draw_calls::record();
            at1VkRenderPassDraw(pass,3,1,0,0);
        }
        at1VkRenderPassEnd(pass);
    }
    void require_ready(At1VkDevice device) const {
        if(device_!=device || !rgb_pipeline_ || !rgb_words_pipeline_ || !band_pipeline_)
            throw std::logic_error("native surface programs must be prepared before recording");
    }
    void initialize_rgb(At1VkShaderModule module,At1VkRenderPipeline &pipeline,At1VkDescriptorSetLayout &layout,
                        At1VkStringView entry_point,At1VkDescriptorType source_type,bool alpha=false) {
        auto descriptor=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
        descriptor.vertex.module=module;descriptor.vertex.entryPoint={"vertex",6};
        auto target=AT1_VK_COLOR_TARGET_STATE_INIT;
        target.format=At1VkTextureFormat_RGBA8Unorm;
        target.writeMask=At1VkColorWriteMask_Red|At1VkColorWriteMask_Green|At1VkColorWriteMask_Blue;
        if(alpha)target.writeMask=At1VkColorWriteMask_All;
        auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
        fragment.module=module;fragment.entryPoint=entry_point;
        fragment.targetCount=1;fragment.targets=&target;descriptor.fragment=&fragment;
        const At1VkDescriptorSetLayoutEntry entries[]{
            {1,At1VkShaderStage_Fragment,source_type},
            {2,At1VkShaderStage_Vertex|At1VkShaderStage_Fragment,At1VkDescriptor_StorageBuffer},
        };
        pipeline=create_pipeline(descriptor,entries,layout);
    }
public:
    using SurfaceResize::Chart;
    using SurfaceResize::Attachments;
    using SurfaceResize::draw;
    using SurfaceResize::restore;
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
        if(device_==device && rgb_pipeline_ && rgb_words_pipeline_ && band_pipeline_)return;
        reset();
        try {
            SurfaceResize::prepare(device);
            descriptors::Shader rgb(at1VkLoadShaderProgram(device,At1VkShaderProgram_SurfaceRgb),at1VkShaderModuleRelease);
            if(!rgb)throw std::runtime_error("Cannot load native RGB surface upload");
            initialize_rgb(rgb.get(),rgb_pipeline_,rgb_layout_,{"fragment",8},At1VkDescriptor_SampledImage);
            initialize_rgb(rgb.get(),band_pipeline_,band_layout_,{"fragment",8},At1VkDescriptor_SampledImage,true);
            initialize_rgb(rgb.get(),rgb_words_pipeline_,rgb_words_layout_,{"words",5},At1VkDescriptor_StorageBuffer);
        } catch(...) {reset();throw;}
    }
    void reset() {
        SurfaceResize::reset();
        for(auto &projection:projections_) {
            if(projection.slice.buffer)at1VkBufferRelease(projection.slice.buffer);
            projection={};
        }
        for(auto *pipeline:{&rgb_pipeline_,&rgb_words_pipeline_,&band_pipeline_})
            if(*pipeline)at1VkRenderPipelineRelease(std::exchange(*pipeline,nullptr));
        for(auto *layout:{&rgb_layout_,&rgb_words_layout_,&band_layout_})
            if(*layout)at1VkDescriptorSetLayoutRelease(std::exchange(*layout,nullptr));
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
};
}
