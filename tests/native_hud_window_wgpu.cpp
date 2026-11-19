// Connected offscreen gate: real HUD bridge/Consumer -> shipping window
// admission/buffers/pipeline -> shipping encoder/WGSL. Python owns the pinned
// WGPU device and offscreen attachment. Surface present and GS fallback raster
// are outside this fixture; a source draw's suppression decision is observed.
#define main hud_cpu_replay_main
#include "native_hud_gpu_cpu.cpp"
#undef main
#include <webgpu/wgpu.h>
#include <fstream>
#include <iomanip>
#include <iterator>

namespace connected_window {
using Mode=ps2::gs::gpu::Mode;
Mode g_mode=Mode::primary;
WGPUDevice g_device=nullptr;
WGPUQueue g_queue=nullptr;
// The admission code only tests attachment availability. No real surface API
// is called; the actual render target is supplied by the offscreen pass.
bool g_surface=true;
std::atomic_bool g_device_lost{false};
WGPUTextureFormat g_surface_format=WGPUTextureFormat_RGBA8Unorm;
std::uint32_t g_surface_width=0,g_surface_height=0;
WGPULimits g_video_limits=WGPU_LIMITS_INIT;
std::string shader;
const char *kWindowUiShader=nullptr;
#include "hud_window_types.inc"
at1::window_ui::Pictures<WindowLayer> g_window_pictures;
WGPURenderPipeline g_window_pipeline=nullptr;
WGPUBindGroupLayout g_window_layout=nullptr;
#include "hud_window_functions.inc"
}
namespace {
std::string failure;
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
    out<<"],\"accepted_source_draws\":"<<ps2::gs::gpu::g_hud_accepted
        <<",\"fallback_source_draws\":"<<boundary::fallbacks<<"}\n";
    fixture::check(bool(out),"cannot write connected source oracle");
}
}
extern "C" {
const char *hud_window_error(){return failure.c_str();}
int hud_window_begin(void *device,void *queue,unsigned width,unsigned height,const char *shader_path,const char *directory) {
    try {
        fixture::begin("connected real WGPU window admission");fixture::reset();
        ps2::gs::build_tables();ps2::gs::swizzle_tables(ps2::gs::gpu::g_swizzle);
        connected_window::g_device=static_cast<WGPUDevice>(device);
        connected_window::g_queue=static_cast<WGPUQueue>(queue);
        connected_window::g_surface_width=width;connected_window::g_surface_height=height;
        fixture::check(wgpuDeviceGetLimits(connected_window::g_device,&connected_window::g_video_limits)==WGPUStatus_Success,
                       "cannot read real device limits");
        std::ifstream source(shader_path);
        connected_window::shader={std::istreambuf_iterator<char>(source),{}};
        fixture::check(bool(source) && !connected_window::shader.empty(),"cannot read shipping window WGSL");
        connected_window::kWindowUiShader=connected_window::shader.c_str();
        const at1::ui_coordinates::DisplayMetrics display{int(width),int(height),int(width),int(height),41};
        at1::window_ui::publish_display(display);
        boundary::native_submit=connected_submit;
        const auto owner=[&](double x0,double y0,double x1,double y1) {
            auto p=fixture::pair(x0,y0,x1,y1,x0,x1);
            p.first.display=p.second.display=display;return p;
        };
        fixture::upload_original();
        const auto image=owner(500.25,100.125,508.25,104.125);
        fixture::check(fixture::draw(fixture::state(),fixture::vertices(image),image),"real window stage rejected original uploaded image");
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
        fixture::near(accepted.images[0].bounds.left,accepted.space.width-1440+500.25*2.25,"original image stayed in GS buffer coordinates");
        fixture::near(accepted.images[2].bounds.right,accepted.space.width-1440+564*2.25,"caption used old source affine");
        // Exercise the actual renderer's refusal, not a Submit=false stand-in.
        connected_window::g_device_lost=true;
        fixture::check(!fixture::draw(fixture::state(false),fixture::vertices(bar),bar),"renderer rejection suppressed the source draw");
        connected_window::g_device_lost=false;
        fixture::check(boundary::accepted.images.size()==3 && ps2::gs::gpu::g_hud_builder.pending().images.size()==3 &&
                       boundary::fallbacks==1 && ps2::gs::gpu::g_hud_accepted==3,"renderer rejection damaged prior accepted HUD");
        fixture::check(!at1::window_ui::presented(11,41,7,at1::window_ui::Layer::hud),"offscreen admission forged a present receipt");
        reference(directory);return 1;
    }catch(const std::exception &error){failure=error.what();return 0;}
}
std::uint64_t hud_window_encode(void *pass,std::uint64_t frame) {
    try {
        connected_window::g_window_pictures.seal(frame);
        const auto receipts=connected_window::encode_window_ui(static_cast<WGPURenderPassEncoder>(pass));
        const auto &hud=receipts[unsigned(at1::window_ui::Layer::hud)];
        fixture::check(!at1::window_ui::presented(11,41,7,at1::window_ui::Layer::hud),"encode forged a surface receipt");
        if(hud.frame)fixture::check(hud.frame==11 && hud.revision==41 && hud.owner_epoch==7 &&
                                  hud.layer==at1::window_ui::Layer::hud,"encoded layer ticket lost source owner");
        return hud.frame;
    }catch(const std::exception &error){failure=error.what();return UINT64_MAX;}
}
void hud_window_end() {
    boundary::native_submit=nullptr;
    connected_window::g_window_pictures.reset();
    if(connected_window::g_window_pipeline)wgpuRenderPipelineRelease(connected_window::g_window_pipeline);
    if(connected_window::g_window_layout)wgpuBindGroupLayoutRelease(connected_window::g_window_layout);
    connected_window::g_window_pipeline=nullptr;connected_window::g_window_layout=nullptr;
    connected_window::g_device=nullptr;connected_window::g_queue=nullptr;
}
}
