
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
int rejected_width=0,cursor_updates=0;
bool reject_all_sizes=false,reject_fullscreen=false;
unsigned SDL_GetWindowFlags(Window *w) { return w->fullscreen?SDL_WINDOW_FULLSCREEN:0; }
int SDL_SetWindowFullscreen(Window *w,unsigned flag) {
    if(reject_fullscreen)return -1;
    w->fullscreen=flag!=0;return 0;
}
void SDL_SetWindowSize(Window *w,int x,int y) {
    // A backend can clamp a request instead of returning an error.
    if(reject_all_sizes||x==rejected_width){w->width=x-1;w->height=y;return;}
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
int gpu_calls=0;
bool reject_gpu=false;
const char *configure_window_video(std::uint32_t width,std::uint32_t height,int percent,int mode,int latency) {
    ++gpu_calls;
    if(reject_gpu)return "GPU rejected video settings";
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
    g_live_video.width=1280;g_live_video.height=720;g_live_video.fps=60;g_live_video.frame_latency=0;
    host_presentation::boundary.configure(60);
    const auto now=host_presentation::Clock::now();assert(host_presentation::boundary.begin(now));
    auto target=g_live_video;target.width=1920;target.height=1080;target.fps=117;target.cursor=150;target.audio_mode=1;target.audio_background=1;
    target.widescreen=true;target.render_percent=150;target.present_mode=2;target.frame_latency=3;
    std::string error;
    rejected_width=1920;
    assert(!set_player_video(target,error));
    assert(window.width==1280&&window.height==720&&!window.fullscreen);
    assert(g_live_video.fps==60&&g_cursor.scale==0&&cursor_updates==0&&pipe_state.requests==0&&pipe_state.mute_requests==0);
    assert(pipe_state.volume==100);
    assert(!host_presentation::boundary.ready(now)); // failed change did not rearm cap
    rejected_width=0;error.clear();target.fullscreen=true;reject_fullscreen=true;
    assert(!set_player_video(target,error)); // resize succeeded, entering fullscreen failed
    assert(window.width==1280&&window.height==720&&!window.fullscreen);
    assert(g_live_video.width==1280&&cursor_updates==0);
    assert(ps2::gpu_calls==0); // rejected SDL operations did not change GPU state
    reject_fullscreen=false;ps2::reject_gpu=true;error.clear();
    assert(!set_player_video(target,error)&&error=="GPU rejected video settings");
    assert(window.width==1280&&window.height==720&&!window.fullscreen);
    assert((ps2::gpu==ps2::NativePlan{})&&g_live_video.render_percent==100&&cursor_updates==0&&pipe_state.requests==0);
    assert(!host_presentation::boundary.ready(now)&&g_live_video.frame_latency==0);
    ps2::reject_gpu=false;error.clear();assert(set_player_video(target,error));
    assert(host_presentation::boundary.begin(now));
    assert(!host_presentation::boundary.ready(now+std::chrono::milliseconds(8)));
    assert(host_presentation::boundary.ready(now+std::chrono::milliseconds(9)));
    assert(window.fullscreen&&g_live_video.fps==117&&g_cursor.scale==150);
    assert(!g_live_video.widescreen&&g_live_video.render_percent==150);
    assert((ps2::gpu==ps2::NativePlan{3840,2160,150,2,3}));
    assert(!pipe_state.adaptive&&pipe_state.muted);
    assert(pipe_state.volume==100);
    auto before=g_live_video;
    target.width=2560;target.height=1440;rejected_width=2560;error.clear();
    assert(!set_player_video(target,error)); // fullscreen exit succeeded, resize clamped
    assert(window.fullscreen&&window.width==before.width&&window.height==before.height);
    assert(g_live_video.width==before.width&&g_cursor.scale==150);
    // Failure leaving fullscreen must not leak cursor/FPS settings either.
    target=before;target.fullscreen=false;target.fps=30;target.cursor=200;target.audio_mode=0;
    rejected_width=0;reject_fullscreen=true;error.clear();assert(!set_player_video(target,error));
    assert(window.fullscreen&&g_live_video.fps==117&&g_cursor.scale==150);
    assert(!pipe_state.adaptive&&pipe_state.muted);
    reject_fullscreen=false;
    // Apply and both restoration attempts are clamped. Keep cannot save
    // this candidate; a later Cancel must inspect real SDL dimensions.
    window.fullscreen=false;window.width=1280;window.height=720;
    g_live_video.width=1280;g_live_video.height=720;g_live_video.fullscreen=false;
    host_settings::Session session;session.path=argv[1];session.current=g_live_video;
    at1_player_settings::atomic_ini(session.path,at1_player_settings::video_patch(session.current));
    const auto saved=at1_player_settings::read_player(session.path);
    session.edit();session.draft.width=1920;session.draft.height=1080;
    reject_all_sizes=true; // backend clamps both preview and restoration
    assert(!session.apply(100,set_player_video));
    assert(session.preview&&session.recovery&&window.width!=1280);
    assert(session.note.find("REVERT FAILED:")==0);
    assert(!session.apply(101,set_player_video)); // Keep retries, never saves
    assert(session.preview&&session.recovery);
    assert(at1_player_settings::read_player(session.path)==saved);
    reject_all_sizes=false;assert(session.cancel(set_player_video));
    assert(!session.preview&&!session.recovery&&window.width==1280&&window.height==720);
    assert(at1_player_settings::read_player(session.path)==saved);
    // Successful preview followed by failed Cancel and failed internal rollback.
    session.edit();session.draft.width=1920;session.draft.height=1080;
    assert(session.apply(200,set_player_video));
    reject_all_sizes=true;assert(!session.cancel(set_player_video));
    assert(session.preview&&session.recovery);
    assert(!session.apply(201,set_player_video));
    assert(at1_player_settings::read_player(session.path)==saved);
    reject_all_sizes=false;assert(session.cancel(set_player_video));
    // GPU refuses both the new request and explicit restoration. Keep cannot
    // persist an unverified candidate; successful restoration releases it.
    session.edit();session.draft.render_percent=200;session.draft.present_mode=1;session.draft.frame_latency=8;
    ps2::reject_gpu=true;assert(!session.apply(300,set_player_video));
    assert(session.recovery&&session.preview&&session.note.starts_with("REVERT FAILED:"));
    ps2::reject_gpu=false;assert(!session.apply(301,set_player_video)&&!session.recovery&&!session.preview);
    assert(at1_player_settings::read_player(session.path)==saved);
    assert((ps2::gpu==ps2::NativePlan{2560,1440,150,2,3}));
    session.edit();session.draft.render_percent=200;session.draft.present_mode=1;session.draft.frame_latency=8;
    assert(session.apply(302,set_player_video));
    assert((ps2::gpu==ps2::NativePlan{2560,1440,200,1,8}));
    assert(session.cancel(set_player_video));
    assert((ps2::gpu==ps2::NativePlan{2560,1440,150,2,3}));
    session.edit();session.draft.frame_latency=0;
    const auto time=host_presentation::boundary.deadline();assert(host_presentation::boundary.begin(time));
    assert(session.apply(400,set_player_video));
    assert(ps2::gpu.latency==0 && g_live_video.frame_latency==0 && g_live_video.fps==117);
    assert(!host_presentation::boundary.ready(time)); // changing queue latency cannot reset the armed output cap
    assert(session.cancel(set_player_video));
    assert(ps2::gpu.latency==3 && g_live_video.frame_latency==3 && g_live_video.fps==117);
    assert(!host_presentation::boundary.ready(time));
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
    source = (ROOT / 'upstream/runtime/runtime/src/render/gpu/gpu.cpp').read_text()
    helpers = source[source.index('constexpr std::array kWindowPresentModes'):source.index('// Physical storage belongs to the configured drawable')]
    transaction = source[source.index('const char *configure_window_video('):source.index('bool has_surface()')]
    code = r'''
#include "ps2/native_video.hpp"
#include <at1/hal.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <string>
namespace native_video=ps2::native_video;
At1HalLimits g_video_limits=AT1_HAL_LIMITS_INIT;
int g_boot_present_request=0, g_render_percent=100;
unsigned g_surface_width=2560,g_surface_height=1440,g_frame_latency=0;
auto g_present_mode=At1HalPresentMode_Mailbox;
bool g_surface=true,g_blit=true,g_pc_scene=true,g_adapter=true,lose_on_drain=false;
std::atomic<bool> g_device_lost{false};
struct { bool widescreen=true; } g_options;
bool surface_recovery_pending(){return false;}
namespace post { void drain(){if(lose_on_drain)g_device_lost=true;} }
struct Surface {
    unsigned width=2560,height=1440,latency=0;
    At1HalPresentMode mode=At1HalPresentMode_Mailbox;
    bool operator==(const Surface&)const=default;
} configured;
bool surface_called=false;
void configure_surface(){
    assert(!g_device_lost);
    configured={g_surface_width,g_surface_height,g_frame_latency,g_present_mode};
    surface_called=true;
}
auto current_extent(){
    const auto viewport=native_video::fit(int(g_surface_width),int(g_surface_height),
        ::at1::camera::drawable_aspect(int(g_surface_width),int(g_surface_height),g_options.widescreen));
    return native_video::scene_extent(viewport.width,viewport.height,g_render_percent);
}
const char *present_mode_name(At1HalPresentMode){return "test";}
bool surface_capabilities(bool,At1HalSurfaceCapabilities &caps){
    static constexpr At1HalPresentMode modes[]={At1HalPresentMode_Fifo,At1HalPresentMode_Mailbox};
    caps.presentModes=modes;caps.presentModeCount=2;return true;
}
extern "C" void at1HalSurfaceCapabilitiesFreeMembers(At1HalSurfaceCapabilities){}
/*HELPERS*/
/*TRANSACTION*/
int main(){
    const At1HalPresentMode modes[]={At1HalPresentMode_Immediate,At1HalPresentMode_FifoRelaxed,At1HalPresentMode_Fifo,At1HalPresentMode_Mailbox};
    At1HalSurfaceCapabilities caps=AT1_HAL_SURFACE_CAPABILITIES_INIT;caps.presentModes=modes;caps.presentModeCount=3;
    assert(choose_surface_mode(caps,0,true)==At1HalPresentMode_Fifo); // observed RX 6800 XT caps
    assert(choose_surface_mode(caps,3,false)==At1HalPresentMode_Immediate);
    assert(choose_surface_mode(caps,4,false)==At1HalPresentMode_FifoRelaxed);
    assert(choose_surface_mode(caps,2,true)==At1HalPresentMode_Fifo); // unsupported stored mailbox
    caps.presentModeCount=4;
    assert(choose_surface_mode(caps,0,true)==At1HalPresentMode_Mailbox);
    caps.presentModeCount=2;
    assert(choose_surface_mode(caps,0,true)==At1HalPresentMode_Undefined);
    g_video_limits.maxTextureDimension2D=4096;
    g_video_limits.maxStorageBufferBindingSize=64u<<20;
    g_video_limits.maxBufferSize=64u<<20;
    assert(configure_window_video(2560,1440,200,0,0)); // target 5120 wide, ineligible
    assert(configure_window_video(2560,1440,125,3,0)); // Immediate not offered
    assert(configure_window_video(2560,1440,125,0,9));
    // A temporary renderer outage must leave the live picture and its size
    // selected. The supported edit can proceed once the renderer is ready.
    g_surface=false;
    assert(configure_window_video(2560,1440,125,0,0));
    g_surface=true;
    assert(!surface_called && configured==Surface{} && current_extent().width==2560 && current_extent().height==1440);
    assert(!configure_window_video(2560,1440,125,0,0));
    assert(current_extent().width==3200 && current_extent().height==1800);
    assert(!configure_window_video(2560,1440,125,1,1));
    assert((configured==Surface{2560,1440,1,At1HalPresentMode_Fifo}));
    assert(current_extent().width==3200 && current_extent().height==1800);
    assert(!configure_window_video(2560,1440,100,0,0)); // restored old live settings
    assert(configured==Surface{} && current_extent().width==2560 && current_extent().height==1440);
    const auto before_loss=configured;
    surface_called=false;
    lose_on_drain=true;
    assert(configure_window_video(1280,720,125,1,1));
    assert(!surface_called && configured==before_loss && current_extent().width==2560 && current_extent().height==1440);
    lose_on_drain=false;g_device_lost=false;
    g_options.widescreen=false;
    assert(!configure_window_video(1280,720,125,1,2));
    assert((configured==Surface{1280,720,2,At1HalPresentMode_Fifo}));
    assert(current_extent().width==1200 && current_extent().height==900);
    // Reapplying supported settings preserves the same visible configuration;
    // the implementation can reuse or rebuild its intermediate storage.
    assert(!configure_window_video(1280,720,125,1,2));
    assert((configured==Surface{1280,720,2,At1HalPresentMode_Fifo}));
    assert(current_extent().width==1200 && current_extent().height==900);
    const auto before_limit=configured;
    g_video_limits.maxStorageBufferBindingSize=32;surface_called=false;
    assert(configure_window_video(1920,1080,150,0,0));
    assert(!surface_called && configured==before_limit && current_extent().width==1200 && current_extent().height==900);
    g_video_limits.maxStorageBufferBindingSize=64u<<20;
    assert(!configure_window_video(1920,1080,150,0,0));
    assert((configured==Surface{1920,1080,0,At1HalPresentMode_Mailbox}));
    assert(current_extent().width==2160 && current_extent().height==1620);
}
'''
    cpp = tmp_path / 'window_gpu.cpp'
    cpp.write_text(code.replace('/*HELPERS*/', helpers).replace('/*TRANSACTION*/', transaction))
    exe = tmp_path / 'window_gpu'
    subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(ROOT / 'native'),
                    '-I' + str(ROOT / 'native/hal/include'), str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
