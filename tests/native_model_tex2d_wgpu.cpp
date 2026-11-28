#include "at1/native_model_tex2d.hpp"
#include "at1/wgpu_effect.hpp"
#include <webgpu/wgpu.h>

#include <array>
#include <atomic>
#include <cassert>
#include <iostream>
#include <iterator>
#include <string_view>
#include <vector>

namespace model = at1::native_model;
namespace gpu = at1::wgpu_scene;
namespace author = at1::effect_author;
namespace {
constexpr std::uint32_t width=173,height=149,pitch=768;
struct Texture {
    WGPUTexture image{};
    WGPUTextureView view{};
    Texture(WGPUDevice device,WGPUTextureFormat format,WGPUTextureUsage usage) {
        auto desc=WGPU_TEXTURE_DESCRIPTOR_INIT;
        desc.size={width,height,1}; desc.format=format; desc.usage=usage;
        image=wgpuDeviceCreateTexture(device,&desc); assert(image);
        view=wgpuTextureCreateView(image,nullptr); assert(view);
    }
    ~Texture() { wgpuTextureViewRelease(view); wgpuTextureRelease(image); }
};

std::vector<char> readback(WGPUDevice device,WGPUQueue queue,WGPUCommandEncoder encoder,WGPUTexture color) {
    auto desc=WGPU_BUFFER_DESCRIPTOR_INIT;
    desc.size=pitch*height; desc.usage=WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead;
    const auto rb=wgpuDeviceCreateBuffer(device,&desc); assert(rb);
    auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; src.texture=color;
    auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT; dst.buffer=rb;
    dst.layout.bytesPerRow=pitch; dst.layout.rowsPerImage=height;
    const WGPUExtent3D extent{width,height,1};
    wgpuCommandEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
    const auto commands=wgpuCommandEncoderFinish(encoder,nullptr); assert(commands);
    wgpuQueueSubmit(queue,1,&commands);
    std::atomic_int mapped{};
    auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT; cb.mode=WGPUCallbackMode_AllowSpontaneous; cb.userdata1=&mapped;
    cb.callback=[](WGPUMapAsyncStatus status,WGPUStringView,void *p,void*) {
        *static_cast<std::atomic_int*>(p)=status==WGPUMapAsyncStatus_Success?1:-1;
    };
    wgpuBufferMapAsync(rb,WGPUMapMode_Read,0,pitch*height,cb);
    while (!mapped) wgpuDevicePoll(device,true,nullptr);
    assert(mapped==1);
    const auto *bytes=static_cast<const char*>(wgpuBufferGetConstMappedRange(rb,0,pitch*height)); assert(bytes);
    std::vector<char> image;
    image.reserve(width*height*4);
    for (std::uint32_t y=0;y<height;++y) image.insert(image.end(),bytes+y*pitch,bytes+y*pitch+width*4);
    wgpuBufferUnmap(rb); wgpuBufferRelease(rb);
    wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder);
    return image;
}

void emit_picture(WGPUDevice device,WGPUQueue queue,WGPUCommandEncoder encoder,WGPUTexture color) {
    const auto image=readback(device,queue,encoder,color);
    std::cout.write(image.data(),static_cast<std::streamsize>(image.size()));
}

void render(WGPUDevice device,WGPUQueue queue,const model::TexturedShapeDraw &owned) {
    const Texture color(device,gpu::Painter::color_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,WGPUTextureUsage_RenderAttachment);
    gpu::Painter clear; assert(clear.init(device));
    gpu::EffectRenderer renderer; assert(renderer.init(device,queue,gpu::NearDepth::small));
    const author::Group group{{{{0,0,width,height}}},{owned.image},{owned.draw}};
    const gpu::EffectTarget target{color.view,depth.view,{},width,height,1};
    const auto recording=renderer.prepare(group,target,{0,255,255});
    assert(recording);
    auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(encoder);
    const gpu::ScenePass initialize{{color.view,depth.view,WGPULoadOp_Clear,{0,0,0,0}}, {}};
    assert(clear.encode_ordered(encoder,nullptr,0,std::span(&initialize,1)));
    assert(renderer.record(encoder,*recording));
    emit_picture(device,queue,encoder,color.image);
}
} // namespace

