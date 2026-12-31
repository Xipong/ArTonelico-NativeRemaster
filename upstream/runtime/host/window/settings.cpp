// The embedded Windows file picker requires the Vista-era shell interfaces.
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER) && (!defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0600)
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#include "session.hpp"
#include "audio_menu.hpp"
#include "controls_internal.hpp"
#include "at1_pc_settings_model.hpp"
#include "ps2/system.hpp"
#include "ps2/os.hpp"
#include "ps2/video.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>
#include "window/audio_state.hpp"
#include "window/display_mode.hpp"
#include <fstream>
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER)
#include <windows.h>
#include <shobjidl.h>
#include <SDL_syswm.h>
#include <bit>
#include "../content_pack_selection.hpp"
#endif

namespace host_window {

bool g_controls_wait_release=false;
unsigned g_controls_page=0;
int g_controls_capture=-1;
at1::settings::StatusMessage g_controls_note;
using StatusCode=at1::settings::StatusCode;
host_settings::Session g_settings;
host_settings::Video g_live_video;
bool set_player_video(const host_settings::Video &target,std::string &error) {
    if(!g_window){error="no game window";return false;}
    try{at1_player_settings::validate_video(target);}catch(const std::exception &e){error=e.what();return false;}
    const auto before=g_live_video;
    static bool window_state_uncertain=false;
    const bool client_change=target.width!=before.width||target.height!=before.height;
    if(!g_gpu_present && (target.render_percent!=before.render_percent||
                         target.present_mode!=before.present_mode||target.frame_latency!=before.frame_latency)) {
        error="Native renderer unavailable";
        return false;
    }
    const auto set_window=[&](const host_settings::Video &v,std::string &why) {
        return set_window_mode(g_window, {v.width, v.height, v.fullscreen},
                               client_change || window_state_uncertain, why);
    };
    const auto set_drawable=[&]() -> const char * {
        if(!g_gpu_present)return nullptr;
        int width=0,height=0;
        SDL_GetWindowSizeInPixels(g_window,&width,&height);
        if(width<=0||height<=0)return "No drawable; restore window";
        const char *result{};
        g_graphics.invoke([&] {
            result=ps2::configure_window_video(static_cast<std::uint32_t>(width),static_cast<std::uint32_t>(height),
                target.render_percent,std::max(0,target.present_mode),std::max(0,target.frame_latency));
        });
        return result;
    };
    const auto restore_window=[&] {
        std::string restore_error;
        window_state_uncertain=!set_window(before,restore_error);
        if(window_state_uncertain)
            std::fprintf(stderr,"[settings] WARNING: window rollback failed: %s\n",restore_error.c_str());
    };
    if(!set_window(target,error)) {
        restore_window();
        return false;
    }
    if(const char *why=set_drawable()) {
        // GPU refusal is non-mutating, but SDL may already have resized. The
        // Session also verifies the previous target and latches failed recovery.
        error=why;
        restore_window();
        return false;
    }
    window_state_uncertain=false;
    host_presentation::boundary.configure(target.fps);
    g_cursor.set_scale(target.cursor);g_cursor.update(g_window);
    // Only request callback-owned changes after fallible window/GPU operations.
    // Preview cancellation/timeout uses this same setter and restores audio too.
    if(g_pipe&&target.audio_mode>=0)g_pipe->request_adaptive(target.audio_mode==0);
    if(g_pipe&&target.audio_background>=0)g_pipe->request_muted(target.audio_background==1&&!g_desktop.focused());
    // Store only the values consumed by this live transaction.
    g_live_video.width=target.width;g_live_video.height=target.height;g_live_video.fullscreen=target.fullscreen;
    g_live_video.fps=target.fps;g_live_video.cursor=target.cursor;
    g_live_video.render_percent=target.render_percent;g_live_video.present_mode=target.present_mode;
    g_live_video.frame_latency=target.frame_latency;
    if(target.audio_mode>=0)g_live_video.audio_mode=target.audio_mode;
    if(target.audio_background>=0)g_live_video.audio_background=target.audio_background;
    std::fprintf(stderr,"[settings] host window %dx%d fullscreen=%d present_cap=%d cursor=%d render_percent=%d present_mode=%d frame_latency=%d; EE/audio speed unchanged\n",
        target.width,target.height,int(target.fullscreen),target.fps,target.cursor,target.render_percent,target.present_mode,target.frame_latency);
    return true;
}
// The native System page owns settings requests. SDL/INI work stays on the
// host thread.
bool edit_player_setting(ps2::at1_system_menu::Command command, int step) {
    using ps2::at1_system_menu::Command;
    if(ps2::at1_system_menu::command_route(command)!=ps2::at1_system_menu::CommandRoute::player)return false;
    try {
        if (command == Command::cancel) return g_settings.cancel(set_player_video);
        if (command==Command::apply || command==Command::finish) {
            if (!g_settings.preview && !g_settings.recovery && g_settings.draft==g_settings.current) return true;
            return g_settings.apply(SDL_GetTicks(),set_player_video,command==Command::finish);
        }
        if (command == Command::begin) {
            if (g_settings.preview && !g_settings.cancel(set_player_video)) return false;
            // As for F11, a transient zero client size is not a usable
            // restore target. Keep the last valid pair for Cancel/timeout.
            const bool fullscreen=(SDL_GetWindowFlags(g_window)&SDL_WINDOW_FULLSCREEN)!=0;
            int width=0,height=0;
            if(!fullscreen)SDL_GetWindowSize(g_window,&width,&height);
            g_settings.current=host_settings::windowed_restore(g_settings.current,fullscreen,width,height);
            g_settings.current.fullscreen=fullscreen;
            g_live_video.width=g_settings.current.width;g_live_video.height=g_settings.current.height;
            g_live_video.fullscreen=g_settings.current.fullscreen;
            g_settings.edit();
            return true;
        }
        if (g_settings.preview) {
            if(!g_settings.recovery)g_settings.note = StatusCode::preview;
            return false;
        }
        if (!ps2::at1_system_menu::setting_enabled(command, g_settings.draft.fullscreen)) return false;
        if (command == Command::resolution) {
            auto modes = display_modes(g_window);
            // Keep the draft and the original size across monitor changes.
            modes.sizes.emplace_back(g_settings.draft.width,g_settings.draft.height);
            const auto sizes=host_presentation::sizes_for_display({modes.desktop.w,modes.desktop.h},
                {g_settings.current.width,g_settings.current.height}, modes.sizes);
            const auto it = std::find(sizes.begin(), sizes.end(), std::pair{g_settings.draft.width,g_settings.draft.height});
            const int n = int(sizes.size()), index = it == sizes.end() ? (step < 0 ? 0 : n-1) : int(it-sizes.begin());
            const auto next = sizes[(index + (step < 0 ? -1 : 1) + n) % n];
            g_settings.draft.width = next.first; g_settings.draft.height = next.second;
        } else if (command == Command::fullscreen) g_settings.draft.fullscreen = !g_settings.draft.fullscreen;
        else if (command == Command::fps) {
            SDL_DisplayMode mode{};
            const int display=g_window?SDL_GetWindowDisplayIndex(g_window):-1;
            const int hz=display>=0&&SDL_GetCurrentDisplayMode(display,&mode)==0?mode.refresh_rate:0;
            auto choices=display_modes(g_window).rates;
            choices.push_back(g_settings.current.fps); // retain a custom cap after the first step
            const auto rates=host_presentation::rates_for_display(std::move(choices),hz,g_settings.draft.fps);
            g_settings.draft.fps=host_settings::cycle(g_settings.draft.fps,step,rates);
        }
        else if (command == Command::cursor) g_settings.draft.cursor = host_settings::cycle(g_settings.draft.cursor, step, {0,100,150,200});
        else if (command == Command::render_percent || command == Command::aspect) {
            if (g_settings.path.empty()) { g_settings.note = {StatusCode::diagnostic,"Native video settings unavailable."}; return false; }
            if(command==Command::aspect)g_settings.draft.widescreen=!g_settings.draft.widescreen;
            else host_settings::step_render(g_settings.draft,step);
        } else return false;
        g_settings.note.clear();
        return true;
    } catch (const std::exception &e) { g_settings.note = {StatusCode::diagnostic,e.what()}; return false; }
}

void load_pc_settings_text(const std::filesystem::path &settings_path) {
    try {
        const auto path = settings_path.parent_path() / "pc-settings.lang";
        at1_player_settings::no_reparse(path);
        if (!std::filesystem::is_regular_file(path)) return;
        std::ifstream file(path, std::ios::binary);
        std::string data(::at1::pc_settings_text::max_catalog_bytes + 1, '\0');
        file.read(data.data(), std::streamsize(data.size()));
        if (file.bad() || (!file && !file.eof())) return;
        data.resize(std::size_t(file.gcount()));
        auto catalog = ::at1::pc_settings_text::Catalog::parse(data, ::at1::pc_settings::text_fields);
        if (!catalog || catalog->empty()) return;
        ps2::at1_system_menu::host_set_pc_settings_text(std::move(*catalog));
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[settings] PC text override unavailable: %s\n", error.what());
    }
}

Section g_settings_section = Section::main;
bool g_system_settings = false;
// Begin with the field actions players need to discover. Both drawing and
// capture use this same order while keys.ini keeps its controller action IDs.
constexpr std::array<keymap::Action, keymap::kChangeableCount> system_control_actions{
    keymap::R2, keymap::Cross, keymap::Circle, keymap::Triangle,
    keymap::LeftUp, keymap::LeftDown, keymap::LeftLeft, keymap::LeftRight,
    keymap::DpadUp, keymap::DpadDown, keymap::DpadLeft, keymap::DpadRight,
    keymap::RightUp, keymap::RightDown, keymap::RightLeft, keymap::RightRight,
    keymap::Square, keymap::L1, keymap::R1, keymap::L2,
    keymap::L3, keymap::R3, keymap::Start, keymap::Select,
};
constexpr unsigned system_control_rows = 4;
constexpr unsigned system_control_pages = system_control_actions.size() / system_control_rows;
static_assert(system_control_pages * system_control_rows == system_control_actions.size());

namespace {
unsigned controls_part=0, binding_status_row=0;

// Prefer SDL names for the usual lists. Swaps may move several inputs onto
// an already populated action. Use the same short legends as in-game prompts
// before splitting a long list, and never slice a physical key in half.
unsigned control_parts(unsigned page, unsigned part, ps2::at1_system_menu::HostView *view=nullptr) {
    namespace pc=at1::pc_settings;
    constexpr unsigned footer_budget=44; // two lines including separators and wide Latin capitals
    static_assert(footer_budget<pc::View::KeyRow{}.keys.size());
    unsigned count=1;
    for(unsigned i=0;i<system_control_rows;++i) {
        const auto action=system_control_actions[page*system_control_rows+i];
        const auto &inputs=g_keys.inputs[action];
        auto text=keymap::keys_text(g_keys,action);
        const auto name_length=std::max(pc::key_action_name(action,pc::Locale::russian).size(),
                                        pc::key_action_name(action,pc::Locale::japanese).size());
        if(text.size()>footer_budget || !pc::key_prefix(text,pc::source_line_glyphs-name_length-4) ||
           std::any_of(text.begin(),text.end(),[](unsigned char ch){return ch<32 || ch>=127;})) {
            keymap::Config single;
            single.inputs[action].resize(1);
            unsigned index=0;
            std::string segment;
            text.clear();
            for(int input:inputs) {
                single.inputs[action][0]=input;
                const auto label=at1_host_input::key_label(single,action).text;
                if(segment.size()+2+label.size()>footer_budget) {
                    if(index==part)text=segment;
                    ++index;
                    segment.clear();
                }
                if(!segment.empty())segment+=", ";
                segment+=label;
            }
            if(part>=index)text=segment;
            count=std::max(count,index+1);
        }
        if(view) {
            auto &row=view->key_rows[i];
            row.action=unsigned(action);
            std::copy(text.begin(),text.end(),row.keys.begin());
        }
    }
    return count;
}
void step_controls_page(int step) {
    if(step<0) {
        if(controls_part) {--controls_part;return;}
        g_controls_page=(g_controls_page+system_control_pages-1)%system_control_pages;
        controls_part=control_parts(g_controls_page,0)-1;
    } else if(controls_part+1<control_parts(g_controls_page,0)) {
        ++controls_part;
    } else {
        g_controls_page=(g_controls_page+1)%system_control_pages;
        controls_part=0;
    }
}
}

bool russian_text_active() {
    // The launcher selects the PC locale independently of game text. Only
    // direct runtime launches without a language handoff infer it from text.
    static const bool selected = [] {
        const auto language = at1_player_settings::language(ps2::os::env("PS2_PLAYER_LANGUAGE"));
        if (language == at1_player_settings::Language::unspecified)
            return !ps2::os::env("PS2_AT1_TEXT_PACKAGE").empty();
        return language == at1_player_settings::Language::russian_opening;
    }();
    return selected;
}

bool content_packs_available() {
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER)
    static const bool manifest_owns_packs = ps2::os::env("PS2_PLAYER_MANIFEST_OWNS_PACKS") == "1";
    return !manifest_owns_packs && !g_settings.path.empty();
#else
    return false;
#endif
}
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER)
template<class T> struct PickCom {
    T* ptr=nullptr;
    ~PickCom() { if(ptr)ptr->Release(); }
};
std::optional<std::filesystem::path> choose_pack(bool texture) {
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if(!SDL_GetWindowWMInfo(g_window,&info)||info.subsystem!=SDL_SYSWM_WINDOWS)
        throw std::runtime_error("no native owner window");
    // Windows supplies the picker. No second frontend/process, extra packaged
    // DLL, COM registration or dependence on the global linker flags.
    struct Library {
        HMODULE handle=LoadLibraryExW(L"ole32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        ~Library(){if(handle)FreeLibrary(handle);}
    } dll;
    if(!dll.handle)throw std::runtime_error("cannot load Windows COM");
    const auto address=[&](const char* name){return GetProcAddress(dll.handle,name);};
    const auto co_initialize=std::bit_cast<decltype(&CoInitializeEx)>(address("CoInitializeEx"));
    const auto co_uninitialize=std::bit_cast<decltype(&CoUninitialize)>(address("CoUninitialize"));
    const auto co_create=std::bit_cast<decltype(&CoCreateInstance)>(address("CoCreateInstance"));
    const auto co_free=std::bit_cast<decltype(&CoTaskMemFree)>(address("CoTaskMemFree"));
    if(!co_initialize||!co_uninitialize||!co_create||!co_free)throw std::runtime_error("missing Windows COM entry point");
    struct Apartment { decltype(&CoUninitialize) close; ~Apartment(){close();} };
    if(FAILED(co_initialize(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE)))throw std::runtime_error("cannot initialize COM apartment");
    Apartment apartment{co_uninitialize};
    // IFileOpenDialog CLSID and IID from the Windows SDK. Inline identities
    // avoid the separately linked UUID library on MinGW and on MSVC.
    constexpr GUID file_open{0xDC1C5A9C,0xE88A,0x4DDE,{0xA5,0xA1,0x60,0xF8,0x2A,0x20,0xAE,0xF7}};
    constexpr GUID iid{0xD57C7288,0xD4AD,0x4768,{0xBE,0x02,0x9D,0x96,0x95,0x32,0xD9,0x60}};
    PickCom<IFileOpenDialog> dialog;
    if(FAILED(co_create(file_open,nullptr,CLSCTX_INPROC_SERVER,iid,reinterpret_cast<void**>(&dialog.ptr)))||!dialog.ptr)
        throw std::runtime_error("cannot create picker");
    FILEOPENDIALOGOPTIONS options{};
    if(FAILED(dialog.ptr->GetOptions(&options)) ||
       FAILED(dialog.ptr->SetOptions(options|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_NOCHANGEDIR|FOS_DONTADDTORECENT|
                                    (texture?FOS_PICKFOLDERS:FOS_FILEMUSTEXIST))))
        throw std::runtime_error("cannot configure picker");
    if(!texture) {
        const COMDLG_FILTERSPEC types[]={{L"Music manifests (*.txt)",L"*.txt"},{L"All files",L"*.*"}};
        if(FAILED(dialog.ptr->SetFileTypes(2,types)))throw std::runtime_error("cannot select manifest filter");
    }
    if(FAILED(dialog.ptr->SetTitle(texture?L"Choose texture pack folder":L"Choose music pack manifest")))throw std::runtime_error("cannot set picker title");
    g_desktop.suppress();
    g_port_gate[0].suspend();g_port_gate[1].suspend();
    const auto hr=dialog.ptr->Show(info.info.win.window);
    if(hr==HRESULT_FROM_WIN32(ERROR_CANCELLED))return std::nullopt;
    PickCom<IShellItem> item;
    if(FAILED(hr)||FAILED(dialog.ptr->GetResult(&item.ptr))||!item.ptr)
        throw std::runtime_error("cannot read picker result");
    struct PickPath { decltype(&CoTaskMemFree) free; PWSTR value=nullptr; ~PickPath(){free(value);} } result{co_free};
    if(FAILED(item.ptr->GetDisplayName(SIGDN_FILESYSPATH,&result.value))||!result.value)
        throw std::runtime_error("no filesystem path selected");
    return std::filesystem::path(result.value);
}
#endif
bool edit_content_pack(ps2::at1_system_menu::Command command) {
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER)
    using Command=ps2::at1_system_menu::Command;
    const bool texture=command==Command::choose_textures||command==Command::clear_textures;
    const bool clear=command==Command::clear_textures||command==Command::clear_music;
    std::optional<std::filesystem::path> selected;
    if(!clear){
        try { selected=choose_pack(texture); }
        catch(const std::exception &e) {std::fprintf(stderr,"[settings] pack picker: %s\n",e.what());g_settings.note=StatusCode::picker_error;return false;}
        if(!selected)return false; // cancel leaves draft and status untouched
    }
    std::string value;
    try { if(selected)value=host_content_pack::validate_pack_path(*selected,texture,g_settings.path); }
    catch(const std::exception &e) {std::fprintf(stderr,"[settings] rejected pack: %s\n",e.what());g_settings.note=StatusCode::invalid_pack;return false;}
    auto &draft=g_settings.draft;
    if(texture) { draft.texture_pack=std::move(value); if(clear)draft.wall_textures=at1_player_settings::WallTextures::original; }
    else { draft.music_pack=std::move(value); if(clear)draft.soundtrack=at1_player_settings::Soundtrack::original; }
    g_settings.note.clear();
    return true;
#else
    (void)command;
    return false;
#endif
}
ps2::at1_system_menu::HostView system_settings_view() {
    ps2::at1_system_menu::HostView result;
    result.available = g_window;
    result.preview = g_settings.preview;
    result.recovery = g_settings.recovery;
    result.save_for_restart = g_system_settings && g_settings.restart_only();
    result.unchanged = !g_system_settings || g_settings.draft == g_settings.current;
    result.section = g_settings_section;
    result.widescreen = ps2::g_options.widescreen;
    result.packs_available=content_packs_available();
    const auto &video = g_system_settings ? g_settings.draft : g_settings.current;
    result.next_widescreen=video.widescreen;
    result.texture_pack_set=video.texture_pack&&!video.texture_pack->empty();
    result.music_pack_set=video.music_pack&&!video.music_pack->empty();
    result.texture_pack_pending=video.texture_pack!=g_settings.boot.texture_pack;
    result.music_pack_pending=video.music_pack!=g_settings.boot.music_pack;
    result.aspect_pending=video.widescreen!=g_settings.boot.widescreen;
    result.language_managed=video.language!=at1_player_settings::Language::unspecified && !g_settings.path.empty();
    result.next_russian=video.language==at1_player_settings::Language::russian_opening;
    result.japanese=!russian_text_active();
    result.language_pending=video.language!=g_settings.boot.language;
    result.russian_available=g_settings.russian_available;
    using WallTextures = at1_player_settings::WallTextures;
    result.walls_available = !result.texture_pack_set && g_settings.boot.wall_textures != WallTextures::unavailable && !g_settings.path.empty();
    result.next_installed_walls = video.wall_textures == WallTextures::installed;
    result.walls_pending = video.wall_textures != g_settings.boot.wall_textures;
    using Soundtrack = at1_player_settings::Soundtrack;
    result.soundtrack_available = !result.music_pack_set && g_settings.boot.soundtrack != Soundtrack::unavailable && !g_settings.path.empty();
    result.next_installed_soundtrack = video.soundtrack == Soundtrack::installed;
    result.soundtrack_pending = video.soundtrack != g_settings.boot.soundtrack;
    result.render_percent=video.render_percent;
    result.width=video.width; result.height=video.height; result.fullscreen=video.fullscreen;
    // Before applying a fullscreen draft there is no fullscreen drawable to
    // report. Auto is more honest than the windowed restore size or a guessed
    // conversion from desktop logical units to high-DPI pixels.
    if (g_system_settings && result.available && result.fullscreen && result.section == Section::display &&
        (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN))
        SDL_GetWindowSizeInPixels(g_window, &result.desktop_width, &result.desktop_height);
    result.fps=video.fps; result.cursor=video.cursor;result.audio_background=video.audio_background;
    result.audio_output_default=video.audio_device.empty();
    // The device identity remains exact UTF-8. Enumerate/prepare its bounded
    // display name only while the Audio page is open.
    if(result.section == Section::audio && !result.audio_output_default)
        result.audio_output_label=audio_output_label(video.audio_device);
    result.note=g_settings.note;
    if(g_settings.preview&&result.note.code==StatusCode::preview)
        result.preview_seconds=g_settings.remaining(SDL_GetTicks());
    // Free-form diagnostics are display-only. Retain the former source bounds
    // without treating the resulting characters as state or language keys.
    result.note.detail.resize(std::min(result.note.detail.size(),std::size_t(95)));
    for(auto &c:result.note.detail)if(static_cast<unsigned char>(c)<32||static_cast<unsigned char>(c)>=127)c='?';
    result.controls_page=g_controls_page;result.key_capture=g_controls_capture>=0;
    if(result.section == Section::controls) {
        result.controls_parts=control_parts(g_controls_page,controls_part,&result);
        // An edit or external reload may remove the current continuation.
        controls_part=std::min(controls_part,result.controls_parts-1);
        result.controls_part=controls_part;
        result.binding_status_row=binding_status_row;
        result.note=result.key_capture&&g_controls_note.empty()?at1::settings::StatusMessage{StatusCode::capture}:g_controls_note;
    }
    return result;
}
bool reset_system_settings() {
    if (g_system_settings && !g_settings.cancel(set_player_video)) return false;
    g_controls_capture=-1;g_controls_note.clear();
    g_system_settings = false;g_settings_section=Section::main;
    ps2::at1_system_menu::host_reset();
    return true;
}
void service_system_settings() {
    namespace page = ps2::at1_system_menu;
    page::HostRequest request;
    if (page::host_take(request)) {
        // Focus loss or the timeout poll can roll back between enqueue and
        // delivery. Complete the old request without closing or retrying.
        if(request.preview!=g_settings.preview || request.recovery!=g_settings.recovery) {
            page::host_complete(request,system_settings_view(),false);
            return;
        }
        if(request.command==page::Command::quit_to_desktop) {
            const bool accepted=g_window && g_desktop.focused() &&
                !g_system_settings && admit_card_shutdown();
            if(page::host_complete(request,system_settings_view(),accepted) && accepted)
                ps2::halt("quit to desktop from System");
            return;
        }
        bool accepted = false;
        if (g_window) {
            const bool control_command=page::command_route(request.command)==page::CommandRoute::controls;
            if(control_command) {
                if(g_system_settings&&!g_settings.preview&&!g_settings.recovery) {
                    if(request.command==page::Command::controls && g_settings_section==Section::main) {
                        // Reload the actual disk snapshot, even after an edit with
                        // unchanged mtime. Opening the editor must not create files.
                        if (!g_keys_path.empty()) load_keys(/*create_if_missing=*/false);
                        g_settings_section=Section::controls;g_controls_page=controls_part=0;g_controls_note.clear();accepted=true;
                    } else if(g_settings_section==Section::controls && g_controls_capture<0) {
                        if(request.command==page::Command::controls_back) {g_settings_section=Section::main;g_controls_note.clear();accepted=true;}
                        else if (request.command==page::Command::key_page) {
                            step_controls_page(request.step);
                            g_controls_note.clear();accepted=true;
                        }
                        else if(request.command==page::Command::key_edit&&request.step>=1&&unsigned(request.step)<=system_control_rows) {
                            g_controls_note.clear();
                            binding_status_row=unsigned(request.step)-1;
                            g_controls_capture = system_control_actions[g_controls_page * system_control_rows + request.step - 1];
                            g_controls_wait_release=true;g_desktop.suppress();
                            g_port_gate[0].suspend();g_port_gate[1].suspend();accepted=true;
                        } else if(request.command==page::Command::key_save) {
                            binding_status_row=system_control_rows+1;
                            std::vector<int> actions;for(int i=0;i<keymap::kChangeableCount;++i)actions.push_back(i);
                            accepted=write_key_lines(actions);g_controls_note=accepted?StatusCode::binding_saved:StatusCode::binding_unsaved;
                        }
                    }
                }
                page::host_complete(request,system_settings_view(),accepted);
                return;
            }
            if(g_settings_section==Section::controls) {page::host_complete(request,system_settings_view(),false);return;}
            const bool pack_command=page::command_route(request.command)==page::CommandRoute::packs;
            if(pack_command) {
                if(g_system_settings&&content_packs_available()&&!g_settings.preview&&!g_settings.recovery) {
                    if(request.command==page::Command::packs && g_settings_section==Section::main) {
                        g_settings_section=Section::packs;g_settings.note.clear();accepted=true;
                    } else if(g_settings_section==Section::packs) {
                        if(request.command==page::Command::packs_back) {g_settings_section=Section::main;g_settings.note.clear();accepted=true;}
                        else if(request.command!=page::Command::packs) accepted=edit_content_pack(request.command);
                    }
                }
                page::host_complete(request,system_settings_view(),accepted);
                return;
            }
            if(g_settings_section==Section::packs && request.command!=page::Command::apply&&request.command!=page::Command::cancel&&
               request.command!=page::Command::finish&&request.command!=page::Command::wall_textures) {
                page::host_complete(request,system_settings_view(),false);return;
            }
            const bool page_request=page::navigation_command(request.command);
            const auto route=page::command_route(request.command);
            const bool audio_field=route==page::CommandRoute::audio;
            const bool language_field=route==page::CommandRoute::language;
            const bool walls_field=route==page::CommandRoute::walls;
            const bool soundtrack_field=route==page::CommandRoute::soundtrack;
            if((page_request||audio_field||language_field||walls_field||soundtrack_field)&&g_system_settings) {
                if(g_settings.preview){if(!g_settings.recovery)g_settings.note=StatusCode::preview;}
                else if(page_request) {
                    g_settings_section=page::command_descriptor(request.command)->target;
                    accepted=true;g_settings.note.clear();
                } else if (soundtrack_field) {
                    using Soundtrack = at1_player_settings::Soundtrack;
                    auto &soundtrack = g_settings.draft.soundtrack;
                    if (g_settings_section!=Section::audio) g_settings.note = StatusCode::open_audio;
                    else if (g_settings.path.empty() || soundtrack == Soundtrack::unavailable)
                        g_settings.note = StatusCode::unavailable_soundtrack;
                    else {
                        soundtrack = soundtrack == Soundtrack::original ? Soundtrack::installed : Soundtrack::original;
                        accepted = true;
                        g_settings.note.clear();
                    }
                } else if (walls_field) {
                    using WallTextures = at1_player_settings::WallTextures;
                    auto &walls = g_settings.draft.wall_textures;
                    if (g_settings_section!=Section::packs) g_settings.note = StatusCode::open_packs;
                    else if (g_settings.path.empty() || walls == WallTextures::unavailable ||
                             (g_settings.draft.texture_pack && !g_settings.draft.texture_pack->empty()))
                        g_settings.note = StatusCode::unavailable_walls;
                    else {
                        walls = walls == WallTextures::original ? WallTextures::installed : WallTextures::original;
                        accepted = true;
                        g_settings.note.clear();
                    }
                } else if(language_field) {
                    if(g_settings_section!=Section::game)g_settings.note=StatusCode::open_game;
                    else if(g_settings.path.empty() || g_settings.draft.language==at1_player_settings::Language::unspecified)
                        g_settings.note=StatusCode::unavailable_language;
                    else if(!(accepted=host_settings::step_language(g_settings.draft,g_settings.russian_available)))
                        g_settings.note=StatusCode::unavailable_russian;
                    else g_settings.note.clear();
                } else if(g_settings_section!=Section::audio) g_settings.note=StatusCode::open_audio;
                else if(request.command==page::Command::background_audio) {
                    g_settings.draft.audio_background = g_settings.draft.audio_background == 1 ? 0 : 1;
                    accepted=true;
                    g_settings.note.clear();
                } else if(request.command==page::Command::audio_output) {
                    std::string error;
                    accepted=select_audio_output(g_settings.draft,request.step,error);
                    g_settings.note=error.empty()?at1::settings::StatusMessage{}:at1::settings::StatusMessage{StatusCode::diagnostic,std::move(error)};
                }
            } else if ((request.command==page::Command::aspect && g_settings_section!=Section::game) ||
                       (request.command==page::Command::render_percent && g_settings_section!=Section::display))g_settings.note=StatusCode::open_display;
            else if (request.command == page::Command::begin || request.command == page::Command::cancel || g_system_settings) {
                accepted=edit_player_setting(request.command, request.step);
                if (request.command==page::Command::begin) {g_system_settings=accepted;g_settings_section=Section::main;}
                if (accepted && (request.command==page::Command::cancel || request.command==page::Command::finish)) {
                    g_system_settings=false;g_settings_section=Section::main;
                }
            }
        }
        page::host_complete(request, system_settings_view(), accepted);
        std::fprintf(stderr,"[system-settings] request=%llu command=%u accepted=%d preview=%d present_cap=%d\n",
            static_cast<unsigned long long>(request.id), unsigned(request.command), int(accepted), int(g_settings.preview), g_live_video.fps);
    } else {
        page::host_publish(system_settings_view());
    }
}

