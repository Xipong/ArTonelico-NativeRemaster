
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import subprocess

from rendering.presentation.test_gpu_present_ack import scope

ROOT = Path(__file__).resolve().parents[2]


def test_actual_window_setter_failure_recovery(tmp_path):
    source = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
    setter = scope(source, 'bool set_player_video(')
    code = r'''
#include "settings.hpp"
#include "presentation.hpp"
#include <cassert>
#include <cstdio>
constexpr unsigned SDL_WINDOW_FULLSCREEN = 1, SDL_WINDOW_FULLSCREEN_DESKTOP = 4097;
struct Window { int width=1280,height=720; bool fullscreen=false; } window;
Window *g_window=&window;
bool g_gpu_present=true;
host_settings::Video g_live_video;
int reject_size=0,reject_fullscreen=0,cursor_updates=0;
unsigned SDL_GetWindowFlags(Window *w) { return w->fullscreen?SDL_WINDOW_FULLSCREEN:0; }
int SDL_SetWindowFullscreen(Window *w,unsigned flag) {
    if(reject_fullscreen>0){--reject_fullscreen;return -1;}
    w->fullscreen=flag!=0;return 0;
}
void SDL_SetWindowSize(Window *w,int x,int y) {
    // A backend can clamp a request instead of returning an error.
    if(reject_size>0){--reject_size;w->width=x-1;w->height=y;return;}
    w->width=x;w->height=y;
}
void SDL_GetWindowSize(Window *w,int *x,int *y){*x=w->width;*y=w->height;}
void SDL_GetWindowSizeInPixels(Window *w,int *x,int *y){*x=w->fullscreen?3840:w->width*2;*y=w->fullscreen?2160:w->height*2;}
const char *SDL_GetError(){return "display transition rejected";}
namespace ps2 {
struct NativePlan {
    std::uint32_t width=2560,height=1440;
    int percent=100,mode=0,latency=0;
    bool operator==(const NativePlan&)const=default;
} gpu;
int gpu_calls=0, gpu_rejections=0;
const char *configure_window_video(std::uint32_t width,std::uint32_t height,int percent,int mode,int latency) {
    ++gpu_calls;
    if(gpu_rejections){--gpu_rejections;return "GPU rejected video settings";}
    gpu={width,height,percent,mode,latency};
    return nullptr;
}
}
struct Cursor {int scale=0;void set_scale(int v){scale=v;}void update(Window*){++cursor_updates;}} g_cursor;
struct Desktop {bool focus=false;bool focused()const{return focus;}} g_desktop;
struct Pipe { int volume=100;void request_volume(int v){volume=v;} int mute_requests=0;bool muted=false;void request_muted(bool v){++mute_requests;muted=v;} int requests=0; bool adaptive=true; void request_adaptive(bool v){++requests;adaptive=v;} } pipe_state;
Pipe *g_pipe=&pipe_state;
/*SETTER*/
int main(int argc,char **argv){
    assert(argc==2);
    g_live_video.width=1280;g_live_video.height=720;g_live_video.fps=60;
    host_presentation::boundary.configure(60);
    const auto now=host_presentation::Clock::now();assert(host_presentation::boundary.begin(now));
    auto target=g_live_video;target.width=1920;target.height=1080;target.fps=144;target.cursor=150;target.audio_mode=1;target.audio_background=1;
    target.widescreen=true;target.render_percent=150;target.present_mode=2;target.frame_latency=3;
    assert(host_presentation::interpolation_hz()==0);
    target.interpolation_hz=240;
    std::string error;
    reject_size=1;
    assert(!set_player_video(target,error));
    assert(window.width==1280&&window.height==720&&!window.fullscreen);
    assert(g_live_video.fps==60&&g_cursor.scale==0&&cursor_updates==0&&pipe_state.requests==0&&pipe_state.mute_requests==0);
    assert(pipe_state.volume==100);
    assert(!host_presentation::boundary.ready(now)); // failed change did not rearm cap
    error.clear();target.fullscreen=true;reject_fullscreen=1;
    assert(!set_player_video(target,error)); // resize succeeded, entering fullscreen failed
    assert(window.width==1280&&window.height==720&&!window.fullscreen);
    assert(g_live_video.width==1280&&cursor_updates==0);
    assert(ps2::gpu_calls==0); // rejected SDL operations did not change GPU state
    ps2::gpu_rejections=1;error.clear();
    assert(!set_player_video(target,error)&&error=="GPU rejected video settings");
    assert(window.width==1280&&window.height==720&&!window.fullscreen);
    assert((ps2::gpu==ps2::NativePlan{})&&g_live_video.render_percent==100&&cursor_updates==0&&pipe_state.requests==0);
    assert(host_presentation::interpolation_hz()==0); // neither SDL nor GPU failure published the rate
    error.clear();assert(set_player_video(target,error));
    assert(host_presentation::interpolation_hz()==240 && g_live_video.interpolation_hz==240);
    assert(window.fullscreen&&g_live_video.fps==144&&g_cursor.scale==150);
    assert(!g_live_video.widescreen&&g_live_video.render_percent==150);
    assert((ps2::gpu==ps2::NativePlan{3840,2160,150,2,3}));
    assert(pipe_state.requests==1&&!pipe_state.adaptive&&pipe_state.mute_requests==1&&pipe_state.muted);
    assert(pipe_state.volume==100);
    auto before=g_live_video;
    target.width=2560;target.height=1440;reject_size=1;error.clear();
    assert(!set_player_video(target,error)); // fullscreen exit succeeded, resize clamped
    assert(window.fullscreen&&window.width==before.width&&window.height==before.height);
    assert(g_live_video.width==before.width&&cursor_updates==1);
    // Failure leaving fullscreen must not leak cursor/FPS settings either.
    target=before;target.fullscreen=false;target.fps=30;target.cursor=200;target.audio_mode=0;
    reject_fullscreen=1;error.clear();assert(!set_player_video(target,error));
    assert(window.fullscreen&&g_live_video.fps==144&&g_cursor.scale==150&&cursor_updates==1);
    assert(pipe_state.requests==1&&!pipe_state.adaptive&&pipe_state.mute_requests==1&&pipe_state.muted);
    // Apply and both restoration attempts are clamped. Keep cannot save
    // this candidate; a later Cancel must inspect real SDL dimensions.
    window.fullscreen=false;window.width=1280;window.height=720;
    g_live_video.width=1280;g_live_video.height=720;g_live_video.fullscreen=false;
    host_settings::Session session;session.path=argv[1];session.current=g_live_video;
    at1_player_settings::atomic_ini(session.path,at1_player_settings::video_patch(session.current));
    const auto saved=at1_player_settings::read_player(session.path);
    session.edit();session.draft.width=1920;session.draft.height=1080;
    reject_size=4; // target, own rollback, explicit restore, its rollback
    assert(!session.apply(100,set_player_video));
    assert(session.preview&&session.recovery&&window.width!=1280);
    assert(session.note.find("REVERT FAILED:")==0);
    reject_size=2;assert(!session.apply(101,set_player_video)); // Keep retries, never saves
    assert(session.preview&&session.recovery);
    assert(at1_player_settings::read_player(session.path)==saved);
    reject_size=0;assert(session.cancel(set_player_video));
    assert(!session.preview&&!session.recovery&&window.width==1280&&window.height==720);
    assert(at1_player_settings::read_player(session.path)==saved);
    // Successful preview followed by failed Cancel and failed internal rollback.
    session.edit();session.draft.width=1920;session.draft.height=1080;
    assert(session.apply(200,set_player_video));
    reject_size=2;assert(!session.cancel(set_player_video));
    assert(session.preview&&session.recovery);
    reject_size=2;assert(!session.apply(201,set_player_video));
    assert(at1_player_settings::read_player(session.path)==saved);
    reject_size=0;assert(session.cancel(set_player_video));
    // GPU refuses both the new request and explicit restoration. Keep cannot
    // persist an unverified candidate; successful restoration releases it.
    session.edit();session.draft.render_percent=200;session.draft.present_mode=1;session.draft.frame_latency=8;
    ps2::gpu_rejections=2;assert(!session.apply(300,set_player_video));
    assert(session.recovery&&session.preview&&session.note.starts_with("REVERT FAILED:"));
    assert(!session.apply(301,set_player_video)&&!session.recovery&&!session.preview);
    assert(at1_player_settings::read_player(session.path)==saved);
    assert((ps2::gpu==ps2::NativePlan{2560,1440,150,2,3}));
    session.edit();session.draft.render_percent=200;session.draft.present_mode=1;session.draft.frame_latency=8;
    assert(session.apply(302,set_player_video));
    assert((ps2::gpu==ps2::NativePlan{2560,1440,200,1,8}));
    assert(session.cancel(set_player_video));
    assert((ps2::gpu==ps2::NativePlan{2560,1440,150,2,3}));
    session.edit();session.draft.interpolation_hz=0;
    const auto time=host_presentation::Clock::now();assert(host_presentation::boundary.begin(time));
    assert(session.apply(400,set_player_video));
    assert(host_presentation::interpolation_hz()==0 && g_live_video.fps==144);
    assert(!host_presentation::boundary.ready(time)); // interpolation does not reset the armed cap
    assert(session.cancel(set_player_video));
    assert(host_presentation::interpolation_hz()==240 && g_live_video.fps==144);
    g_window=nullptr;error.clear();assert(!set_player_video(target,error)&&error=="no game window");
}
'''
    cpp = tmp_path / 'window.cpp'
    cpp.write_text(code.replace('/*SETTER*/', setter))
    exe = tmp_path / 'window'
    subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=undefined', '-fno-sanitize-recover=all',
                    '-I'+str(ROOT / 'upstream/runtime/host'), '-I'+str(ROOT/'native'), str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe),str(tmp_path / "player.ini")], check=True)


