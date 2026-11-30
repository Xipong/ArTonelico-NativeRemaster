#include "at1/wgpu_effect.hpp"
#include <webgpu/wgpu.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <functional>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {
thread_local bool measuring{};
thread_local std::uint64_t writes{}, uploaded{}, buffers{};
}
extern "C" void __real_wgpuQueueWriteBuffer(WGPUQueue,WGPUBuffer,std::uint64_t,const void *,std::size_t);
extern "C" void __wrap_wgpuQueueWriteBuffer(WGPUQueue q,WGPUBuffer b,std::uint64_t offset,const void *data,std::size_t size) {
    if (measuring) { ++writes; uploaded+=size; }
    __real_wgpuQueueWriteBuffer(q,b,offset,data,size);
}
extern "C" WGPUBuffer __real_wgpuDeviceCreateBuffer(WGPUDevice,const WGPUBufferDescriptor *);
extern "C" WGPUBuffer __wrap_wgpuDeviceCreateBuffer(WGPUDevice d,const WGPUBufferDescriptor *desc) {
    if (measuring && (desc->usage&WGPUBufferUsage_Vertex)) {
        ++buffers;
        if (desc->mappedAtCreation) { ++writes; uploaded+=desc->size; }
    }
    return __real_wgpuDeviceCreateBuffer(d,desc);
}

namespace {
namespace gpu=at1::wgpu_scene;
namespace author=at1::effect_author;
constexpr unsigned width=64,height=48,pitch=256;
using Color=std::array<std::uint8_t,4>;
constexpr Color red{255,0,0,255},green{0,255,0,255},blue{0,0,255,255};

struct Texture {
    WGPUTexture image{};
    WGPUTextureView view{};
    Texture(WGPUDevice d,WGPUTextureFormat format) {
        auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;
        desc.size={width,height,1}; desc.format=format;
        desc.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc;
        image=wgpuDeviceCreateTexture(d,&desc); assert(image);
        view=wgpuTextureCreateView(image,nullptr); assert(view);
    }
    ~Texture() { wgpuTextureViewRelease(view); wgpuTextureRelease(image); }
};

author::Image image(unsigned ordinal,Color c,std::uint64_t generation) {
    auto pixels=std::make_shared<author::RgbaImage>();
    pixels->width=pixels->height=1;
    pixels->pixels.push_back({c[0],c[1],c[2],c[3]});
    return {static_cast<std::uint16_t>(ordinal),std::move(pixels),generation};
}

author::ImageQuad quad(unsigned image,int l,int t,int r,int b,int z) {
    author::ImageQuad q;
    q.image=image;
    q.material.depth_write=true;
    q.vertices={{{16*l,16*t,z,0,0},{16*r,16*t,z,16,0},
                 {16*l,16*b,z,0,16},{16*r,16*b,z,16,16}}};
    return q;
}

author::Group group() {
    author::Group g;
    g.surfaces={{{0,0,width,height}}};
    g.images={image(1,red,1),image(2,green,2)};
    // Drawing the occluder first makes the result depend on correct Z too.
    g.passes={quad(2,28,16,36,32,750),quad(1,8,8,48,40,300)};
    return g;
}

std::vector<Color> readback(WGPUDevice device,WGPUQueue queue,const Texture &target,
                          const std::function<void(WGPUCommandEncoder)> &record) {
    auto bd=WGPU_BUFFER_DESCRIPTOR_INIT;
    bd.size=pitch*height; bd.usage=WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead;
    const auto rb=wgpuDeviceCreateBuffer(device,&bd); assert(rb);
    const auto enc=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(enc);
    record(enc);
    auto from=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture=target.image;
    auto to=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer=rb;
    to.layout.bytesPerRow=pitch; to.layout.rowsPerImage=height;
    const WGPUExtent3D extent{width,height,1};
    wgpuCommandEncoderCopyTextureToBuffer(enc,&from,&to,&extent);
    const auto cmd=wgpuCommandEncoderFinish(enc,nullptr); assert(cmd);
    wgpuQueueSubmit(queue,1,&cmd);
    std::atomic_int mapped{};
    auto callback=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.mode=WGPUCallbackMode_AllowSpontaneous; callback.userdata1=&mapped;
    callback.callback=[](WGPUMapAsyncStatus status,WGPUStringView,void *p,void *) {
        *static_cast<std::atomic_int *>(p)=status==WGPUMapAsyncStatus_Success?1:-1;
    };
    wgpuBufferMapAsync(rb,WGPUMapMode_Read,0,bd.size,callback);
    while (!mapped.load()) wgpuDevicePoll(device,true,nullptr);
    assert(mapped.load()==1);
    const auto *pixels=static_cast<const Color *>(wgpuBufferGetConstMappedRange(rb,0,bd.size)); assert(pixels);
    std::vector<Color> result(pixels,pixels+width*height);
    wgpuBufferUnmap(rb); wgpuBufferRelease(rb);
    wgpuCommandBufferRelease(cmd); wgpuCommandEncoderRelease(enc);
    return result;
}

void exercise(WGPUDevice device,WGPUQueue queue) {
    const Texture color(device,gpu::Painter::color_format),other(device,gpu::Painter::color_format);
    const Texture depth(device,gpu::Painter::depth_format),other_depth(device,gpu::Painter::depth_format);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,width,height,999};
    const gpu::EffectTarget second{other.view,other_depth.view,nullptr,width,height,999};
    gpu::Painter clear; assert(clear.init(device,gpu::NearDepth::large));
    gpu::EffectRenderer renderer; assert(renderer.init(device,queue,gpu::NearDepth::large));
    const auto input=group();
    writes=uploaded=buffers=0; measuring=true;
    auto first=renderer.prepare(input,target,{0,255,255}); assert(first);
    for (unsigned i=1;i<300;++i) assert(renderer.prepare(input,target,{0,255,255}));
    measuring=false;
    std::cout<<"300 repeated groups: "<<writes<<" vertex uploads, "<<uploaded<<" B, "<<buffers<<" buffers\n";

