from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_actual_window_setter_failure_recovery(tmp_path):
    source = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
    start = source.index('bool set_player_video(')
    end = source.index('// Both the original', start)
    setter = source[start:end]
    code = r'''
#include "settings.hpp"
#include "presentation.hpp"
#include <cassert>
#include <cstdio>
constexpr unsigned SDL_WINDOW_FULLSCREEN = 1, SDL_WINDOW_FULLSCREEN_DESKTOP = 4097;
struct Window { int width=1280,height=720; bool fullscreen=false; } window;
Window *g_window=&window;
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
const char *SDL_GetError(){return "display transition rejected";}
struct Cursor {int scale=0;void set_scale(int v){scale=v;}void update(Window*){++cursor_updates;}} g_cursor;
struct Desktop {bool focus=false;bool focused()const{return focus;}} g_desktop;
struct Pipe { int mute_requests=0;bool muted=false;void request_muted(bool v){++mute_requests;muted=v;} int requests=0; bool adaptive=true; void request_adaptive(bool v){++requests;adaptive=v;} } pipe_state;
Pipe *g_pipe=&pipe_state;
/*SETTER*/
int main(int argc,char **argv){
    assert(argc==2);
    g_live_video.width=1280;g_live_video.height=720;g_live_video.fps=60;
    host_presentation::boundary.configure(60);
    const auto now=host_presentation::Clock::now();assert(host_presentation::boundary.begin(now));
    auto target=g_live_video;target.width=1920;target.height=1080;target.fps=144;target.cursor=150;target.audio_mode=1;target.audio_background=1;
    target.widescreen=true;target.render_percent=150;target.scale=0;
    std::string error;
    reject_size=1;
    assert(!set_player_video(target,error));
    assert(window.width==1280&&window.height==720&&!window.fullscreen);
    assert(g_live_video.fps==60&&g_cursor.scale==0&&cursor_updates==0&&pipe_state.requests==0&&pipe_state.mute_requests==0);
    assert(!host_presentation::boundary.ready(now)); // failed change did not rearm cap
    error.clear();target.fullscreen=true;reject_fullscreen=1;
    assert(!set_player_video(target,error)); // resize succeeded, entering fullscreen failed
    assert(window.width==1280&&window.height==720&&!window.fullscreen);
    assert(g_live_video.width==1280&&cursor_updates==0);
    error.clear();assert(set_player_video(target,error));
    assert(window.fullscreen&&g_live_video.fps==144&&g_cursor.scale==150);
    assert(!g_live_video.widescreen&&g_live_video.render_percent==0&&g_live_video.scale==4);
    assert(pipe_state.requests==1&&!pipe_state.adaptive&&pipe_state.mute_requests==1&&pipe_state.muted);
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
    g_window=nullptr;error.clear();assert(!set_player_video(target,error)&&error=="no game window");
}
'''
    cpp = tmp_path / 'window.cpp'
    cpp.write_text(code.replace('/*SETTER*/', setter))
    exe = tmp_path / 'window'
    subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=undefined', '-fno-sanitize-recover=all',
                    '-I'+str(ROOT / 'upstream/runtime/host'), str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe),str(tmp_path / "player.ini")], check=True)
