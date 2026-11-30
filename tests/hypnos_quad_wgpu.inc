// Bound by test_hypnos_quad_source.py; no GS renderer dependencies.
#include "at1/wgpu_effect.hpp"
#include <at1/hal.h>
#include <atomic>
#include <functional>

namespace {
namespace gpu=at1::wgpu_scene;
using Pixel=at1::hse_source::Pixel;
constexpr unsigned W=320,H=224,pitch=W*4;
constexpr Pixel bg{120,160,200,255};

void render_quads(At1HalDevice dev,At1HalQueue queue,std::span<const author::Group> groups,
                  std::span<const std::uint8_t> reference) {
    const auto texture=[&](auto fmt,auto usage) {
        auto d=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        d.size={W,H,1}; d.format=fmt; d.usage=usage;
        auto image=at1HalDeviceCreateTexture(dev,&d); assert(image);
        return image;
    };
    const auto color=texture(gpu::Painter::color_format,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    const auto depth=texture(gpu::Painter::depth_format,At1HalTextureUsage_RenderAttachment);
    const auto cview=at1HalTextureCreateView(color,nullptr),zview=at1HalTextureCreateView(depth,nullptr);
    assert(cview && zview);
    const gpu::EffectTarget target{cview,zview,nullptr,W,H,65535};
    const auto read=[&](const std::function<void(At1HalEncoder)> &draw,float z=0.f) {
        auto d=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        d.size=pitch*H; d.usage=At1HalBufferUsage_CopyDst|At1HalBufferUsage_MapRead;
        auto rb=at1HalDeviceCreateBuffer(dev,&d); assert(rb);
        auto enc=at1HalBeginEncoding(dev,nullptr); assert(enc);
        auto ca=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        ca.view=cview; ca.clearValue={bg[0]/255.,bg[1]/255.,bg[2]/255.,1.};
        ca.loadOp=At1HalLoadOp_Clear; ca.storeOp=At1HalStoreOp_Store;
        auto da=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        da.view=zview; da.depthClearValue=z; da.depthLoadOp=At1HalLoadOp_Clear; da.depthStoreOp=At1HalStoreOp_Store;
        auto pass=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        pass.colorAttachmentCount=1; pass.colorAttachments=&ca; pass.depthStencilAttachment=&da;
        const auto clear=at1HalEncoderBeginRenderPass(enc,&pass); assert(clear);
        at1HalRenderPassEnd(clear); at1HalRenderPassRelease(clear);
        draw(enc);
        auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture=color;
        auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT; dst.buffer=rb; dst.layout.bytesPerRow=pitch;
        const At1HalExtent3D bounds{W,H,1};
        at1HalEncoderCopyTextureToBuffer(enc,&src,&dst,&bounds);
        const auto cmd=at1HalEncoderFinish(enc,nullptr); assert(cmd);
        at1HalSubmit(queue,1,&cmd);
        std::atomic_int done{};
        auto cb=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.userdata1=&done;
        cb.callback=[](At1HalMapAsyncStatus s,At1HalStringView,void *p) {
            *static_cast<std::atomic_int*>(p)=s==At1HalMapAsyncStatus_Success?1:-1;
        };
        at1HalBufferMapAsync(rb,At1HalMapMode_Read,0,d.size,cb);
        while (!done.load()) at1HalDevicePoll(dev,true,nullptr);
        assert(done==1);
        const auto *map=static_cast<const Pixel*>(at1HalBufferGetConstMappedRange(rb,0,d.size)); assert(map);
        std::vector<Pixel> pixels(map,map+W*H);
        at1HalBufferUnmap(rb); at1HalBufferRelease(rb);
        at1HalCommandBufferRelease(cmd); at1HalEncoderRelease(enc);
        return pixels;
    };
    gpu::EffectRenderer renderer; assert(renderer.init(dev,queue,gpu::NearDepth::large));
    const auto prepare=[&](const auto &group) { return renderer.prepare(group,target,{0,0,0}); };
    const auto earlier=prepare(groups[0]); assert(earlier);
    // A new generation can reuse the ordinal and even have non-square dimensions.
    // Its fractional opacity must be premultiplied before applying source-over.
    auto other=groups[0];
    auto &resource=other.images.front();
    const Pixel rgba{192,64,32,128};
    const auto pixels=std::make_shared<author::RgbaImage>(author::RgbaImage{7,3,std::vector<Pixel>(21,rgba)});
    resource.pixels=author::Image::Rgba(pixels);
    ++resource.generation;
    auto &draw=std::get<author::ImageQuad>(other.passes.front());
    draw.material.tint={1,1,1,1};
    for (unsigned i=0;i<4;++i) {
        draw.vertices[i].u16=(i&1)?7*16:0;
        draw.vertices[i].v16=(i&2)?3*16:0;
    }
    const auto later=prepare(other); assert(later);
    auto wrong=other;
    auto &invalid=std::get<author::ImageQuad>(wrong.passes.front());
    invalid.vertices[3].u16=7*16+1; assert(!prepare(wrong));
    invalid=draw; ++invalid.image; assert(!prepare(wrong));
    invalid=draw; invalid.vertices[3]=invalid.vertices[2]; assert(!prepare(wrong));
    invalid=draw; invalid.vertices[0].z=65536; assert(!prepare(wrong));
    invalid=draw; invalid.scissor=author::Scissor{8,0,7,3}; assert(!prepare(wrong));
    invalid=draw; wrong.images[0].pixels=std::make_shared<const author::RgbaImage>(); assert(!prepare(wrong));
    const auto run=[&](const auto &work,float z=0.f) { return read([&](auto e) { assert(renderer.record(e,work)); },z); };
    // Reuse the CPU allocation only between generations, after the first
    // prepare has snapshotted it. A late record must still use its old upload.
    std::ranges::fill(pixels->pixels,Pixel{0,255,0,255});
    ++resource.generation;
    const auto replaced=prepare(other); assert(replaced);
    const auto newer=run(*later);
    const auto center=112*W+160;
    const auto close=[](int a,int b) { return std::abs(a-b)<=2; };
    assert(close(newer[center][0],156) && close(newer[center][1],112) && close(newer[center][2],116));
    assert(newer[0]==bg && newer[center][3]==255);
    assert((run(*replaced)[center]==Pixel{0,255,0,255}));
    const auto occluded=run(*earlier,1.f);
    assert(std::ranges::all_of(occluded,[](const auto &pixel) { return pixel==bg; }));
    unsigned prior_count=0;
    for (unsigned i=0;i<groups.size();++i) {
        const auto owned=i?prepare(groups[i]):nullptr;
        const auto &record=i?owned:earlier; assert(record);
        const auto pixels=run(*record);
        const auto &verts=std::get<author::ImageQuad>(groups[i].passes[0]).vertices;
        const auto &clip=groups[i].surfaces[0].clip;
        const auto point=[&](unsigned index) {
            const auto &v=verts[index];
            return std::array{(double(v.x16)-clip.x16)*W/(16.*clip.width),
                (double(v.y16)-clip.y16)*H/(16.*clip.height)};
        };
        // Independent CPU triangle coverage and bilinear reference from the
        // original texture's decoded bytes, using only the source chart.
        unsigned compared=0, painted=0;
        for (unsigned y=0;y<H;++y) for (unsigned x=0;x<W;++x) {
            const auto &pixel=pixels[y*W+x];
            assert(pixel[3]==255);
            double largest_edge=-1e6;
            for (const auto &t:std::array{std::array{0u,1u,2u},std::array{1u,3u,2u}}) {
                const auto [ax,ay]=point(t[0]); const auto [bx,by]=point(t[1]); const auto [cx,cy]=point(t[2]);
                const auto det=(bx-ax)*(cy-ay)-(by-ay)*(cx-ax);
                const auto u=((x+.5-ax)*(cy-ay)-(y+.5-ay)*(cx-ax))/det;
                const auto v=((bx-ax)*(y+.5-ay)-(by-ay)*(x+.5-ax))/det;
                const auto a=1-u-v;
                largest_edge=std::max(largest_edge,std::min({a,u,v}));
                if (std::min({a,u,v})<.004) continue; // raster edge tolerance
                const auto coord=[&](bool vert) {
                    auto q=[&](unsigned k) { return vert?verts[k].v16:verts[k].u16; };
                    return (a*q(t[0])+u*q(t[1])+v*q(t[2]))/16-.5;
                };
                const auto sx=coord(false),sy=coord(true),ix=std::floor(sx),iy=std::floor(sy);
                const auto texel=[&](int dx,int dy) {
                    const auto tx=std::clamp(int(ix)+dx,0,127),ty=std::clamp(int(iy)+dy,0,127);
                    return reference[(ty*128+tx)*4+3]*(dx?sx-ix:1-(sx-ix))*(dy?sy-iy:1-(sy-iy));
                };
                const auto alpha=(texel(0,0)+texel(1,0)+texel(0,1)+texel(1,1))*.75/255;
                for (unsigned c=0;c<3;++c) assert(close(pixel[c],int(std::lround(bg[c]*(1-alpha)))));
                ++compared;
                painted+=pixel!=bg;
                break;
            }
            if (largest_edge<-.004) assert(pixel==bg);
        }
        assert(compared>1000 && painted>600 && painted>prior_count);
        prior_count=painted;
        std::cout<<"disk_5 quad "<<i<<": "<<compared<<" compared pixels, "<<painted<<" changed\n";
    }
    at1HalTextureViewRelease(zview); at1HalTextureViewRelease(cview);
    at1HalTextureRelease(depth); at1HalTextureRelease(color);
}

void draw_offscreen(std::span<const author::Group> groups,std::span<const std::uint8_t> reference) {
    const auto inst=at1HalCreateContext(nullptr); assert(inst);
    auto opts=AT1_HAL_ADAPTER_OPTIONS_INIT; opts.backendType=At1HalBackendType_Vulkan;
    At1HalAdapter adapter{};
    adapter = at1HalSelectAdapter(inst,&opts);
    assert(adapter);
    At1HalDevice dev{};
    std::atomic_uint errors{};
    auto desc=AT1_HAL_DEVICE_DESCRIPTOR_INIT;
    desc.uncapturedErrorCallbackInfo.userdata1=&errors;
    desc.uncapturedErrorCallbackInfo.callback=[](const At1HalDevice*,At1HalErrorType,At1HalStringView msg,void *p) {
        ++*static_cast<std::atomic_uint*>(p); std::cerr.write(msg.data,msg.length)<<'\n';
    };
    dev = at1HalOpenDevice(adapter,&desc);
    assert(dev);
    const auto queue=at1HalDeviceGetQueue(dev); assert(queue);
    render_quads(dev,queue,groups,reference);
    at1HalDevicePoll(dev,true,nullptr); assert(!errors);
    at1HalQueueRelease(queue); at1HalDeviceRelease(dev); at1HalAdapterRelease(adapter); at1HalContextRelease(inst);
}
}
