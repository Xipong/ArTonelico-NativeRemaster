// Run the normal SDL host and its settings, keymap and menu code. The game
// exchanges requests and views across the same boundary as the running PLAYER.
#include "window.hpp"
#include "window/controls_internal.hpp"
#include "at1_pc_settings_model.hpp"
#include "../fixtures/pc_settings_source_oracle.hpp"
#include "window/session.hpp"
#include "window/audio_state.hpp"
#include "presentation.hpp"
#include "ps2/os.hpp"
#include "../runtime/src/render/gpu/gpu.hpp"
#include "../runtime/src/render/gpu/overlay.hpp"
#include <fstream>
using namespace host_window;
#include <cassert>
#include <cmath>
#include <iostream>
#include <set>

static Uint32 now=100;
static int drawable_w=3440,drawable_h=1440;
static bool refuse_set=false;
static unsigned configure_calls=0;
static int applied_render_percent=0,applied_frame_latency=-1;

// The dummy SDL window has no Vulkan surface. Observe the same RGBA overlay
// submissions that the player sends to its presenter.
static bool overlay_visible = false;
void ps2::renderer::gpu::set_overlay(const std::uint32_t *rgba, std::uint32_t width,
                                     std::uint32_t height, std::uint32_t x, std::uint32_t y) {
    if (!rgba) {
        assert(!width && !height);
        overlay_visible = false;
        return;
    }
    assert(width && height && x + width <= unsigned(drawable_w) && y + height <= unsigned(drawable_h));
    overlay_visible = std::any_of(rgba, rgba + std::size_t(width) * height,
                                  [](std::uint32_t pixel) { return (pixel >> 24) != 0; });
}

// Measure the interval that the presenter actually grants after a settings edit.
static int observed_fps() {
    using namespace host_presentation;
    static Clock::time_point frame{};
    frame+=std::chrono::seconds(1);
    assert(boundary.begin(frame));
    const auto deadline=boundary.deadline();
    if(deadline==Clock::time_point{})return 0;
    const double period=std::chrono::duration<double>(deadline-frame).count();
    assert(period>0);
    return static_cast<int>(std::lround(1.0/period));
}
extern "C" Uint32 __wrap_SDL_GetTicks() {return now;}
extern "C" Uint64 __wrap_SDL_GetTicks64() {return now;}
extern "C" void __wrap_SDL_GetWindowSizeInPixels(SDL_Window *,int *w,int *h) {*w=drawable_w;*h=drawable_h;}
extern "C" int __wrap_SDL_GetNumAudioDevices(int capture) {return capture?0:2;}
extern "C" const char *__wrap_SDL_GetAudioDeviceName(int index,int capture) {
    if(capture||index<0||index>=2)return nullptr;
    return index==0?"USB headphones":"Наушники 音楽";
}
static int monitor_rate=-1;
static bool clamp_size=false;
extern "C" void __real_SDL_SetWindowSize(SDL_Window *,int,int);
extern "C" int __real_SDL_GetDesktopDisplayMode(int,SDL_DisplayMode *);
extern "C" int __real_SDL_GetCurrentDisplayMode(int,SDL_DisplayMode *);
extern "C" void __wrap_SDL_SetWindowSize(SDL_Window *window,int w,int h) {
    __real_SDL_SetWindowSize(window,clamp_size?1024:w,clamp_size?768:h);
}
extern "C" int __wrap_SDL_GetDesktopDisplayMode(int display,SDL_DisplayMode *mode) {
    if(monitor_rate<0)return __real_SDL_GetDesktopDisplayMode(display,mode);
    if(!monitor_rate)return -1;
    *mode={};mode->w=3440;mode->h=1440;mode->refresh_rate=monitor_rate;return 0;
}
extern "C" int __wrap_SDL_GetCurrentDisplayMode(int display,SDL_DisplayMode *mode) {
    if(monitor_rate<0)return __real_SDL_GetCurrentDisplayMode(display,mode);
    return __wrap_SDL_GetDesktopDisplayMode(display,mode);
}
namespace ps2 {
std::uint64_t frames_run(){return 23;}
void reset_native_input(){}
void set_video_options(std::uint32_t){}
bool card_ok=true;
unsigned flushes=0,halts=0;
bool flush_memory_card(bool){++flushes;return card_ok;}
bool memory_card_write_failed() noexcept{return !card_ok;}
bool quick_notice(QuickNotice &){return false;}
bool halted() { return halts != 0; }
void halt(const std::string&){++halts;}
const char *configure_window_video(std::uint32_t,std::uint32_t,int render_percent,int,int frame_latency) {
    ++configure_calls;
    if(refuse_set)return "drawable Ж unavailable";
    applied_render_percent=render_percent;
    applied_frame_latency=frame_latency;
    return nullptr;
}
}
namespace ps2 {
Options g_options;
unsigned loads=0,saves=0;
void quick_request(QuickKey key){if(key==QuickKey::load)++loads;else if(key==QuickKey::save)++saves;}
}
namespace page=ps2::at1_system_menu;
namespace ps2::at1_system_menu {
HostRequest request; HostView snapshot; bool queued=false,accepted=false;
unsigned completions=0;
bool current=true;
void host_publish(const HostView &v){snapshot=v;}
bool host_take(HostRequest &v){if(!queued)return false;v=request;queued=false;return true;}
bool host_complete(const HostRequest &r,const HostView &v,bool ok){assert(r.id==request.id);++completions;snapshot=v;accepted=ok && current;return current;}
void host_reset(){queued=false;snapshot={};}
}


