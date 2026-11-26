#include "native_model_direct_fixture.hpp"
#include "at1/wgpu_effect.hpp"
#include <webgpu/wgpu.h>
#include <atomic>

using namespace direct_fixture;
namespace gpu=at1::wgpu_scene;
namespace author=at1::effect_author;
ordered::Packet retail(const direct::Shape &,const Matrix &,const Matrix &,const Words &);

namespace {
using Pixel=std::array<std::uint8_t,4>;
constexpr Pixel floor_color{17,31,119,255},cover_color{21,219,40,255},
    model_color{64,160,200,255},far_color{210,7,190,255},tie_color{231,180,10,255};
struct Readback {
    std::vector<Pixel> color;
    std::vector<float> depth;
    bool operator==(const Readback &) const=default;
};
struct Target {
    WGPUTexture color{},depth{};
    WGPUTextureView cv{},dv{};
    unsigned width,height;
    Target(WGPUDevice device,unsigned w,unsigned h):width(w),height(h) {
        auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;desc.size={w,h,1};
        desc.format=gpu::Painter::color_format;
        desc.usage=WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc;
        color=wgpuDeviceCreateTexture(device,&desc);
        desc.format=gpu::Painter::depth_format;
        depth=wgpuDeviceCreateTexture(device,&desc);check(color && depth,"GPU target");
        cv=wgpuTextureCreateView(color,nullptr);dv=wgpuTextureCreateView(depth,nullptr);check(cv && dv,"GPU view");
    }
    ~Target() {
        wgpuTextureViewRelease(cv);wgpuTextureViewRelease(dv);
        wgpuTextureRelease(color);wgpuTextureRelease(depth);
    }
};
author::Group band(Pixel color,int left,int top,int right,int bottom,int z) {
    constexpr author::ClipTransform clip{1728*16,1824*16,640,448};
    auto image=std::make_shared<const author::RgbaImage>(author::RgbaImage{1,1,{color}});
    const auto corner=[&](int x,int y,int u,int v) {return author::SpriteVertex{clip.x16+16*x,clip.y16+16*y,z,u,v};};
    author::Material paint;paint.depth_write=true;
    return {{{clip}},{{1,std::move(image),std::uint64_t(z)+1,false}},
        {author::ImageQuad{0,1,{corner(left,top,0,0),corner(right,top,16,0),
                              corner(left,bottom,0,16),corner(right,bottom,16,16)},paint,{}}}};
}
class Witness {
    WGPUInstance instance{};
    WGPUAdapter adapter{};
    WGPUDevice device{};
    WGPUQueue queue{};
    std::atomic_uint errors{};
    gpu::Painter clear;
    gpu::EffectRenderer renderer;
    unsigned cases{},pixels{};

