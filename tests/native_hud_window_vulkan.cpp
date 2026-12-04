// Connected offscreen gate: real HUD bridge/Consumer -> shipping window
// admission/buffers/pipeline -> shipping encoder/WGSL -> direct HAL readback.
#define main hud_cpu_replay_main
#include "native_hud_gpu_cpu.cpp"
#undef main
#include <at1/hal.h>
#include <at1/visual_content.hpp>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <mutex>

namespace { bool forbid_program_compilation{}; }
extern "C" At1HalRenderPipeline __real_at1HalDeviceCreateRenderPipeline(At1HalDevice,const At1HalRenderPipelineDescriptor *);
extern "C" At1HalRenderPipeline __wrap_at1HalDeviceCreateRenderPipeline(At1HalDevice device,const At1HalRenderPipelineDescriptor *descriptor) {
    if(forbid_program_compilation)throw std::runtime_error("surface compositor compiled after startup");
    return __real_at1HalDeviceCreateRenderPipeline(device,descriptor);
}

namespace connected_window {
using Mode=ps2::renderer::gpu::Mode;
Mode g_mode=Mode::primary;
At1HalDevice g_device=nullptr;
// The admission code only tests attachment availability. No real surface API
// is called; the actual render target is supplied by the offscreen pass.
bool g_surface=true;
std::atomic_bool g_device_lost{false};
At1HalTextureFormat g_surface_format=At1HalTextureFormat_RGBA8Unorm;
std::uint32_t g_surface_width=0,g_surface_height=0;
At1HalLimits g_video_limits=AT1_HAL_LIMITS_INIT;
std::string shader;
const char *kWindowUiShader=nullptr;
struct {bool on{};} g_overlay;
#include "hud_window_types.inc"
std::array<SurfacePrograms,2> surface_programs{{{At1HalTextureFormat_RGBA8Unorm},{At1HalTextureFormat_BGRA8Unorm}}};
at1::window_ui::Pictures<WindowLayer> g_window_pictures;
WindowLayer::Pool g_window_payload_pool;
std::uint64_t g_window_content_revision{};
At1HalRenderPipeline g_window_pipeline=nullptr;
At1HalDescriptorSetLayout g_window_layout=nullptr;
#include "hud_window_functions.inc"
}
namespace {
std::string failure;
std::string adapter_name;
At1HalInstance instance{};

template<auto Release,class Handle>
auto own(Handle handle) {
    return std::unique_ptr<std::remove_pointer_t<Handle>,decltype(Release)>(handle,Release);
}

bool connected_submit(const at1::window_ui::Canvas &canvas) {
    return connected_window::draw_window_ui(canvas,nullptr);
}
void reference(const char *directory) {
    const auto &canvas=boundary::accepted;
    std::ofstream out(std::string(directory)+"/reference.json");out<<std::setprecision(17);
    out<<"{\"logical\":["<<canvas.space.width<<','<<canvas.space.height<<"],\"draws\":[";
    bool first=true;
    for(const auto &image:canvas.images) {
        if(!first)out<<',';
        first=false;
        const auto b=image.bounds;
        const auto uv=image.source_uv.value_or(at1::ui_coordinates::RectD{0,0,double(image.width),double(image.height)});
        out<<"{\"kind\":\"image\",\"bounds\":["<<b.left<<','<<b.top<<','<<b.right<<','<<b.bottom
            <<"],\"rgba\":"<<image.rgba<<",\"size\":["<<image.width<<','<<image.height
            <<"],\"nearest\":"<<(image.sampling==at1::window_ui::ImageSampling::nearest?"true":"false")
            <<",\"uv\":["<<uv.left<<','<<uv.top<<','<<uv.right<<','<<uv.bottom<<"],\"pixels\":[";
        for(unsigned i=0;i<image.pixels.size();++i){if(i)out<<',';out<<image.pixels[i];}
        out<<"]}";
    }
    out<<"],\"accepted_source_draws\":"<<ps2::renderer::gpu::g_hud_accepted
        <<",\"fallback_source_draws\":"<<boundary::fallbacks<<"}\n";
    fixture::check(bool(out),"cannot write connected source oracle");
}
}
extern "C" {
const char *hud_window_error(){return failure.c_str();}
const char *hud_window_adapter(){return adapter_name.c_str();}
int hud_window_begin(unsigned width,unsigned height,const char *shader_path,const char *directory) {
    try {
        fixture::begin("connected direct HAL window admission");fixture::reset();
        instance=at1HalCreateInstance(nullptr);
        fixture::check(instance,"HAL instance unavailable");

        auto desc = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
        desc.preference = At1HalDevicePreference_Software;
        connected_window::g_device=at1HalCreateDevice(instance,&desc);
        fixture::check(connected_window::g_device,"cannot open HAL device");
        auto info=AT1_HAL_DEVICE_INFO_INIT;
        fixture::check(at1HalDeviceGetInfo(connected_window::g_device,&info)==At1HalStatus_Success,"unexpected HAL adapter");
        adapter_name.assign(info.device.data,info.device.length);

        fixture::check(connected_window::g_device,"HAL queue unavailable");
        connected_window::g_surface_width=width;connected_window::g_surface_height=height;
        fixture::check(at1HalDeviceGetLimits(connected_window::g_device,&connected_window::g_video_limits)==At1HalStatus_Success,
                       "cannot read real device limits");
        std::ifstream source(shader_path);
        connected_window::shader={std::istreambuf_iterator<char>(source),{}};
        fixture::check(bool(source) && !connected_window::shader.empty(),"cannot read shipping window WGSL");
        connected_window::kWindowUiShader=connected_window::shader.c_str();
        fixture::check(connected_window::prepare_window_ui_programs(connected_window::surface_programs),
                       "prepare window compositor formats before first HUD");
        connected_window::g_window_pipeline=connected_window::surface_programs[0].window;
        forbid_program_compilation=true;
        const at1::ui_coordinates::DisplayMetrics display{int(width),int(height),int(width),int(height),41};
        at1::window_ui::publish_display(display);
        boundary::native_submit=connected_submit;
        const auto owner=[&](double x0,double y0,double x1,double y1) {
            auto p=fixture::pair(x0,y0,x1,y1,x0,x1);
            p.first.display=p.second.display=display;return p;
        };
        auto image=owner(582,385,614,424); // exact retail dialogue indicator bounds
        image.first.family=image.second.family=at1::hud_source::Family::dialogue_advance;
        fixture::Pixels texels(32*64);
        for(unsigned y=0;y<39;++y)for(unsigned x=0;x<32;++x)
            texels[y*32+x]=((x==0?0u:x==31?64u:128u)<<24)|(y<<16)|(x<<8)|(70+x+y);
        const auto image_id=ps2::at1_tim2_transfer::kNativeSourceBit|31u;
        fixture::check(bool(ps2::renderer::gpu::g_native_images.upload({image_id,0,0},{32,64,ps2::renderer::PSMCT32},
            {reinterpret_cast<const std::uint8_t *>(texels.data()),texels.size()*sizeof texels[0]})),
            "native dialogue indicator publication refused");
        auto state=fixture::state();state.ctx[0].tex0=fixture::tex0(ps2::renderer::PSMCT32,5,6);
        image.first.texture=image.second.texture={state.ctx[0].tex0,{image_id,0,0},{}};
        fixture::check(fixture::draw(state,fixture::vertices(image,.5,.5,32.5,39.5),image),
                       "real window stage rejected source-owned image without packed upload");
        const auto bar=owner(500.25,110.25,564.25,116.25);
        fixture::check(fixture::draw(fixture::state(false),fixture::vertices(bar,.5,.5,8.5,4.5,0x401234e7),bar),
                       "real window stage rejected source bar");
        const auto label=owner(500,125,564,143);
        auto canvas=fixture::dense(label);canvas.x=500;canvas.y=125;canvas.width=64;canvas.height=18;
        canvas.rgba.resize(256*72);
        for(unsigned y=0;y<72;++y)for(unsigned x=0;x<256;++x) {
            const unsigned alpha=x<3 || x>251 || y<2 || y>69?0:((x+y)%3?128:64);
            canvas.rgba[y*256+x]=(alpha<<24)|((x%251)<<16)|((y*3)<<8)|0xb7;
        }
        fixture::check(fixture::caption(fixture::state(),canvas,label),"real window stage rejected dense translated caption");
        const auto &accepted=boundary::accepted;
        fixture::check(accepted.images.size()==3,"connected layer lost source order");
        fixture::near(accepted.images[0].bounds.left,accepted.space.width-1440+582*2.25,"original image stayed in GS buffer coordinates");
        fixture::near(accepted.images[2].bounds.right,accepted.space.width-1440+564*2.25,"caption used old source affine");
        // Exercise the actual renderer's refusal, not a Submit=false stand-in.
        connected_window::g_device_lost=true;
        fixture::check(!fixture::draw(fixture::state(false),fixture::vertices(bar),bar),"renderer rejection suppressed the source draw");
        connected_window::g_device_lost=false;
        fixture::check(boundary::accepted.images.size()==3 && ps2::renderer::gpu::g_hud_builder.pending().images.size()==3 &&
                       boundary::fallbacks==1 && ps2::renderer::gpu::g_hud_accepted==3,"renderer rejection damaged prior accepted HUD");
        fixture::check(!at1::window_ui::presented(11,41,7,at1::window_ui::Layer::hud),"offscreen admission forged a present receipt");
        reference(directory);return 1;
    }catch(const std::exception &error){failure=error.what();return 0;}
}
std::uint64_t hud_window_render(std::uint64_t frame,int x,int y,int w,int h,
                                std::uint8_t *pixels,std::size_t size) {
    try {
        using namespace connected_window;
        const auto width=g_surface_width, height=g_surface_height;
        const std::size_t row=std::size_t(width)*4;
        const auto pitch=(row+255)&~std::size_t(255);
        fixture::check(pixels && size==row*height,"invalid pixel destination");
        auto &pictures=connected_window::g_window_pictures;
        const auto previous=pictures.shown(at1::window_ui::display())[0];
        if(frame==12 && (!previous || previous->packet.frame!=frame)) {
            auto next=boundary::accepted;next.frame=12;next.owner_epoch=8;
            fixture::check(connected_submit(next),"identical next HUD rejected");
            pictures.seal(frame);
            const auto current=pictures.shown(at1::window_ui::display())[0];
            fixture::check(previous && current && previous!=current && previous->gpu==current->gpu,
                           "identical HUD data reuploaded or stale frame reused");
        } else pictures.seal(frame);
        const auto display=at1::window_ui::display();
        const WindowPicture window{display,pictures.shown(display),{}};
        auto td=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
        td.format=g_surface_format;
        td.size={width,height,1};
        td.usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc;
        auto target=own<at1HalTextureRelease>(at1HalDeviceCreateTexture(g_device,&td));
        fixture::check(bool(target),"offscreen target");
        auto view=own<at1HalTextureViewRelease>(at1HalTextureCreateView(target.get(),nullptr));
        auto encoder=own<at1HalEncoderRelease>(at1HalBeginEncoding(g_device));
        fixture::check(view && encoder,"offscreen view or encoder");
        auto attachment=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        attachment.view=view.get();
        attachment.loadOp=At1HalLoadOp_Clear;
        attachment.storeOp=At1HalStoreOp_Store;
        attachment.clearValue={0,0,0,0};
        auto rd=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        rd.colorAttachmentCount=1;
        rd.colorAttachments=&attachment;
        {
            auto pass=own<at1HalRenderPassRelease>(at1HalEncoderBeginRenderPass(encoder.get(),&rd));
            fixture::check(bool(pass),"offscreen pass");
            const auto receipts=encode_window_ui(pass.get(),window,{x,y,w,h},nullptr);
            at1HalRenderPassEnd(pass.get());
            const auto &hud=receipts[unsigned(at1::window_ui::Layer::hud)];
            fixture::check(!at1::window_ui::presented(11,41,7,at1::window_ui::Layer::hud),"encode forged a surface receipt");
            if(hud.frame)fixture::check(hud.frame==frame && hud.revision==41 && hud.owner_epoch==(frame==12?8u:7u) &&
                                      hud.layer==at1::window_ui::Layer::hud,"encoded layer ticket lost source owner");
            frame=hud.frame;
        }
        auto bd=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        bd.size=pitch*height;
        bd.usage=At1HalBufferUsage_CopyDst;bd.memory=At1HalMemory_Readback;
        auto readback=own<at1HalBufferRelease>(at1HalDeviceCreateBuffer(g_device,&bd));
        fixture::check(bool(readback),"offscreen readback buffer");
        auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        src.texture=target.get();
        auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
        dst.buffer=readback.get();
        dst.layout.bytesPerRow=pitch;
        dst.layout.rowsPerImage=height;
        at1HalEncoderCopyTextureToBuffer(encoder.get(),&src,&dst,&td.size);
        auto commands=own<at1HalCommandBufferRelease>(at1HalEncoderFinish(encoder.get()));
        fixture::check(bool(commands),"finish HUD frame");
        auto recorded=commands.get();
        const auto fence=at1HalSubmit(g_device,1,&recorded);
        fixture::check(fence!=0,"submit HUD frame");
        g_window_payload_pool.submitted(fence);
        at1HalDevicePoll(g_device,true,&fence);
        fixture::check(at1HalBufferInvalidate(readback.get(),0,bd.size),"invalidate HUD pixels");
        const auto *data=static_cast<const std::uint8_t *>(at1HalBufferHostPointer(readback.get()));
        fixture::check(data,"read mapped HUD pixels");
        for(unsigned y=0;y<height;++y)std::memcpy(pixels+y*row,data+y*pitch,row);
        if(g_surface_format==At1HalTextureFormat_BGRA8Unorm)
            for(std::size_t pixel=0;pixel<std::size_t(width)*height;++pixel)std::swap(pixels[4*pixel],pixels[4*pixel+2]);
        return frame;
    }catch(const std::exception &error){failure=error.what();return UINT64_MAX;}
}
void hud_window_format(bool bgra) {
    const auto &program=connected_window::surface_programs[bgra];
    connected_window::g_surface_format=program.format;
    connected_window::g_window_pipeline=program.window;
}
void hud_window_end() {
    boundary::native_submit=nullptr;
    connected_window::g_window_pictures.reset();
    connected_window::g_window_payload_pool.clear();
    for(auto &program:connected_window::surface_programs)
        if(program.window)at1HalRenderPipelineRelease(std::exchange(program.window,nullptr));
    forbid_program_compilation=false;
    if(connected_window::g_window_layout)at1HalDescriptorSetLayoutRelease(connected_window::g_window_layout);
    connected_window::g_window_pipeline=nullptr;connected_window::g_window_layout=nullptr;

    if(connected_window::g_device)at1HalDeviceRelease(connected_window::g_device);
    if(instance)at1HalInstanceRelease(instance);
    connected_window::g_device=nullptr;
    instance=nullptr;
}
}