void enqueue(page::Command c,int step=1) {
    assert(!page::queued);
    page::request={page::request.id+1,c,step,page::snapshot.preview,page::snapshot.recovery};
    page::queued=true;
}
bool receive() {
    const auto before=page::completions;service_system_settings();assert(page::completions==before+1);
    return page::accepted;
}
bool send(page::Command c,int step=1) {
    enqueue(c,step);
    return receive();
}
void settings_scenario(int argc,char **argv){
    assert(argc==3);
    g_gpu_present=true;
    SDL_SetWindowSize(g_window,1920,1080);
    const bool expect_japanese=std::string_view(argv[2])=="jp";
    g_settings.path=std::filesystem::path(argv[1])/"player.ini";
    {std::ofstream f(g_settings.path);f<<"[launcher]\nlanguage=japanese\nwidth=1920\nheight=1080\nfullscreen=0\nfps_limit=60\ncursor_scale=100\nrender_percent=100\n";}
    g_settings.current.width=1920;g_settings.current.height=1080;
    g_settings.current.fps=60;g_settings.current.render_percent=100;g_settings.current.cursor=100;
    // The saved preference can be the opposite of the manifest or CLI choice.
    using Language=at1_player_settings::Language;
    g_settings.current.language=expect_japanese?Language::russian_opening:Language::japanese;
    g_settings.boot=g_settings.current;
    g_live_video=g_settings.current;
    host_presentation::boundary.configure(60);
    service_system_settings();assert(page::snapshot.available);
    assert(page::snapshot.japanese==expect_japanese);
    assert(!send(page::Command::fps)); // cannot edit outside transaction
    assert(send(page::Command::begin));
    assert(page::snapshot.japanese==expect_japanese);
    assert(send(page::Command::controls));
    assert(page::snapshot.key_rows[0].action==keymap::R2 && std::string(page::snapshot.key_rows[0].keys.data())=="M");
    assert(page::snapshot.key_rows[1].action==keymap::Cross &&
           std::string(page::snapshot.key_rows[1].keys.data())=="Left Ctrl, Right Ctrl, Backspace");
    assert(page::snapshot.key_rows[2].action==keymap::Circle &&
           std::string(page::snapshot.key_rows[2].keys.data())=="Enter, Keypad Enter, Space, E, Middle Mouse");
    assert(send(page::Command::key_page,-1) && page::snapshot.controls_page==5);
    assert(send(page::Command::key_page,1) && page::snapshot.controls_page==0);
    assert(send(page::Command::controls_back));
    assert(send(page::Command::audio));
    assert(page::snapshot.audio_output_default && page::snapshot.audio_output_label.name[0]==0);
    assert(send(page::Command::audio_output));
    assert(at1::pc_settings::build(page::snapshot,0).note==U"#1/2: USB headphones");
    assert(send(page::Command::audio_output));
    assert(at1::pc_settings::build(page::snapshot,0).note==U"#2/2: Наушники 音楽");
    // Navigate between sibling pages just as Esc, controller Back or
    // the footer would. Only Back at the root may discard the draft.
    const auto back=[] { return send(at1::pc_settings::back_action(page::snapshot).command); };
    assert(back() && page::snapshot.section==Section::main);
    assert(!page::snapshot.audio_output_default);
    assert(send(page::Command::display) && page::snapshot.section==Section::display);
    assert(back() && page::snapshot.section==Section::main);
    assert(back() && page::snapshot.audio_output_default && !send(page::Command::fps));
    assert(send(page::Command::begin));
    assert(page::snapshot.unchanged && !page::snapshot.save_for_restart);
    assert(send(page::Command::fps));assert(page::snapshot.fps==90 && observed_fps()==60);
    assert(send(page::Command::fps));assert(page::snapshot.fps==120);
    assert(!page::snapshot.unchanged && !page::snapshot.save_for_restart);
    assert(send(page::Command::apply));assert(page::snapshot.preview && observed_fps()==120);
    assert(page::snapshot.note.code==at1::settings::StatusCode::preview && page::snapshot.preview_seconds==15);
    now+=14001;service_system_settings();
    assert(page::snapshot.note.code==at1::settings::StatusCode::preview && page::snapshot.preview_seconds==1);
    assert(!send(page::Command::fps));assert(observed_fps()==120);
    assert(page::snapshot.note.code==at1::settings::StatusCode::preview && page::snapshot.preview_seconds==1);
    assert(send(page::Command::apply));assert(!page::snapshot.preview && page::snapshot.fps==120);
    assert(at1_player_settings::read_player(g_settings.path).at("fps_limit")=="120");
    assert(send(page::Command::fps));assert(page::snapshot.fps==144);
    assert(send(page::Command::audio));
    assert(send(page::Command::apply));assert(observed_fps()==144);
    assert(back() && !send(page::Command::fps) && observed_fps()==120);
    assert(send(page::Command::begin));assert(send(page::Command::fps));assert(send(page::Command::apply));
    assert(g_settings.tick(now,false,set_player_video));service_system_settings();
    assert(!page::snapshot.preview && page::snapshot.fps==120 && observed_fps()==120);
    assert(send(page::Command::fps));assert(send(page::Command::apply));
    refuse_set=true;request_quick(ps2::QuickKey::load);
    service_system_settings();assert(ps2::loads==0 && page::snapshot.preview);
    refuse_set=false;request_quick(ps2::QuickKey::load);
    assert(ps2::loads==1 && !send(page::Command::fps));
    assert(observed_fps()==120);
    assert(send(page::Command::begin));
    assert(send(page::Command::advanced));
    const auto before_display=at1_player_settings::read_player(g_settings.path);
    auto expected_display=before_display;
    assert(send(page::Command::aspect));
    assert(page::snapshot.save_for_restart && !page::snapshot.unchanged);
    assert(!page::snapshot.widescreen && page::snapshot.next_widescreen);
    assert(at1_player_settings::read_player(g_settings.path)==before_display);
    assert(send(page::Command::apply) && !page::snapshot.preview);
    expected_display["widescreen"]="1";
    auto saved_display=at1_player_settings::read_player(g_settings.path);
    assert(saved_display==expected_display && saved_display.at("render_percent")=="100");
    assert(page::snapshot.aspect_pending && !page::snapshot.widescreen);
    assert(page::snapshot.unchanged && !page::snapshot.save_for_restart);
    assert(send(page::Command::display) && send(page::Command::render_percent));
    assert(page::snapshot.render_percent==125 && !page::snapshot.save_for_restart);
    assert(send(page::Command::render_percent,-1));
    assert(page::snapshot.render_percent==100 && page::snapshot.unchanged);
    assert(send(page::Command::render_percent));
    assert(send(page::Command::cancel));
    assert(at1_player_settings::read_player(g_settings.path)==saved_display);
    assert(send(page::Command::begin));assert(send(page::Command::display));
    assert(send(page::Command::render_percent,-1));
    assert(page::snapshot.render_percent==75);
    assert(send(page::Command::render_percent,-1));
    assert(page::snapshot.render_percent==50);
    assert(send(page::Command::render_percent,-1));
    assert(page::snapshot.render_percent==200);
    assert(send(page::Command::apply) && page::snapshot.preview);
    assert(applied_render_percent==200 && at1_player_settings::read_player(g_settings.path)==saved_display);
    assert(send(page::Command::apply) && !page::snapshot.preview);
    saved_display=at1_player_settings::read_player(g_settings.path);
    assert(saved_display.at("render_percent")=="200" && !saved_display.count("scale"));
    assert(!page::snapshot.widescreen && page::snapshot.aspect_pending);
    assert(send(page::Command::cancel));
    // A launch-only --render-percent/--widescreen override must not rewrite
    // the saved render percentage or aspect when the player keeps an FPS change.
    auto run_override=saved_display;run_override["render_percent"]="100";run_override["widescreen"]="0";
    at1_player_settings::atomic_ini(g_settings.path,run_override);
    g_settings.boot=g_settings.current;ps2::g_options.widescreen=true;
    assert(send(page::Command::begin));assert(send(page::Command::fps));
    assert(send(page::Command::apply));assert(send(page::Command::apply));
    const auto unrelated=at1_player_settings::read_player(g_settings.path);
    assert(unrelated.at("render_percent")=="100" && unrelated.at("widescreen")=="0");
    assert(send(page::Command::cancel));
    // QHD render changes are live during Preview, not persisted until Keep.
    SDL_SetWindowSize(g_window,2560,1440);
    g_settings.path=std::filesystem::path(argv[1])/"qhd-player.ini";
    SDL_GetWindowSize(g_window,&g_settings.current.width,&g_settings.current.height);
    g_settings.current.render_percent=75;g_settings.current.widescreen=true;
    g_settings.boot=g_live_video=g_settings.current;
    const at1_player_settings::Settings qhd{{"profile","desktop-qhd"},{"widescreen","1"},
        {"render_percent","75"},{"language","japanese"},{"fps_limit","60"},{"cursor_scale","auto"}};
    at1_player_settings::atomic_ini(g_settings.path,qhd);
    assert(send(page::Command::begin) && send(page::Command::display) && send(page::Command::render_percent));
    assert(page::snapshot.render_percent==100 && page::snapshot.width==2560 && page::snapshot.height==1440);
    assert(send(page::Command::apply) && page::snapshot.preview && applied_render_percent==100);
    assert(at1_player_settings::read_player(g_settings.path)==qhd);
    assert(g_settings.tick(now,false,set_player_video));service_system_settings();
    assert(!page::snapshot.preview && applied_render_percent==75);
    assert(at1_player_settings::read_player(g_settings.path)==qhd);
    assert(send(page::Command::render_percent) && send(page::Command::apply) && page::snapshot.preview);
    assert(send(page::Command::apply) && !page::snapshot.preview);
    auto kept=qhd;kept["render_percent"]="100";
    assert(at1_player_settings::read_player(g_settings.path)==kept);
    assert(applied_render_percent==100 && page::snapshot.render_percent==100);
    assert(page::snapshot.note.code==at1::settings::StatusCode::saved);
    // Repeated Confirm and Back cannot repeat the write or undo the kept live choice.
    using FileTime=std::filesystem::file_time_type;
    std::filesystem::last_write_time(g_settings.path,FileTime::clock::now()-std::chrono::hours(24));
    const auto saved_time=std::filesystem::last_write_time(g_settings.path);
    assert(send(page::Command::apply) && !page::snapshot.preview && send(page::Command::cancel));
    assert(std::filesystem::last_write_time(g_settings.path)==saved_time);
    assert(send(page::Command::begin) && send(page::Command::display));
    assert(page::snapshot.render_percent==100 && page::snapshot.unchanged);
    assert(send(page::Command::render_percent,-1));
    assert(!page::snapshot.save_for_restart && !page::snapshot.unchanged);
    assert(send(page::Command::apply) && page::snapshot.preview && applied_render_percent==75);
    auto concurrent=kept;concurrent["music_pack"]="music/other.txt";
    at1_player_settings::atomic_ini(g_settings.path,concurrent);
    assert(!send(page::Command::apply) && !page::snapshot.preview && !page::snapshot.recovery);
    assert(at1_player_settings::read_player(g_settings.path)==concurrent);
    assert(page::snapshot.render_percent==100 && applied_render_percent==100);
    assert(pc_settings_source_oracle::build(page::snapshot,5).note=="Not saved; reopen PC settings");
    assert(send(page::Command::cancel));
    // Mixed FPS + render changes roll back at 15 s.
    assert(send(page::Command::begin));
    const int kept_fps=page::snapshot.fps;
    assert(send(page::Command::fps) && send(page::Command::display));
    assert(send(page::Command::render_percent,-1));
    assert(send(page::Command::apply) && page::snapshot.preview);
    assert(page::snapshot.fps!=kept_fps && observed_fps()==page::snapshot.fps && applied_render_percent==75);
    assert(at1_player_settings::read_player(g_settings.path)==concurrent);
    assert(!g_settings.tick(now+14999,true,set_player_video));
    assert(g_settings.tick(now+15000,true,set_player_video));service_system_settings();
    assert(!page::snapshot.preview && page::snapshot.render_percent==100 && applied_render_percent==100 && observed_fps()==kept_fps);
    assert(at1_player_settings::read_player(g_settings.path)==concurrent);
    assert(send(page::Command::render_percent,-1) && send(page::Command::apply) && send(page::Command::apply));
    assert(applied_render_percent==75 && page::snapshot.unchanged);
    concurrent["render_percent"]="75";
    assert(at1_player_settings::read_player(g_settings.path)==concurrent);
    const int fps_before_close=observed_fps();
    assert(send(page::Command::cancel));
    auto *window=std::exchange(g_window,nullptr);service_system_settings();assert(!page::snapshot.available);g_window=window;
    // An invalid request must leave both the displayed menu and saved preferences intact.
    assert(send(page::Command::begin));
    for(const auto destination:{page::Command::basic,page::Command::display,page::Command::advanced,
                               page::Command::audio}) {
        assert(send(destination));
        const auto visible=pc_settings_source_oracle::build(page::snapshot,0);
        const auto saved=at1_player_settings::read_player(g_settings.path);
        for(const std::uint32_t id:{0xffffffffu}) {
            assert(!send(static_cast<page::Command>(id)));
            const auto after=pc_settings_source_oracle::build(page::snapshot,0);
            assert(after.rows==visible.rows && after.note==visible.note);
            assert(!page::snapshot.preview && !page::snapshot.recovery);
            assert(at1_player_settings::read_player(g_settings.path)==saved);
        }
    }
    assert(send(page::Command::cancel));
    // A windowed preset is not a borderless fullscreen output size. While
    // pending, say Auto; once preview/Keep uses fullscreen, show actual pixels.
    assert(send(page::Command::begin) && send(page::Command::display));
    const auto dimensions=[] {return std::pair{page::snapshot.width,page::snapshot.height};};
    const auto fullscreen=[] {return (SDL_GetWindowFlags(g_window)&SDL_WINDOW_FULLSCREEN)!=0;};
    const auto windowed=dimensions();
    const auto before_full=at1_player_settings::read_player(g_settings.path);
    const auto resolution=[] { return pc_settings_source_oracle::build(page::snapshot,0).rows[0]; };
    assert(resolution()=="> Resolution: 2560 x 1440");
    assert(send(page::Command::fullscreen));
    assert(!send(page::Command::resolution) && !send(page::Command::resolution,-1));
    assert(resolution()=="> Desktop: Auto");
    assert(dimensions()==windowed);
    assert(at1_player_settings::read_player(g_settings.path)==before_full);
    assert(pc_settings_source_oracle::build(page::snapshot,0).note=="Turn off fullscreen to resize");
    assert(send(page::Command::apply) && page::snapshot.preview);
    assert(resolution()=="> Desktop: 3440 x 1440");
    assert(at1_player_settings::read_player(g_settings.path)==before_full);
    assert(send(page::Command::apply) && !page::snapshot.preview);
    assert(resolution()=="> Desktop: 3440 x 1440");
    drawable_w=3840;drawable_h=2160;
    service_system_settings();assert(resolution()=="> Desktop: 3840 x 2160");
    drawable_w=0;drawable_h=0;
    service_system_settings();assert(resolution()=="> Desktop: Auto");
    drawable_w=3440;drawable_h=1440;
    auto kept_full=before_full;kept_full["fullscreen"]="1";
    assert(at1_player_settings::read_player(g_settings.path)==kept_full);
    assert(!send(page::Command::resolution) && send(page::Command::apply));
    assert(!page::snapshot.preview);
    assert(send(page::Command::fullscreen));
    assert(resolution()=="> Resolution: 2560 x 1440" && send(page::Command::resolution,-1));
    assert(dimensions()!=windowed);
    assert(send(page::Command::apply) && page::snapshot.preview && !fullscreen());
    assert(send(page::Command::cancel) && fullscreen());
    assert(at1_player_settings::read_player(g_settings.path)==kept_full);
    // Auto starts fullscreen without a fullscreen key. Editing the restore
    // size and turning fullscreen back on replaces auto with a custom profile.
    g_settings.path=std::filesystem::path(argv[1])/"auto-player.ini";
    const at1_player_settings::Settings automatic{{"profile","auto"},{"language","japanese"}};
    at1_player_settings::atomic_ini(g_settings.path,automatic);
    assert(send(page::Command::begin) && send(page::Command::display) && page::snapshot.fullscreen);
    assert(send(page::Command::fullscreen) && send(page::Command::resolution,-1));
    const auto restore=dimensions();
    assert(restore!=windowed && send(page::Command::fullscreen));
    assert(send(page::Command::apply) && page::snapshot.preview && fullscreen());
    assert(at1_player_settings::read_player(g_settings.path)==automatic);
    assert(send(page::Command::apply) && !page::snapshot.preview && fullscreen());
    auto custom=automatic;
    custom["profile"]="custom";custom["fullscreen"]="1";
    custom["width"]=std::to_string(restore.first);custom["height"]=std::to_string(restore.second);
    assert(at1_player_settings::read_player(g_settings.path)==custom);
    assert(send(page::Command::cancel));
    g_settings.path.clear();assert(send(page::Command::begin));assert(send(page::Command::fps));
    assert(!send(page::Command::apply) && !page::snapshot.preview && observed_fps()==fps_before_close);
    assert(send(page::Command::display));assert(!send(page::Command::render_percent));assert(send(page::Command::cancel));
    g_settings.path=std::filesystem::path(argv[1])/"invalid.ini";
    {std::ofstream f(g_settings.path);f<<"[invalid]";}
    assert(!send(page::Command::begin) && !send(page::Command::fps));
    assert(send(page::Command::cancel)); // failed entry must not trap the guest page
    g_settings.path=std::filesystem::path(argv[1])/"finish.ini";
    at1_player_settings::atomic_ini(g_settings.path,at1_player_settings::video_patch(g_settings.current));
    assert(!send(page::Command::finish)); // a closed panel has no draft to commit
    assert(send(page::Command::begin));
    const auto original=at1_player_settings::read_player(g_settings.path);
    assert(send(page::Command::finish) && !send(page::Command::fps));
    assert(at1_player_settings::read_player(g_settings.path)==original);
    // Escape validates, applies and commits a changed display value in one
    // transaction before returning to the System screen.
    assert(send(page::Command::begin) && send(page::Command::fps));
    const auto target=page::snapshot.fps;
    assert(target!=observed_fps() && send(page::Command::finish));
    assert(!send(page::Command::fps) && observed_fps()==target);
    assert(at1_player_settings::read_player(g_settings.path).at("fps_limit")==std::to_string(target));
    // A changed file refuses Finish and restores the active output.
    assert(send(page::Command::begin) && send(page::Command::fps));
    auto external=at1_player_settings::read_player(g_settings.path);
    external["fps_limit"]="333";
    at1_player_settings::atomic_ini(g_settings.path,external);
    assert(!send(page::Command::finish) && !page::snapshot.preview);
    assert(observed_fps()==target && at1_player_settings::read_player(g_settings.path)==external);
    assert(send(page::Command::cancel));
    std::cout<<"PASS actual host bridge, preview/keep/cancel/focus/load and persistence\n";
}