#ifdef AT1_NATIVE_MODEL_LIVE
#include "native_model_author_wgpu.inc"
#include "model_shadow_motion.hpp"
namespace {
author::ImageQuad band(author::ClipTransform clip,unsigned image,int l,int t,int r,int b,int z,bool write=false) {
    const auto corner=[&](int x,int y,int u,int v) {
        return author::SpriteVertex{clip.x16+16*int(clip.width)*x/100,clip.y16+16*int(clip.height)*y/100,z,u,v};
    };
    author::Material material;
    material.depth_write=write;
    return {0,static_cast<std::uint16_t>(image),{corner(l,t,0,0),corner(r,t,16,0),corner(l,b,0,16),corner(r,b,16,16)},material,{}};
}

struct FixtureLayers {
    author::Image floor{101,std::make_shared<const author::RgbaImage>(author::RgbaImage{1,1,{{10,45,120,255}}}),101};
    author::Image cover{102,std::make_shared<const author::RgbaImage>(author::RgbaImage{1,1,{{14,220,30,255}}}),102};
    author::Image hud{103,std::make_shared<const author::RgbaImage>(author::RgbaImage{1,1,{{230,180,10,128}}}),103};
    author::Image probe{104,std::make_shared<const author::RgbaImage>(author::RgbaImage{1,1,{{210,7,190,255}}}),104};

    author::Group scene(const Sample &sample,bool ordered) const {
        auto result=sample.group;
        result.passes.insert(result.passes.begin(),author::Clear{0,{}});
        if (ordered) {
            const auto clip=result.surfaces.front().clip;
            result.images.insert(result.images.end(),{floor,cover,hud});
            result.passes.insert(result.passes.begin()+1,{band(clip,101,2,3,98,97,0xfffffe),
                                                        band(clip,102,44,30,51,68,0,true)});
            result.passes.emplace_back(band(clip,103,35,42,75,49,0));
        }
        return result;
    }

