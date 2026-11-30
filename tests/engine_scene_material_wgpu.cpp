#include "at1/wgpu_scene.hpp"
#include <at1/hal.h>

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
extern "C" void __real_at1HalRenderPassDraw(At1HalRenderPass,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
extern "C" void __wrap_at1HalRenderPassDraw(At1HalRenderPass pass,std::uint32_t count,std::uint32_t instances,
                                                  std::uint32_t first,std::uint32_t base) {
    ++native_draws;
    __real_at1HalRenderPassDraw(pass,count,instances,first,base);
}
#endif

namespace {
constexpr unsigned width=24, height=12, pitch=256;
constexpr Color blue{0,0,255,255}, green{0,255,0,255}, yellow{255,255,0,255};
constexpr std::array<Color,4> texels{{{255,0,0,0},{255,0,0,64},{255,0,0,128},{255,0,0,192}}};

struct Target {
    At1HalTexture texture;
    At1HalTextureView view;
    Target(At1HalDevice device, At1HalTextureFormat format, At1HalTextureUsage usage) {
        auto desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        desc.size={width,height,1}; desc.format=format; desc.usage=usage;
        texture=at1HalDeviceCreateTexture(device,&desc); assert(texture);
        view=at1HalTextureCreateView(texture,nullptr); assert(view);
    }
    Target(const Target &)=delete;
    ~Target() { at1HalTextureViewRelease(view); at1HalTextureRelease(texture); }
};

At1HalBuffer buffer(At1HalDevice device, std::uint64_t bytes, At1HalBufferUsage usage) {
    auto desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT; desc.size=bytes; desc.usage=usage;
    const auto result=at1HalDeviceCreateBuffer(device,&desc); assert(result);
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

void exercise(At1HalDevice device, At1HalQueue queue, NearDepth near, bool perspective) {
    scene::Painter painter; assert(painter.init(device,near));
    scene::ImageMaterial back, front, subject, probe;
    const auto upload=[&](scene::ImageMaterial &material, const Color &color) {
        assert(material.upload(painter.materials(),device,queue,1,1,std::as_bytes(std::span(color)),false));
    };
    upload(back,blue); upload(front,yellow); upload(probe,green);
    assert(subject.upload(painter.materials(),device,queue,texels.size(),1,std::as_bytes(std::span(texels)),false));
    const Target target(device,scene::Painter::color_format,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    const Target depth(device,scene::Painter::depth_format,At1HalTextureUsage_RenderAttachment);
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
    const auto vb=buffer(device,vertices.size()*sizeof(scene::Vertex),At1HalBufferUsage_Vertex|At1HalBufferUsage_CopyDst);
    const auto rb=buffer(device,pitch*height,At1HalBufferUsage_MapRead|At1HalBufferUsage_CopyDst);
    at1HalQueueWriteBuffer(queue,vb,0,vertices.data(),vertices.size()*sizeof(scene::Vertex));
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
            {{target.view,depth.view,At1HalLoadOp_Load},effect},
        }};
        const auto encoder=at1HalBeginEncoding(device,nullptr); assert(encoder);
#ifdef AT1_COUNT_NATIVE_DRAWS
        native_draws=0;
#endif
        assert(painter.encode_ordered(encoder,vb,vertices.size(),passes));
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
            const auto copy_only=buffer(device,vertices.size()*sizeof(scene::Vertex),At1HalBufferUsage_CopyDst);
            assert(!painter.encode_ordered(encoder,copy_only,vertices.size(),late));
            at1HalBufferRelease(copy_only);
        }
        auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture=target.texture;
        auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT; dst.buffer=rb;
        dst.layout.bytesPerRow=pitch; dst.layout.rowsPerImage=height;
        const At1HalExtent3D extent{width,height,1};
        at1HalEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
        const auto commands=at1HalEncoderFinish(encoder,nullptr); assert(commands);
        at1HalSubmit(queue,1,&commands);
        std::atomic_int mapped{};
        auto map=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        map.userdata1=&mapped;
        map.callback=[](At1HalMapAsyncStatus s,At1HalStringView,void *value) {
            *static_cast<std::atomic_int*>(value)=s==At1HalMapAsyncStatus_Success?1:-1;
        };
        at1HalBufferMapAsync(rb,At1HalMapMode_Read,0,pitch*height,map);
        while (!mapped.load()) at1HalDevicePoll(device,true,nullptr);
        assert(mapped.load()==1);
        const auto *pixels=static_cast<const Color*>(at1HalBufferGetConstMappedRange(rb,0,pitch*height));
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
        at1HalBufferUnmap(rb);
        at1HalCommandBufferRelease(commands); at1HalEncoderRelease(encoder);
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
    at1HalBufferRelease(rb); at1HalBufferRelease(vb);
}
void exercise_image_identity(At1HalDevice device,At1HalQueue queue) {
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
    const auto instance=at1HalCreateContext(nullptr); assert(instance);
    At1HalAdapter adapter{};
    auto options=AT1_HAL_ADAPTER_OPTIONS_INIT;
    options.backendType=At1HalBackendType_Vulkan;
    adapter = at1HalSelectAdapter(instance,&options);
    assert(adapter);
    auto info=AT1_HAL_ADAPTER_INFO_INIT;
    assert(at1HalAdapterGetInfo(adapter,&info)==At1HalStatus_Success && info.backendType==At1HalBackendType_Vulkan);
    std::cout<<"Vulkan: "<<std::string_view(info.device.data,info.device.length)<<std::endl;
    at1HalAdapterInfoFreeMembers(info);
    At1HalDevice device{};
    auto desc=AT1_HAL_DEVICE_DESCRIPTOR_INIT;
    std::atomic_uint errors{};
    desc.uncapturedErrorCallbackInfo.userdata1=&errors;
    desc.uncapturedErrorCallbackInfo.callback=[](const At1HalDevice*,At1HalErrorType,At1HalStringView v,void *p) {
        ++*static_cast<std::atomic_uint*>(p); std::cerr.write(v.data,v.length)<<'\n';
    };
    device = at1HalOpenDevice(adapter,&desc);
    assert(device);
    auto queue=at1HalDeviceGetQueue(device); assert(queue);
    for (const auto near:{NearDepth::small,NearDepth::large})
        for (const bool perspective:{false,true}) exercise(device,queue,near,perspective);
    exercise_image_identity(device,queue);
    at1HalDevicePoll(device,true,nullptr);
    assert(!errors.load());
    at1HalQueueRelease(queue); at1HalDeviceRelease(device); at1HalAdapterRelease(adapter); at1HalContextRelease(instance);
    std::cout<<"Native Painter: perspective-correct UV, all alpha comparisons, independent color/depth effects, both depth conventions, and legacy paint defaults\n";
}