void wide_quick_scenario(const std::filesystem::path &directory) {
    using C=page::Command;
    ps2::g_options.widescreen=true;
    g_gpu_present=true;
    g_settings.path=directory/"player-settings.ini";
    g_settings.current.widescreen=true;
    g_settings.boot=g_live_video=g_settings.current;
    const auto initial=at1_player_settings::video_patch(g_live_video);
    at1_player_settings::atomic_ini(g_settings.path,initial);
    assert(send(C::begin) && send(C::advanced) && send(C::aspect));
    assert(page::snapshot.widescreen && !page::snapshot.next_widescreen);
    assert(send(C::display) && send(C::render_percent));
    for(bool preview:{false,true}) {
        if(preview)assert(send(C::apply) && applied_render_percent==125);
        const auto calls=configure_calls;
        assert(handle_hotkey(SDL_SCANCODE_F8));
        service_system_settings();
        assert(g_system_settings && page::snapshot.section==Section::display);
        assert(page::snapshot.preview==preview && page::snapshot.render_percent==125);
        assert(page::snapshot.aspect_pending && !page::snapshot.next_widescreen);
        assert(!ps2::loads && configure_calls==calls && overlay_visible);
        assert(at1_player_settings::read_player(g_settings.path)==initial);
    }
    assert(send(C::apply) && !page::snapshot.preview && send(C::cancel));
    auto saved=initial;saved["render_percent"]="125";saved["widescreen"]="0";
    assert(at1_player_settings::read_player(g_settings.path)==saved);
    assert(handle_hotkey(SDL_SCANCODE_F8) && ps2::loads==1);
}

