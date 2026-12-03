// Execute the actual window.cpp bridge and settings transaction. SDL/window,
// page transport and quickload are controlled boundaries; this is not game QA.
#include "settings.hpp"
#include "audio_output_device.hpp"
#include "presentation.hpp"
#include "at1_system_menu.hpp"
#include "ps2/native_video.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>

using Uint32=std::uint32_t;
constexpr unsigned SDL_WINDOW_FULLSCREEN=1;
int window_token;
int *g_window=&window_token;
unsigned window_flags=0;
Uint32 now=100;
unsigned SDL_GetWindowFlags(int *) { return window_flags; }
Uint32 SDL_GetTicks() { return now; }
std::uint64_t SDL_GetTicks64() { return now; }
struct AudioOutputOps {
    static inline unsigned calls=0;
    static bool enumerate(std::vector<std::string> &names) {
        ++calls;names={"USB headphones","Наушники 音楽"};return true;
    }
    // Keep production enumeration/label/selection code, but don't trace SDL here.
    template<class Call> auto trace_call(const char*, Call call) { return call(); }
} g_audio_ops;
ps2sound::OutputChoiceCache g_audio_choices;
int client_w=1920,client_h=1080;
void SDL_GetWindowSize(int *,int *w,int *h) { *w=client_w;*h=client_h; }
int drawable_w=3440,drawable_h=1440;
void SDL_GetWindowSizeInPixels(int *,int *w,int *h) { *w=drawable_w;*h=drawable_h; }
struct SDL_DisplayMode {int w=1920,h=1080,refresh_rate=60;};
int SDL_GetWindowDisplayIndex(int *window) {assert(window==g_window);return 0;}
int SDL_GetDesktopDisplayMode(int display,SDL_DisplayMode *mode) {assert(display==0);*mode={};return 0;}
int SDL_GetCurrentDisplayMode(int display,SDL_DisplayMode *mode) {assert(display==0);*mode={};return 0;}
int SDL_GetNumDisplayModes(int display) {assert(display==0);return 0;}
int SDL_GetDisplayMode(int,int,SDL_DisplayMode *) {std::abort();}
struct MenuBoundary { bool open=false; bool is_open() const {return open;} } g_menu;
host_settings::Session g_settings;
host_settings::Video g_live_video;
int setter_calls=0;
bool refuse_set=false;
bool set_player_video(const host_settings::Video &v,std::string &error) {
    ++setter_calls;
    if(refuse_set){error="fixture rejection";return false;}
    g_live_video=v;window_flags=v.fullscreen?SDL_WINDOW_FULLSCREEN:0;return true;
}
namespace ps2 {
Options g_options;
unsigned loads=0;
void quick_request(QuickKey key){if(key==QuickKey::load)++loads;}
}
namespace page=ps2::at1_system_menu;
namespace ps2::at1_system_menu {
HostRequest request; HostView snapshot; bool queued=false,accepted=false;
unsigned resets=0,completions=0;
void host_publish(const HostView &v){snapshot=v;}
bool host_take(HostRequest &v){if(!queued)return false;v=request;queued=false;return true;}
bool host_complete(const HostRequest &r,const HostView &v,bool ok){assert(r.id==request.id);++completions;snapshot=v;accepted=ok;return true;}
void host_reset(){++resets;queued=false;snapshot={};}
}
#include "system-settings-owner.inc"

