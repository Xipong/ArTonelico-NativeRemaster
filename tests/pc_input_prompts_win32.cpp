// Reuse the NO-GAME private-desktop SDL fixture, not a second fake input owner.
#define wmain old_input_wmain
#include "desktop_input_win32.cpp"
#undef wmain
#include "at1_host_input.hpp"
#include "at1_cursor.hpp"
#include "ps2/memory.hpp"
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("unexpected watch");}
std::uint8_t slow_ld8(std::uint32_t){throw std::runtime_error("unexecuted MMIO");}
std::uint16_t slow_ld16(std::uint32_t){throw std::runtime_error("unexecuted MMIO");}
std::uint32_t slow_ld32(std::uint32_t){throw std::runtime_error("unexecuted MMIO");}
std::uint64_t slow_ld64(std::uint32_t){throw std::runtime_error("unexecuted MMIO");}
void slow_st32(std::uint32_t,std::uint32_t){throw std::runtime_error("unexecuted MMIO");}
void slow_st64(std::uint32_t,std::uint64_t){throw std::runtime_error("unexecuted MMIO");}
}
void pc_cases(const std::filesystem::path &out) {
    namespace ai=at1_host_input;namespace ip=ps2::at1_input_prompts;
    wchar_t desktop[256]{},input_name[256]{};DWORD length{};
    GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,desktop,sizeof desktop,&length);
    HDESK input=OpenInputDesktop(0,FALSE,DESKTOP_READOBJECTS);
    if(input){GetUserObjectInformationW(input,UOI_NAME,input_name,sizeof input_name,&length);CloseDesktop(input);}
    check(std::wstring(desktop).find(L"ArTonelicoPC_")==0,"actual_private_desktop_identity");
    check(input && std::wstring(input_name)!=desktop,"native_harness_not_on_user_input_desktop");
    Harness h;h.config=ai::defaults();
    std::vector<std::uint16_t> masks;
    for(auto scan:{SDL_SCANCODE_RETURN,SDL_SCANCODE_SPACE,SDL_SCANCODE_E,SDL_SCANCODE_ESCAPE,SDL_SCANCODE_BACKSPACE}) {
        h.reset();h.key(scan,true);auto mask=h.sample();masks.push_back(mask);
        check(mask==((scan==SDL_SCANCODE_ESCAPE||scan==SDL_SCANCODE_BACKSPACE)?16384:8192),"PC_default_key_to_correct_native_mask");
    }
    h.reset();h.key(SDL_SCANCODE_TAB,true);check(h.sample()==4096,"Tab_is_only_game_menu_not_Select");
    h.reset();h.key(SDL_SCANCODE_T,true);check(h.sample()==4096,"T_menu_alias_retained");
    h.reset();h.key(SDL_SCANCODE_F1,true);check(h.sample()==0,"F1_stays_host_only");
    for(auto old:{keymap::defaults(),keymap::desktop_defaults()}){
        old.mouse_speed=2;check(ai::upgrade_stock(old)&&ai::same_inputs(old,h.config)&&old.mouse_speed==2,"whole_stock_maps_only_migrate_settings_unchanged");
    }
    auto custom=keymap::desktop_defaults();custom.inputs[keymap::Circle]={SDL_SCANCODE_Q};auto saved=custom;
    check(!ai::upgrade_stock(custom)&&ai::same_inputs(custom,saved),"custom_binding_never_migrated");
    std::vector<std::string> problems;auto parsed=ai::defaults();keymap::parse(ai::default_file_text(),parsed,problems);
    check(problems.empty()&&ai::same_inputs(parsed,h.config),"new_keys_ini_roundtrip_actual_PCdefaults");
    ai::publish(h.config);check(ip::label(ip::snapshot(),0).text=="ENTER"&&ip::label(ip::snapshot(),1).text=="ESC","prompt_labels_from_actual_defaults");
    ai::publish(custom);check(ip::label(ip::snapshot(),0).text=="Q","custom_label_from_actual_keys_ini");ai::publish(h.config);
    // Actual SDL virtual-controller consumer, using the same pad_mask as window.
    int index=SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,SDL_CONTROLLER_AXIS_MAX,SDL_CONTROLLER_BUTTON_MAX,0);
    check(index>=0,"SDL_virtual_controller_attached");
    auto *pad=SDL_GameControllerOpen(index);check(pad!=nullptr,"actual_SDL_gamecontroller_open");auto *joy=SDL_GameControllerGetJoystick(pad);
    for(auto b:{SDL_CONTROLLER_BUTTON_A,SDL_CONTROLLER_BUTTON_B}){
        SDL_JoystickSetVirtualButton(joy,int(b),1);SDL_JoystickUpdate();
        check(SDL_GameControllerGetButton(pad,b)!=0,"actual_SDL_logical_face_button_read");masks.push_back(ai::pad_mask(b));
        SDL_JoystickSetVirtualButton(joy,int(b),0);SDL_JoystickUpdate();
    }
    check(masks[5]==8192&&masks[6]==16384,"SDL_A_Cross_confirm_B_Circle_cancel_not_raw_PS2_position");
    auto file=out/L"consequence-masks.bin";std::ofstream mf(file,std::ios::binary);for(auto mask:masks)mf.write(reinterpret_cast<char*>(&mask),2);mf.close();
    const auto id=SDL_JoystickInstanceID(joy);ai::Activity activity;desktop_input::Snapshot accepted;
    auto feed=[&](SDL_Event e,bool allowed=true){activity.event(e,h.config,accepted,id,ip::Device::playstation,allowed);};
    SDL_Event e{};e.type=SDL_CONTROLLERDEVICEADDED;feed(e);
    check(ip::snapshot().device==ip::Device::keyboard_mouse,"connection_alone_never_changes_input_mode");
    e={};e.type=SDL_CONTROLLERAXISMOTION;e.caxis.which=id;e.caxis.axis=SDL_CONTROLLER_AXIS_LEFTX;e.caxis.value=1000;feed(e);
    check(ip::snapshot().device==ip::Device::keyboard_mouse,"idle_axis_noise_does_not_steal_mode");
    e.caxis.value=20000;feed(e);check(ip::snapshot().device==ip::Device::playstation,"meaningful_pad_axis_selects_correct_family");
    e={};e.type=SDL_KEYDOWN;e.key.keysym.scancode=SDL_SCANCODE_RETURN;accepted.set(SDL_SCANCODE_RETURN);feed(e);
    check(ip::snapshot().device==ip::Device::keyboard_mouse,"accepted_keyboard_switches_back_from_pad");
    e={};e.type=SDL_CONTROLLERAXISMOTION;e.caxis.which=id;e.caxis.axis=SDL_CONTROLLER_AXIS_LEFTX;e.caxis.value=20500;feed(e);
    check(ip::snapshot().device==ip::Device::keyboard_mouse,"held_stick_does_not_reselect_after_keyboard");
    e={};e.type=SDL_CONTROLLERBUTTONDOWN;e.cbutton.which=id;e.cbutton.button=SDL_CONTROLLER_BUTTON_A;feed(e,false);
    check(ip::snapshot().device==ip::Device::keyboard_mouse,"menu_blocked_input_not_activity");feed(e);
    check(ip::label(ip::snapshot(),0).mark==ip::Mark::cross && ip::label(ip::snapshot(),1).mark==ip::Mark::circle,"PS_actual_action_symbols");
    e={};e.type=SDL_MOUSEMOTION;e.motion.xrel=1;feed(e);check(ip::snapshot().device==ip::Device::playstation,"unmapped_pointer_motion_is_not_meaningful_action");
    e={};e.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;accepted.reset();feed(e);
    check(ip::snapshot().device==ip::Device::playstation,"unsupported_click_refusal_does_not_steal_device");
    accepted.set(desktop_input::kPointerConfirm);feed(e);check(ip::snapshot().device==ip::Device::keyboard_mouse,"accepted_semantic_pointer_action_selects_PC");
    check(ai::family(SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO,true)==ip::Device::nintendo_labels && ai::family(SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO,false)==ip::Device::nintendo_position,"Nintendo_labels_vs_position_hint_not_guessed");
    ip::accepted_input(ip::Device::unknown_pad);check(ip::label(ip::snapshot(),0).mark==ip::Mark::none,"unknown_controller_legend_refused");
    ip::accepted_input(ip::Device::keyboard_mouse);activity.select_delivered(true,ip::Device::xbox,true);
    check(ip::snapshot().device==ip::Device::xbox,"only_delivered_not_reserved_Select_is_meaningful");
    ip::accepted_input(ip::Device::keyboard_mouse);activity.select_delivered(true,ip::Device::xbox,true);
    check(ip::snapshot().device==ip::Device::keyboard_mouse,"held_Select_cannot_steal_mode_back");
    ip::accepted_input(ip::Device::playstation);accepted.reset();accepted.set(desktop_input::kPointerConfirm);
    e={};e.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;
    activity.event(e,h.config,accepted,id,ip::Device::playstation,true,accepted);
    check(ip::snapshot().device==ip::Device::playstation,"older_pointer_pulse_cannot_make_unknown_click_meaningful");
    SDL_GameControllerClose(pad);SDL_JoystickDetachVirtual(index);
    // Native SDL cursor surface -> CreateColorCursor -> SetCursor consumer.
    ai::Cursor cursor;check(cursor.load((out/L"assets/cursors").string()),"all_32_48_64_RGBA_assets_consumed_by_real_SDL_CreateColorCursor");
    check(cursor.ready(32)&&cursor.ready(48)&&cursor.ready(64)&&ai::Cursor::hotspot(32)==2&&ai::Cursor::hotspot(48)==3&&ai::Cursor::hotspot(64)==4,"DPI_variants_preserve_true_arrow_hotspot");
    check(ai::Cursor::dpi_size(96)==32&&ai::Cursor::dpi_size(144)==48&&ai::Cursor::dpi_size(192)==64,"DPI_size_selection");
    check(ai::Cursor::selected_size(96,540)==48&&ai::Cursor::selected_size(96,900)==48&&ai::Cursor::selected_size(96,1080)==32,"auto_small_client_larger_without_redrawing_original_art");
    check(ai::Cursor::selected_size(144,900)==64&&ai::Cursor::selected_size(192,1080)==64&&ai::Cursor::selected_size(384,540)==64,"DPI_scaled_auto_clamped_to_existing_assets");
    int scale=0;
    check(ai::Cursor::parse_scale(nullptr,scale)&&scale==0&&ai::Cursor::parse_scale("auto",scale)&&scale==0,"cursor_auto_default_and_env_parser");
    check(ai::Cursor::parse_scale("150",scale)&&scale==150&&ai::Cursor::selected_size(96,540,scale)==48&&ai::Cursor::selected_size(96,1080,scale)==48,"manual_150_independent_of_client_size");
    check(ai::Cursor::parse_scale("100",scale)&&ai::Cursor::selected_size(96,540,scale)==32&&ai::Cursor::parse_scale("200",scale)&&ai::Cursor::selected_size(96,1080,scale)==64,"manual_100_200_original_asset_consumers");
    check(!ai::Cursor::parse_scale("",scale)&&!ai::Cursor::parse_scale("175",scale)&&!ai::Cursor::parse_scale("AUTO",scale),"invalid_cursor_scale_refused_not_silently_clamped");
    check(ai::Cursor::effective_dpi(h.window)>=96&&ai::Cursor::window_size(h.window)>=48,"real_Win32_effective_DPI_and_lowres_SDL_client_selection");
    const auto window_id=SDL_GetWindowID(h.window);
    auto cursor_event=[&](SDL_Event ev,bool focused=true){
        if(!SDL_PushEvent(&ev))throw std::runtime_error("SDL_PushEvent cursor");
        SDL_Event got{};while(SDL_PollEvent(&got))cursor.event(got,window_id,focused,id);
        cursor.update_owned(true,true,48);
    };
    cursor.update_owned(true,true,48);
    check(SDL_ShowCursor(SDL_QUERY)==SDL_DISABLE,"keyboard_only_startup_has_no_cursor");
    e={};e.type=SDL_KEYDOWN;e.key.windowID=window_id;e.key.keysym.scancode=SDL_SCANCODE_RETURN;cursor_event(e);
    check(SDL_ShowCursor(SDL_QUERY)==SDL_DISABLE,"keyboard_confirm_does_not_manufacture_mouse_intent");
    e={};e.type=SDL_MOUSEMOTION;e.motion.windowID=window_id;e.motion.xrel=2;cursor_event(e);
    check(SDL_GetCursor()!=SDL_GetDefaultCursor()&&SDL_ShowCursor(SDL_QUERY)==SDL_ENABLE,"real_SDL_mouse_motion_selects_owned_original_cursor");
    // This private non-input desktop cannot own the user's OS mouse focus.
    // SDL_GetCursor verifies the process-local resource; GetCursor() would
    // inspect the desktop's fallback arrow, not the SDL color-cursor bitmap.
    e={};e.type=SDL_KEYDOWN;e.key.windowID=window_id;e.key.keysym.scancode=SDL_SCANCODE_W;cursor_event(e);
    check(SDL_ShowCursor(SDL_QUERY)==SDL_ENABLE,"mixed_keyboard_mouse_does_not_flicker_or_idle_hide");
    e={};e.type=SDL_CONTROLLERBUTTONDOWN;e.cbutton.which=id;e.cbutton.button=SDL_CONTROLLER_BUTTON_A;cursor_event(e);
    check(SDL_ShowCursor(SDL_QUERY)==SDL_DISABLE,"actual_SDL_pad_activity_hides_owned_cursor");
    e={};e.type=SDL_MOUSEBUTTONDOWN;e.button.windowID=window_id+999;e.button.button=SDL_BUTTON_LEFT;cursor_event(e);
    check(SDL_ShowCursor(SDL_QUERY)==SDL_DISABLE,"foreign_window_click_does_not_show_cursor");
    e.button.windowID=window_id;cursor_event(e,false);
    check(SDL_ShowCursor(SDL_QUERY)==SDL_DISABLE,"unfocused_mouse_activity_does_not_show_cursor");
    cursor_event(e);check(SDL_ShowCursor(SDL_QUERY)==SDL_ENABLE,"unsupported_owned_click_still_shows_mouse_without_game_action");
    e={};e.type=SDL_CONTROLLERAXISMOTION;e.caxis.which=id;e.caxis.axis=SDL_CONTROLLER_AXIS_LEFTX;e.caxis.value=1000;cursor_event(e);
    check(SDL_ShowCursor(SDL_QUERY)==SDL_ENABLE,"pad_idle_axis_drift_does_not_hide_mouse");
    e.caxis.value=20000;cursor_event(e);check(SDL_ShowCursor(SDL_QUERY)==SDL_DISABLE,"meaningful_pad_axis_hides_mouse");
    e={};e.type=SDL_MOUSEWHEEL;e.wheel.windowID=window_id;e.wheel.y=1;cursor_event(e);
    check(SDL_ShowCursor(SDL_QUERY)==SDL_ENABLE,"SDL_wheel_restores_mouse_visibility");
    e={};e.type=SDL_CONTROLLERAXISMOTION;e.caxis.which=id;e.caxis.axis=SDL_CONTROLLER_AXIS_LEFTX;e.caxis.value=20500;cursor_event(e);
    check(SDL_ShowCursor(SDL_QUERY)==SDL_ENABLE,"held_pad_axis_cannot_steal_back_mouse_visibility");
    cursor.update_owned(true,true,48,true);check(SDL_ShowCursor(SDL_QUERY)==SDL_DISABLE,"relative_stick_mode_keeps_pointer_hidden");
    cursor.update_owned(false,true,48);
    check(SDL_GetCursor()==SDL_GetDefaultCursor()&&SDL_ShowCursor(SDL_QUERY)==SDL_ENABLE,"leaving_game_window_restores_default_visible_SDL_cursor");
    cursor.update_owned(true,false,48);
    check(SDL_GetCursor()==SDL_GetDefaultCursor(),"unfocused_game_does_not_own_custom_cursor");
    auto click_coordinates=[&](bool custom_cursor){
        h.reset();desktop_input::Surface surface{};surface.kind=desktop_input::SurfaceKind::menu;surface.generation=123;surface.frame=h.frame;
        desktop_input::pointer_bridge().publish(surface);
        cursor.update_owned(custom_cursor,true,48);h.mouse(300,200);
        desktop_input::PointerCommand command{};
        check(desktop_input::pointer_bridge().take(h.frame,123,command),"real_pointer_command_still_accepted_with_cursor");
        return std::pair{command.x,command.y};
    };
    check(click_coordinates(false)==click_coordinates(true),"native_cursor_hotspot_never_offsets_actual_game_click_coordinates");
    cursor.release();check(SDL_GetCursor()==SDL_GetDefaultCursor(),"cursor_resources_released_before_SDL_quit");
}
int pc_worker(const wchar_t *report) {
    std::string failure;try{pc_cases(std::filesystem::path(report).parent_path());}catch(const std::exception &e){failure=e.what();}
    auto *f=_wfopen(report,L"wb");if(!f)return 7;
    std::fprintf(f,"{\"status\":\"%s\",\"game_launched\":false,\"private_desktop\":true,\"checks\":%zu,\"cases\":[",failure.empty()?"passed":"failed",passed.size());
    for(std::size_t i=0;i<passed.size();++i)std::fprintf(f,"%s\"%s\"",i?",":"",passed[i].c_str());
    std::fprintf(f,"],\"failure\":\"%s\"}\n",failure.c_str());std::fclose(f);return failure.empty()?0:1;
}
int wmain(int argc,wchar_t **argv) {
    if(argc==3&&std::wstring(argv[1])==L"--worker")return pc_worker(argv[2]);if(argc!=2)return 2;
    wchar_t self[32768]{};if(!GetModuleFileNameW(nullptr,self,32768))return 3;
    auto name=L"ArTonelicoPC_"+std::to_wstring(GetCurrentProcessId());HDESK desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);if(!desktop)return 4;
    std::wstring desk=L"WinSta0\\"+name,command=L"\""+std::wstring(self)+L"\" --worker \""+argv[1]+L"\"";
    STARTUPINFOW si{};si.cb=sizeof si;si.lpDesktop=desk.data();PROCESS_INFORMATION pi{};
    if(!CreateProcessW(self,command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi)){CloseDesktop(desktop);return 5;}
    CloseHandle(pi.hThread);DWORD code=6;if(WaitForSingleObject(pi.hProcess,30000)==WAIT_OBJECT_0)GetExitCodeProcess(pi.hProcess,&code);else{TerminateProcess(pi.hProcess,6);WaitForSingleObject(pi.hProcess,3000);}
    CloseHandle(pi.hProcess);CloseDesktop(desktop);return int(code);
}
