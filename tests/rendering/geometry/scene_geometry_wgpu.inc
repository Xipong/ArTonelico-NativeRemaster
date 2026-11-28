// Included by the retail writer fixture when the pinned Linux WGPU SDK is available.
#include "at1_scene_geometry_cut.hpp"
#include "at1/wgpu_effect.hpp"
#include "gs/gpu/hwdraw.hpp"
#include <webgpu/wgpu.h>
#include <atomic>

namespace ps2::gs::gpu::hw {
namespace {
WGPUCommandEncoder fixture_encoder{};
std::uint64_t fixture_generation{};
}
// Supply the tiny fixture's already ordered encoder in place of the game
// command queue. Preparation and recording use the production scene appender.
bool scene_append(std::uint64_t generation,std::shared_ptr<const void> owned,RecordSceneWork record,SceneDepthAccess) {
    if (!fixture_encoder || generation!=fixture_generation || !owned || !record) return false;
    const auto *work=owned.get();
    record(fixture_encoder,std::span(&work,1));
    return true;
}
}

namespace {
template<class Deliver>
void verify_wgpu(const mesh::Work &work,const mesh::Position &position,
                 std::span<const std::uint8_t> bytes,Deliver &&deliver) {
    namespace wgpu=::at1::wgpu_scene;
    namespace hw=ps2::gs::gpu::hw;
    using mesh::scene_fan::Reader;
    using mesh::scene_fan::Use;
    const auto &group=work.group;
    constexpr unsigned size=64, pitch=256;
    auto instance=wgpuCreateInstance(nullptr);
    check(instance,"WGPU instance");
    auto options=WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.backendType=WGPUBackendType_Vulkan;
    WGPUAdapter adapter{};
    auto acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode=WGPUCallbackMode_AllowProcessEvents; acb.userdata1=&adapter;
    acb.callback=[](WGPURequestAdapterStatus s,WGPUAdapter a,WGPUStringView,void *v,void*) {
        if (s!=WGPURequestAdapterStatus_Success) std::abort();
        *static_cast<WGPUAdapter*>(v)=a;
    };
    wgpuInstanceRequestAdapter(instance,&options,acb);
    while (!adapter) wgpuInstanceProcessEvents(instance);
    WGPUDevice device{};
    auto dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode=WGPUCallbackMode_AllowProcessEvents; dcb.userdata1=&device;
    dcb.callback=[](WGPURequestDeviceStatus s,WGPUDevice d,WGPUStringView,void *v,void*) {
        if (s!=WGPURequestDeviceStatus_Success) std::abort();
        *static_cast<WGPUDevice*>(v)=d;
    };
    wgpuAdapterRequestDevice(adapter,nullptr,dcb);
    while (!device) wgpuInstanceProcessEvents(instance);
    const auto queue=wgpuDeviceGetQueue(device);
    auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
    td.size={size,size,1}; td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc;
    td.format=wgpu::Painter::color_format;
    const auto color=wgpuDeviceCreateTexture(device,&td);
    const auto cv=wgpuTextureCreateView(color,nullptr);
    td.usage=WGPUTextureUsage_CopyDst|WGPUTextureUsage_CopySrc;
    const auto next_surface=wgpuDeviceCreateTexture(device,&td);
    td.format=wgpu::Painter::depth_format; td.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc;
    const auto depth=wgpuDeviceCreateTexture(device,&td);
    const auto dv=wgpuTextureCreateView(depth,nullptr);
    {
        wgpu::Painter clear;
        wgpu::EffectRenderer painter;
        check(clear.init(device,wgpu::NearDepth::large) && painter.init(device,queue,wgpu::NearDepth::large),"real native WGPU consumer");
        check(hw::authored_scene_init(device,queue),"production authored scene appender initialized");
        const auto enc=wgpuDeviceCreateCommandEncoder(device,nullptr);
        const wgpu::ScenePass init{{cv,dv,WGPULoadOp_Clear,{0,0,0,0}}, {}};
        const wgpu::EffectTarget target{cv,dv,nullptr,size,size,0xffffff,.75f};
        const mesh::scene_fan::Pair pair{cv,dv,123,position.target.stamp.layout,5,size,size,640,448,0xffffff,.75f};
        constexpr float z=512.f/0x1000000;
        const auto paint_rect=[&](unsigned left,unsigned top,unsigned right,unsigned bottom,float depth,
                                  std::array<std::uint8_t,4> rgba,bool write,unsigned version) {
            auto image=std::make_shared<mesh::author::RgbaImage>();
            image->width=image->height=1; image->pixels={rgba};
            auto geometry=std::make_shared<mesh::author::MeshGeometry>();
            for (auto [x,y]:std::array{std::pair(left,top),std::pair(right,top),
                                        std::pair(right,bottom),std::pair(left,bottom)})
                geometry->vertices.push_back({{(2.f*x/size-1.f)/target.x_scale,1.f-2.f*y/size,depth,1.f},{0,0}});
            geometry->indices={0,1,2,0,2,3};
            auto material=mesh::author::Material{}; material.depth_write=write;
            mesh::author::Group next{group.surfaces,{{0,image,version,false}},
                {mesh::author::MeshDraw{0,0,std::move(geometry),0,6,material,{}}}};
            check(painter.record(enc,next,target,{255,255,255}),"ordinary native depth-tested paint");
        };
        check(clear.encode_ordered(enc,nullptr,0,std::span(&init,1)),"initialized native pair");
        paint_rect(0,30,4,31,2*z,{0,255,0,255},true,21);

        constexpr std::uint64_t order=10;
        std::array following{Reader{11,pair,Use::native_depth_test},Reader{12,pair,Use::native_depth_test},
                             Reader{13,pair,Use::native_depth_test},Reader{14,pair,Use::native_color_copy},
                             Reader{15,pair,Use::native_depth_copy},Reader{16,pair,Use::native_seal}};
        const mesh::scene_fan::Closure closure{pair,order,position.target.writes,following};
        const auto refuse=[&](const auto &proof) {
            unsigned forwarded=0;
            check(!mesh::replace_closed_fan(work,position,position,bytes,pair,order,proof,
                [](const auto &) { check(false,"refusal cannot record any native commands"); return true; },
                [&](auto original,auto regs) { ++forwarded; check(original.data()==bytes.data() && !regs,"legacy suffix untouched"); }) &&
                forwarded==1,"unproved retirement forwards original exactly once");
        };
        for (auto use:{Use::packed_color,Use::packed_depth,Use::unresolved}) {
            following[4].use=use;
            refuse(closure);
        }
        following[4].use=Use::native_depth_copy;
        following[4].pair.generation++;
        refuse(closure);
        following[4].pair=pair;
        refuse(mesh::scene_fan::Closure{pair,order,closure.writes,std::span(following).first(5)});
        auto stale=closure;
        ++stale.writes; refuse(stale);
        stale=closure;
        ++stale.pair.recording_epoch; refuse(stale);

        hw::fixture_encoder=enc;
        hw::fixture_generation=pair.generation;
        check(mesh::replace_closed_fan(work,position,position,bytes,pair,order,closure,
            [&](const auto &committed) {
                return hw::append_authored_scene({cv,dv,pair.generation,size,size,640,448,.75f},committed);
            },deliver),
            "load/store of actual color and depth commits before the original suffix is retired");
        hw::fixture_encoder=nullptr;

        // These are real ordinary painter passes, in the same encoder and on
        // the same pair. A color-only replacement lets the first paint through.
        paint_rect(0,30,64,31,z/2,{255,0,255,255},false,22);
        paint_rect(0,8,64,9,z/2,{255,0,255,255},false,22);
        paint_rect(16,30,20,31,z,{255,255,0,255},false,23);

        auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture=color;
        auto next=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; next.texture=next_surface;
        const WGPUExtent3D extent{size,size,1};
        wgpuCommandEncoderCopyTextureToTexture(enc,&src,&next,&extent);
        auto bd=WGPU_BUFFER_DESCRIPTOR_INIT; bd.size=2*pitch*size; bd.usage=WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst;
        const auto rb=wgpuDeviceCreateBuffer(device,&bd);
        auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; dst.buffer=rb; dst.layout.bytesPerRow=pitch; dst.layout.rowsPerImage=size;
        wgpuCommandEncoderCopyTextureToBuffer(enc,&next,&dst,&extent);
        src.texture=depth; src.aspect=WGPUTextureAspect_DepthOnly; dst.layout.offset=pitch*size;
        wgpuCommandEncoderCopyTextureToBuffer(enc,&src,&dst,&extent);
        const auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(queue,1,&cmd);
        std::atomic_int mapped{};
        auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT; cb.mode=WGPUCallbackMode_AllowSpontaneous; cb.userdata1=&mapped;
        cb.callback=[](WGPUMapAsyncStatus s,WGPUStringView,void *p,void*) {
            *static_cast<std::atomic_int*>(p)=s==WGPUMapAsyncStatus_Success?1:-1;
        };
        wgpuBufferMapAsync(rb,WGPUMapMode_Read,0,bd.size,cb);
        while (!mapped) wgpuDevicePoll(device,true,nullptr);
        check(mapped==1,"WGPU readback completed");
        const auto pixels=static_cast<const std::uint8_t *>(wgpuBufferGetConstMappedRange(rb,0,bd.size));
        check(pixels,"mapped colors");
        const auto pixel=[&](unsigned x,unsigned y) {
            std::array<std::uint8_t,4> result{};
            std::memcpy(result.data(),pixels+y*pitch+4*x,4);
            return result;
        };
        const auto transferred_depth=[&](unsigned x,unsigned y) {
            float value{}; std::memcpy(&value,pixels+(size+y)*pitch+4*x,4);
            return value;
        };
        check(pixel(2,30)==std::array<std::uint8_t,4>{0,255,0,255} && transferred_depth(2,30)==2*z,
              "original foreground survives fan and later draw");
        check(pixel(8,30)!=std::array<std::uint8_t,4>{255,0,255,255} && transferred_depth(8,30)==z,
              "real later GEQUAL rejects far paint because the fan owns stored depth");
        check(pixel(17,30)==std::array<std::uint8_t,4>{255,255,0,255} && transferred_depth(17,30)==z,
              "equal-depth GEQUAL passes; read-only later paint leaves depth intact");
        check(pixel(8,8)==std::array<std::uint8_t,4>{255,0,255,255} && transferred_depth(8,8)==0,
              "far control passes away from the fan without modifying the depth transfer");
        const auto &image=*std::get<mesh::author::Image::Indexed>(group.images.front().pixels);
        for (unsigned x=0;x<size;++x) {
            constexpr unsigned y=size/2;
            const auto u=(700.+320.*(2.*(x+.5)/size-1.)/.75)/1400.;
            const auto v=(40.+448.*((y+.5)/size-.5))/80.;
            const auto rgb=image.palette[image.indices[256*unsigned(v*256)+unsigned(u*256)]];
            const auto *sample=pixels+y*pitch+4*x;
            check(sample[3]==255 && pixels[4*x+3]==0,"floor covers both fringes; untouched background stays clear");
            for (unsigned i=0;i<3;++i) {
                const auto lane=(rgb>>(5*i))&31;
                check(sample[i]==((lane<<3)|(lane>>2)),"source TIM index and CLUT sampled at projected coordinate");
            }
        }
        wgpuBufferUnmap(rb); wgpuBufferRelease(rb); wgpuCommandBufferRelease(cmd); wgpuCommandEncoderRelease(enc);
        hw::authored_scene_device_reset();
    }
    wgpuTextureViewRelease(cv); wgpuTextureViewRelease(dv); wgpuTextureRelease(color); wgpuTextureRelease(depth);
    wgpuTextureRelease(next_surface);
    wgpuQueueRelease(queue); wgpuDeviceRelease(device); wgpuAdapterRelease(adapter); wgpuInstanceRelease(instance);
    std::cout << "native Vulkan: real retail fan owns color + depth; later GEQUAL/copies and 64 TIM samples pass\n";
}
}