    Readback read(WGPUCommandEncoder encoder,const Target &target) {
        const auto pitch=(target.width*4+255)&~255u;
        const std::uint64_t plane=std::uint64_t(pitch)*target.height;
        auto bd=WGPU_BUFFER_DESCRIPTOR_INIT;bd.size=2*plane;bd.usage=WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead;
        const auto buffer=wgpuDeviceCreateBuffer(device,&bd);check(buffer,"readback buffer");
        auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        src.texture=target.color;dst.buffer=buffer;dst.layout.bytesPerRow=pitch;
        const WGPUExtent3D extent{target.width,target.height,1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
        src.texture=target.depth;src.aspect=WGPUTextureAspect_DepthOnly;dst.layout.offset=plane;
        wgpuCommandEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
        const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);check(commands,"GPU commands");
        wgpuQueueSubmit(queue,1,&commands);
        std::atomic_int mapped{};auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode=WGPUCallbackMode_AllowSpontaneous;cb.userdata1=&mapped;
        cb.callback=[](WGPUMapAsyncStatus status,WGPUStringView,void *p,void*) {
            *static_cast<std::atomic_int*>(p)=status==WGPUMapAsyncStatus_Success ? 1 : -1;
        };
        wgpuBufferMapAsync(buffer,WGPUMapMode_Read,0,bd.size,cb);
        while (!mapped.load()) wgpuDevicePoll(device,true,nullptr);
        check(mapped.load()==1,"GPU map");
        const auto *bytes=static_cast<const std::byte*>(wgpuBufferGetConstMappedRange(buffer,0,bd.size));check(bytes,"GPU mapped range");
        Readback out;out.color.resize(std::size_t(target.width)*target.height);out.depth.resize(out.color.size());
        for (unsigned y=0;y<target.height;++y) {
            std::memcpy(out.color.data()+std::size_t(y)*target.width,bytes+std::size_t(y)*pitch,target.width*4);
            std::memcpy(out.depth.data()+std::size_t(y)*target.width,bytes+plane+std::size_t(y)*pitch,target.width*4);
        }
        wgpuBufferUnmap(buffer);wgpuBufferRelease(buffer);
        wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);check(!errors,"GPU validation errors");
        return out;
    }
    Readback render(const Target &target,float dx,float dy,unsigned negative=0) {
        auto w=identity();w[3]=words(dx,dy,0,1);
        auto native=direct::build(shape(),camera(),w,guard(),0x40,9);
        check(bool(native),"native source pose");
        const std::vector<ordered::Packet> original{control(0),retail(shape(),camera(),w,guard()),control(1)};
        const auto enc=wgpuDeviceCreateCommandEncoder(device,nullptr);check(enc,"encoder");
        check(clear.encode(enc,{target.cv,target.dv,WGPULoadOp_Clear,{0,0,0,0}},nullptr,0,{}),"clear target");
        const gpu::EffectTarget destination{target.cv,target.dv,nullptr,target.width,target.height,65535};
        const auto record=[&](const author::Group &group) {
            const auto work=renderer.prepare(group,destination,{0,255,255});
            return work && renderer.record(enc,*work);
        };
        check(record(band(floor_color,0,0,640,448,100)),"prior floor");
        check(record(band(cover_color,300,100,340,350,30001)),"prior closer object");
        const auto probes=[&] {
            check(record(band(far_color,0,180,640,195,29999)),"later farther probe");
            check(record(band(tie_color,0,240,640,255,30000)),"later equal-depth probe");
        };
        if (negative==2) probes();
        ordered::Capture capture;
        at1::scene_transport::Ticket ticket{};
        const at1::scene_transport::Stamp stamp{4,9};
        check(ordered::pending.try_publish(stamp,std::move(*native),[&](auto t) noexcept {ticket=t;return true;})==
            at1::scene_transport::Publish::queued,"GPU source work publish");
        unsigned stages=0,replayed=0;
        const auto replay=[&](const ordered::Packet &p) {
            check(stages==1,"original kicks replayed before native GPU acceptance");
            const auto &old=original[replayed++];check(p.path==old.path && p.bytes.size()==old.bytes.size(),"packet layout changed");
            auto bytes=old.bytes;
            if (p.path==1) for (unsigned i=0;i<6;++i) bytes[16*(6+3*i)+13]|=128;
            check(p.bytes==bytes,"GPU acceptance changed more than source ADC bits");
        };
        const auto stage=[&](const direct::Draw &draw) {
            auto group=draw.group;
            if (negative==1) std::get<author::MeshDraw>(group.passes.front()).material.depth_write=false;
            if (!record(group)) return false;
            ++stages;return true;
        };
        capture.marker({ticket,ordered::Kind::begin,0},stamp,true,stage,replay);
        for (const auto &p:original) check(capture.packet(p.path,p.bytes.data(),unsigned(p.bytes.size()/16),unsigned(p.bytes.size()),replay),"GPU packet capture");
        capture.marker({ticket,ordered::Kind::end,0},stamp,true,stage,replay);
        check(stages==1 && replayed==3 && !capture.active(),"native GPU receipt");
        if (negative!=2) probes();
        return read(enc,target);
    }
public:
    Witness() {
        instance=wgpuCreateInstance(nullptr);check(instance,"GPU instance");
        auto options=WGPU_REQUEST_ADAPTER_OPTIONS_INIT;options.backendType=WGPUBackendType_Vulkan;
        auto acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        acb.mode=WGPUCallbackMode_AllowProcessEvents;acb.userdata1=&adapter;
        acb.callback=[](WGPURequestAdapterStatus status,WGPUAdapter a,WGPUStringView,void *p,void*) {
            check(status==WGPURequestAdapterStatus_Success,"Vulkan adapter");*static_cast<WGPUAdapter*>(p)=a;
        };
        wgpuInstanceRequestAdapter(instance,&options,acb);
        while (!adapter) wgpuInstanceProcessEvents(instance);
        auto desc=WGPU_DEVICE_DESCRIPTOR_INIT;
        desc.uncapturedErrorCallbackInfo.userdata1=&errors;
        desc.uncapturedErrorCallbackInfo.callback=[](WGPUDevice const*,WGPUErrorType,WGPUStringView message,void *p,void*) {
            ++*static_cast<std::atomic_uint*>(p);std::cerr<<std::string_view(message.data,message.length)<<'\n';
        };
        auto dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
        dcb.mode=WGPUCallbackMode_AllowProcessEvents;dcb.userdata1=&device;
        dcb.callback=[](WGPURequestDeviceStatus status,WGPUDevice d,WGPUStringView,void *p,void*) {
            check(status==WGPURequestDeviceStatus_Success,"Vulkan device");*static_cast<WGPUDevice*>(p)=d;
        };
        wgpuAdapterRequestDevice(adapter,&desc,dcb);
        while (!device) wgpuInstanceProcessEvents(instance);
        queue=wgpuDeviceGetQueue(device);check(queue,"GPU queue");
        check(clear.init(device,gpu::NearDepth::large) && renderer.init(device,queue,gpu::NearDepth::large),"native renderer");
    }
    ~Witness() {
        renderer.reset();clear.reset();wgpuQueueRelease(queue);wgpuDeviceRelease(device);
        wgpuAdapterRelease(adapter);wgpuInstanceRelease(instance);
    }
    void check_case(unsigned width,unsigned height,float dx,float dy) {
        const Target target(device,width,height);
        const auto result=render(target,dx,dy);
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            // Independent coverage at the native PC sample centers. The VU
            // source positions are compared separately bit-for-bit; this
            // does not claim the GS sample convention at fractional edges.
            const double px=(x+.5)*640/width,py=(y+.5)*448/height;
            Pixel want=floor_color;unsigned z=100;
            const auto layer=[&](bool inside,Pixel c,unsigned depth) {if (inside && depth>=z) {want=c;z=depth;}};
            layer(px>=300 && px<340 && py>=100 && py<350,cover_color,30001);
            layer(px>=220+dx && px<420+dx && py>=124+dy && py<324+dy,model_color,30000);
            layer(py>=180 && py<195,far_color,29999);
            layer(py>=240 && py<255,tie_color,30000);
            const auto i=std::size_t(y)*width+x;
            if (result.color[i]!=want || result.depth[i]!=float(z)/65536.f) {
                std::cerr<<"GPU mismatch "<<width<<'x'<<height<<" at "<<x<<','<<y<<" expected depth "<<float(z)/65536.f<<" actual "<<result.depth[i]<<'\n';
                throw std::runtime_error("ordered color/depth readback differs");
            }
        }
        if (!cases) {
            const auto no_write=render(target,dx,dy,1),reordered=render(target,dx,dy,2);
            check(no_write.color!=result.color && no_write.depth!=result.depth,"depth negative control ineffective");
            check(reordered.color!=result.color,"ordered native handoff negative control ineffective");
        }
        ++cases;pixels+=width*height;
    }
    void finish() {check(cases==6 && !errors,"GPU witness count");std::cout<<"native bank8 Vulkan: cases="<<cases<<" exact_rgba_depth_pixels="<<pixels<<" depth/order controls=2 API errors=0\n";}
};
}
int main() {
    try {
        Witness witness;
        for (auto size:std::array<std::array<unsigned,2>,3>{{{320,224},{640,448},{960,672}}}) {
            witness.check_case(size[0],size[1],0,0);
            witness.check_case(size[0],size[1],11.25f,-7.25f);
        }
        witness.finish();
    } catch (const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
}
