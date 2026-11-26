#include "at1/wgpu_effect.hpp"
#include <webgpu/wgpu.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <vector>

namespace gpu=at1::wgpu_scene;
namespace author=at1::effect_author;
using Pixel=at1::hse_source::Pixel;
namespace {
unsigned textures{}, refuse_texture{};
}
extern "C" WGPUTexture __real_wgpuDeviceCreateTexture(WGPUDevice,const WGPUTextureDescriptor *);
extern "C" WGPUTexture __wrap_wgpuDeviceCreateTexture(WGPUDevice d,const WGPUTextureDescriptor *desc) {
    if (++textures==refuse_texture) return nullptr;
    return __real_wgpuDeviceCreateTexture(d,desc);
}
namespace {
constexpr unsigned width=8,height=8;
struct Context {
    WGPUInstance instance=wgpuCreateInstance(nullptr);
    WGPUAdapter adapter{};
    WGPUDevice device{};
    WGPUQueue queue{};
    std::atomic_uint errors{};
    Context() {
        assert(instance);
        auto options=WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
        options.backendType=WGPUBackendType_Vulkan;
        auto acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        acb.mode=WGPUCallbackMode_AllowProcessEvents; acb.userdata1=&adapter;
        acb.callback=[](WGPURequestAdapterStatus s,WGPUAdapter a,WGPUStringView msg,void *p,void*) {
            if (s!=WGPURequestAdapterStatus_Success) std::cerr.write(msg.data,msg.length)<<'\n';
            assert(s==WGPURequestAdapterStatus_Success); *static_cast<WGPUAdapter *>(p)=a;
        };
        wgpuInstanceRequestAdapter(instance,&options,acb);
        while (!adapter) wgpuInstanceProcessEvents(instance);
        auto dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
        dcb.mode=WGPUCallbackMode_AllowProcessEvents; dcb.userdata1=&device;
        dcb.callback=[](WGPURequestDeviceStatus s,WGPUDevice d,WGPUStringView msg,void *p,void*) {
            if (s!=WGPURequestDeviceStatus_Success) std::cerr.write(msg.data,msg.length)<<'\n';
            assert(s==WGPURequestDeviceStatus_Success); *static_cast<WGPUDevice *>(p)=d;
        };
        auto desc=WGPU_DEVICE_DESCRIPTOR_INIT;
        desc.uncapturedErrorCallbackInfo.userdata1=&errors;
        desc.uncapturedErrorCallbackInfo.callback=[](const WGPUDevice*,WGPUErrorType,WGPUStringView msg,void *p,void*) {
            ++*static_cast<std::atomic_uint *>(p); std::cerr.write(msg.data,msg.length)<<'\n';
        };
        wgpuAdapterRequestDevice(adapter,&desc,dcb);
        while (!device) wgpuInstanceProcessEvents(instance);
        queue=wgpuDeviceGetQueue(device); assert(queue);
    }
    ~Context() {
        wgpuDevicePoll(device,true,nullptr); assert(!errors);
        wgpuQueueRelease(queue); wgpuDeviceRelease(device);
        wgpuAdapterRelease(adapter); wgpuInstanceRelease(instance);
    }
};
struct Target {
    WGPUTexture color{},depth{};
    WGPUTextureView cv{},dv{};
    Target(WGPUDevice device) {
        auto d=WGPU_TEXTURE_DESCRIPTOR_INIT;
        d.size={width,height,1}; d.format=gpu::Painter::color_format;
        d.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc|WGPUTextureUsage_TextureBinding;
        color=wgpuDeviceCreateTexture(device,&d); assert(color);
        d.format=gpu::Painter::depth_format;
        d.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc;
        depth=wgpuDeviceCreateTexture(device,&d); assert(depth);
        cv=wgpuTextureCreateView(color,nullptr); dv=wgpuTextureCreateView(depth,nullptr); assert(cv && dv);
    }
    ~Target() {
        wgpuTextureViewRelease(cv); wgpuTextureViewRelease(dv);
        wgpuTextureRelease(color); wgpuTextureRelease(depth);
    }
    gpu::EffectTarget view() const { return {cv,dv,nullptr,width,height,255}; }
};
struct Pixels { std::vector<Pixel> color; std::vector<float> depth; };
Pixels read(Context &c,const Target &t,WGPUCommandEncoder encoder) {
    constexpr unsigned pitch=256,plane=pitch*height;
    auto d=WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size=2*plane; d.usage=WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst;
    const auto b=wgpuDeviceCreateBuffer(c.device,&d); assert(b);
    auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    to.buffer=b; to.layout.bytesPerRow=pitch;
    const WGPUExtent3D extent{width,height,1};
    from.texture=t.color;
    wgpuCommandEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
    from.texture=t.depth; from.aspect=WGPUTextureAspect_DepthOnly; to.layout.offset=plane;
    wgpuCommandEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr); assert(commands);
    wgpuQueueSubmit(c.queue,1,&commands);
    std::atomic_int mapped{};
    auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode=WGPUCallbackMode_AllowSpontaneous; cb.userdata1=&mapped;
    cb.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *p,void*) {
        *static_cast<std::atomic_int *>(p)=s==WGPUMapAsyncStatus_Success?1:-1;
    };
    wgpuBufferMapAsync(b,WGPUMapMode_Read,0,d.size,cb);
    while (!mapped) wgpuDevicePoll(c.device,true,nullptr);
    assert(mapped==1 && !c.errors);
    const auto *raw=static_cast<const std::byte *>(wgpuBufferGetConstMappedRange(b,0,d.size)); assert(raw);
    Pixels result{std::vector<Pixel>(width*height),std::vector<float>(width*height)};
    for (unsigned y=0;y<height;++y) {
        std::memcpy(result.color.data()+y*width,raw+y*pitch,width*sizeof(Pixel));
        std::memcpy(result.depth.data()+y*width,raw+plane+y*pitch,width*sizeof(float));
    }
    wgpuBufferUnmap(b); wgpuBufferRelease(b); wgpuCommandBufferRelease(commands);
    return result;
}
std::array<author::SpriteVertex,4> corners(unsigned texture_width=1) {
    return {{{0,0,100,0,0},{width*16,0,100,int(texture_width*16),0},
             {0,height*16,100,0,16},{width*16,height*16,100,int(texture_width*16),16}}};
}
author::Group mask(unsigned alpha,Pixel tint={255,255,255,255},bool half=false) {
    author::Group g;
    g.surfaces={{{0,0,width,height}},{{0,0,width,height}}};
    const auto image=std::make_shared<author::RgbaImage>(author::RgbaImage{
        half?2u:1u,1,half ? std::vector<Pixel>{{0,0,0,255},{0,0,0,0}} : std::vector<Pixel>{{0,0,0,255}}});
    g.images.push_back({7,author::Image::Rgba{image},1,false});
    g.passes.emplace_back(author::Clear{1,{}});
    g.passes.emplace_back(author::ImageQuad{1,7,corners(image->width),{}, {}});
    author::SurfaceDraw draw;
    draw.source=1;
    draw.material.blend=author::Material::Blend::coverage_source_over_rgb;
    draw.material.tint={tint[0]/255.f,tint[1]/255.f,tint[2]/255.f,alpha/128.f};
    draw.quads.push_back({{{{0,0,100,0,0},{width*16,0,100,width*16,0},
                           {0,height*16,100,0,height*16},{width*16,height*16,100,width*16,height*16}}},false});
    g.passes.emplace_back(std::move(draw));
    return g;
}
Pixel blended(Pixel destination,Pixel source,unsigned alpha) {
    // Independent integer oracle: signed division must round down, including
    // negative color deltas. The destination's alpha channel is never written.
    for (unsigned i=0;i<3;++i) {
        const int n=(int(source[i])-destination[i])*int(alpha);
        const int term=n>=0?n/128:-((-n+127)/128);
        destination[i]=static_cast<std::uint8_t>(std::clamp(int(destination[i])+term,0,255));
    }
    return destination;
}
Pixels run(Context &c,gpu::EffectRenderer &renderer,const author::Group &g,Pixel base,
           unsigned repeats=1,bool refuse_snapshot=false,float aperture=1.f) {
    const Target target(c.device);
    gpu::Painter clear; assert(clear.init(c.device,gpu::NearDepth::large));
    const auto initialize=[&](WGPUCommandEncoder encoder) {
        assert(clear.encode(encoder,{target.cv,target.dv,WGPULoadOp_Clear,
            {base[0]/255.,base[1]/255.,base[2]/255.,base[3]/255.}},nullptr,0,{}));
    };
    if (refuse_snapshot) {
        // Establish the scene before admission. A later clear would conceal
        // an accidental target write during failed resource preparation.
        const auto encoder=wgpuDeviceCreateCommandEncoder(c.device,nullptr); assert(encoder);
        initialize(encoder);
        const auto commands=wgpuCommandEncoderFinish(encoder,nullptr); assert(commands);
        wgpuQueueSubmit(c.queue,1,&commands);
        wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder);
    }
    if (refuse_snapshot) refuse_texture=textures+4; // image, scratch color/depth, then snapshot color
    std::vector<std::unique_ptr<gpu::EffectRenderer::Recording>> owned;
    std::vector<const gpu::EffectRenderer::Recording *> ordered;
    for (unsigned i=0;i<repeats;++i) {
        auto view=target.view(); view.x_scale=aperture;
        auto recording=renderer.prepare(g,view,{0,255,255});
        if (refuse_snapshot) { assert(!recording && textures==refuse_texture); break; }
        assert(recording); ordered.push_back(recording.get()); owned.push_back(std::move(recording));
    }
    refuse_texture=0;
    const auto encoder=wgpuDeviceCreateCommandEncoder(c.device,nullptr); assert(encoder);
    if (!refuse_snapshot) initialize(encoder);
    if (!ordered.empty()) assert(renderer.record_batch(encoder,ordered));
    auto output=read(c,target,encoder);
    wgpuCommandEncoderRelease(encoder);
    return output;
}
void expect(const Pixels &p,Pixel left,Pixel right,float left_depth=0,float right_depth=0) {
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const auto want=x<width/2?left:right;
        if (p.color[y*width+x]!=want) {
            std::cerr<<"pixel "<<x<<','<<y<<" got";
            for (auto v:p.color[y*width+x]) std::cerr<<' '<<unsigned(v);
            std::cerr<<" expected"; for (auto v:want) std::cerr<<' '<<unsigned(v); std::cerr<<'\n';
            std::abort();
        }
        assert(p.depth[y*width+x]==(x<width/2?left_depth:right_depth));
    }
}
void exercise_composition(Context &c) {
    gpu::EffectRenderer renderer; assert(renderer.init(c.device,c.queue,gpu::NearDepth::large));
    constexpr Pixel base{130,170,20,77}, white{255,255,255,255}, color{64,192,128,255};
    expect(run(c,renderer,mask(64,white,true),base),blended(base,white,64),base);
    for (const auto alpha:{0u,1u,64u,127u,128u,129u,192u,255u}) {
        const auto expected=blended(base,color,alpha);
        expect(run(c,renderer,mask(alpha,color),base),expected,expected);
    }
    auto overlapping=mask(64,color);
    auto &draw=std::get<author::SurfaceDraw>(overlapping.passes.back());
    draw.quads.push_back(draw.quads.front());
    const auto twice=blended(blended(base,color,64),color,64);
    expect(run(c,renderer,overlapping,base),twice,twice);
    // Prepared groups reuse scratch attachments but must snapshot destination
    // only at execution, after the immediately preceding group has finished.
    expect(run(c,renderer,mask(64,color),base,2),twice,twice);
    auto clipped=mask(64,color);
    std::get<author::SurfaceDraw>(clipped.passes.back()).scissor=author::Scissor{0,0,width/2-1,height-1};
    expect(run(c,renderer,clipped,base),blended(base,color,64),base);
    auto half_quad=mask(64,color);
    for (auto &v:std::get<author::SurfaceDraw>(half_quad.passes.back()).quads.front().vertices) v.x16/=2;
    expect(run(c,renderer,half_quad,base),blended(base,color,64),base);
    const auto wide=run(c,renderer,half_quad,base,1,false,.75f);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        assert(wide.color[y*width+x]==(x>=1 && x<4 ? blended(base,color,64) : base));
        assert(wide.depth[y*width+x]==0);
    }
    auto tested=mask(64,color);
    std::get<author::SurfaceDraw>(tested.passes.back()).material.alpha={author::Material::AlphaCompare::greater,64};
    expect(run(c,renderer,tested,base),base,base);
    auto writes=mask(64,color);
    std::get<author::SurfaceDraw>(writes.passes.back()).material.depth_write=true;
    expect(run(c,renderer,writes,base),blended(base,color,64),blended(base,color,64),100/256.f,100/256.f);
    auto occluded=mask(64,color);
    constexpr Pixel foreground{50,20,220,255};
    const auto foreground_image=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{foreground}});
    occluded.images.push_back({8,author::Image::Rgba{foreground_image},1,false});
    auto nearer=corners();
    for (auto &v:nearer) { v.x16/=2; v.z=200; }
    author::Material write_depth;
    write_depth.depth_write=true;
    occluded.passes.insert(occluded.passes.begin(),author::ImageQuad{0,8,nearer,write_depth,{}});
    expect(run(c,renderer,occluded,base),foreground,blended(base,color,64),200/256.f,0);
    gpu::EffectRenderer refusing; assert(refusing.init(c.device,c.queue,gpu::NearDepth::large));
    expect(run(c,refusing,mask(64,color),base,1,true),base,base);
}
void exercise_part_alpha(Context &c) {
    gpu::EffectRenderer renderer; assert(renderer.init(c.device,c.queue,gpu::NearDepth::large));
    auto image=std::make_shared<at1::hse_source::IndexedImage>();
    image->indices.resize(256*256,1); image->palette[1]=0x801f; // opaque red, including the alpha bit
    for (const auto alpha:{0u,63u,127u,128u}) {
        author::Group g;
        g.surfaces={{{0,0,width,height}}};
        g.images.push_back({1,author::Image::Indexed{image},1,false});
        author::HseDraw draw{0,{},{{0,-8}},100,{},0,{}};
        draw.material.tint[3]=alpha/128.f;
        // Mixed source flags: full, partial, and strongest fade. Both part
        // order and low flag bits are deliberately independent of image ID.
        for (unsigned x=0;x<width;++x) {
            const unsigned flags=x<2?0u:x<4?512u:x<6?1016u:1023u;
            draw.pose.parts.push_back({.flags=flags,.image=1,.width=1,.height=height,
                .x=static_cast<std::int16_t>(128+x),.y=128,.x_scale=4096,.y_scale=4096});
        }
        g.passes.emplace_back(draw);
        const auto output=run(c,renderer,g,{0,0,0,255});
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const auto flags=draw.pose.parts[x].flags;
            const unsigned part=alpha*(128-((flags&1023)/8))/128;
            const auto red=static_cast<std::uint8_t>((255*part+64)/128);
            assert((output.color[y*width+x]==Pixel{red,0,0,255}));
            assert(output.depth[y*width+x]==0);
        }
    }
}
void exercise_replaced_alpha(Context &c) {
    gpu::EffectRenderer renderer; assert(renderer.init(c.device,c.queue,gpu::NearDepth::large));
    auto image=std::make_shared<at1::hse_source::IndexedImage>();
    image->palette[1]=0x8000; // covered black is distinct from the clear word
    image->palette[2]=0x801f;
    image->palette[3]=0x03e0; // either nonzero palette-alpha class is opaque
    image->palette[4]=0x8001; // smallest nonzero color in the current source path
    image->indices.resize(256*256);
    constexpr std::array<std::uint8_t,8> lower{1,1,2,2,0,0,3,4}, upper{0,1,0,1,0,1,2,0};
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        image->indices[y*256+x]=lower[x];
        image->indices[y*256+width+x]=upper[x];
    }
    author::Group g;
    g.surfaces={{{0,0,width,height}},{{0,0,width,height}}};
    g.images.push_back({1,author::Image::Indexed{image},1,false});
    g.passes.emplace_back(author::Clear{1,{}});
    for (unsigned layer=0;layer<2;++layer) {
        author::HseDraw draw{1,{},{{0,-8}},100,{},0,{}};
        draw.material.blend=author::Material::Blend::source_over_replace_alpha;
        draw.pose.parts.push_back({.image=1,.u=static_cast<std::uint16_t>(layer*width),
            .width=width,.height=height,.x=128,.y=128,.x_scale=4096,.y_scale=4096});
        g.passes.emplace_back(std::move(draw));
    }
    auto consumer=std::get<author::SurfaceDraw>(mask(64).passes.back());
    consumer.material.coverage=author::Material::Coverage::nonzero_color_or_alpha;
    g.passes.emplace_back(std::move(consumer));
    constexpr Pixel base{30,80,120,93},white{255,255,255,255};
    const auto output=run(c,renderer,g,base);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        // Independent packed-word oracle: opaque source replaces RGB; a
        // transparent source retains RGB but still replaces the alpha bit.
        const auto first=image->palette[lower[x]], last=image->palette[upper[x]];
        const unsigned packed=(last ? last&0x7fff : first&0x7fff) | (last ? 0x8000 : 0);
        assert(output.color[y*width+x]==(packed ? blended(base,white,64) : base));
        assert(output.depth[y*width+x]==0);
    }
    for (const auto blend:{author::Material::Blend::source_over,author::Material::Blend::additive}) {
        auto ordinary=g;
        auto &material=std::get<author::SurfaceDraw>(ordinary.passes.back()).material;
        material.blend=blend;
        const auto actual=run(c,renderer,ordinary,base);
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const auto first=image->palette[lower[x]],last=image->palette[upper[x]];
            const unsigned rgb=(last ? last : first)&0x7fff;
            const bool covered=rgb || last;
            Pixel expected=base;
            if (covered) {
                for (unsigned channel=0;channel<3;++channel) {
                    const auto component=(rgb>>(5*channel))&31;
                    const auto source=(component<<3)|(component>>2);
                    const auto destination=blend==author::Material::Blend::additive ? base[channel]*128 : base[channel]*64;
                    expected[channel]=static_cast<std::uint8_t>(std::min(255u,(source*64+destination+64)/128));
                }
                expected[3]=(255+base[3]+1)/2;
            }
            assert(actual.color[y*width+x]==expected);
            assert(actual.depth[y*width+x]==0);
        }
    }
    // Ordinary source-over retains its previous alpha; the new write rule
    // applies only when the producer explicitly selects it.
    for (auto &pass:g.passes) if (auto *draw=std::get_if<author::HseDraw>(&pass))
        draw->material.blend=author::Material::Blend::source_over;
    std::get<author::SurfaceDraw>(g.passes.back()).material.coverage=author::Material::Coverage::alpha;
    const auto previous=run(c,renderer,g,base);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
        assert(previous.color[y*width+x]==((lower[x] || upper[x]) ? blended(base,white,64) : base));
}

