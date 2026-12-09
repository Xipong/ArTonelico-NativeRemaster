#include "at1/vulkan_effect.hpp"
#include <at1/vulkan.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <vector>

namespace gpu=at1::vulkan_scene;
namespace author=at1::effect_author;
using Pixel=at1::hse_source::Pixel;
namespace {
unsigned textures{}, refuse_texture{},render_passes{},local_passes{},copies{},copied_texels{};
bool sample_only{};
At1VkTexture tested_target{};
}
extern "C" At1VkTexture __real_at1VkDeviceCreateTexture(At1VkDevice,const At1VkTextureDescriptor *);
extern "C" At1VkTexture __wrap_at1VkDeviceCreateTexture(At1VkDevice d,const At1VkTextureDescriptor *desc) {
    if (++textures==refuse_texture) return nullptr;
    return __real_at1VkDeviceCreateTexture(d,desc);
}
extern "C" At1VkTextureUsage __real_at1VkTextureGetUsage(At1VkTexture);
extern "C" At1VkTextureUsage __wrap_at1VkTextureGetUsage(At1VkTexture texture) {
    const auto usage=__real_at1VkTextureGetUsage(texture);
    // Keep readback available while exercising the sampled-only import contract.
    return sample_only && texture==tested_target ? usage & ~At1VkTextureUsage_CopySrc : usage;
}
extern "C" At1VkRenderPass __real_at1VkEncoderBeginRenderPass(At1VkEncoder,const At1VkRenderPassDescriptor *);
extern "C" At1VkRenderPass __wrap_at1VkEncoderBeginRenderPass(At1VkEncoder e,const At1VkRenderPassDescriptor *d) {
    ++render_passes;
    return __real_at1VkEncoderBeginRenderPass(e,d);
}
extern "C" At1VkRenderPass __real_at1VkEncoderBeginColorInputPass(At1VkEncoder,const At1VkRenderPassDescriptor *);
extern "C" At1VkRenderPass __wrap_at1VkEncoderBeginColorInputPass(At1VkEncoder e,const At1VkRenderPassDescriptor *d) {
    ++local_passes;
    return __real_at1VkEncoderBeginColorInputPass(e,d);
}
extern "C" void __real_at1VkEncoderCopyTextureToTexture(At1VkEncoder,const At1VkTexelCopyTextureInfo *,
    const At1VkTexelCopyTextureInfo *,const At1VkExtent3D *);
extern "C" void __wrap_at1VkEncoderCopyTextureToTexture(At1VkEncoder e,const At1VkTexelCopyTextureInfo *from,
    const At1VkTexelCopyTextureInfo *to,const At1VkExtent3D *size) {
    ++copies;copied_texels+=size->width*size->height;
    __real_at1VkEncoderCopyTextureToTexture(e,from,to,size);
}
namespace {
constexpr unsigned width=8,height=8;
struct Context {
    At1VkInstance instance=at1VkCreateInstance(nullptr);