def test_renderer_refuses_unsupported_preview_before_mutating_swapchain(tmp_path):
    source = (ROOT / 'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
    helpers = source[source.index('constexpr std::array kWindowPresentModes'):source.index('// Physical storage belongs to the configured drawable')]
    transaction = source[source.index('const char *configure_window_video('):source.index('bool has_surface()')]
    code = r'''
#include "ps2/native_video.hpp"
#include <webgpu/webgpu.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <string>
namespace native_video=ps2::native_video;
WGPULimits g_video_limits=WGPU_LIMITS_INIT;
int drains=0, configs=0, prepares=0, g_boot_present_request=0, g_render_percent=100;
unsigned g_surface_width=2560,g_surface_height=1440,g_frame_latency=0;
unsigned g_raster_seal=43; // only lifetime invalidation is in scope in this fixture
auto g_present_mode=WGPUPresentMode_Mailbox;
bool g_surface=true,g_blit=true,g_pc_scene=true,g_adapter=true,lose_on_drain=false;
std::atomic<bool> g_device_lost{false};
struct { bool widescreen=true; } g_options;
namespace tiles { bool is_owner=true; bool owner(){return is_owner;} }
namespace post { void drain(){++drains;if(lose_on_drain)g_device_lost=true;} }
void configure_surface(){++configs;assert(drains==configs);}
void prepare_dense_classic(unsigned w,unsigned h,int percent) {
    assert(w==g_surface_width && h==g_surface_height && percent==g_render_percent);
    ++prepares;
}
const char *present_mode_name(WGPUPresentMode){return "test";}
bool surface_capabilities(bool,WGPUSurfaceCapabilities &caps){
    static constexpr WGPUPresentMode modes[]={WGPUPresentMode_Fifo,WGPUPresentMode_Mailbox};
    caps.presentModes=modes;caps.presentModeCount=2;return true;
}
extern "C" void wgpuSurfaceCapabilitiesFreeMembers(WGPUSurfaceCapabilities){}
/*HELPERS*/
/*TRANSACTION*/
int main(){
    const WGPUPresentMode modes[]={WGPUPresentMode_Immediate,WGPUPresentMode_FifoRelaxed,WGPUPresentMode_Fifo,WGPUPresentMode_Mailbox};
    WGPUSurfaceCapabilities caps=WGPU_SURFACE_CAPABILITIES_INIT;caps.presentModes=modes;caps.presentModeCount=3;
    assert(choose_surface_mode(caps,0,true)==WGPUPresentMode_Fifo); // observed RX 6800 XT caps
    assert(choose_surface_mode(caps,3,false)==WGPUPresentMode_Immediate);
    assert(choose_surface_mode(caps,4,false)==WGPUPresentMode_FifoRelaxed);
    assert(choose_surface_mode(caps,2,true)==WGPUPresentMode_Fifo); // unsupported stored mailbox
    caps.presentModeCount=4;
    assert(choose_surface_mode(caps,0,true)==WGPUPresentMode_Mailbox);
    caps.presentModeCount=2;
    assert(choose_surface_mode(caps,0,true)==WGPUPresentMode_Undefined);
    g_video_limits.maxTextureDimension2D=4096;
    g_video_limits.maxStorageBufferBindingSize=64u<<20;
    g_video_limits.maxBufferSize=64u<<20;
    assert(configure_window_video(2560,1440,200,0,0)); // target 5120 wide, ineligible
    assert(configure_window_video(2560,1440,125,3,0)); // Immediate not offered
    assert(configure_window_video(2560,1440,125,0,9));
    tiles::is_owner=false;
    assert(configure_window_video(2560,1440,125,0,0));
    tiles::is_owner=true;
    assert(!configs&&!drains&&!prepares&&g_render_percent==100&&g_present_mode==WGPUPresentMode_Mailbox&&g_raster_seal==43);
    assert(!configure_window_video(2560,1440,125,0,0));
    assert(g_raster_seal==0);
    assert(g_render_percent==125&&!configs&&!drains); // scale does not reopen swapchain
    assert(!configure_window_video(2560,1440,125,1,1));
    assert(configs==1&&drains==1&&g_present_mode==WGPUPresentMode_Fifo&&g_frame_latency==1);
    assert(!configure_window_video(2560,1440,100,0,0)); // restored old live settings
    assert(configs==2&&g_present_mode==WGPUPresentMode_Mailbox&&g_frame_latency==0&&g_render_percent==100);
    lose_on_drain=true;
    assert(configure_window_video(1280,720,125,1,1));
    assert(drains==3&&configs==2&&prepares==3&&g_surface_width==2560&&g_frame_latency==0&&g_render_percent==100);
}
'''
    cpp = tmp_path / 'window_gpu.cpp'
    cpp.write_text(code.replace('/*HELPERS*/', helpers).replace('/*TRANSACTION*/', transaction))
    exe = tmp_path / 'window_gpu'
    subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(ROOT / 'tests/vendor/wgpu-native/include'), str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)