void language_scenario(const std::filesystem::path &directory,bool japanese) {
    using C=page::Command;
    g_settings.path=directory/"player-settings.ini";
    g_settings.current.language=at1_player_settings::language(ps2::os::env("PS2_PLAYER_LANGUAGE"));
    g_settings.boot=g_live_video=g_settings.current;
    g_settings.russian_available=true;
    assert(send(C::begin) && send(C::advanced));
    assert(page::snapshot.japanese==japanese && page::snapshot.next_russian==!japanese);
    const auto caption=[] {return at1::pc_settings::build(page::snapshot,0).rows[0];};
    const auto before=caption();
    assert(before.starts_with(japanese?U"> 画面比率: ":U"> Формат: "));
    assert(send(C::language) && page::snapshot.language_pending && page::snapshot.next_russian==japanese);
    assert(page::snapshot.japanese==japanese && caption()==before);
    assert(send(C::apply) && page::snapshot.language_pending && !page::snapshot.preview);
    assert(at1_player_settings::read_player(g_settings.path).at("language")== (japanese?"ru-opening":"japanese"));
    assert(send(C::cancel) && send(C::begin) && send(C::advanced));
    assert(page::snapshot.japanese==japanese && caption()==before && page::snapshot.language_pending);
}

void start_edges(const keymap::Config &keys,SDL_Scancode start) {
    desktop_input::State state;
    state.bind(g_window);state.set_focus(true);
    const auto id=SDL_GetWindowID(g_window);
    const auto event=[&](Uint32 type,SDL_Scancode key,bool repeat=false,Uint32 target=0) {
        SDL_Event e{};e.type=type;e.key.windowID=target?target:id;
        e.key.keysym.scancode=key;e.key.repeat=repeat;
        state.handle(e,true,false,10);
    };
    const auto pressed=[&](unsigned frame){return (desktop_input::project_source_pad(desktop_input::resolve_actions(keys,state.sample(frame))) & 8u)!=0;};
    event(SDL_KEYDOWN,start);event(SDL_KEYUP,start);
    assert(pressed(10) && pressed(10) && !pressed(11));
    event(SDL_KEYDOWN,start);assert(pressed(12) && pressed(13));
    event(SDL_KEYUP,start);assert(!pressed(14));
    event(SDL_KEYDOWN,start,true);assert(!pressed(15));
    event(SDL_KEYDOWN,start,false,id+1);assert(!pressed(16));
    event(SDL_KEYDOWN,start);state.set_focus(false);assert(!pressed(17));
    state.set_focus(true);event(SDL_KEYUP,start);assert(!pressed(18));
    event(SDL_KEYDOWN,start);state.suppress();assert(!pressed(19));
    event(SDL_KEYUP,start);
    if(start!=SDL_SCANCODE_P) {
        event(SDL_KEYDOWN,SDL_SCANCODE_P);event(SDL_KEYUP,SDL_SCANCODE_P);assert(!pressed(20));
    }
    unsigned frame=21;
    for(auto key:{SDL_SCANCODE_F2,SDL_SCANCODE_F5,SDL_SCANCODE_F8,SDL_SCANCODE_F9,SDL_SCANCODE_F11}) {
        auto hand_edited=keys;hand_edited.inputs[keymap::Start]={key};
        event(SDL_KEYDOWN,key);event(SDL_KEYUP,key);
        assert(!(desktop_input::project_source_pad(desktop_input::resolve_actions(hand_edited,state.sample(frame++))) & 8u));
    }
    assert(at1_host_input::pad_mask(SDL_CONTROLLER_BUTTON_START)==8);
    assert(!(at1_host_input::pad_mask(SDL_CONTROLLER_BUTTON_A)&8));
}

