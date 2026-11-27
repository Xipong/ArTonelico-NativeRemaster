#include "at1/wgpu_scene.hpp"
#include <webgpu/wgpu.h>

#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <utility>
#include <vector>

namespace scene = at1::wgpu_scene;
using Color = std::array<std::uint8_t,4>;
using scene::AlphaCompare;
using scene::DepthWrite;
using scene::NearDepth;
using scene::Paint;

#ifdef AT1_COUNT_NATIVE_DRAWS
static unsigned native_draws;
extern "C" void __real_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder pass,std::uint32_t count,std::uint32_t instances,
                                                  std::uint32_t first,std::uint32_t base) {
    ++native_draws;
    __real_wgpuRenderPassEncoderDraw(pass,count,instances,first,base);
}
#endif

namespace {
constexpr unsigned width=24, height=12, pitch=256;
constexpr Color blue{0,0,255,255}, green{0,255,0,255}, yellow{255,255,0,255};
constexpr std::array<Color,4> texels{{{255,0,0,0},{255,0,0,64},{255,0,0,128},{255,0,0,192}}};

struct Target {
    WGPUTexture texture;
    WGPUTextureView view;
    Target(WGPUDevice device, WGPUTextureFormat format, WGPUTextureUsage usage) {
        auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;
        desc.size={width,height,1}; desc.format=format; desc.usage=usage;
        texture=wgpuDeviceCreateTexture(device,&desc); assert(texture);
        view=wgpuTextureCreateView(texture,nullptr); assert(view);
    }
    Target(const Target &)=delete;
    ~Target() { wgpuTextureViewRelease(view); wgpuTextureRelease(texture); }
};

WGPUBuffer buffer(WGPUDevice device, std::uint64_t bytes, WGPUBufferUsage usage) {
    auto desc=WGPU_BUFFER_DESCRIPTOR_INIT; desc.size=bytes; desc.usage=usage;
    const auto result=wgpuDeviceCreateBuffer(device,&desc); assert(result);
    return result;
}

void quad(std::vector<scene::Vertex> &vertices, unsigned top, unsigned bottom, float z, float opacity=1) {
    const auto y=[](unsigned v) { return 1.f-2.f*v/height; };
    const std::array<scene::Vertex,4> corners{{
        {-1,y(top),z,0,0,1,1,1,opacity},{1,y(top),z,1,0,1,1,1,opacity},
        {-1,y(bottom),z,0,1,1,1,1,opacity},{1,y(bottom),z,1,1,1,1,1,opacity},
    }};
    for (auto i:{0,1,2,1,3,2}) vertices.push_back(corners[i]);
}

void exercise(WGPUDevice device, WGPUQueue queue, NearDepth near, bool perspective) {
    scene::Painter painter; assert(painter.init(device,near));
    scene::ImageMaterial back, front, subject, probe;
    const auto upload=[&](scene::ImageMaterial &material, const Color &color) {
        assert(material.upload(painter.materials(),device,queue,1,1,std::as_bytes(std::span(color)),false));
    };
    upload(back,blue); upload(front,yellow); upload(probe,green);
    assert(subject.upload(painter.materials(),device,queue,texels.size(),1,std::as_bytes(std::span(texels)),false));
    const Target target(device,scene::Painter::color_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    const Target depth(device,scene::Painter::depth_format,WGPUTextureUsage_RenderAttachment);
    const auto z=[near](float near_small) { return near==NearDepth::small ? near_small : 1.f-near_small; };
    std::vector<scene::Vertex> vertices;
    quad(vertices,0,height,z(.75f));
    quad(vertices,8,height,z(.125f));
    quad(vertices,0,height,z(.25f),.5f); // shaded alpha bytes: 0, 32, 64, 96
    if (perspective) for (unsigned i=12;i<18;++i) {
        auto &v=vertices[i];
        v.w = v.u==0 ? 1.f : 4.f;
        v.x *= v.w; v.y *= v.w; v.z *= v.w;
    }
    quad(vertices,4,height,z(.5f));
    const auto vb=buffer(device,vertices.size()*sizeof(scene::Vertex),WGPUBufferUsage_Vertex|WGPUBufferUsage_CopyDst);
    const auto rb=buffer(device,pitch*height,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(queue,vb,0,vertices.data(),vertices.size()*sizeof(scene::Vertex));
    const std::array<scene::Draw,2> seed{{{back.group(),0,6},{front.group(),6,6}}};
    const scene::Draw after{probe.group(),18,6};

    // The top row band observes color before the later probe can touch it. The
    // middle band observes depth via that probe; the last has a nearer occluder
    // already in depth and must remain unchanged even with subject writes off.
    const auto run=[&](Paint paint, scene::MaterialPolicy policy, unsigned accepted, bool writes_depth,
                       bool refusal_control=false) {
        const scene::Draw draw{subject.group(),12,6,paint,policy};
        auto one=draw, two=draw;
        one.count=two.count=3; two.first+=3;
        const std::array effect{one,two,after};
        const std::array<scene::ScenePass,2> passes{{
            {{target.view,depth.view},seed},
            {{target.view,depth.view,WGPULoadOp_Load},effect},
        }};
        const auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(encoder);
#ifdef AT1_COUNT_NATIVE_DRAWS
        native_draws=0;
#endif
        assert(painter.encode_ordered(encoder,vb,vertices.size(),passes));
#ifdef AT1_COUNT_NATIVE_DRAWS
        assert(native_draws==4); // Two seed materials, the joined subject triangles, then probe.
#endif
        if (refusal_control) {
            auto invalid=draw;
            auto late=passes;
            late[0].target.clear={1,0,1,1};
            late[0].draws={};
            late[1].draws=std::span(&invalid,1);
            invalid.policy.alpha.compare=static_cast<AlphaCompare>(255);
            assert(!painter.encode_ordered(encoder,vb,vertices.size(),late));
            invalid=draw;
            invalid.policy.depth_write=static_cast<DepthWrite>(255);
            assert(!painter.encode_ordered(encoder,vb,vertices.size(),late));

            invalid=draw;
            const auto copy_only=buffer(device,vertices.size()*sizeof(scene::Vertex),WGPUBufferUsage_CopyDst);
            assert(!painter.encode_ordered(encoder,copy_only,vertices.size(),late));
            wgpuBufferRelease(copy_only);
        }
        auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture=target.texture;
        auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; dst.buffer=rb;
        dst.layout.bytesPerRow=pitch; dst.layout.rowsPerImage=height;
        const WGPUExtent3D extent{width,height,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
        const auto commands=wgpuCommandEncoderFinish(encoder,nullptr); assert(commands);
        wgpuQueueSubmit(queue,1,&commands);
        std::atomic_int mapped{};
        auto map=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        map.mode=WGPUCallbackMode_AllowSpontaneous; map.userdata1=&mapped;
        map.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *value,void*) {
            *static_cast<std::atomic_int*>(value)=s==WGPUMapAsyncStatus_Success?1:-1;
        };
        wgpuBufferMapAsync(rb,WGPUMapMode_Read,0,pitch*height,map);
        while (!mapped.load()) wgpuDevicePoll(device,true,nullptr);
        assert(mapped.load()==1);
        const auto *pixels=static_cast<const Color*>(wgpuBufferGetConstMappedRange(rb,0,pitch*height));
        assert(pixels);
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const double screen_u=(x+.5)/width;
            const double sample_u=perspective ? (screen_u/4)/(1-screen_u+screen_u/4) : screen_u;
            const unsigned slot=static_cast<unsigned>(sample_u*texels.size());
            const std::uint8_t a=texels[slot][3]/2;
            const Color shaded=paint==Paint::solid ? Color{a,0,0,a} :
                paint==Paint::source_over ? Color{a,0,std::uint8_t(255-a),255} : Color{a,0,255,255};
            const bool pass=(accepted & (1u<<slot))!=0;
            const auto expected=y>=8 ? yellow : y>=4 ? (pass && writes_depth ? shaded : green) :
                pass ? shaded : blue;
            if (pixels[y*pitch/4+x]!=expected) {
                std::cerr<<"color/depth mismatch at "<<x<<','<<y<<" compare="<<unsigned(policy.alpha.compare)
                         <<" reference="<<unsigned(policy.alpha.reference)<<" paint="<<unsigned(paint)
                         <<" depth write="<<unsigned(policy.depth_write)<<'\n';
                for (auto c:pixels[y*pitch/4+x]) std::cerr<<unsigned(c)<<' ';
                std::cerr<<" != ";
                for (auto c:expected) std::cerr<<unsigned(c)<<' ';
                std::cerr<<'\n';
                std::abort();
            }
        }
        wgpuBufferUnmap(rb);
        wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder);
    };

    const std::array comparisons{
        std::pair{AlphaCompare::always,0b1111u}, std::pair{AlphaCompare::never,0b0000u},
        std::pair{AlphaCompare::less,0b0011u}, std::pair{AlphaCompare::less_equal,0b0111u},
        std::pair{AlphaCompare::equal,0b0100u}, std::pair{AlphaCompare::greater_equal,0b1100u},
        std::pair{AlphaCompare::greater,0b1000u}, std::pair{AlphaCompare::not_equal,0b1011u},
    };
    for (const auto [compare,expected]:comparisons)
        run(Paint::solid,{{compare,64},DepthWrite::enabled},expected,true);
    run(Paint::solid,{{AlphaCompare::equal,32},DepthWrite::disabled},0b0010,false);
    run(Paint::solid,{},0b1111,true);
    run(Paint::source_over,{},0b1111,false);
    run(Paint::additive,{},0b1111,false);
    for (const auto paint:{Paint::source_over,Paint::additive})
        run(paint,{{AlphaCompare::greater_equal,64},DepthWrite::enabled},0b1100,true);
    run(Paint::solid,{{AlphaCompare::greater,0}},0b1110,true,true);
    wgpuBufferRelease(rb); wgpuBufferRelease(vb);
}
void exercise_image_identity(WGPUDevice device,WGPUQueue queue) {
    namespace author=at1::effect_author;
    namespace source=at1::hse_source;
    scene::Painter painter;
    assert(painter.init(device,NearDepth::small));
    scene::TextureResourceManager manager(painter.materials(),device,queue);
    assert(manager.ready());
    const auto rgba=std::make_shared<author::RgbaImage>(author::RgbaImage{1,1,{{128,96,64,128}}});
    author::Image image{1,author::Image::Rgba{rgba},1,false};
    const auto acquire=[&](const author::Image &candidate,source::Opacity opacity={}) {
        std::array<std::shared_ptr<scene::ImageMaterial>,1> result{};
        assert(manager.acquire(std::span(&candidate,1),opacity,result));
        return result[0];
    };
    const auto first=acquire(image);
    assert(acquire(image,{1,2,3})==first); // RGBA owns its alpha
    auto changed=image;changed.linear=true;
    assert(acquire(changed)!=first);
    changed=image;changed.sampling=author::Image::Sampling::straight_alpha128;
    assert(acquire(changed)!=first);
    manager.reset();
    const auto oldest=acquire(image);
    changed=image;++changed.generation;
    const auto second=acquire(changed);
    for(std::size_t i=2;i<manager.max_images;++i) {
        changed.generation=i+1;
        assert(acquire(changed)!=oldest);
    }
    assert(acquire(image)==oldest); // refresh older entry
    changed.generation=manager.max_images+1;
    assert(acquire(changed)!=second);
    assert(acquire(image)==oldest);
    changed.generation=2;
    assert(acquire(changed)!=second); // retained external reference is valid but evicted
}
} // namespace