bool send(page::Command c,int step=1){
    ++page::request.id;page::request.command=c;page::request.step=step;page::queued=true;
    const auto before=page::completions;service_system_settings();assert(page::completions==before+1);
    return page::accepted;
}
int main(int argc,char **argv){
    assert(argc==3);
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
    service_system_settings();assert(page::snapshot.available && !g_system_settings);
    assert(page::snapshot.japanese==expect_japanese);
    assert(AudioOutputOps::calls==0); // basic page does not enumerate outputs
    assert(!send(page::Command::fps)); // cannot edit outside transaction
    assert(send(page::Command::begin) && g_system_settings);
    assert(page::snapshot.japanese==expect_japanese);
    assert(send(page::Command::display) && send(page::Command::advanced) && send(page::Command::controls));
    assert(std::string(page::snapshot.key_rows[0].data())=="Area map: M");
    assert(std::string(page::snapshot.key_rows[1].data())=="Jump/Back: Left Ctrl");
    assert(send(page::Command::key_edit,1) && g_controls_capture==keymap::R2);
    g_controls_capture=-1;
    assert(send(page::Command::key_edit,2) && g_controls_capture==keymap::Cross);
    g_controls_capture=-1;
    assert(send(page::Command::key_page,-1) && page::snapshot.controls_page==5);
    assert(send(page::Command::key_page,1) && page::snapshot.controls_page==0);
    assert(send(page::Command::controls_back));
    assert(send(page::Command::audio));
    assert(std::string(page::snapshot.audio_output_name.data())=="System default");
    assert(send(page::Command::audio_output) && g_settings.draft.audio_device=="USB headphones");
    assert(send(page::Command::audio_output) && g_settings.draft.audio_device=="Наушники 音楽");
    assert(std::string(page::snapshot.audio_output_name.data())=="#2/2: Naushniki ??");
    const auto enumerations=AudioOutputOps::calls;
    for(int i=0;i<300;++i)service_system_settings();
    assert(AudioOutputOps::calls==enumerations && g_settings.draft.audio_device=="Наушники 音楽");
    // Navigate back out of two nested pages just as Esc, controller Back or
    // the footer would. Only Back at the root may discard the draft.
    const auto back=[] { return send(at1::pc_settings::back_action(page::snapshot).command); };
    assert(send(page::Command::audio_levels) && page::snapshot.audio_levels);
    assert(back() && page::snapshot.audio && !page::snapshot.audio_levels);
    assert(back() && g_system_settings && !page::snapshot.audio && !page::snapshot.advanced);
    assert(g_settings.draft.audio_device=="Наушники 音楽" && g_settings.current.audio_device.empty());
    assert(send(page::Command::display) && send(page::Command::advanced));
    assert(back() && page::snapshot.advanced && page::snapshot.audio);
    assert(back() && g_system_settings && !page::snapshot.advanced && !page::snapshot.audio);
    assert(g_settings.draft.audio_device=="Наушники 音楽");
    assert(back() && !g_system_settings && g_settings.draft.audio_device.empty());
    assert(send(page::Command::begin));
    assert(page::snapshot.unchanged && !page::snapshot.save_for_restart);
    assert(send(page::Command::fps));assert(g_settings.draft.fps==90 && g_live_video.fps==60);
    assert(send(page::Command::fps));assert(g_settings.draft.fps==120);
    assert(!page::snapshot.unchanged && !page::snapshot.save_for_restart);
    assert(send(page::Command::apply));assert(g_settings.preview && g_live_video.fps==120);
    assert(std::string(page::snapshot.note.data())=="Revert in 15 s: keep / cancel");
    now+=14001;service_system_settings();
    assert(std::string(page::snapshot.note.data())=="Revert in 1 s: keep / cancel");
    // A failed restoration must retain its diagnostic, not be hidden by time.
    g_settings.note="REVERT FAILED: fixture rejection";service_system_settings();
    assert(std::string(page::snapshot.note.data())==g_settings.note);
    g_settings.note="Preview: keep changes or cancel within 15 seconds.";

    assert(!send(page::Command::fps));assert(g_live_video.fps==120);
    assert(std::string(page::snapshot.note.data())=="Revert in 1 s: keep / cancel");
    assert(send(page::Command::apply));assert(!g_settings.preview && g_settings.current.fps==120);
    assert(at1_player_settings::read_player(g_settings.path).at("fps_limit")=="120");
    assert(send(page::Command::fps));assert(g_settings.draft.fps==144);
    assert(send(page::Command::audio) && send(page::Command::audio_levels));
    assert(send(page::Command::apply));assert(g_live_video.fps==144);
    assert(back());assert(!g_system_settings && g_live_video.fps==120);
    assert(send(page::Command::begin));assert(send(page::Command::fps));assert(send(page::Command::apply));
    assert(g_settings.tick(now,false,set_player_video));service_system_settings();
    assert(!page::snapshot.preview && page::snapshot.fps==120 && g_live_video.fps==120);
    assert(send(page::Command::fps));assert(send(page::Command::apply));
    refuse_set=true;const auto resets=page::resets;request_quick(ps2::QuickKey::load);
    assert(ps2::loads==0 && page::resets==resets && g_settings.preview);
    refuse_set=false;request_quick(ps2::QuickKey::load);
    assert(ps2::loads==1 && page::resets==resets+1 && !g_settings.preview && !g_system_settings);
    assert(g_live_video.fps==120);
    assert(send(page::Command::begin));
    assert(send(page::Command::display));
    const auto before_display=at1_player_settings::read_player(g_settings.path);
    auto expected_display=before_display;
    const int live_calls=setter_calls;
    assert(send(page::Command::aspect));
    assert(page::snapshot.save_for_restart && !page::snapshot.unchanged);
    assert(!ps2::g_options.widescreen && page::snapshot.next_widescreen);
    assert(at1_player_settings::read_player(g_settings.path)==before_display);
    assert(send(page::Command::apply) && !page::snapshot.preview && setter_calls==live_calls);
    expected_display["widescreen"]="1";
    auto saved_display=at1_player_settings::read_player(g_settings.path);
    assert(saved_display==expected_display && saved_display.at("render_percent")=="100");
    assert(page::snapshot.aspect_pending && !g_live_video.widescreen);
    assert(page::snapshot.unchanged && !page::snapshot.save_for_restart);
    assert(send(page::Command::render_percent));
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
    assert(send(page::Command::apply) && page::snapshot.preview && setter_calls==live_calls+1);
    assert(g_live_video.render_percent==200 && at1_player_settings::read_player(g_settings.path)==saved_display);
    assert(send(page::Command::apply) && !page::snapshot.preview);
    saved_display=at1_player_settings::read_player(g_settings.path);
    assert(saved_display.at("render_percent")=="200" && !saved_display.count("scale"));
    assert(!ps2::g_options.widescreen && page::snapshot.aspect_pending);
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
    client_w=2560;client_h=1440;
    g_settings.path=std::filesystem::path(argv[1])/"qhd-player.ini";
    g_settings.current.width=client_w;g_settings.current.height=client_h;
    g_settings.current.render_percent=75;g_settings.current.widescreen=true;
    g_settings.boot=g_live_video=g_settings.current;
    const at1_player_settings::Settings qhd{{"profile","desktop-qhd"},{"widescreen","1"},
        {"render_percent","75"},{"language","japanese"},{"fps_limit","60"},{"cursor_scale","auto"}};
    at1_player_settings::atomic_ini(g_settings.path,qhd);
    assert(send(page::Command::begin) && send(page::Command::display) && send(page::Command::render_percent));
    assert(page::snapshot.render_percent==100 && page::snapshot.width==2560 && page::snapshot.height==1440);
    assert(at1::pc_settings::build(page::snapshot,5).rows[5]=="> Preview for 15 s");
    assert(send(page::Command::apply) && page::snapshot.preview && g_live_video.render_percent==100);
    assert(at1_player_settings::read_player(g_settings.path)==qhd);
    assert(g_settings.tick(now,false,set_player_video));service_system_settings();
    assert(!page::snapshot.preview && g_live_video.render_percent==75);
    assert(at1_player_settings::read_player(g_settings.path)==qhd);
    assert(send(page::Command::render_percent) && send(page::Command::apply) && page::snapshot.preview);
    assert(send(page::Command::apply) && !page::snapshot.preview);
    auto kept=qhd;kept["render_percent"]="100";
    assert(at1_player_settings::read_player(g_settings.path)==kept);
    assert(g_settings.boot.render_percent==75 && g_live_video.render_percent==100 && g_settings.current.render_percent==100);
    assert(std::string(page::snapshot.note.data())=="Settings saved.");
    assert(at1::pc_settings::build(page::snapshot,5).rows[5]=="> No changes to save");
    // Repeated Confirm and Back cannot repeat the write or undo the kept live choice.
    using FileTime=std::filesystem::file_time_type;
    std::filesystem::last_write_time(g_settings.path,FileTime::clock::now()-std::chrono::hours(24));
    const auto saved_time=std::filesystem::last_write_time(g_settings.path);
    const int qhd_calls=setter_calls;
    assert(send(page::Command::apply) && !page::snapshot.preview && send(page::Command::cancel));
    assert(std::filesystem::last_write_time(g_settings.path)==saved_time && setter_calls==qhd_calls);
    assert(send(page::Command::begin) && send(page::Command::display));
    assert(page::snapshot.render_percent==100 && page::snapshot.unchanged);
    assert(send(page::Command::render_percent,-1));
    assert(!page::snapshot.save_for_restart && !page::snapshot.unchanged);
    assert(send(page::Command::apply) && page::snapshot.preview && g_live_video.render_percent==75);
    auto concurrent=kept;concurrent["music_pack"]="music/other.txt";
    at1_player_settings::atomic_ini(g_settings.path,concurrent);
    assert(!send(page::Command::apply) && !page::snapshot.preview && !page::snapshot.recovery);
    assert(g_settings.note.starts_with("Not saved: player settings changed externally"));
    assert(at1_player_settings::read_player(g_settings.path)==concurrent);
    assert(g_settings.current.render_percent==100 && g_settings.draft.render_percent==100 && g_live_video.render_percent==100);
    assert(at1::pc_settings::build(page::snapshot,5).note=="Not saved; reopen PC settings");
    assert(send(page::Command::cancel));
    // Mixed FPS + render changes roll back at 15 s.
    assert(send(page::Command::begin) && send(page::Command::fps) && send(page::Command::display));
    assert(send(page::Command::render_percent,-1));
    assert(send(page::Command::apply) && page::snapshot.preview);
    assert(g_live_video.fps!=g_settings.current.fps && g_live_video.render_percent==75);
    assert(at1_player_settings::read_player(g_settings.path)==concurrent);
    assert(!g_settings.tick(now+14999,true,set_player_video));
    assert(g_settings.tick(now+15000,true,set_player_video));service_system_settings();
    assert(!page::snapshot.preview && page::snapshot.render_percent==100 && g_live_video.render_percent==100 && g_live_video.fps==g_settings.current.fps);
    assert(at1_player_settings::read_player(g_settings.path)==concurrent);
    assert(send(page::Command::render_percent,-1) && send(page::Command::apply) && send(page::Command::apply));
    assert(g_settings.current.render_percent==75 && page::snapshot.unchanged);
    concurrent["render_percent"]="75";
    assert(at1_player_settings::read_player(g_settings.path)==concurrent);
    const int calls_before_invalid=setter_calls;
    g_settings.draft.render_percent=76;
    assert(!send(page::Command::apply) && !page::snapshot.preview && !page::snapshot.recovery);
    assert(g_settings.note=="invalid render percentage" && g_settings.current.render_percent==75);
    assert(at1_player_settings::read_player(g_settings.path)==concurrent && setter_calls==calls_before_invalid);
    assert(send(page::Command::cancel));
    const int fps_before_close=g_live_video.fps;
    assert(send(page::Command::begin));g_settings.note="bad \xd0\xbf path";
    auto v=system_settings_view();assert(std::string(v.note.data())=="bad ?? path");
    assert(send(page::Command::cancel));g_menu.open=true;service_system_settings();
    assert(!page::snapshot.available && !send(page::Command::begin));g_menu.open=false;
    g_window=nullptr;service_system_settings();assert(!page::snapshot.available);g_window=&window_token;
    // A restored retired command or a damaged transport ID must not acquire a
    // new meaning through table indexing, on any ordinary settings page.
    assert(send(page::Command::begin));
    for(const auto destination:{page::Command::basic,page::Command::display,page::Command::advanced,
                               page::Command::audio,page::Command::audio_levels}) {
        assert(send(destination));
        const auto draft=g_settings.draft,current=g_settings.current,live=g_live_video;
        const auto saved=at1_player_settings::read_player(g_settings.path);
        const auto note=g_settings.note;
        const int calls=setter_calls;
        const auto page_bits=std::array{g_system_advanced,g_system_audio,g_system_audio_levels};
        for(const std::uint32_t id:{34u,37u,0xffffffffu}) {
            const auto command=static_cast<page::Command>(id);
            assert(!page::navigation_command(command) && !page::adjustment_command(command));
            assert(!edit_player_setting(command,1) && !send(command));
            assert(g_settings.draft==draft && g_settings.current==current && g_live_video==live);
            assert(at1_player_settings::read_player(g_settings.path)==saved && setter_calls==calls);
            assert(g_settings.note==note && !g_settings.preview && !g_settings.recovery);
            assert((std::array{g_system_advanced,g_system_audio,g_system_audio_levels}==page_bits));
        }
    }
    assert(send(page::Command::cancel));
    // A windowed preset is not a borderless fullscreen output size. While
    // pending, say Auto; once preview/Keep uses fullscreen, show actual pixels.
    assert(send(page::Command::begin));
    const auto windowed=g_settings.current;
    const auto before_full=at1_player_settings::read_player(g_settings.path);
    const auto full_calls=setter_calls;
    const auto resolution=[] { return at1::pc_settings::build(page::snapshot,0).rows[0]; };
    assert(resolution()=="> Resolution: 2560 x 1440");
    assert(send(page::Command::fullscreen));
    assert(!send(page::Command::resolution) && !send(page::Command::resolution,-1));
    assert(resolution()=="> Desktop: Auto");
    assert(g_settings.draft.width==windowed.width && g_settings.draft.height==windowed.height);
    assert(setter_calls==full_calls && at1_player_settings::read_player(g_settings.path)==before_full);
    assert(at1::pc_settings::build(page::snapshot,0).note=="Turn off fullscreen to resize");
    assert(send(page::Command::apply) && page::snapshot.preview);
    assert(resolution()=="> Desktop: 3440 x 1440");
    assert(at1_player_settings::read_player(g_settings.path)==before_full);
    assert(send(page::Command::apply) && !page::snapshot.preview);
    assert(resolution()=="> Desktop: 3440 x 1440");
    drawable_w=3840;drawable_h=2160;
    service_system_settings();assert(resolution()=="> Desktop: 3840 x 2160");
    drawable_w=0;drawable_h=0;
    service_system_settings();assert(resolution()=="> Desktop: Auto");
    auto kept_full=before_full;kept_full["fullscreen"]="1";
    assert(at1_player_settings::read_player(g_settings.path)==kept_full);
    assert(!send(page::Command::resolution) && send(page::Command::apply));
    assert(setter_calls==full_calls+1 && !page::snapshot.preview);
    assert(send(page::Command::fullscreen));
    assert(resolution()=="> Resolution: 2560 x 1440" && send(page::Command::resolution,-1));
    assert(g_settings.draft.width!=windowed.width || g_settings.draft.height!=windowed.height);
    assert(send(page::Command::apply) && page::snapshot.preview && !g_live_video.fullscreen);
    assert(send(page::Command::cancel) && g_live_video.fullscreen);
    assert(at1_player_settings::read_player(g_settings.path)==kept_full);
    g_settings.path.clear();assert(send(page::Command::begin));assert(send(page::Command::fps));
    assert(!send(page::Command::apply) && !g_settings.preview && g_live_video.fps==fps_before_close);
    assert(send(page::Command::display));assert(!send(page::Command::render_percent));assert(send(page::Command::cancel));
    g_settings.path=std::filesystem::path(argv[1])/"invalid.ini";
    {std::ofstream f(g_settings.path);f<<"[invalid]";}
    assert(!send(page::Command::begin) && !g_system_settings);
    assert(send(page::Command::cancel)); // failed entry must not trap the guest page
    g_settings.path=std::filesystem::path(argv[1])/"finish.ini";
    at1_player_settings::atomic_ini(g_settings.path,at1_player_settings::video_patch(g_settings.current));
    assert(!send(page::Command::finish)); // a closed panel has no draft to commit
    assert(send(page::Command::begin));
    const auto no_change_calls=setter_calls;
    const auto original=at1_player_settings::read_player(g_settings.path);
    assert(send(page::Command::finish) && !g_system_settings);
    assert(setter_calls==no_change_calls && at1_player_settings::read_player(g_settings.path)==original);
    // Escape validates, applies and commits a changed display value in one
    // transaction before returning to the System screen.
    assert(send(page::Command::begin) && send(page::Command::fps));
    const auto target=g_settings.draft.fps;
    assert(target!=g_live_video.fps && send(page::Command::finish));
    assert(!g_system_settings && !g_settings.preview && g_live_video.fps==target);
    assert(at1_player_settings::read_player(g_settings.path).at("fps_limit")==std::to_string(target));
    // A changed file refuses Finish and restores the active output.
    assert(send(page::Command::begin) && send(page::Command::fps));
    auto external=at1_player_settings::read_player(g_settings.path);
    external["fps_limit"]="333";
    at1_player_settings::atomic_ini(g_settings.path,external);
    assert(!send(page::Command::finish) && g_system_settings && !g_settings.preview);
    assert(g_live_video.fps==target && at1_player_settings::read_player(g_settings.path)==external);
    assert(send(page::Command::cancel));
    std::cout<<"PASS actual host bridge, preview/keep/cancel/focus/load and persistence\n";
}