    const auto draw=[&](const auto &work,const Texture &color,const gpu::EffectTarget &target) {
        return readback(device,queue,color,[&](auto enc) {
            assert(clear.encode(enc,{target.color,target.depth,WGPULoadOp_Clear,{0,0,1,1}},nullptr,0,{}));
            assert(renderer.record(enc,*work));
        });
    };
    const auto original=draw(first,color,target);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const auto expected=x>=28&&x<36&&y>=16&&y<32 ? green :
            x>=8&&x<48&&y>=8&&y<40 ? red : blue;
        assert(original[y*width+x]==expected);
    }

    // Only geometry is reused: target views, material revisions, alpha/depth
    // policy, scissor and author order continue to belong to each Recording.
    auto changed=input;
    changed.images.front()=image(1,green,3);
    auto &last=std::get<author::ImageQuad>(changed.passes.back());
    last.scissor=author::Scissor{10,12,20,30};
    writes=0; measuring=true;
    auto clipped=renderer.prepare(changed,second,{0,255,255}); assert(clipped);
    measuring=false;
    const auto clipped_pixels=draw(clipped,other,second);
    assert(clipped_pixels[20*width+12]==green && clipped_pixels[20*width+8]==blue);
    assert(clipped_pixels[20*width+30]==green); // original foreground still drawn
    last.material.alpha.compare=author::Material::AlphaCompare::never;
    writes=0; measuring=true;
    auto invisible=renderer.prepare(changed,second,{0,255,255}); assert(invisible);
    measuring=false;
    assert(draw(invisible,other,second)[20*width+12]==blue);

    // Changed position/UV/tint/depth and aperture cannot borrow stale bytes.
    for (unsigned kind=0;kind<5;++kind) {
        changed=input;
        auto &q=std::get<author::ImageQuad>(changed.passes.back());
        auto layout=target;
        if (kind==0) for (auto &v:q.vertices) v.x16+=16;
        if (kind==1) {
            auto texels=std::make_shared<author::RgbaImage>();
            texels->width=2;texels->height=1;
            texels->pixels={{255,0,0,255},{0,255,0,255}};
            changed.images.front().pixels=author::Image::Rgba{texels};
            for(auto &v:q.vertices)v.u16+=16;
        }
        if (kind==2) q.material.tint[0]=.5f;
        if (kind==3) for (auto &v:q.vertices) v.z=900;
        if (kind==4) layout.x_scale=.75f;
        writes=0; measuring=true;
        auto distinct=renderer.prepare(changed,layout,{0,255,255}); assert(distinct);
        measuring=false;
        const auto pixels=draw(distinct,color,layout);
        if (kind==0) assert(pixels[20*width+8]==blue);
        if (kind==1) assert(pixels[20*width+12]==green);
        if (kind==2) assert((pixels[20*width+12]==Color{128,0,0,255}));
        if (kind==3) assert(pixels[20*width+30]==red);
        if (kind==4) assert(pixels[20*width+10]==blue);
    }

    // Evict every residency entry and roll the append-only stream onto newer
    // pages while the first Recording still owns its original vertex range.
    for (unsigned i=0;i<300;++i) {
        changed=input;
        for (auto &v:std::get<author::ImageQuad>(changed.passes.back()).vertices) v.x16+=i+1;
        assert(renderer.prepare(changed,target,{0,255,255}));
    }
    assert(draw(first,color,target)==original);

    // Long animation backs off optional cache probes, but a stationary scene
    // recovers on its own. Once recognized, no further vertex upload is needed.
    for (unsigned i=0;i<64;++i) assert(renderer.prepare(input,target,{0,255,255}));
    writes=0; measuring=true;
    for (unsigned i=0;i<300;++i) assert(renderer.prepare(input,target,{0,255,255}));
    measuring=false;

    // The dedicated-buffer path is retained too. Oversized streams are still
    // accepted, but the cache cannot pin unbounded geometry or CPU snapshots.
    auto mesh=std::make_shared<author::MeshGeometry>();
    mesh->vertices={{{-.75f,.5f,.3f,1},{0,0}},{{.5f,.5f,.3f,1},{1,0}},{{-.75f,-.5f,.3f,1},{0,1}}};
    mesh->indices.resize(600);
    for (unsigned i=0;i<mesh->indices.size();++i) mesh->indices[i]=i%3;
    auto many=input;
    many.passes={author::MeshDraw{0,1,mesh,0,600,{},{}}};
    writes=buffers=0; measuring=true;
    auto large=renderer.prepare(many,target,{0,255,255}); assert(large);
    assert(renderer.prepare(many,target,{0,255,255}));
    measuring=false;
    mesh=std::make_shared<author::MeshGeometry>(*mesh);
    mesh->indices.resize(3000);
    for (unsigned i=0;i<mesh->indices.size();++i) mesh->indices[i]=i%3;
    many.passes={author::MeshDraw{0,1,mesh,0,3000,{},{}}};
    writes=buffers=0; measuring=true;
    const auto oversized=renderer.prepare(many,target,{0,255,255}); assert(oversized);
    assert(draw(oversized,color,target)==draw(large,color,target));
    measuring=false;

    // A mostly culled large plan also must not pin its large CPU capacity
    // just because the remaining GPU range contains only one visible quad.
    auto mostly_culled=input;
    author::MeshDraw hidden{0,1,mesh,0,600,{},author::Scissor{65,0,70,height-1}};
    mostly_culled.passes.assign(100,hidden);
    mostly_culled.passes.push_back(input.passes.front());
    writes=0; measuring=true;
    const auto visible=renderer.prepare(mostly_culled,target,{0,255,255}); assert(visible);
    const auto visible_pixels=draw(visible,color,target);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)
        assert(visible_pixels[y*width+x]==(x>=28&&x<36&&y>=16&&y<32?green:blue));
    measuring=false;

    renderer.reset();
    assert(renderer.init(device,queue,gpu::NearDepth::large));
    const auto enc=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(enc);
    assert(!renderer.record(enc,*first));
    wgpuCommandEncoderRelease(enc);
    writes=0; measuring=true;
    auto fresh=renderer.prepare(input,target,{0,255,255}); assert(fresh);
    measuring=false;
    assert(draw(fresh,color,target)==original);
    std::cout<<"Native geometry lifetime: exact bytes, independent material/scissor/targets, depth, eviction and reset passed\n";
}