int main() {
    const auto instance=wgpuCreateInstance(nullptr); assert(instance);
    WGPUAdapter adapter{};
    auto options=WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.backendType=WGPUBackendType_Vulkan;
    auto acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode=WGPUCallbackMode_AllowProcessEvents; acb.userdata1=&adapter;
    acb.callback=[](WGPURequestAdapterStatus s,WGPUAdapter a,WGPUStringView,void *p,void*) {
        assert(s==WGPURequestAdapterStatus_Success); *static_cast<WGPUAdapter*>(p)=a;
    };
    wgpuInstanceRequestAdapter(instance,&options,acb);
    while (!adapter) wgpuInstanceProcessEvents(instance);
    auto info=WGPU_ADAPTER_INFO_INIT;
    assert(wgpuAdapterGetInfo(adapter,&info)==WGPUStatus_Success && info.backendType==WGPUBackendType_Vulkan);
    std::cout<<"Vulkan: "<<std::string_view(info.device.data,info.device.length)<<std::endl;
    wgpuAdapterInfoFreeMembers(info);
    WGPUDevice device{};
    auto dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode=WGPUCallbackMode_AllowProcessEvents; dcb.userdata1=&device;
    dcb.callback=[](WGPURequestDeviceStatus s,WGPUDevice d,WGPUStringView,void *p,void*) {
        assert(s==WGPURequestDeviceStatus_Success); *static_cast<WGPUDevice*>(p)=d;
    };
    auto desc=WGPU_DEVICE_DESCRIPTOR_INIT;
    std::atomic_uint errors{};
    desc.uncapturedErrorCallbackInfo.userdata1=&errors;
    desc.uncapturedErrorCallbackInfo.callback=[](const WGPUDevice*,WGPUErrorType,WGPUStringView v,void *p,void*) {
        ++*static_cast<std::atomic_uint*>(p); std::cerr.write(v.data,v.length)<<'\n';
    };
    wgpuAdapterRequestDevice(adapter,&desc,dcb);
    while (!device) wgpuInstanceProcessEvents(instance);
    auto queue=wgpuDeviceGetQueue(device); assert(queue);
    for (const auto near:{NearDepth::small,NearDepth::large})
        for (const bool perspective:{false,true}) exercise(device,queue,near,perspective);
    exercise_image_identity(device,queue);
    wgpuDevicePoll(device,true,nullptr);
    assert(!errors.load());
    wgpuQueueRelease(queue); wgpuDeviceRelease(device); wgpuAdapterRelease(adapter); wgpuInstanceRelease(instance);
    std::cout<<"Native Painter: perspective-correct UV, all alpha comparisons, independent color/depth effects, both depth conventions, and legacy paint defaults\n";
}