void toggle_fullscreen() {
    if (!g_window) return;
    if (g_system_settings && !reset_system_settings()) return;
    if (g_settings.preview && !g_settings.cancel(set_player_video)) return;
    const bool fullscreen=(SDL_GetWindowFlags(g_window)&SDL_WINDOW_FULLSCREEN)!=0;
    int width=0,height=0;
    if(!fullscreen)SDL_GetWindowSize(g_window,&width,&height);
    g_live_video=host_settings::windowed_restore(g_live_video,fullscreen,width,height);
    g_settings.current.width=g_live_video.width;g_settings.current.height=g_live_video.height;
    auto target=g_live_video;target.fullscreen=!fullscreen;
    std::string error;
    if(set_player_video(target,error))g_settings.current.fullscreen=target.fullscreen;
    else std::fprintf(stderr,"[video] fullscreen change failed: %s\n",error.c_str());
}

// Native System capture consumes input before debug hotkeys/game dispatch.
bool system_controls_event(const SDL_Event &e) {
    if(g_controls_capture<0)return false;
    if(g_settings_section!=Section::controls||!g_system_settings||!g_desktop.focused()) {
        g_controls_capture=-1;g_controls_note=StatusCode::binding_cancelled;g_desktop.suppress();return false;
    }
    if (!desktop_input::desktop_event(e) && !controller_input(e)) return false;
    if (controller_input(e)) {
        const auto id = controller_id(e);
        // A queued event can outlive its controller. Only a connected,
        // neutral-admitted owner may cancel a keyboard binding.
        bool admitted=false;
        for (int port = 0; port < 2; ++port)
            if (g_pads[port] && controller_id(g_pads[port]) == id)
                admitted=!g_connection_gate[port].blocked();
        if (!admitted) return true;
    }
    // Escape is reserved and never opens capture. Honor a fresh Escape
    // even while another key/button keeps the opening-release guard active.
    const bool escape=e.type==SDL_KEYDOWN && !e.key.repeat && e.key.keysym.scancode==SDL_SCANCODE_ESCAPE;
    if (g_controls_wait_release && !escape) return true;
    if (binding_cancelled(e)) {
        g_controls_capture=-1;g_controls_note=StatusCode::binding_cancelled;
    } else {
        const int key = binding_input(e);
        if (!key) return true;
        std::vector<int> changed;
        if(!keymap::assign_input(g_keys,g_controls_capture,key,changed)) {
            g_controls_note=StatusCode::binding_reserved;return true;
        }
        g_controls_capture=-1;
        g_controls_note=write_key_lines(changed)?StatusCode::binding_saved:StatusCode::binding_unsaved;
    }
    g_desktop.suppress();g_port_gate[0].suspend();g_port_gate[1].suspend();
    ps2::at1_system_menu::host_publish(system_settings_view());
    return true;
}

int configured_present_fps() { return g_live_video.fps; }

} // namespace host_window