void keymap_scenario(const std::filesystem::path &directory) {
    using namespace at1_host_input;
    g_gpu_present = true;
    const auto path=directory/"keys.ini";
    const auto bytes=[&](){return keymap_file::read(path).bytes;};
    const auto write=[&](const std::string &data){std::ofstream(path,std::ios::binary)<<data;};
    using C=page::Command;
    using Code=at1::settings::StatusCode;
    g_keys_path=path.string();
    assert(send(C::begin) && send(C::controls));
    assert(!send(C::key_save) && !std::filesystem::exists(path));
    assert(page::snapshot.note.code==Code::binding_unsaved);
    load_keys();const auto initial=bytes();
    start_edges(g_keys,SDL_SCANCODE_P);
    write("; keep my comments\nmenu = U\n"+initial);
    load_keys();
    for(const auto key:{SDL_SCANCODE_F1,SDL_SCANCODE_U}) {
        assert(!is_help_key(key) && !handle_hotkey(key));
        assert(!overlay_visible && !window_overlay_visible());
        assert(g_system_settings && page::snapshot.section==Section::controls);
    }
    // The Controls editor must not remove Tab/T in favor of a button
    // consumed by native pointer surfaces. Neither failure writes keys.ini.
    const auto mouse_row=[&] {
        const auto &rows=page::snapshot.key_rows;
        const auto menu=std::find_if(rows.begin(),rows.end(),[](const auto &row){return row.action==keymap::Triangle;});
        assert(menu!=rows.end());
        return int(menu-rows.begin())+1;
    };
    const auto before_mouse=bytes();
    assert(send(C::key_edit,mouse_row()) && page::snapshot.key_capture);
    SDL_Event capture{};
    capture.type=SDL_MOUSEBUTTONDOWN;capture.button.windowID=SDL_GetWindowID(g_window);
    for(auto button:{SDL_BUTTON_LEFT,SDL_BUTTON_RIGHT}) {
        g_controls_wait_release=false;capture.button.button=button;
        assert(system_controls_event(capture) && g_controls_capture==keymap::Triangle);
        service_system_settings();
        assert(page::snapshot.note.code==Code::binding_reserved && bytes()==before_mouse);
        assert(g_keys.inputs[keymap::Triangle]==keymap::defaults().inputs[keymap::Triangle]);
    }
    // A held control must not trap the user in capture. Repeat Escape is not
    // a fresh cancel, but a fresh keydown leaves the modal immediately.
    g_controls_wait_release=true;
    capture={};capture.type=SDL_KEYDOWN;capture.key.windowID=SDL_GetWindowID(g_window);
    capture.key.keysym.scancode=SDL_SCANCODE_ESCAPE;capture.key.repeat=true;
    assert(system_controls_event(capture) && g_controls_capture==keymap::Triangle);
    capture.key.repeat=false;
    assert(system_controls_event(capture) && !page::snapshot.key_capture && bytes()==before_mouse);
    assert(page::snapshot.note.code==Code::binding_cancelled);
    // Loading an old mouse-only profile recovers a usable, unclaimed menu
    // key while preserving existing bindings and exact stored file text.
    write(before_mouse+"triangle = Left Mouse, Right Mouse\nsquare = Tab, T\n");
    load_keys();
    assert(g_keys.inputs[keymap::Triangle]==std::vector<int>({SDL_SCANCODE_F10,keymap::kMouseLeft,keymap::kMouseRight}));
    assert(g_keys.inputs[keymap::Square]==std::vector<int>({SDL_SCANCODE_TAB,SDL_SCANCODE_T}));
    assert(bytes()==before_mouse+"triangle = Left Mouse, Right Mouse\nsquare = Tab, T\n");
    write(before_mouse);
    load_keys();
    assert(send(C::key_page,-1));
    const auto bind=[&](int action,SDL_Scancode key) {
        const auto &rows=page::snapshot.key_rows;
        const auto found=std::find_if(rows.begin(),rows.end(),[&](const auto &row){return row.action==unsigned(action);});
        assert(found!=rows.end());
        assert(send(C::key_edit,int(found-rows.begin())+1) && page::snapshot.key_capture);
        SDL_Event event{};event.type=SDL_KEYDOWN;event.key.windowID=SDL_GetWindowID(g_window);
        event.key.keysym.scancode=key;
        assert(system_controls_event(event) && g_controls_capture==action); // wait for opening press to release
        g_controls_wait_release=false;
        assert(system_controls_event(event) && !page::snapshot.key_capture);
    };
    bind(keymap::Start,SDL_SCANCODE_F1); // no special host binding; explicitly assignable
    load_keys();start_edges(g_keys,SDL_SCANCODE_F1);
    bind(keymap::Start,SDL_SCANCODE_H);
    assert(bytes().find("; keep my comments\nmenu = U\n")!=std::string::npos);
    load_keys();start_edges(g_keys,SDL_SCANCODE_H);

    const auto external=bytes()+"; external edit\n";
    write(external);
    bind(keymap::Start,SDL_SCANCODE_H); // unchanged in memory still requires a current file
    assert(page::snapshot.note.code==Code::binding_unsaved && bytes()==external);
    bind(keymap::Start,SDL_SCANCODE_K);
    assert(page::snapshot.note.code==Code::binding_unsaved && bytes()==external);
    bind(keymap::Start,SDL_SCANCODE_K); // retry the same edit, not a second swap
    assert(page::snapshot.note.code==Code::binding_unsaved && bytes()==external);
    start_edges(g_keys,SDL_SCANCODE_K);
    assert(!send(C::key_save) && page::snapshot.note.code==Code::binding_unsaved && bytes()==external);
    const auto old_time=std::filesystem::last_write_time(path);
    reload_keys_if_changed();start_edges(g_keys,SDL_SCANCODE_H);
    std::filesystem::remove(path);std::filesystem::create_directory(path);
    load_keys();start_edges(g_keys,SDL_SCANCODE_H);
    assert(std::filesystem::is_directory(path));
    std::filesystem::remove(path);write(external);std::filesystem::last_write_time(path,old_time);
    assert(send(C::key_save) && page::snapshot.note.code==Code::binding_saved);
    assert(bytes().find("; external edit")!=std::string::npos);
    // If writing a swap temporarily fails, another successful edit must
    // commit both sides of that swap, not only the newly selected row.
    const auto prior=bytes();
    write(prior+"; concurrent edit\n");
    bind(keymap::Start,SDL_SCANCODE_K);
    assert(page::snapshot.note.code==Code::binding_unsaved);
    write(prior);
    bind(keymap::Select,SDL_SCANCODE_V);
    assert(page::snapshot.note.code==Code::binding_saved);
    load_keys();
    start_edges(g_keys,SDL_SCANCODE_K);
    assert(g_keys.inputs[keymap::RightDown]==std::vector<int>{SDL_SCANCODE_H});
    assert(g_keys.inputs[keymap::Select]==std::vector<int>{SDL_SCANCODE_V});
    assert(send(C::key_page,1));
    bind(keymap::Circle,SDL_SCANCODE_K);
    assert(ps2::at1_input_prompts::snapshot().keyboard[0].text == "K");
    assert(kStartNotice.find("Confirm [K]") != std::string::npos);
    namespace ip=ps2::at1_input_prompts;
    const auto before=ip::snapshot();
    assert(ip::label(before,2).text=="Z");
    assert(ip::label(before,3).mark==ip::Mark::tab);
    assert(send(C::controls_back) && send(C::cancel));
    // A changed file must be visible when reopening Controls without Alt+Tab,
    // even if an editor preserved the previous file timestamp.
    const auto prior_time=std::filesystem::last_write_time(path);
    auto changed=keymap::with_inputs(bytes(),keymap::Circle,{SDL_SCANCODE_U});
    changed=keymap::with_inputs(changed,keymap::Triangle,{SDL_SCANCODE_KP_8});
    changed=keymap::with_inputs(changed,keymap::Square,{SDL_SCANCODE_PAGEUP});
    write(changed);
    std::filesystem::last_write_time(path,prior_time);
    assert(send(C::begin) && send(C::controls));
    assert(std::string(page::snapshot.key_rows[2].keys.data())=="U");
    const auto after=ip::snapshot();
    assert(after.keyboard[0].text=="U" && bytes()==changed);
    assert(ip::label(after,2).text=="PGUP" && ip::label(after,3).text=="KP8");
    assert(send(C::controls_back) && send(C::cancel));
    assert(handle_hotkey(SDL_SCANCODE_F5) && ps2::saves==1);
    assert(handle_hotkey(SDL_SCANCODE_F8) && ps2::loads==1);
    std::filesystem::remove(path);load_keys();assert(bytes()==initial);
    start_edges(g_keys,SDL_SCANCODE_P);
    quickmenu::use_font(nullptr,true);
    g_notice_text=kStartNotice;
    assert(send(C::begin) && send(C::controls));
    bind(keymap::Cross,SDL_SCANCODE_RETURN);
    assert(g_notice_text==kStartNotice && kStartNotice==
        "Карта [M]  Прыжок / Назад [Enter]  Подтвердить [Keypad Enter, Space, E, Middle Mouse, Left Ctrl, Right Ctrl, Backspace]  Меню игры [Tab, T]");
    namespace pc=at1::pc_settings;
    const auto selected=pc::build(page::snapshot,2);
    assert(selected.rows[2].starts_with(U"> Действие/ОК: KPENT"));
    assert(pc::key_details(selected)==U"KPENT, SPACE, E, M3, LCTRL, RCTRL, BKSP");
    assert(pc::build(page::snapshot,1).note==U"Назначение сохранено");
    load_keys();
    assert(keymap::keys_text(g_keys,keymap::Circle)=="Keypad Enter, Space, E, Middle Mouse, Left Ctrl, Right Ctrl, Backspace");
    // A long but valid file assignment must remain inspectable in both directions.
    write(initial+"\ncircle = A,B,C,D,E,F,G,H,I,J,K,L,M,N,O,P,Q,R,S,T,U,V,W,X,Y,Z\n");
    assert(send(C::controls_back) && send(C::controls));
    std::string joined;
    const auto parts=page::snapshot.controls_parts;
    assert(parts>1);
    for(unsigned part=0;part<parts;++part) {
        assert(page::snapshot.controls_page==0 && page::snapshot.controls_part==part);
        if(part)joined+=", ";
        joined+=page::snapshot.key_rows[2].keys.data();
        assert(send(C::key_page));
    }
    assert(joined=="A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z");
    assert(page::snapshot.controls_page==1 && send(C::key_page,-1));
    assert(page::snapshot.controls_page==0 && page::snapshot.controls_part==parts-1);
    bind(keymap::Circle,SDL_SCANCODE_U);
    assert(page::snapshot.controls_part==0 && page::snapshot.controls_parts==1);
    assert(send(C::controls_back) && send(C::cancel));
}

