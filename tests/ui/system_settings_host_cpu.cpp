// Run the normal SDL host and its settings, keymap and menu code. The game
// exchanges requests and views across the same boundary as the running PLAYER.
#include "window.cpp"
#include <cassert>
#include <iostream>
#include <set>

static Uint32 now=100;
static int drawable_w=3440,drawable_h=1440;
static bool refuse_set=false;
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
void flush_memory_card(bool){std::abort();}
void halt(const std::string&){std::abort();}
const char *configure_window_video(std::uint32_t,std::uint32_t,int,int,int) {
    return refuse_set?"fixture renderer refused drawable":nullptr;
}
}
namespace ps2 {
Options g_options;
unsigned loads=0;
void quick_request(QuickKey key){if(key==QuickKey::load)++loads;}
}
namespace page=ps2::at1_system_menu;
namespace ps2::at1_system_menu {
HostRequest request; HostView snapshot; bool queued=false,accepted=false;
unsigned completions=0;
void host_publish(const HostView &v){snapshot=v;}
bool host_take(HostRequest &v){if(!queued)return false;v=request;queued=false;return true;}
bool host_complete(const HostRequest &r,const HostView &v,bool ok){assert(r.id==request.id);++completions;snapshot=v;accepted=ok;return true;}
void host_reset(){queued=false;snapshot={};}
}