def test_classic_storage_prepares_one_bounded_buffer_for_actual_drawable(tmp_path):
    source = (ROOT / 'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
    extent = source[source.index('static std::uint64_t scene_copy_pitch('):source.index('static bool window_scene_extents_fit(std::uint32_t width, std::uint32_t height, int percent) {')]
    prepare = source[source.index('static void prepare_dense_classic('):source.index('static bool prepare_surface(const SurfaceTarget &target) {')]
    code = r'''
#include "ps2/native_video.hpp"
#include <webgpu/webgpu.h>
#include <algorithm>
#include <cassert>
#include <memory>
namespace native_video=ps2::native_video;
WGPULimits g_video_limits=WGPU_LIMITS_INIT;
bool g_pc_scene=true,g_raster_native=true, valid=true;
WGPUDevice g_device{};
unsigned allocations, frees, drains;
std::uint64_t bytes;
WGPUStringView view(const char *s){return {s,WGPU_STRLEN};}
struct DenseEffectTarget {
    WGPUBuffer pixels{};
    std::uint32_t width{},height{},pitch{},depth_at{};
    ~DenseEffectTarget(){frees+=bool(pixels);}
};
std::shared_ptr<DenseEffectTarget> g_dense_classic_pool;
struct ShaderStartupScopes { bool finish(){return valid;} };
namespace post { void drain(){++drains;} }
extern "C" WGPUBuffer wgpuDeviceCreateBuffer(WGPUDevice,const WGPUBufferDescriptor *desc){
    assert(desc->usage==(WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc));
    bytes=desc->size;
    return reinterpret_cast<WGPUBuffer>(++allocations);
}
/*EXTENT*/
/*PREPARE*/
int main(){
    g_video_limits.maxTextureDimension2D=8192;
    g_video_limits.maxStorageBufferBindingSize=g_video_limits.maxBufferSize=256u<<20;
    prepare_dense_classic(2560,1440,125); // exact G drawable/scale
    const auto packed=g_dense_classic_pool;
    assert(packed && packed->width==2400 && packed->height==1800 && packed->pitch==2432);
    assert(packed->depth_at==2432u*1800u && bytes==8ull*packed->depth_at);
    prepare_dense_classic(2560,1440,125);
    assert(g_dense_classic_pool==packed && allocations==1 && drains==1);
    g_video_limits.maxStorageBufferBindingSize=18u<<20;
    prepare_dense_classic(1920,1080,150); // only the single color plane fits
    const auto color=g_dense_classic_pool;
    assert(color && color!=packed && !color->depth_at && bytes==4ull*color->pitch*color->height);
    assert(frees==0 && allocations==2); // earlier queued users retain the old buffer
    valid=false; // an error handle is not publishable
    prepare_dense_classic(1280,720,125);
    assert(!g_dense_classic_pool && allocations==3 && drains==3 && frees==1);
    g_video_limits.maxStorageBufferBindingSize=32;
    prepare_dense_classic(1920,1080,125);
    assert(!g_dense_classic_pool && allocations==3);
}
'''
    cpp = tmp_path / 'classic_storage.cpp'
    cpp.write_text(code.replace('/*EXTENT*/', extent).replace('/*PREPARE*/', prepare))
    exe = tmp_path / 'classic_storage'
    subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(ROOT / 'tests/vendor/wgpu-native/include'), str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