void benchmark(WGPUDevice device,WGPUQueue queue,unsigned draws) {
    assert(draws && draws<=128);
    const Texture color(device,gpu::Painter::color_format),depth(device,gpu::Painter::depth_format);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,width,height,999};
    for (bool changing:{false,true}) {
        gpu::EffectRenderer renderer; assert(renderer.init(device,queue,gpu::NearDepth::large));
        auto input=group();
        if (draws==1) input.passes.resize(1);
        while (input.passes.size()<draws) input.passes.push_back(input.passes.back());
        assert(renderer.prepare(input,target,{0,255,255}));
        constexpr unsigned iterations=60000;
        writes=uploaded=buffers=0; measuring=true;
#ifdef CLOCK_THREAD_CPUTIME_ID
        const auto cpu_now=[] {
            timespec t{};
            assert(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t)==0);
            return double(t.tv_sec)*1e6+double(t.tv_nsec)/1e3;
        };
        const auto cpu_start=cpu_now();
#endif
        const auto start=std::chrono::steady_clock::now();
        for (unsigned i=0;i<iterations;++i) {
            if (changing) {
                auto &q=std::get<author::ImageQuad>(input.passes.back());
                q.vertices[0].x16=128+i%257;
            }
            assert(renderer.prepare(input,target,{0,255,255}));
            if (i%128==127) { wgpuQueueSubmit(queue,0,nullptr); wgpuDevicePoll(device,true,nullptr); }
        }
        const auto elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
        measuring=false;
        wgpuQueueSubmit(queue,0,nullptr); wgpuDevicePoll(device,true,nullptr);
        std::cout<<(changing?"changing":"repeated")<<" prepare: "<<elapsed/iterations<<" us/group, "
                 <<writes<<" uploads, "<<uploaded<<" B, "<<buffers<<" buffers\n";