static unsigned card_errors=0;
static std::string card_message;
extern "C" int __wrap_SDL_ShowSimpleMessageBox(Uint32 flags,const char *,const char *message,SDL_Window *window) {
    assert(window==g_window && (flags & SDL_MESSAGEBOX_ERROR));
    card_message=message;
    ++card_errors;
    return 0;
}
void quit_scenario() {
    using C=page::Command;
    // A failed background write warns once, without exiting. A successful
    // retry must rearm that warning if a later save fails again.
    quickmenu::use_font(nullptr,true);
    for(unsigned failure=1;failure<=2;++failure) {
        ps2::card_ok=false;
        show_notice();show_notice();
        assert(card_errors==failure && !ps2::halts && !ps2::flushes);
        assert(card_message.starts_with("Ошибка записи карты памяти"));
        ps2::card_ok=true;show_notice();
    }
    card_errors=0;
    assert(send(C::begin) && !send(C::quit_to_desktop) && send(C::cancel));
    g_desktop.set_focus(false);
    assert(!send(C::quit_to_desktop) && !ps2::flushes && !ps2::halts);
    g_desktop.set_focus(true);
    ps2::card_ok=false;
    assert(!send(C::quit_to_desktop) && ps2::flushes==1 && !ps2::halts && card_errors==1);
    show_notice();
    assert(card_errors==1 && card_message.starts_with("Не удалось записать карту памяти"));
    ps2::card_ok=true;
    page::current=false; // withdrawn while the card was being flushed
    assert(!send(C::quit_to_desktop) && ps2::flushes==2 && !ps2::halts);
    page::current=true;
    assert(send(C::quit_to_desktop) && ps2::flushes==3 && ps2::halts==1);
    service_system_settings();
    assert(ps2::halts==1 && card_errors==1);

    // SDL_QUIT uses the same dirty-card guard as the in-game exit. Retrying
    // must publish the card again; an already halted guest must not block.
    ps2::halts = ps2::flushes = card_errors = 0;
    ps2::card_ok = false;
    close_window();
    assert(ps2::flushes == 1 && !ps2::halts && card_errors == 1);
    ps2::card_ok = true;
    close_window();
    assert(ps2::flushes == 2 && ps2::halts == 1 && card_errors == 1);
    ps2::card_ok = false;
    close_window();
    assert(ps2::flushes == 2 && ps2::halts == 1 && card_errors == 1);
}

