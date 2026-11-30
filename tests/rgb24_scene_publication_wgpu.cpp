// One immutable RGB24 band publishes to packed memory and the native scene.
#include "at1/wgpu_rgb24_compositor.hpp"
#include "at1/wgpu_scene.hpp"
#include <at1/hal.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace native = at1::wgpu_scene;
namespace {
using Color = std::array<std::uint8_t,4>;
constexpr unsigned w=9, h=7, width=29, height=23, pitch=256;
constexpr Color seed{23,67,131,191}, probe{0,255,0,255};
constexpr native::RGB24SceneBand projection{width,height,w,h,0,0,3,width-6};
constexpr At1HalExtent3D extent{width,height,1};

At1HalTexture texture(At1HalDevice device,At1HalTextureFormat format,At1HalTextureUsage usage) {
    auto d=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    d.format=format; d.usage=usage; d.size=extent;
    auto result=at1HalDeviceCreateTexture(device,&d);
    assert(result);
    return result;
}
At1HalBuffer buffer(At1HalDevice device,std::uint64_t bytes,At1HalBufferUsage usage) {
    auto d=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    d.size=bytes; d.usage=usage;
    auto result=at1HalDeviceCreateBuffer(device,&d);
    assert(result);
    return result;
}
void exercise(At1HalDevice device,At1HalQueue queue) {
    auto color=texture(device,native::Painter::color_format,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    auto depth=texture(device,native::Painter::depth_format,At1HalTextureUsage_RenderAttachment);
    auto color_view=at1HalTextureCreateView(color,nullptr), depth_view=at1HalTextureCreateView(depth,nullptr);
    auto enc=at1HalBeginEncoding(device,nullptr);
    assert(enc && color_view && depth_view);

    auto ca=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    ca.view=color_view; ca.loadOp=At1HalLoadOp_Clear; ca.storeOp=At1HalStoreOp_Store;
    ca.clearValue={seed[0]/255.0,seed[1]/255.0,seed[2]/255.0,seed[3]/255.0};
    auto da=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    da.view=depth_view; da.depthLoadOp=At1HalLoadOp_Clear; da.depthStoreOp=At1HalStoreOp_Store; da.depthClearValue=.4f;
    auto d=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    d.colorAttachmentCount=1; d.colorAttachments=&ca; d.depthStencilAttachment=&da;
    const auto clear=at1HalEncoderBeginRenderPass(enc,&d);
    assert(clear);
    at1HalRenderPassEnd(clear); at1HalRenderPassRelease(clear);

    native::RGB24Compositor compositor;
    assert(compositor.init(device) && compositor.init_scene_pipeline());
    std::array<std::array<std::uint8_t,w*h*3>,2> pixels{};
    for (unsigned n=0;n<w*h*3;++n) {
        pixels[0][n]=std::uint8_t((29*n+31)%256);
        pixels[1][n]=std::uint8_t((53*n+7)%256);
    }
    const auto source=compositor.prepare_band_source(pixels[0],w,h);
    assert(source);
    const native::RGB24Coat neutral{0x80808080u,0x80000044u,0x30000u,0};
    auto opt=neutral; opt.mask=255u;
    assert(!compositor.prepare_scene_band(*source,opt,color_view,projection));
    opt=neutral; opt.test|=0x4000u;
    assert(!compositor.prepare_scene_band(*source,opt,color_view,projection));
    std::array<std::uint32_t,w*h> addresses{}, initial{};
    for(unsigned i=0;i<w*h;++i) { addresses[i]=w*h-1-i; initial[i]=0xedcba9u|(i<<24); }
    auto layout=buffer(device,sizeof addresses,At1HalBufferUsage_Storage|At1HalBufferUsage_CopyDst);
    auto packed=buffer(device,sizeof initial,At1HalBufferUsage_Storage|At1HalBufferUsage_CopyDst|At1HalBufferUsage_CopySrc);
    at1HalQueueWriteBuffer(queue,layout,0,addresses.data(),sizeof addresses);
    at1HalQueueWriteBuffer(queue,packed,0,initial.data(),sizeof initial);
    assert(!compositor.prepare(*source,{neutral,neutral},packed,layout,0,h,2));
    auto job=compositor.prepare_band_publication(*source,neutral,packed,layout,color_view,projection);
    auto stale=compositor.prepare_scene_band(*source,neutral,color_view,projection);
    assert(job && stale && compositor.band_ready(*job,packed,color_view));
    assert(compositor.record_committed_band(enc,*job) && !compositor.record_committed_band(enc,*job));

    constexpr auto read_bytes=2*pitch*height+2*sizeof initial;
    auto read=buffer(device,read_bytes,At1HalBufferUsage_MapRead|At1HalBufferUsage_CopyDst);
    at1HalEncoderCopyBufferToBuffer(enc,packed,0,read,2*pitch*height,sizeof initial);
    // A real two-image source still addresses its second plane and honors a
    // partial RGB write mask. It must not enter the neutral overwrite path.
    auto pair=compositor.prepare_source({pixels[0],pixels[1]},w,h);
    auto masked=neutral; masked.mask=0xffu;
    assert(pair);
    auto second=compositor.prepare(*pair,{neutral,masked},packed,layout,0,h,2);
    assert(second && compositor.record(enc,*second));
    at1HalEncoderCopyBufferToBuffer(enc,packed,0,read,2*pitch*height+sizeof initial,sizeof initial);
    auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture=color;
    auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
    to.buffer=read; to.layout.bytesPerRow=pitch; to.layout.rowsPerImage=height;
    at1HalEncoderCopyTextureToBuffer(enc,&from,&to,&extent);

    // The same depth saved before the color publication rejects the far
    // sample and admits the near sample in a later real depth-tested draw.
    native::Painter painter;
    native::ImageMaterial material;
    assert(painter.init(device));
    assert(material.upload(painter.materials(),device,queue,1,1,std::as_bytes(std::span(probe)),false));
    constexpr auto rect=[](float z) {
        return std::array<native::Vertex,6>{{
            {-1,-1,z,0,0,1,1,1,1},{1,-1,z,0,0,1,1,1,1},{-1,1,z,0,0,1,1,1,1},
            {1,-1,z,0,0,1,1,1,1},{1,1,z,0,0,1,1,1,1},{-1,1,z,0,0,1,1,1,1}
        }};
    };
    constexpr auto far=rect(.8f), near=rect(.2f);
    auto vb=buffer(device,2*sizeof(far),At1HalBufferUsage_Vertex|At1HalBufferUsage_CopyDst);
    at1HalQueueWriteBuffer(queue,vb,0,far.data(),sizeof(far));
    at1HalQueueWriteBuffer(queue,vb,sizeof(far),near.data(),sizeof(near));
    const native::Draw far_draw{material.group(),0,6}, near_draw{material.group(),6,6};
    assert(painter.encode(enc,{color_view,depth_view,At1HalLoadOp_Load},vb,12,std::span(&far_draw,1)));
    native::Pass load{color_view,depth_view,At1HalLoadOp_Load};
    load.scissor={13,9,1,1};
    assert(painter.encode(enc,load,vb,12,std::span(&near_draw,1)));
    to.layout.offset=pitch*height;
    at1HalEncoderCopyTextureToBuffer(enc,&from,&to,&extent);
    compositor.reset();
    assert(compositor.init(device) && compositor.init_scene_pipeline());
    assert(!compositor.prepare_scene_band(*source,neutral,color_view,projection) && !compositor.record_scene(enc,*stale));

    auto commands=at1HalEncoderFinish(enc,nullptr);
    assert(commands);
    at1HalSubmit(queue,1,&commands);
    std::atomic_int ready{};
    auto map=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    map.userdata1=&ready;
    map.callback=[](At1HalMapAsyncStatus s,At1HalStringView,void *p) {
        *static_cast<std::atomic_int*>(p)=s==At1HalMapAsyncStatus_Success ? 1 : -1;
    };
    at1HalBufferMapAsync(read,At1HalMapMode_Read,0,read_bytes,map);
    while (!ready) at1HalDevicePoll(device,true,nullptr);
    assert(ready==1);
    const auto *actual=static_cast<const Color *>(at1HalBufferGetConstMappedRange(read,0,read_bytes));
    assert(actual);
    const auto *raw=reinterpret_cast<const std::uint32_t *>(actual+2*pitch*height/4);
    for(unsigned i=0;i<w*h;++i) {
        const auto *rgb=&pixels[0][i*3];
        assert(raw[addresses[i]]==((initial[addresses[i]]&0xff000000u)|rgb[0]|(unsigned(rgb[1])<<8)|(unsigned(rgb[2])<<16)));
        assert(raw[w*h+addresses[i]]==((raw[addresses[i]]&0xff0000ffu)|(unsigned(pixels[1][3*i+1])<<8)|(unsigned(pixels[1][3*i+2])<<16)));
    }
    unsigned phase_controls=0;
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const double u=(x+.5-projection.viewport_x)/projection.viewport_width, v=(y+.5)/height;
        Color expected=seed;
        if (0<=u && u<1 && 0<=v && v<1) {
            const auto sx=std::min(unsigned(std::floor(u*w+.5)),w-1);
            const auto sy=std::min(unsigned(std::floor(v*h+.5)),h-1);
            phase_controls+=(sx!=unsigned(u*w) || sy!=unsigned(v*h));
            for (unsigned i=0;i<3;++i) {
                const auto p=(sy*w+sx)*3+i;
                expected[i]=pixels[0][p];
            }
        }
        const auto offset=y*pitch/4+x;
        assert(actual[offset]==expected);
        assert(actual[pitch*height/4+offset]==(x==13 && y==9 ? probe : expected));
    }
    assert(phase_controls>0);
    at1HalBufferUnmap(read);
    at1HalCommandBufferRelease(commands); at1HalEncoderRelease(enc);
    at1HalBufferRelease(vb); at1HalBufferRelease(read); at1HalBufferRelease(layout); at1HalBufferRelease(packed);
    at1HalTextureViewRelease(depth_view); at1HalTextureViewRelease(color_view);
    at1HalTextureRelease(depth); at1HalTextureRelease(color);
    std::printf("PASS %ux%u cut into %ux%u, exact RGBA and preserved depth, %u samples distinguish UV phase\n",w,h,width,height,phase_controls);
}

void whole_fade(At1HalDevice device,At1HalQueue queue) {
    constexpr unsigned tw=640, th=448;
    std::array<native::RGB24WholePixels,2> pixels;
    for (unsigned j=0;j<2;++j) {
        auto rows=std::make_shared<std::vector<std::uint32_t>>(tw*th);
        for (unsigned y=0;y<th;++y) for (unsigned x=0;x<tw;++x)
            (*rows)[y*tw+x]=((x*(13u+j)+y*(5u+j*9u)+37u*j)&255u)|
                (((y*9u+x*(7u+j)+93u*j)&255u)<<8)|(((y*(11u+j)+x*3u+217u*j)&255u)<<16);
        pixels[j]={{rows,rows->data()},rows->size()};
    }
    native::RGB24Compositor compositor;
    assert(compositor.init(device) && compositor.init_whole_fade_pipeline());
    const auto resource=compositor.whole_source(pixels);
    assert(resource && compositor.whole_source(pixels)==resource);
    constexpr native::RGB24Coat old{0x80808080u,0x44u,0x30000u,0}, current{0x206080b0u,0x44u,0x30000u,0};
    const native::RGB24Compositor::WholeFade a{resource,{old,current},11,1,9,width,height,false};
    auto b=a;
    ++b.tick;
    b.coats[1].rgba+=4u<<24u;
    const auto color=texture(device,native::Painter::color_format,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    const auto color_view=at1HalTextureCreateView(color,nullptr);
    const auto enc=at1HalBeginEncoding(device,nullptr);
    assert(enc && color_view);
    auto ca=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    ca.view=color_view; ca.loadOp=At1HalLoadOp_Clear; ca.storeOp=At1HalStoreOp_Store;
    ca.clearValue={0,0,0,seed[3]/255.0};
    auto d=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    d.colorAttachmentCount=1; d.colorAttachments=&ca;
    auto pass=at1HalEncoderBeginRenderPass(enc,&d);
    assert(pass); at1HalRenderPassEnd(pass); at1HalRenderPassRelease(pass);
    auto mismatch=b; ++mismatch.layout;
    assert(!compositor.prepare_whole_fade(a,mismatch,.5,color_view));
    mismatch=b; mismatch.coats[1].rgba^=1u;
    assert(!compositor.prepare_whole_fade(a,mismatch,.5,color_view));
    mismatch=b; mismatch.linear=true;
    assert(!compositor.prepare_whole_fade(a,mismatch,.5,color_view));
    mismatch=b; mismatch.coats[1].rgba=0x006080b0u; // loop wrap
    assert(!compositor.prepare_whole_fade(a,mismatch,.5,color_view));
    mismatch=b; mismatch.images=compositor.whole_source({pixels[1],pixels[0]});
    assert(mismatch.images && !compositor.prepare_whole_fade(a,mismatch,.5,color_view));
    const auto out=buffer(device,2*pitch*height,At1HalBufferUsage_MapRead|At1HalBufferUsage_CopyDst);
    auto from=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture=color;
    auto to=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
    to.buffer=out; to.layout.bytesPerRow=pitch; to.layout.rowsPerImage=height;
    for (unsigned i=0;i<2;++i) {
        auto layer=i ? compositor.prepare_whole_fade(a,b,.5,color_view) : compositor.prepare_whole_endpoint(a,color_view);
        assert(layer && compositor.record_scene(enc,*layer) && !compositor.record_scene(enc,*layer));
        to.layout.offset=i*pitch*height;
        at1HalEncoderCopyTextureToBuffer(enc,&from,&to,&extent);
    }
    compositor.reset();
    assert(compositor.init(device) && compositor.init_whole_fade_pipeline() && !compositor.prepare_whole_endpoint(a,color_view));
    const auto cmd=at1HalEncoderFinish(enc,nullptr);
    assert(cmd);
    at1HalSubmit(queue,1,&cmd);
    std::atomic_int ready{};
    auto map=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    map.userdata1=&ready;
    map.callback=[](At1HalMapAsyncStatus s,At1HalStringView,void *p) {
        *static_cast<std::atomic_int*>(p)=s==At1HalMapAsyncStatus_Success ? 1 : -1;
    };
    at1HalBufferMapAsync(out,At1HalMapMode_Read,0,2*pitch*height,map);
    while (!ready) at1HalDevicePoll(device,true,nullptr);
    assert(ready==1);
    const auto *actual=static_cast<const Color *>(at1HalBufferGetConstMappedRange(out,0,2*pitch*height));
    unsigned changed=0;
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const auto sx=std::min(((2*x+1)*tw+width)/(2*width),tw-1);
        const auto sy=std::min(((2*y+1)*th+height)/(2*height),th-1);
        const auto at=y*pitch/4+x;
        changed+=actual[at]!=actual[at+pitch*height/4];
        for (unsigned i=0;i<2;++i) {
            Color expected{0,0,0,seed[3]};
            for (unsigned c=0;c<3;++c) {
                const auto bg=int((pixels[0].data.get()[sy*tw+sx]>>(c*8))&255u);
                const auto fg=int((pixels[1].data.get()[sy*tw+sx]>>(c*8))&255u);
                const auto tint=int((current.rgba>>(c*8))&255u);
                expected[c]=std::uint8_t(bg+((std::min(fg*tint/128,255)-bg)*int(32+i*2)>>7));
            }
            assert(actual[at+i*pitch*height/4]==expected);
        }
    }
    assert(changed>width*height/2);
    at1HalBufferUnmap(out); at1HalBufferRelease(out);
    at1HalCommandBufferRelease(cmd); at1HalEncoderRelease(enc);
    at1HalTextureViewRelease(color_view); at1HalTextureRelease(color);
    std::printf("PASS exact RGB24 full title source and interior author modulation (%u distinct pixels); preserved alpha\n",changed);
}
}

int main() {
    const auto instance=at1HalCreateContext(nullptr);
    assert(instance);
    At1HalAdapter adapter{};
    auto opts=AT1_HAL_ADAPTER_OPTIONS_INIT;
    opts.backendType=At1HalBackendType_Vulkan;
    adapter = at1HalSelectAdapter(instance,&opts);
    assert(adapter);
    auto info=AT1_HAL_ADAPTER_INFO_INIT;
    assert(at1HalAdapterGetInfo(adapter,&info)==At1HalStatus_Success && info.backendType==At1HalBackendType_Vulkan);
    std::printf("Vulkan: %.*s\n",int(info.device.length),info.device.data);
    at1HalAdapterInfoFreeMembers(info);
    At1HalDevice device{};
    device = at1HalOpenDevice(adapter,nullptr);
    assert(device);
    auto queue=at1HalDeviceGetQueue(device);
    assert(queue);
    exercise(device,queue);
    whole_fade(device,queue);
    at1HalQueueRelease(queue); at1HalDeviceRelease(device); at1HalAdapterRelease(adapter); at1HalContextRelease(instance);
}