#ifdef CLOCK_THREAD_CPUTIME_ID
        std::cout<<"render thread CPU: "<<(cpu_now()-cpu_start)/iterations<<" us/group\n";
#endif
    }
}
}

int main(int argc,char **argv) {
    const auto instance=wgpuCreateInstance(nullptr); assert(instance);
    WGPUAdapter adapter{};
    auto options=WGPU_REQUEST_ADAPTER_OPTIONS_INIT; options.backendType=WGPUBackendType_Vulkan;
    auto acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode=WGPUCallbackMode_AllowProcessEvents; acb.userdata1=&adapter;
    acb.callback=[](WGPURequestAdapterStatus s,WGPUAdapter a,WGPUStringView,void *p,void *) {
        assert(s==WGPURequestAdapterStatus_Success); *static_cast<WGPUAdapter *>(p)=a;
    };
    wgpuInstanceRequestAdapter(instance,&options,acb);
    while (!adapter) wgpuInstanceProcessEvents(instance);
    WGPUDevice device{};
    std::atomic_uint errors{};
    auto desc=WGPU_DEVICE_DESCRIPTOR_INIT;
    desc.uncapturedErrorCallbackInfo.userdata1=&errors;
    desc.uncapturedErrorCallbackInfo.callback=[](const WGPUDevice *,WGPUErrorType,WGPUStringView message,void *p,void *) {
        ++*static_cast<std::atomic_uint *>(p); std::cerr.write(message.data,message.length)<<'\n';
    };
    auto dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode=WGPUCallbackMode_AllowProcessEvents; dcb.userdata1=&device;
    dcb.callback=[](WGPURequestDeviceStatus s,WGPUDevice d,WGPUStringView,void *p,void *) {
        assert(s==WGPURequestDeviceStatus_Success); *static_cast<WGPUDevice *>(p)=d;
    };
    wgpuAdapterRequestDevice(adapter,&desc,dcb);
    while (!device) wgpuInstanceProcessEvents(instance);
    const auto queue=wgpuDeviceGetQueue(device); assert(queue);
    if (argc>1) benchmark(device,queue,argc>2?std::stoul(argv[2]):16);
    else exercise(device,queue);
    wgpuDevicePoll(device,true,nullptr); assert(!errors.load());
    wgpuQueueRelease(queue); wgpuDeviceRelease(device); wgpuAdapterRelease(adapter); wgpuInstanceRelease(instance);
}