namespace {
std::optional<at1::pc_settings_text::Catalog> installed;
}
void ps2::at1_system_menu::host_set_pc_settings_text(at1::pc_settings_text::Catalog catalog) {
    installed=std::move(catalog);
}
void text_scenario(const std::filesystem::path &directory) {
    const std::filesystem::path settings = directory / "player-settings.ini";
    const auto file = settings.parent_path() / "pc-settings.lang";
    load_pc_settings_text(settings);
    assert(!installed && !std::filesystem::exists(file));
    {
        std::ofstream out(file, std::ios::binary);
        out << "AT1-PC-SETTINGS-LANG 1\nsettings.title = Native options\n";
    }
    load_pc_settings_text(settings);
    assert(installed && !std::filesystem::exists(settings));
    std::u32string line;assert(at1::pc_settings::russian_line(0,pc_settings_source_oracle::build({},0),line,&*installed) && line==U"Native options");

    installed.reset();
    // Check the link with the same accepted bytes, not the oversized input
    // below, which would be rejected even if the host followed the link.
    std::filesystem::copy_file(file,directory/"original"/"pc-settings.lang");
    assert(std::filesystem::equivalent(file.parent_path()/"original"/"pc-settings.lang",
                                       directory/"linked"/"pc-settings.lang"));
    load_pc_settings_text(directory/"linked"/"player-settings.ini");
    assert(!installed);
    {
        std::ofstream out(file, std::ios::binary);
        out << "AT1-PC-SETTINGS-LANG 1\nsettings.title = Native options\n"
            << std::string(at1::pc_settings_text::max_catalog_bytes, 'x');
    }
    load_pc_settings_text(settings);
    assert(!installed);
}