bool send(page::Command c,int step=1){
    ++page::request.id;page::request.command=c;page::request.step=step;page::queued=true;
    const auto before=page::completions;service_system_settings();assert(page::completions==before+1);
    return page::accepted;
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
    service_system_settings();assert(page::snapshot.available && !g_system_settings);
    assert(page::snapshot.japanese==expect_japanese);
    assert(!send(page::Command::fps)); // cannot edit outside transaction
    assert(send(page::Command::begin) && g_system_settings);
    assert(page::snapshot.japanese==expect_japanese);
    assert(send(page::Command::controls));
    assert(std::string(page::snapshot.key_rows[0].data())=="Area map: M");
    assert(std::string(page::snapshot.key_rows[1].data()).starts_with("Jump/Back: Left Ctrl"));
    assert(send(page::Command::key_page,-1) && page::snapshot.controls_page==5);
    assert(send(page::Command::key_page,1) && page::snapshot.controls_page==0);
    assert(send(page::Command::controls_back));
    assert(send(page::Command::audio));
    assert(std::string(page::snapshot.audio_output_name.data())=="System default");
    assert(send(page::Command::audio_output) && g_settings.draft.audio_device=="USB headphones");
    assert(send(page::Command::audio_output) && g_settings.draft.audio_device=="Наушники 音楽");
    assert(std::string(page::snapshot.audio_output_name.data())=="#2/2: Naushniki ??");
    // Navigate between sibling pages just as Esc, controller Back or
    // the footer would. Only Back at the root may discard the draft.
    const auto back=[] { return send(at1::pc_settings::back_action(page::snapshot).command); };
    assert(back() && g_system_settings && !page::snapshot.audio && !page::snapshot.advanced);
    assert(g_settings.draft.audio_device=="Наушники 音楽" && g_settings.current.audio_device.empty());
    assert(send(page::Command::display) && page::snapshot.advanced && page::snapshot.audio);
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
    assert(send(page::Command::audio));
    assert(send(page::Command::apply));assert(g_live_video.fps==144);
    assert(back());assert(!g_system_settings && g_live_video.fps==120);
    assert(send(page::Command::begin));assert(send(page::Command::fps));assert(send(page::Command::apply));
    assert(g_settings.tick(now,false,set_player_video));service_system_settings();
    assert(!page::snapshot.preview && page::snapshot.fps==120 && g_live_video.fps==120);
    assert(send(page::Command::fps));assert(send(page::Command::apply));
    refuse_set=true;request_quick(ps2::QuickKey::load);
    assert(ps2::loads==0 && g_settings.preview);
    refuse_set=false;request_quick(ps2::QuickKey::load);
    assert(ps2::loads==1 && !g_settings.preview && !g_system_settings);
    assert(g_live_video.fps==120);
    assert(send(page::Command::begin));
    assert(send(page::Command::advanced));
    const auto before_display=at1_player_settings::read_player(g_settings.path);
    auto expected_display=before_display;
    assert(send(page::Command::aspect));
    assert(page::snapshot.save_for_restart && !page::snapshot.unchanged);
    assert(!ps2::g_options.widescreen && page::snapshot.next_widescreen);
    assert(at1_player_settings::read_player(g_settings.path)==before_display);
    assert(send(page::Command::apply) && !page::snapshot.preview);
    expected_display["widescreen"]="1";
    auto saved_display=at1_player_settings::read_player(g_settings.path);
    assert(saved_display==expected_display && saved_display.at("render_percent")=="100");
    assert(page::snapshot.aspect_pending && !g_live_video.widescreen);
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
    g_settings.draft.render_percent=76;
    assert(!send(page::Command::apply) && !page::snapshot.preview && !page::snapshot.recovery);
    assert(g_settings.note=="invalid render percentage" && g_settings.current.render_percent==75);
    assert(at1_player_settings::read_player(g_settings.path)==concurrent);
    assert(send(page::Command::cancel));
    const int fps_before_close=g_live_video.fps;
    assert(send(page::Command::begin));g_settings.note="bad \xd0\xbf path";
    auto v=system_settings_view();assert(std::string(v.note.data())=="bad ?? path");
    assert(send(page::Command::cancel));g_menu.open();service_system_settings();
    assert(!page::snapshot.available && !send(page::Command::begin));g_menu.close();
    auto *window=std::exchange(g_window,nullptr);service_system_settings();assert(!page::snapshot.available);g_window=window;
    // A restored retired command or a damaged transport ID must not acquire a
    // new meaning through table indexing, on any ordinary settings page.
    assert(send(page::Command::begin));
    for(const auto destination:{page::Command::basic,page::Command::display,page::Command::advanced,
                               page::Command::audio,page::Command::audio_levels}) {
        assert(send(destination));
        const auto draft=g_settings.draft,current=g_settings.current,live=g_live_video;
        const auto saved=at1_player_settings::read_player(g_settings.path);
        const auto note=g_settings.note;
        const auto page_bits=std::array{g_system_advanced,g_system_audio,g_system_audio_levels};
        for(const std::uint32_t id:{34u,37u,0xffffffffu}) {
            const auto command=static_cast<page::Command>(id);
            assert(!page::navigation_command(command) && !page::adjustment_command(command));
            assert(!edit_player_setting(command,1) && !send(command));
            assert(g_settings.draft==draft && g_settings.current==current && g_live_video==live);
            assert(at1_player_settings::read_player(g_settings.path)==saved);
            assert(g_settings.note==note && !g_settings.preview && !g_settings.recovery);
            assert((std::array{g_system_advanced,g_system_audio,g_system_audio_levels}==page_bits));
        }
    }
    assert(send(page::Command::cancel));
    // A windowed preset is not a borderless fullscreen output size. While
    // pending, say Auto; once preview/Keep uses fullscreen, show actual pixels.
    assert(send(page::Command::begin) && send(page::Command::display));
    const auto windowed=g_settings.current;
    const auto before_full=at1_player_settings::read_player(g_settings.path);
    const auto resolution=[] { return at1::pc_settings::build(page::snapshot,0).rows[0]; };
    assert(resolution()=="> Resolution: 2560 x 1440");
    assert(send(page::Command::fullscreen));
    assert(!send(page::Command::resolution) && !send(page::Command::resolution,-1));
    assert(resolution()=="> Desktop: Auto");
    assert(g_settings.draft.width==windowed.width && g_settings.draft.height==windowed.height);
    assert(at1_player_settings::read_player(g_settings.path)==before_full);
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
    drawable_w=3440;drawable_h=1440;
    auto kept_full=before_full;kept_full["fullscreen"]="1";
    assert(at1_player_settings::read_player(g_settings.path)==kept_full);
    assert(!send(page::Command::resolution) && send(page::Command::apply));
    assert(!page::snapshot.preview);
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
    const auto original=at1_player_settings::read_player(g_settings.path);
    assert(send(page::Command::finish) && !g_system_settings);
    assert(at1_player_settings::read_player(g_settings.path)==original);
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

void start_edges(const keymap::Config &keys,SDL_Scancode start) {
    desktop_input::State state;
    state.bind(g_window);state.set_focus(true);
    const auto id=SDL_GetWindowID(g_window);
    const auto event=[&](Uint32 type,SDL_Scancode key,bool repeat=false,Uint32 target=0) {
        SDL_Event e{};e.type=type;e.key.windowID=target?target:id;
        e.key.keysym.scancode=key;e.key.repeat=repeat;
        state.handle(e,true,false,10);
    };
    const auto pressed=[&](unsigned frame){return (desktop_input::buttons(keys,state.sample(frame)) & 8u)!=0;};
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
    for(auto key:{SDL_SCANCODE_F1,SDL_SCANCODE_F2,SDL_SCANCODE_F5,SDL_SCANCODE_F8,SDL_SCANCODE_F9,SDL_SCANCODE_F11}) {
        auto hand_edited=keys;hand_edited.inputs[keymap::Start]={key};
        event(SDL_KEYDOWN,key);event(SDL_KEYUP,key);
        assert(!(desktop_input::buttons(hand_edited,state.sample(frame++)) & 8u));
    }
    assert(at1_host_input::pad_mask(SDL_CONTROLLER_BUTTON_START)==8);
    assert(!(at1_host_input::pad_mask(SDL_CONTROLLER_BUTTON_A)&8));
}

void keymap_scenario(const std::filesystem::path &directory) {
    using namespace at1_host_input;
    const auto path=directory/"keys.ini";
    const auto bytes=[&](){return keymap_file::read(path).bytes;};
    const auto write=[&](const std::string &data){std::ofstream(path,std::ios::binary)<<data;};
    const auto action=[](Action value,Source source,bool repeat=false) {
        g_input_dispatcher.menu(value,Edge::press,0,repeat,source);
        g_input_dispatcher.menu(value,Edge::release,0,false,source);
        g_input_dispatcher.drain(native_menu_action);
    };
    g_keys_path=path.string();
    menu_command(quickmenu::Command::key_save,1);
    assert(!std::filesystem::exists(path) && g_key_note.starts_with("Not saved"));
    load_keys();const auto initial=bytes();
    start_edges(g_keys,SDL_SCANCODE_P);
    write("; keep my comments\n"+initial);
    load_keys();
    action(Action::menu,Source::controller);assert(g_menu.is_open());
    // Find Change keys by the command the real menu offers at each selection.
    for(unsigned i=0;;++i) {
        assert(i<100);auto current=g_menu;
        if(current.choose()==quickmenu::Command::change_keys) break;
        action(Action::down,Source::pointer);
    }
    action(Action::confirm,Source::desktop,true);assert(!g_menu.on_keys_page());
    action(Action::confirm,Source::desktop);assert(g_menu.on_keys_page());
    g_menu.move(keymap::Start);
    const auto bind=[&](SDL_Scancode key) {
        action(Action::confirm,Source::controller);assert(g_menu.capturing());
        SDL_Event event{};event.type=SDL_KEYDOWN;event.key.windowID=SDL_GetWindowID(g_window);
        event.key.keysym.scancode=key;assert(capture_event(event));
    };
    bind(SDL_SCANCODE_H);assert(!g_menu.capturing());
    assert(bytes().find("; keep my comments")!=std::string::npos);
    load_keys();start_edges(g_keys,SDL_SCANCODE_H);

    const auto external=bytes()+"; external edit\n";
    write(external);bind(SDL_SCANCODE_K);
    assert(g_key_note.find("session only")!=std::string::npos && bytes()==external);
    start_edges(g_keys,SDL_SCANCODE_K);
    menu_command(quickmenu::Command::key_save,1);
    assert(g_key_note.starts_with("Not saved") && bytes()==external);
    const auto old_time=std::filesystem::last_write_time(path);
    reload_keys_if_changed();start_edges(g_keys,SDL_SCANCODE_H);
    std::filesystem::remove(path);std::filesystem::create_directory(path);
    load_keys();start_edges(g_keys,SDL_SCANCODE_H);
    assert(std::filesystem::is_directory(path));
    std::filesystem::remove(path);write(external);std::filesystem::last_write_time(path,old_time);
    menu_command(quickmenu::Command::key_save,1);assert(g_key_note=="Displayed bindings saved.");
    assert(bytes().find("; external edit")!=std::string::npos);
    action(Action::cancel,Source::desktop);assert(g_menu.is_open() && !g_menu.on_keys_page());
    action(Action::cancel,Source::controller);assert(!g_menu.is_open());
    std::filesystem::remove(path);load_keys();assert(bytes()==initial);
    start_edges(g_keys,SDL_SCANCODE_P);
}

namespace {
std::optional<at1::pc_settings_text::Catalog> installed;
at1::native_ui::Raster bitmap=nullptr;
}
void ps2::at1_system_menu::host_set_pc_settings_text(at1::pc_settings_text::Catalog catalog,at1::native_ui::Raster raster) {
    installed=std::move(catalog);bitmap=raster;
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
    assert(installed && bitmap && !std::filesystem::exists(settings));
    std::u32string line;assert(at1::pc_settings::russian_line(0,"PC SETTINGS",line,&*installed) && line==U"Native options");
    at1::native_ui::Glyph glyph;
    assert(bitmap(U'A', glyph) && glyph.advance == 12);
    assert(std::any_of(glyph.alpha4.begin(), glyph.alpha4.end(), [](auto a) { return a != 0; }));
    assert(!bitmap(U'Ж', glyph));

    installed.reset();
    {
        std::ofstream out(file, std::ios::binary);
        out << "AT1-PC-SETTINGS-LANG 1\nsettings.title = Native options\n"
            << std::string(at1::pc_settings_text::max_catalog_bytes, 'x');
    }
    load_pc_settings_text(settings);
    assert(!installed);
    const auto destination = settings.parent_path() / "other.lang";
    std::filesystem::rename(file, destination);
    std::filesystem::create_symlink(destination, file);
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
    assert(send(C::begin) && !send(C::frame_latency));
    assert(send(C::advanced) && send(C::present_mode) && send(C::frame_latency));
    assert(send(C::apply) && page::snapshot.preview);
    assert(g_live_video.frame_latency==1 && at1_player_settings::read_player(g_settings.path)==before);
    refuse_set=true;
    assert(!send(C::cancel) && page::snapshot.recovery);
    assert(!send(C::apply) && at1_player_settings::read_player(g_settings.path)==before);
    refuse_set=false;
    assert(!send(C::apply) && !page::snapshot.preview && !page::snapshot.recovery);
    assert(g_live_video.frame_latency==0 && at1_player_settings::read_player(g_settings.path)==before);
    assert(send(C::cancel) && send(C::begin) && send(C::advanced));
    assert(send(C::present_mode) && send(C::frame_latency) && send(C::apply) && send(C::apply));
    auto kept=at1_player_settings::read_player(g_settings.path);
    assert(kept.at("present_mode")=="fifo" && kept.at("frame_latency")=="1");

    ps2sound::SoundPipe pipe;g_pipe=&pipe;
    assert(send(C::cancel) && send(C::begin) && send(C::audio));
    assert(send(C::audio_mode) && send(C::background_audio) && send(C::audio_buffer));
    g_desktop.set_focus(false);
    assert(send(C::apply) && page::snapshot.preview);
    assert(!pipe.adaptive_requested() && pipe.muted_requested());
    assert(at1_player_settings::read_player(g_settings.path)==kept);
    assert(send(C::cancel) && pipe.adaptive_requested() && !pipe.muted_requested());
    assert(at1_player_settings::read_player(g_settings.path)==kept);
    assert(send(C::begin) && send(C::audio) && send(C::audio_mode) && send(C::background_audio));
    assert(send(C::audio_buffer) && send(C::apply) && send(C::apply));
    const auto audio=at1_player_settings::read_player(g_settings.path);
    assert(audio.at("audio_mode")=="direct" && audio.at("background_audio")=="mute" && audio.at("audio_buffer")=="1024");
    assert(send(C::cancel) && send(C::begin) && send(C::audio));
    assert(send(C::audio_output,-1) && send(C::apply) && !page::snapshot.preview);
    assert(at1_player_settings::read_player(g_settings.path).at("audio_device")=="Наушники 音楽");
    auto edited=at1_player_settings::read_player(g_settings.path);
    edited["master_volume"]="65";at1_player_settings::atomic_ini(g_settings.path,edited);
    pipe.request_volume(25);
    assert(send(C::cancel) && send(C::begin) && send(C::audio) && send(C::audio_mode));
    assert(send(C::apply) && send(C::apply) && pipe.volume_requested()==25);
    assert(at1_player_settings::read_player(g_settings.path).at("master_volume")=="65");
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
    assert(rates().contains(170) && g_live_video.fps==60);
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
}

int main(int argc,char **argv) {
    assert(argc==3);
    assert(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_AUDIO)==0);
    g_window=SDL_CreateWindow("Host integration",0,0,1280,720,0);
    assert(g_window);
    g_desktop.bind(g_window);
    g_desktop.set_focus(true);
    if(std::string_view(argv[2])=="keymap")keymap_scenario(argv[1]);
    else if(std::string_view(argv[2])=="catalog")text_scenario(argv[1]);
    else if(std::string_view(argv[2])=="recovery")recovery_scenario(argv[1]);
    else if(std::string_view(argv[2])=="monitor")monitor_scenario(argv[1]);
    else settings_scenario(argc,argv);
    SDL_DestroyWindow(g_window);g_window=nullptr;
    SDL_Quit();
}