Pixel packed_pixel(std::uint16_t word) {
    return {std::uint8_t((word&31)<<3),std::uint8_t(((word>>5)&31)<<3),
            std::uint8_t(((word>>10)&31)<<3),std::uint8_t(word&0x8000 ? 255 : 0)};
}
std::uint16_t packed_write(std::uint16_t destination,std::uint16_t source,unsigned alpha) {
    // Independent packed-word producer. A zero texture word clears source
    // alpha, while either nonzero palette-alpha class uses TEXA=128. Every
    // write truncates the blended RGB to five bits, even when alpha is zero.
    if (!source) alpha=0;
    const auto color=blended(packed_pixel(destination),packed_pixel(source),alpha);
    return std::uint16_t((color[0]>>3)|((color[1]>>3)<<5)|((color[2]>>3)<<10)|
                         (alpha>=128 ? 0x8000 : 0));
}
void exercise_faded_packed_parts(Context &c) {
    gpu::EffectRenderer renderer; assert(renderer.init(c.device,c.queue,gpu::NearDepth::large));
    auto image=std::make_shared<at1::hse_source::IndexedImage>();
    image->indices.resize(256*256);
    image->palette[1]=0x8000; image->palette[2]=0x801f; image->palette[3]=0x03e0;
    image->palette[4]=0x8001; image->palette[5]=0x7c00; image->palette[6]=0x8421;
    constexpr std::array<std::array<unsigned,width>,3> rows{{
        {{4,1,2,3,4,6,5,2}},{{4,0,0,1,4,2,6,3}},{{4,0,0,0,4,0,0,4}}}};
    constexpr std::array<std::array<unsigned,width>,3> flags{{
        {{512,0,0,256,1016,512,8,0}},{{512,0,0,512,1016,1016,512,0}},{{512,0,0,0,1016,0,0,1016}}}};
    for (unsigned layer=0;layer<rows.size();++layer)
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
            image->indices[y*256+layer*width+x]=rows[layer][x];
    for (const unsigned actor_alpha:{83u,128u}) {
        author::Group g;
        g.surfaces={{{0,0,width,height},author::Surface::Encoding::rgb5a1}};
        author::Image atlas{1,author::Image::Indexed{image}};
        atlas.sampling=author::Image::Sampling::straight_coverage;
        atlas.precision=author::Image::Precision::rgb5;
        g.images.push_back(atlas);
        std::array<std::uint16_t,width> packed{};
        std::array<Pixel,width> unquantized{};
        for (unsigned layer=0;layer<rows.size();++layer) {
            author::HseDraw draw{0,{},{{0,-8}},100,{},0,{}};
            draw.material.blend=author::Material::Blend::source_over_replace_alpha;
            draw.material.tint[3]=actor_alpha/128.f;
            for (unsigned x=0;x<width;++x) {
                draw.pose.parts.push_back({.flags=flags[layer][x],.image=1,
                    .u=std::uint16_t(layer*width+x),.width=1,.height=height,
                    .x=std::int16_t(128+x),.y=128,.x_scale=4096,.y_scale=4096});
                const unsigned alpha=actor_alpha*(128-((flags[layer][x]&1023)/8))/128;
                const auto word=image->palette[rows[layer][x]];
                packed[x]=packed_write(packed[x],word,alpha);
                unquantized[x]=blended(unquantized[x],packed_pixel(word),word ? alpha : 0);
                unquantized[x][3]=word && alpha>=128 ? 255 : 0;
            }
            g.passes.emplace_back(std::move(draw));
        }
        const auto produced=run(c,renderer,g,{});
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            assert(produced.color[y*width+x]==packed_pixel(packed[x]));
            assert(produced.depth[y*width+x]==0);
        }
        assert(packed[0]==0 && unquantized[0]!=Pixel{}); // accumulated fractional color is false coverage
        assert(packed[1]==0 && packed[2]!=0 && !(packed[2]&0x8000)); // black erased, colored history retained

        // Exercise the native consumer too: derive its mask from the packed
        // result, including color that survived a zero-alpha replacement.
        g.surfaces.insert(g.surfaces.begin(),author::Surface{{0,0,width,height}});
        for (auto &pass:g.passes) std::get<author::HseDraw>(pass).target=1;
        g.passes.insert(g.passes.begin(),author::Clear{1,{}});
        auto consumer=std::get<author::SurfaceDraw>(mask(64).passes.back());
        consumer.material.coverage=author::Material::Coverage::nonzero_color_or_alpha;
        g.passes.emplace_back(consumer);
        constexpr Pixel base{30,80,120,93},white{255,255,255,255};
        const auto consumed=run(c,renderer,g,base);
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            assert(consumed.color[y*width+x]==(packed[x] ? blended(base,white,64) : base));
            assert(consumed.depth[y*width+x]==0);
        }
    }
}
void exercise_rgb_target(Context &c) {
    gpu::EffectRenderer renderer; assert(renderer.init(c.device,c.queue,gpu::NearDepth::large));
    auto image=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{{248,8,24,255}}});
    author::Group g;
    g.surfaces={{{0,0,width,height},author::Surface::Encoding::rgb8}};
    g.images.push_back({1,author::Image::Rgba{image}});
    author::ImageQuad draw{0,1,corners(),{}, {}};
    draw.material.blend=author::Material::Blend::source_over_replace_alpha;
    draw.material.tint[3]=83/128.f;
    g.passes.emplace_back(draw);
    constexpr Pixel base{40,64,88,93},source{248,8,24,255};
    const auto expected=blended(base,source,83);
    expect(run(c,renderer,g,base),expected,expected);
    for (const auto date:{author::Material::DestinationAlpha::zero,author::Material::DestinationAlpha::one}) {
        std::get<author::ImageQuad>(g.passes.back()).material.destination_alpha=date;
        expect(run(c,renderer,g,base),base,base); // no alpha bit exists in an RGB-only target
    }
    g.surfaces[0].encoding=author::Surface::Encoding::rgba8_alpha128;
    auto &first=std::get<author::ImageQuad>(g.passes.front());
    first.material.destination_alpha=author::Material::DestinationAlpha::always;
    auto raw_expected=expected; raw_expected[3]=83;
    expect(run(c,renderer,g,base),raw_expected,raw_expected);
    const auto blue=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{{8,24,248,255}}});
    g.images.push_back({2,author::Image::Rgba{blue}});
    author::ImageQuad second{0,2,corners(),{}, {}};
    second.material.blend=author::Material::Blend::source_over_replace_alpha;
    g.passes.emplace_back(second);
    for (const unsigned alpha:{83u,128u}) {
        std::get<author::ImageQuad>(g.passes.front()).material.tint[3]=alpha/128.f;
        auto previous=blended(base,source,alpha); previous[3]=alpha;
        for (const auto date:{author::Material::DestinationAlpha::zero,author::Material::DestinationAlpha::one}) {
            std::get<author::ImageQuad>(g.passes.back()).material.destination_alpha=date;
            const auto selected=(alpha>=128)==(date==author::Material::DestinationAlpha::one);
            const auto wanted=selected ? Pixel{8,24,248,128} : previous;
            expect(run(c,renderer,g,base),wanted,wanted);
        }
    }
}
} // namespace
int main() {
    Context context;
    exercise_composition(context);
    exercise_part_alpha(context);
    exercise_replaced_alpha(context);
    exercise_faded_packed_parts(context);
    exercise_rgb_target(context);
    std::cout<<"native coverage composition: black coverage, signed opacity, order, scissor, depth, refusal; HSE fades, packed overlapping writes, RGB-only target and alpha replacement: PASS\n";
}