void recovery_scenario(const std::filesystem::path &directory) {
    using C=page::Command;
    g_gpu_present=true;
    g_settings.path=directory/"player.ini";
    g_settings.current.width=1280;g_settings.current.height=720;
    g_settings.current.render_percent=100;g_settings.current.frame_latency=0;
    g_settings.current.present_mode=0;g_settings.current.audio_mode=0;
    g_settings.current.audio_background=0;g_settings.current.audio_buffer=512;
    g_settings.boot=g_live_video=g_settings.current;
    at1_player_settings::atomic_ini(g_settings.path,at1_player_settings::video_patch(g_settings.current));
    const auto before=at1_player_settings::read_player(g_settings.path);
    // poll() expires the live transaction before servicing an already queued
    // Keep / Finish. A failed rollback must wait for an explicit new command.
    using Code=at1::settings::StatusCode;
    for(auto command:{C::apply,C::finish})for(bool failed:{false,true})for(bool focused:{true,false}) {
        assert(send(C::begin) && send(C::display) && send(C::render_percent));
        assert(send(C::apply) && page::snapshot.preview && applied_render_percent==125);
        enqueue(command);
        refuse_set=failed;
        const auto calls=configure_calls;
        now+=focused?15000:1;
        assert(g_settings.tick(now,focused,set_player_video));
        refuse_set=false; // a spurious retry would succeed
        assert(!receive() && configure_calls==calls+1);
        assert(page::snapshot.section==page::Section::display && g_system_settings);
        assert(page::snapshot.preview==failed && page::snapshot.recovery==failed);
        const auto reason=focused?Code::timeout_reverted:Code::focus_reverted;
        assert(page::snapshot.note.code==(failed?Code::diagnostic:reason));
        if(failed) {
            assert(applied_render_percent==125);
            if(command==C::finish) {
                assert(send(C::cancel) && !g_system_settings);
            } else {
                assert(!send(C::apply) && g_system_settings && page::snapshot.note.code==Code::restored);
            }
            assert(configure_calls==calls+2);
        }
        assert(!page::snapshot.preview && !page::snapshot.recovery && applied_render_percent==100);
        assert(at1_player_settings::read_player(g_settings.path)==before);
        if(g_system_settings)assert(send(C::cancel));
    }
    assert(send(C::begin) && !send(C::render_percent));
    assert(send(C::display) && send(C::render_percent));
    assert(send(C::apply) && page::snapshot.preview);
    assert(applied_render_percent==125 && at1_player_settings::read_player(g_settings.path)==before);
    refuse_set=true;
    assert(!send(C::cancel) && page::snapshot.recovery);
    now+=5000;service_system_settings();
    assert(page::snapshot.note.code==at1::settings::StatusCode::diagnostic && page::snapshot.note.detail=="REVERT FAILED: drawable ?? unavailable");
    assert(!send(C::apply) && at1_player_settings::read_player(g_settings.path)==before);
    refuse_set=false;
    assert(!send(C::apply) && !page::snapshot.preview && !page::snapshot.recovery);
    assert(applied_render_percent==100 && at1_player_settings::read_player(g_settings.path)==before);
    assert(send(C::cancel) && send(C::begin) && send(C::display));
    assert(send(C::render_percent) && send(C::apply) && send(C::apply));
    auto kept=at1_player_settings::read_player(g_settings.path);
    assert(kept.at("render_percent")=="125");

    ps2sound::SoundPipe pipe;g_pipe=&pipe;
    assert(send(C::cancel) && send(C::begin) && send(C::audio));
    assert(send(C::background_audio));
    g_desktop.set_focus(false);
    assert(send(C::apply) && page::snapshot.preview);
    assert(pipe.adaptive_requested() && pipe.muted_requested());
    assert(at1_player_settings::read_player(g_settings.path)==kept);
    assert(send(C::cancel) && pipe.adaptive_requested() && !pipe.muted_requested());
    assert(at1_player_settings::read_player(g_settings.path)==kept);
    assert(send(C::begin) && send(C::audio) && send(C::background_audio));
    assert(send(C::apply) && send(C::apply));
    const auto audio=at1_player_settings::read_player(g_settings.path);
    assert(audio.at("audio_mode")=="adaptive" && audio.at("background_audio")=="mute" && audio.at("audio_buffer")=="512");
    assert(send(C::cancel) && send(C::begin) && send(C::audio));
    assert(send(C::audio_output,-1) && send(C::apply) && !page::snapshot.preview);
    assert(at1_player_settings::read_player(g_settings.path).at("audio_device")=="Наушники 音楽");
    pipe.request_volume(25);
    assert(send(C::cancel) && send(C::begin) && send(C::audio) && send(C::background_audio));
    assert(send(C::apply) && send(C::apply) && pipe.volume_requested()==25);
    assert(!at1_player_settings::read_player(g_settings.path).contains("master_volume"));
    assert(send(C::cancel));
    g_settings.boot.language=g_settings.current.language=at1_player_settings::Language::japanese;
    assert(send(C::begin) && send(C::advanced) && !send(C::language));
    g_settings.russian_available=true;
    assert(send(C::language) && send(C::apply) && !page::snapshot.preview);
    assert(at1_player_settings::read_player(g_settings.path).at("language")=="ru-opening");
    g_pipe=nullptr;
}
void monitor_scenario(const std::filesystem::path &directory) {
    using C=page::Command;
    g_settings.path=directory/"player.ini";
    g_settings.current.width=1280;g_settings.current.height=720;g_settings.current.fps=60;
    g_settings.boot=g_live_video=g_settings.current;
    const auto original=at1_player_settings::video_patch(g_live_video);
    at1_player_settings::atomic_ini(g_settings.path,original);
    assert(send(C::begin) && send(C::display));
    const auto rates=[] {
        std::set<int> result;
        for(unsigned i=0;i<100;++i) {
            assert(send(page::Command::fps));
            if(!result.insert(page::snapshot.fps).second)return result;
        }
        std::abort();
    };
    monitor_rate=170;
    assert(rates().contains(170) && at1_player_settings::read_player(g_settings.path)==original);
    monitor_rate=75;
    assert(!rates().contains(170));
    monitor_rate=0;
    assert(!rates().contains(170));
    assert(send(C::resolution));
    const auto extent=[] {
        int w=0,h=0;SDL_GetWindowSize(g_window,&w,&h);return std::pair{w,h};
    };
    assert((extent()==std::pair{1280,720}));
    clamp_size=true;
    assert(!send(C::apply) && page::snapshot.recovery);
    assert(!send(C::apply) && at1_player_settings::read_player(g_settings.path)==original);
    clamp_size=false;
    assert(send(C::cancel) && (extent()==std::pair{1280,720}));
    toggle_fullscreen();
    assert(SDL_GetWindowFlags(g_window)&SDL_WINDOW_FULLSCREEN);
    toggle_fullscreen();
    assert(!(SDL_GetWindowFlags(g_window)&SDL_WINDOW_FULLSCREEN));
    assert((extent()==std::pair{1280,720}) && at1_player_settings::read_player(g_settings.path)==original);

    // Non-preset caps and manually sized windows must remain selectable
    // throughout the edit, not just for the first click.
    SDL_SetWindowSize(g_window,1367,769);
    g_live_video.fps=g_settings.current.fps=117;
    assert(send(C::begin) && send(C::display));
    const auto custom=extent();
    for(int step:{1,-1}) {
        assert(send(C::fps,step) && page::snapshot.fps!=117 && send(C::fps,-step));
        assert(send(C::resolution,step) && send(C::resolution,-step));
        assert(page::snapshot.fps==117);
        assert((std::pair{page::snapshot.width,page::snapshot.height}==custom));
        assert(page::snapshot.unchanged);
    }
    assert(send(C::finish) && extent()==custom && at1_player_settings::read_player(g_settings.path)==original);
}

int main(int argc,char **argv) {
    assert(argc==3);
    assert(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_AUDIO)==0);
    g_window=SDL_CreateWindow("Host integration",0,0,1280,720,0);
    assert(g_window);
    g_desktop.bind(g_window);
    g_desktop.set_focus(true);
    if(std::string_view(argv[2])=="keymap")keymap_scenario(argv[1]);
    else if(std::string_view(argv[2])=="quit")quit_scenario();
    else if(std::string_view(argv[2])=="catalog")text_scenario(argv[1]);
    else if(std::string_view(argv[2])=="recovery")recovery_scenario(argv[1]);
    else if(std::string_view(argv[2])=="monitor")monitor_scenario(argv[1]);
    else if(std::string_view(argv[2])=="wide-quick")wide_quick_scenario(argv[1]);
    else if(std::string_view(argv[2])=="selected-jp")language_scenario(argv[1],true);
    else if(std::string_view(argv[2])=="selected-ru")language_scenario(argv[1],false);
    else settings_scenario(argc,argv);
    SDL_DestroyWindow(g_window);g_window=nullptr;
    SDL_Quit();
}