    At1VkDevice device{};
    At1VkDevice queue{};
    std::atomic_uint errors{};
    gpu::Painter clear;
    Context() {
        assert(instance);

        auto desc=AT1_VK_DEVICE_DESCRIPTOR_INIT;
        desc.uncapturedErrorCallbackInfo.userdata1=&errors;
        desc.uncapturedErrorCallbackInfo.callback=[](At1VkDevice ,At1VkErrorType,At1VkStringView msg,void *p) {
            ++*static_cast<std::atomic_uint *>(p); std::cerr.write(msg.data,msg.length)<<'\n';
        };
        device = at1VkCreateDevice(instance,&desc);
        assert(device);
        queue=device; assert(queue);
        assert(clear.init(device,gpu::NearDepth::large));
    }
    ~Context() {
        clear.reset();
        at1VkDevicePoll(device,true,nullptr); assert(!errors);
         at1VkDeviceRelease(device);
         at1VkInstanceRelease(instance);
    }
};
struct Target {
    At1VkTexture color{},depth{};
    At1VkTexture cv{},dv{};
    unsigned w{}, h{};
    Target(At1VkDevice device,unsigned w=width,unsigned h=height,bool local_color=false) : w(w), h(h) {
        auto d=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
        d.size={w,h,1}; d.format=gpu::Painter::color_format;
        d.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc|At1VkTextureUsage_TextureBinding;
        if (local_color) d.usage|=At1VkTextureUsage_InputAttachment;
        color=at1VkDeviceCreateTexture(device,&d); assert(color);
        d.format=gpu::Painter::depth_format;
        d.usage=At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_CopySrc;
        depth=at1VkDeviceCreateTexture(device,&d); assert(depth);
        cv=at1VkTextureAddRef(color); dv=at1VkTextureAddRef(depth); assert(cv && dv);
    }
    ~Target() {
        at1VkTextureRelease(cv); at1VkTextureRelease(dv);
        at1VkTextureRelease(color); at1VkTextureRelease(depth);
    }
    gpu::EffectTarget view() const { return {cv,dv,nullptr,w,h,255}; }
};
struct Pixels { std::vector<Pixel> color; std::vector<float> depth; };
Pixels read(Context &c,const Target &t,At1VkEncoder encoder) {
    constexpr unsigned pitch=256,plane=pitch*height;
    auto d=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    d.size=2*plane; d.usage=At1VkBufferUsage_CopyDst;d.memory=At1VkMemory_Readback;
    const auto b=at1VkDeviceCreateBuffer(c.device,&d); assert(b);
    auto from=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    auto to=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
    to.buffer=b; to.layout.bytesPerRow=pitch;
    const At1VkExtent3D extent{width,height,1};
    from.texture=t.color;
    at1VkEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
    from.texture=t.depth; from.aspect=At1VkTextureAspect_DepthOnly; to.layout.offset=plane;
    at1VkEncoderCopyTextureToBuffer(encoder,&from,&to,&extent);
    const auto commands=at1VkEncoderFinish(encoder); assert(commands);
    const auto producing=at1VkSubmit(c.queue,1,&commands);
    assert(producing && at1VkDevicePoll(c.device,true,&producing));
    assert(at1VkBufferInvalidate(b,0,d.size));
    const auto *raw=static_cast<const std::byte *>(at1VkBufferHostPointer(b)); assert(raw);
    Pixels result{std::vector<Pixel>(width*height),std::vector<float>(width*height)};
    for (unsigned y=0;y<height;++y) {
        std::memcpy(result.color.data()+y*width,raw+y*pitch,width*sizeof(Pixel));
        std::memcpy(result.depth.data()+y*width,raw+plane+y*pitch,width*sizeof(float));
    }
    at1VkBufferRelease(b); at1VkCommandBufferRelease(commands);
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
           unsigned repeats=1,bool refuse_snapshot=false,float aperture=1.f,bool replace_cached=false,bool local_color=false) {
    const Target target(c.device,width,height,local_color);
    const auto initialize=[&](At1VkEncoder encoder) {
        assert(c.clear.encode(encoder,{target.cv,target.dv,At1VkLoadOp_Clear,
            {base[0]/255.,base[1]/255.,base[2]/255.,base[3]/255.}},nullptr,0,{}));
    };
    if (refuse_snapshot) {
        // Establish the scene before admission. A later clear would conceal
        // an accidental target write during failed resource preparation.
        const auto encoder=at1VkBeginEncoding(c.device); assert(encoder);
        initialize(encoder);
        const auto commands=at1VkEncoderFinish(encoder); assert(commands);
        at1VkSubmit(c.queue,1,&commands);
        at1VkCommandBufferRelease(commands); at1VkEncoderRelease(encoder);
    }
    if (refuse_snapshot) refuse_texture=textures+1; // fail the next real texture request
    std::vector<std::unique_ptr<gpu::EffectRenderer::Recording>> owned;
    std::vector<const gpu::EffectRenderer::Recording *> ordered;
    for (unsigned i=0;i<repeats;++i) {
        auto view=target.view(); view.x_scale=aperture;
        auto recording=renderer.prepare(g,view,{0,255,255});
        if (refuse_snapshot) { assert(!recording); break; }
        assert(recording); ordered.push_back(recording.get()); owned.push_back(std::move(recording));
    }
    if (replace_cached) {
        // Replace both cache slots while the earlier recording is still live.
        // The older pass and both of its bindings must survive this prepare.
        const Target other(c.device,width*2,height*2);
        const auto replacement=renderer.prepare(g,other.view(),{0,255,255});
        assert(replacement);
    }
    refuse_texture=0;
    const auto encoder=at1VkBeginEncoding(c.device); assert(encoder);
    if (!refuse_snapshot) initialize(encoder);
    tested_target=target.color;
    render_passes=local_passes=copies=copied_texels=0;
    if (!ordered.empty()) assert(renderer.record_batch(encoder,ordered));
    tested_target=nullptr;
    auto output=read(c,target,encoder);
    at1VkEncoderRelease(encoder);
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
    gpu::EffectRenderer renderer; assert(renderer.init(c.device,gpu::NearDepth::large));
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
    expect(run(c,renderer,overlapping,base,1,false,1.f,true),twice,twice);
    // Prepared groups reuse scratch attachments but must snapshot destination
    // only at execution, after the immediately preceding group has finished.
    expect(run(c,renderer,mask(64,color),base,2),twice,twice);
    auto clipped=mask(64,color);
    std::get<author::SurfaceDraw>(clipped.passes.back()).scissor=author::Scissor{0,0,width/2-1,height-1};
    sample_only=true;
    expect(run(c,renderer,clipped,base),blended(base,color,64),base);
    const auto sampled_passes=render_passes;
    assert(!copies);
    sample_only=false;
    expect(run(c,renderer,clipped,base),blended(base,color,64),base);
    assert(copies==1 && copied_texels==width/2*height && render_passes+1==sampled_passes);
    std::cout<<"HSE clipped coverage: "<<sampled_passes<<" raster passes -> "<<render_passes
             <<" plus one "<<copied_texels<<"-texel transfer\n";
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
    gpu::EffectRenderer refusing; assert(refusing.init(c.device,gpu::NearDepth::large));
    expect(run(c,refusing,mask(64,color),base,1,true),base,base);
}
author::Group resident_mask(unsigned alpha,Pixel tint) {
    auto group=mask(alpha,tint);
    auto &draw=std::get<author::SurfaceDraw>(group.passes.back());
    draw.quads.clear();
    auto &instance=draw.resident.emplace(author::SurfaceDraw::Source{}).transform;
    instance.rectangle=true;
    instance.x={4,4,0,100};
    instance.y={4,0,4,0};
    instance.uv16={0,0,width*16,height*16};
    for (auto *matrix:{&instance.model,&instance.view,&instance.projection}) {
        for (unsigned i=0;i<4;++i) (*matrix)[i][i]=1;
    }
    return group;
}
void exercise_local_coverage(Context &c) {
    if (!at1VkDeviceHasFeature(c.device,At1VkFeatureName_OrderedColorAttachmentRead)) {
        std::cout<<"Ordered color attachments unavailable\n";
        return;
    }
    gpu::EffectRenderer renderer;
    assert(renderer.init(c.device,gpu::NearDepth::large));
    const auto record=[&](const author::Group &group,bool local) {
        return run(c,renderer,group,{130,170,20,77},1,false,1.f,false,local);
    };
    const auto compare=[&](const author::Group &g,unsigned expected_copies,unsigned expected_local) {
        const auto snapshot=record(g,false);
        assert(copies==expected_copies && !local_passes);
        const auto transferred=copied_texels;
        const auto attachment=record(g,true);
        assert(attachment.color==snapshot.color && attachment.depth==snapshot.depth);
        assert(local_passes==expected_local && copies==(expected_local ? 0u : expected_copies));
        if (expected_local) assert(transferred && !copied_texels);
        return attachment;
    };
    constexpr Pixel base{130,170,20,77},color{64,192,128,255};
    auto group=mask(192,color,true);
    auto &draw=std::get<author::SurfaceDraw>(group.passes.back());
    draw.material.depth_write=true;
    draw.quads.push_back(draw.quads.front());
    const auto overlap=compare(group,2,1);
    expect(overlap,blended(blended(base,color,192),color,192),base,100/256.f,100/256.f);

    auto clipped=mask(64,color);
    auto &clip_draw=std::get<author::SurfaceDraw>(clipped.passes.back());
    clip_draw.scissor=author::Scissor{0,0,width/2-1,height-1};
    clip_draw.material.coverage=author::Material::Coverage::nonzero_color_or_alpha;
    clip_draw.material.alpha={author::Material::AlphaCompare::greater_equal,64};
    expect(compare(clipped,1,1),blended(base,color,64),base);

    auto folded=mask(64,color);
    auto &corners=std::get<author::SurfaceDraw>(folded.passes.back()).quads.front().vertices;
    corners[3].x16=corners[3].y16=0;
    compare(folded,1,0);

    const auto resident=resident_mask(64,color);
    const auto tint=blended(base,color,64);
    expect(compare(resident,1,1),tint,tint);
    std::cout<<"Ordered coverage: 2 overlapping RGBA copies -> 0; one local raster scope, exact RGBA8/D32\n";
}
void exercise_output_replacement(Context &c) {
    gpu::EffectRenderer renderer;
    assert(renderer.init(c.device,gpu::NearDepth::large));
    const Target published(c.device),output(c.device);
    auto group=mask(64);
    group.owner=17;group.lifetime=1;group.generation=1;group.visual_epoch=1;group.time_ns=10;
    const auto recording=renderer.prepare(group,published.view(),{0,255,255});
    assert(recording);
    const Pixel base{0,64,128,64};
    const auto expected=blended(base,{255,255,255,255},64);
    for (const bool sampled:{false,true}) {
        const auto encoder=at1VkBeginEncoding(c.device);
        assert(encoder);
        assert(c.clear.encode(encoder,{published.cv,published.dv,At1VkLoadOp_Clear,{1,0,0,1}},nullptr,0,{}));
        assert(c.clear.encode(encoder,{output.cv,output.dv,At1VkLoadOp_Clear,{0,64/255.,128/255.,64/255.}},nullptr,0,{}));
        tested_target=output.color;sample_only=sampled;copies=0;
        assert(renderer.record_at(encoder,*recording,10,output.view()));
        sample_only=false;tested_target=nullptr;
        assert(copies==unsigned(!sampled));
        expect(read(c,output,encoder),expected,expected);
        at1VkEncoderRelease(encoder);
    }
}
void exercise_unbacked_coverage(Context &c) {
    if (!at1VkDeviceHasFeature(c.device,At1VkFeatureName_OrderedColorAttachmentRead)) return;
    gpu::EffectRenderer renderer;
    assert(renderer.init(c.device,gpu::NearDepth::large));
    const Target native(c.device,width,height,true),transfer(c.device),sampled(c.device);
    auto group=mask(192,{64,192,128,255});
    group.owner=87;group.lifetime=1;group.generation=1;group.visual_epoch=1;group.time_ns=10;
    auto &draw=std::get<author::SurfaceDraw>(group.passes.back());
    draw.material.depth_write=true;
    draw.quads.push_back(draw.quads.front());
    const auto before=textures;
    const auto recording=renderer.prepare(group,native.view(),{0,255,255});
    // One immutable atlas and the actual private color/depth producer. A
    // two-plane display snapshot would have been two more textures.
    assert(recording && textures-before==3);
    const auto paint=[&](const Target &out,bool sample,unsigned expected_copies,unsigned expected_allocations) {
        const auto encoder=at1VkBeginEncoding(c.device);
        assert(encoder);
        assert(c.clear.encode(encoder,{out.cv,out.dv,At1VkLoadOp_Clear,{130/255.,170/255.,20/255.,77/255.}},nullptr,0,{}));
        tested_target=out.color;sample_only=sample;
        copies=local_passes=0;
        const auto before=textures;
        assert(renderer.record_at(encoder,*recording,10,out.view()));
        sample_only=false;tested_target=nullptr;
        assert(textures-before==expected_allocations && copies==expected_copies);
        assert(local_passes==unsigned(&out==&native));
        auto pixels=read(c,out,encoder);
        at1VkEncoderRelease(encoder);
        return pixels;
    };
    const auto reference=paint(native,false,0,0);
    const auto compare=[&](const auto &pixels) {
        assert(reference.color==pixels.color && reference.depth==pixels.depth);
    };
    compare(paint(transfer,false,2,2));
    compare(paint(transfer,false,2,0));
    compare(paint(sampled,true,0,0));
    compare(paint(native,false,0,0));
    // A prepared resident sprite must keep the same interpolated parameters
    // when an alternate color target first requests its snapshot plan.
    auto moving=resident_mask(64,{64,192,128,255});
    moving.owner=88;moving.lifetime=1;moving.generation=1;moving.visual_epoch=1;moving.time_ns=20;
    auto &transform=std::get<author::SurfaceDraw>(moving.passes.back()).resident->transform;
    transform.x={2,2,0,80};
    const auto left=renderer.prepare(moving,native.view(),{0,255,255});
    assert(left);
    moving.time_ns=30;
    transform.x={6,2,0,160};
    const auto right=renderer.prepare(moving,native.view(),{0,255,255});
    assert(right);
    const auto sample=[&](const Target &out,std::int64_t time) {
        const auto encoder=at1VkBeginEncoding(c.device);
        assert(encoder && c.clear.encode(encoder,{out.cv,out.dv,At1VkLoadOp_Clear,{.5,.6,.1,.3}},nullptr,0,{}));
        assert(renderer.record_at(encoder,*right,time,out.view()));
        auto pixels=read(c,out,encoder);
        at1VkEncoderRelease(encoder);
        return pixels;
    };
    const auto middle=sample(native,25);
    const auto alternate=sample(transfer,25);
    assert(middle.color!=sample(native,20).color);
    assert(middle.color==alternate.color && middle.depth==alternate.depth);
    std::cout<<"Native coverage avoids two full attachment allocations; transfer and sampled rebinds match RGBA8/D32\n";
}
void exercise_private_snapshot_storage(Context &c) {
    gpu::TextureResourceManager textures(c.clear.materials(),c.device);
    const gpu::TextureExtent qhd{2560,1440},small{width,height};
    assert(textures.accepts_surfaces(std::array{qhd,qhd},std::array{gpu::TextureExtent{},qhd,qhd}));
    assert(textures.prepare_surfaces(std::array{small},std::array{small,small}));
    assert(textures.surface(0)->depth && textures.snapshot(0)->depth);
    const auto *snapshot=textures.snapshot(1);
    assert(snapshot && !snapshot->depth && snapshot->sampled);
    assert(at1VkTextureGetUsage(snapshot->color)==(At1VkTextureUsage_CopyDst|At1VkTextureUsage_TextureBinding));
}
void exercise_late_surface_input(Context &c) {
    gpu::EffectRenderer renderer;
    assert(renderer.init(c.device,gpu::NearDepth::large));
    constexpr Pixel red{255,0,0,255},green{0,255,0,255};
    author::Group group;
    group.surfaces={{{0,0,width,height}},{{0,0,width,height}}};
    const auto image=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{red}});
    group.images.push_back({7,author::Image::Rgba{image},1,false});
    group.passes.emplace_back(author::Clear{1,{0,128,0,128}});
    group.passes.emplace_back(author::ImageQuad{0,7,corners(),{}, {}});
    author::SurfaceDraw surface;
    surface.source=1;
    auto right=corners(width);
    for (auto &vertex:right) vertex.x16=(vertex.x16+width*16)/2;
    surface.quads.push_back({right,false});
    group.passes.emplace_back(std::move(surface));
    // Both scene draws share one prepared raster phase. The preceding
    // surface writer must be published before its second draw first binds it.
    expect(run(c,renderer,group,{0,0,0,255}),red,green);
}
void exercise_part_alpha(Context &c) {
    gpu::EffectRenderer renderer; assert(renderer.init(c.device,gpu::NearDepth::large));
    auto image=std::make_shared<at1::hse_source::IndexedImage>();
    image->indices.resize(256*256,1); image->palette[1]=0x801f; // opaque red, including the alpha bit
    for (const auto alpha:{0u,63u,127u,128u}) {
        author::Group g;
        g.surfaces={{{0,0,width,height}}};
        g.images.push_back({1,author::Image::Indexed{image},1,false});
        auto pose=std::make_shared<at1::hse_source::Pose>();
        author::HseDraw draw{0,pose,{{0,-8}},100,{},0,{}};
        draw.material.tint[3]=alpha/128.f;
        // Mixed source flags: full, partial, and strongest fade. Both part
        // order and low flag bits are deliberately independent of image ID.
        for (unsigned x=0;x<width;++x) {
            const unsigned flags=x<2?0u:x<4?512u:x<6?1016u:1023u;
            pose->parts.push_back({.offset=28*(x+1),.flags=flags,.image=1,.width=1,.height=height,
                .x=static_cast<std::int16_t>(128+x),.y=128,.x_scale=4096,.y_scale=4096});
        }
        g.passes.emplace_back(draw);
        const auto output=run(c,renderer,g,{0,0,0,255});
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const auto flags=draw.pose->parts[x].flags;
            const unsigned part=alpha*(128-((flags&1023)/8))/128;
            const auto red=static_cast<std::uint8_t>((248*part+64)/128);
            assert((output.color[y*width+x]==Pixel{red,0,0,255}));
            assert(output.depth[y*width+x]==0);
        }
    }
}
void exercise_held_hse_pose(Context &c) {
    gpu::EffectRenderer renderer;
    assert(renderer.init(c.device,gpu::NearDepth::large));
    const Target target(c.device);
    auto atlas=std::make_shared<at1::hse_source::IndexedImage>();
    atlas->palette[1]=0x801f;
    atlas->palette[2]=0x83e0;
    atlas->indices.resize(256*256);
    for (unsigned y=0;y<256;++y) for (unsigned x=0;x<256;++x)
        atlas->indices[y*256+x]=(x/2+y/2)%3;

    author::Group group;
    group.surfaces={{{13,-23,width,height}}};
    group.images={{1,author::Image::Indexed{atlas},1,true}};
    auto pose=std::make_shared<at1::hse_source::Pose>();
    pose->x=1;
    pose->y=-1;
    pose->parts={{.offset=28,.flags=241,.image=1,.u=2,.v=2,.width=5,.height=6,.x=128,.y=128,.x_scale=4096,.y_scale=4150},
                 {.offset=56,.flags=514,.image=1,.u=10,.v=28,.width=5,.height=7,.rotation=769,.x=127,.y=129,
                  .x_scale=3089,.y_scale=4128},
                 {.offset=84,.flags=2,.image=1,.u=251,.v=250,.width=5,.height=6,.rotation=4095,.x=131,.y=128,
                  .x_scale=-4096,.y_scale=4079}};
    author::HseDraw source{0,pose,{{32,28}},90,{},0,{}};
    source.material.depth_write=true;
    constexpr at1::hse_geometry::Trig trig{nullptr,[](void *,float angle) noexcept
        -> std::optional<at1::hse_geometry::SinCos> {return at1::hse_geometry::SinCos{std::sin(angle),std::cos(angle)};}};
    const auto prepare=[&](const author::HseDraw &input) {
        group.passes={input};
        auto work=renderer.prepare(group,target.view(),{0,255,255},trig);
        assert(work && work->writes_scene_depth());
        return work;
    };
    const auto record=[&](const gpu::EffectRenderer::Recording &work,bool batch) {
        const auto encoder=at1VkBeginEncoding(c.device);
        assert(encoder && c.clear.encode(encoder,{target.cv,target.dv,At1VkLoadOp_Clear,{.1,.2,.4,1}},nullptr,0,{}));
        const auto *one=&work;
        assert(batch ? renderer.record_batch(encoder,std::span(&one,1)) : renderer.record(encoder,work));
        auto pixels=read(c,target,encoder);
        at1VkEncoderRelease(encoder);
        return pixels;
    };

    const auto held=prepare(source);
    const auto original=record(*held,false);
    assert(std::ranges::any_of(original.depth,[](float z){return z==90/256.f;}));
    auto next=source;
    next.depth=143;
    next.transform.origin={48,36};
    for (unsigned i=0;i<65;++i) {
        auto cel=std::make_shared<at1::hse_source::Pose>(*pose);
        cel->parts.front().x=static_cast<std::int16_t>(140+i);
        next.pose=std::move(cel);
        const auto prepared=prepare(next);
        if (i==64) {
            const auto changed=record(*prepared,false);
            assert(changed.color!=original.color && changed.depth!=original.depth);
            assert(std::ranges::any_of(changed.depth,[](float z){return z==143/256.f;}));
        }
    }
    const auto replay=record(*held,true);
    assert(replay.color==original.color && replay.depth==original.depth);
    std::cout<<"Held HSE pose preserves exact RGBA and depth after 65 newer cels\n";
}
void exercise_replaced_alpha(Context &c) {
    gpu::EffectRenderer renderer; assert(renderer.init(c.device,gpu::NearDepth::large));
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
        auto pose=std::make_shared<at1::hse_source::Pose>();
        author::HseDraw draw{1,pose,{{0,-8}},100,{},0,{}};
        draw.material.blend=author::Material::Blend::source_over_replace_alpha;
        pose->parts.push_back({.image=1,.u=static_cast<std::uint16_t>(layer*width),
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
                    const auto source=component<<3;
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
} // namespace
int main() {
    Context context;
    exercise_composition(context);
    exercise_local_coverage(context);
    exercise_output_replacement(context);
    exercise_unbacked_coverage(context);
    exercise_private_snapshot_storage(context);
    exercise_late_surface_input(context);
    exercise_part_alpha(context);
    exercise_held_hse_pose(context);
    exercise_replaced_alpha(context);
    std::cout<<"native coverage composition: black coverage, signed opacity, order, scissor, depth, refusal; HSE part alpha and overlapping alpha replacement: PASS\n";
}