    void append_depth_probe(gpu::EffectRenderer &renderer,WGPUCommandEncoder enc,gpu::EffectTarget target,
                            author::ClipTransform clip) const {
        const author::Group later{{{clip}},{probe},{band(clip,104,0,55,100,62,0xfffffe)}};
        const auto work=renderer.prepare(later,target,{0,255,255});
        assert(work && renderer.record(enc,*work)); // load, verify retained depth, not just final color
    }
};

void record_original(gpu::Painter &clear,gpu::EffectRenderer &renderer,WGPUCommandEncoder enc,
                     author::Group group,gpu::EffectTarget target) {
    assert(std::holds_alternative<author::Clear>(group.passes.front()));
    group.passes.erase(group.passes.begin());
    const auto work=renderer.prepare(group,target,{0,255,255});
    assert(work && clear.encode(enc,{target.color,target.depth,WGPULoadOp_Clear,{0,0,0,0}},nullptr,0,{}));
    assert(renderer.record(enc,*work));
}

void render_motion(WGPUDevice device,WGPUQueue queue,const Sample &left,const Sample &right,bool ordered,bool quarter) {
    namespace hw=ps2::gs::gpu::hw;
    hw::ModelShadowMotion shadow;
    hw::OrderedModelMotion playback(device);
    const Texture color(device,gpu::Painter::color_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,WGPUTextureUsage_RenderAttachment);
    const Texture color_a(device,gpu::Painter::color_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    const Texture color_b(device,gpu::Painter::color_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    const Texture depth_a(device,gpu::Painter::depth_format,WGPUTextureUsage_RenderAttachment);
    const Texture depth_b(device,gpu::Painter::depth_format,WGPUTextureUsage_RenderAttachment);
    constexpr gpu::PoseTarget layout{9001,width,height};
    constexpr unsigned zmax=0xffffff;
    const auto a_target=gpu::HeldSceneTarget::retain(layout,101,color_a.image,depth_a.image,zmax);
    const auto b_target=gpu::HeldSceneTarget::retain(layout,102,color_b.image,depth_b.image,zmax);
    const auto output=gpu::HeldSceneTarget::retain(layout,103,color.image,depth.image,zmax);
    const auto depth_alias=gpu::HeldSceneTarget::retain(layout,104,color.image,depth_b.image,zmax);
    const auto source_alias=gpu::HeldSceneTarget::retain(layout,105,color_b.image,depth_a.image,zmax);
    assert(a_target && b_target && output && depth_alias && source_alias);
    assert(!gpu::HeldSceneTarget::retain(layout,105,depth.image,color.image,zmax));
    gpu::EffectRenderer renderer;
    assert(renderer.init(device,queue,gpu::NearDepth::small,gpu::Interpolation::enabled));
    gpu::Painter clear; assert(clear.init(device,gpu::NearDepth::small));
    assert(left.witness==right.witness);
    assert(left.group.images.front().pixels==right.group.images.front().pixels);
    const FixtureLayers layers;
    const auto a_group=layers.scene(left,ordered), b_group=layers.scene(right,ordered);
    const auto seal=[&](const Sample &sample,std::uint64_t picture,std::uint64_t bank) {
        shadow.reset(); // next ordered draw interval starts at VBlank
        assert(shadow.stage(sample.stamp,sample.witness,sample.time_ns,sample.group));
        shadow.seal(sample.stamp,picture);
        assert(!shadow.take(picture,sample.stamp.layout+1,bank));
        assert(!shadow.take(picture+1,sample.stamp.layout,bank));
        assert(!shadow.take(picture,sample.stamp.layout,0));
        auto result=shadow.take(picture,sample.stamp.layout,bank);
        assert(result && result->bank==bank && !shadow.take(picture,sample.stamp.layout,bank));
        return result->interval;
    };
    auto a=seal(left,751,101), b=seal(right,752,102);
    shadow.reset();
    assert(shadow.stage(right.stamp,right.witness,right.time_ns,right.group));
    assert(!shadow.stage(right.stamp,right.witness,right.time_ns,right.group));
    shadow.seal(right.stamp,752);
    assert(!shadow.take(752,right.stamp.layout,102));
    shadow.reset();
    assert(shadow.stage(right.stamp,right.witness,right.time_ns,right.group));
    shadow.reset();
    shadow.seal(right.stamp,752);
    assert(!shadow.take(752,right.stamp.layout,102));

    const auto submit=[&](WGPUCommandEncoder enc) {
        const auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
        assert(cmd);
        const auto index=wgpuQueueSubmitForIndex(queue,1,&cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
        assert(index);
        return gpu::MotionFence{77,index};
    };
    const auto observe_completion=[&](gpu::MotionFence submitted) {
        std::atomic_bool complete{};
        auto cb=WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
        cb.mode=WGPUCallbackMode_AllowSpontaneous;
        cb.userdata1=&complete;
        cb.callback=[](WGPUQueueWorkDoneStatus status,WGPUStringView,void *user,void*) {
            assert(status==WGPUQueueWorkDoneStatus_Success);
            static_cast<std::atomic_bool *>(user)->store(true);
        };
        wgpuQueueOnSubmittedWorkDone(queue,cb);
        while (!complete) wgpuDevicePoll(device,true,nullptr); // fixture only, not in admission
        return submitted;
    };
    const auto seal_picture=[&](const auto &group,const auto &target) {
        const auto enc=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(enc);
        record_original(clear,renderer,enc,group,target->views());
        return submit(enc);
    };
    const auto prefill=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(prefill);
    assert(clear.encode(prefill,{color.view,depth.view,WGPULoadOp_Clear,{1,0,1,1}},nullptr,0,{}));
    (void)submit(prefill);
    // Picture tokens and window deadlines are not the pose stamps/timestamps.
    const gpu::MotionSource older{751,100'000'000,seal_picture(a_group,a_target),a_target,0,{0,a.time_ns}};
    const gpu::MotionSource newer{752,116'000'000,seal_picture(b_group,b_target),b_target,0,{0,b.time_ns}};
    const std::array parts{gpu::AuthoredPart{11,1},gpu::AuthoredPart{12,1},
                           gpu::AuthoredPart{a.draw.motion_part,a.draw.motion_lifetime},gpu::AuthoredPart{13,1}};
    const std::span<const gpu::AuthoredPart> all_parts=parts;
    const auto order=ordered ? all_parts : all_parts.subspan(2,1);
    const std::size_t model_pass=ordered?3:1;
    const auto publish=[&](auto source,const auto &model,auto stamp,const auto &group,auto pass,
                           gpu::TargetCoverage coverage=gpu::TargetCoverage::complete) {
        return playback.publish(model,stamp,source,renderer,{source.token,19,0,layout,order,coverage},group,pass);
    };
    const auto done=observe_completion(newer.sealed);
    const auto read_held=[&](const gpu::MotionSource &source) {
        const auto enc=wgpuDeviceCreateCommandEncoder(device,nullptr);
        assert(enc);
        return readback(device,queue,enc,source.target->color());
    };
    const auto a_pixels=read_held(older), b_pixels=read_held(newer);
    assert(a_pixels!=b_pixels);
    const std::int64_t due=quarter?104'000'000:108'000'000;
    const gpu::MotionSlot slot{&newer,done,older.token,101'000'000,due,due,due+1'000'000,true};
    auto &motion=playback.admission();
    const auto prime=[&] { playback.reset(); assert(publish(older,a,a.stamp,a_group,model_pass)); };
    const auto denied_pair=[&](auto cut,auto next) {
        prime();
        assert(publish(next,cut,cut.stamp,b_group,model_pass));
        auto fresh_slot=slot; fresh_slot.held=&next;
        assert(!motion.eligible(fresh_slot));
    };
    auto cut=b; cut.witness.camera[0]^=1; denied_pair(cut,newer);
    cut=b; ++cut.witness.timeline; denied_pair(cut,newer);
    cut=b; ++cut.stamp.scene; denied_pair(cut,newer);
    cut=b; cut.time_ns=52'000'000; auto late_pose=newer; late_pose.timeline.time_ns=cut.time_ns; denied_pair(cut,late_pose);
    auto late_source=newer; late_source.deadline_ns+=60'000'000; denied_pair(b,late_source);
    auto alias_source=newer; alias_source.target=source_alias; denied_pair(b,alias_source);
    prime();
    assert(!publish(newer,b,a.stamp,b_group,model_pass)); // wrong source join
    prime();
    assert(!publish(newer,b,b.stamp,b_group,model_pass-1)); // wrong painter position
    prime();
    assert(!publish(newer,b,b.stamp,b_group,model_pass,gpu::TargetCoverage::incomplete));
    prime();
    auto changed=b_group;
    std::get<author::MeshDraw>(changed.passes[model_pass]).material.tint[0]=.5f;
    assert(!publish(newer,b,b.stamp,changed,model_pass));
    prime();
    assert(publish(newer,b,b.stamp,b_group,model_pass));
    const auto enc=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(enc);
    auto check=slot; check.spare=false;
    assert(!motion.try_record(check,renderer,enc,output)); // original queue wins without an encode
    check=slot; --check.now_ns; assert(!motion.try_record(check,renderer,enc,output));
    check=slot; check.now_ns=check.expires_ns; assert(!motion.try_record(check,renderer,enc,output));
    check=slot; check.expires_ns=newer.deadline_ns+1; assert(!motion.try_record(check,renderer,enc,output));
    check=slot; check.shown_token=0; assert(!motion.try_record(check,renderer,enc,output));
    check=slot; check.completed=older.sealed; assert(!motion.try_record(check,renderer,enc,output));
    check=slot; ++check.completed.epoch; assert(!motion.try_record(check,renderer,enc,output));
    assert(!motion.try_record(slot,renderer,enc,depth_alias));
    const auto record=motion.try_record(slot,renderer,enc,output);
    assert(record && !motion.take_ready(slot));
    assert(!motion.try_record(slot,renderer,enc,output));
    const auto generated=submit(enc);
    assert(!motion.submitted({record.serial+1},generated));
    assert(motion.submitted(record,generated) && !motion.take_ready(slot));
    check=slot; check.completed=observe_completion(generated); ++check.now_ns;
    const auto image=motion.take_ready(check);
    assert(image==output && !motion.take_ready(check));
    auto after_acquire=check; after_acquire.now_ns=after_acquire.expires_ns;
    assert(!motion.eligible(after_acquire));
    after_acquire=check; after_acquire.shown_token=newer.token;
    assert(!motion.eligible(after_acquire));
    // Verify through a real subsequent pass that loads the generated depth.
    const auto consume=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(consume);
    if (ordered) layers.append_depth_probe(renderer,consume,image->views(),a.clip);
    emit_picture(device,queue,consume,image->color());
    assert(read_held(older)==a_pixels && read_held(newer)==b_pixels);
}

void render_ordered_center(WGPUDevice device,WGPUQueue queue,const Sample &center) {
    const Texture color(device,gpu::Painter::color_format,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    const Texture depth(device,gpu::Painter::depth_format,WGPUTextureUsage_RenderAttachment);
    const gpu::EffectTarget target{color.view,depth.view,nullptr,width,height,0xffffff};
    gpu::EffectRenderer renderer;
    assert(renderer.init(device,queue,gpu::NearDepth::small));
    gpu::Painter clear; assert(clear.init(device,gpu::NearDepth::small));
    const FixtureLayers layers;
    const auto group=layers.scene(center,true);
    const auto enc=wgpuDeviceCreateCommandEncoder(device,nullptr); assert(enc);
    record_original(clear,renderer,enc,group,target);
    layers.append_depth_probe(renderer,enc,target,center.group.surfaces.front().clip);
    emit_picture(device,queue,enc,color.image);
}
}
#endif

int main(int argc,char **argv) {
    const std::vector<std::uint8_t> source{std::istreambuf_iterator<char>(std::cin),{}};
#ifdef AT1_NATIVE_MODEL_LIVE
    const std::string_view control=argc==2?argv[1]:"";
    const bool generate=control=="midpoint" || control=="ordered-midpoint" || control=="ordered-slot-quarter";
    const bool ordered=control.starts_with("ordered-");
    auto first=publish_live(source,ordered && !generate ? control.substr(8) : control);
    if (!first) return 2;
    auto second=generate ? publish_live(source,"move",true) : std::nullopt;
    const auto owned=model::TexturedShapeDraw{first->group.images.front(),std::get<author::MeshDraw>(first->group.passes.front())};
#else
    const auto model_source=model::decode_textured_shape(source);
    if (!model_source) return 2;
    (void)argc; (void)argv;
    // Deliberately nonconstant W. Camera is controlled here, not a claim that
    // the shipped camera would place the model in this target rectangle.
    const model::LocalToClip matrix{{{1.f/128,0,0,0},{0,1.f/128,0,0},{1.f/2048,0,0,0.5f},{1.f/1024,0,0,1}}};
    author::Material paint; paint.depth_write=true;
    const auto generated=model::build_textured_shape_draw(*model_source,matrix,0,7,1,paint,false);
    assert(generated && std::get<author::Image::Rgba>(generated->image.pixels)==model_source->pixels);
    const auto &owned=*generated;
#endif
    assert(owned.draw.image==owned.image.ordinal && owned.draw.count==6);
    auto instance=wgpuCreateInstance(nullptr); assert(instance);
    WGPUAdapter adapter{};
    auto opts=WGPU_REQUEST_ADAPTER_OPTIONS_INIT; opts.backendType=WGPUBackendType_Vulkan;
    auto acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode=WGPUCallbackMode_AllowProcessEvents; acb.userdata1=&adapter;
    acb.callback=[](WGPURequestAdapterStatus s,WGPUAdapter a,WGPUStringView,void *p,void*) {
        assert(s==WGPURequestAdapterStatus_Success); *static_cast<WGPUAdapter*>(p)=a;
    };
    wgpuInstanceRequestAdapter(instance,&opts,acb);
    while (!adapter) wgpuInstanceProcessEvents(instance);
    auto info=WGPU_ADAPTER_INFO_INIT;
    assert(wgpuAdapterGetInfo(adapter,&info)==WGPUStatus_Success && info.backendType==opts.backendType);
    std::cerr<<"Vulkan adapter: "<<std::string_view(info.device.data,info.device.length)<<'\n';
    wgpuAdapterInfoFreeMembers(info);
    WGPUDevice device{};
    auto dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode=WGPUCallbackMode_AllowProcessEvents; dcb.userdata1=&device;
    dcb.callback=[](WGPURequestDeviceStatus s,WGPUDevice d,WGPUStringView,void *p,void*) {
        assert(s==WGPURequestDeviceStatus_Success); *static_cast<WGPUDevice*>(p)=d;
    };
    wgpuAdapterRequestDevice(adapter,nullptr,dcb);
    while (!device) wgpuInstanceProcessEvents(instance);
    const auto queue=wgpuDeviceGetQueue(device); assert(queue);
#ifdef AT1_NATIVE_MODEL_LIVE
    if (generate) {
        assert(second);
        render_motion(device,queue,*first,*second,ordered,control=="ordered-slot-quarter");
    } else if (ordered) render_ordered_center(device,queue,*first);
    else
#endif
    render(device,queue,owned);
    wgpuDevicePoll(device,true,nullptr);
    wgpuQueueRelease(queue); wgpuDeviceRelease(device); wgpuAdapterRelease(adapter); wgpuInstanceRelease(instance);
    return std::cout ? 0 : 3;
}
