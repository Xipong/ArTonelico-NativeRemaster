// NO GAME, no ISO, no saves. Runs SDL only on a private non-input Win32 desktop.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL.h>
#include <SDL_syswm.h>
#include "desktop_input.hpp"
#include "native_snapshot.hpp"
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::vector<std::string> passed;
void check(bool value, const char *name) {
    if (!value) throw std::runtime_error(name);
    passed.emplace_back(name);
}
struct Harness {
    SDL_Window *window{};
    HWND hwnd{};
    desktop_input::State state;
    keymap::Config config = keymap::desktop_defaults();
    std::uint64_t frame = 100;
    unsigned downs{}, ups{};
    SDL_Scancode last_scan{};
    explicit Harness() {
        SDL_SetMainReady();
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1"); // fixture virtual pad on non-input desktop
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)) throw std::runtime_error(SDL_GetError());
        window = SDL_CreateWindow("Ar tonelico NO GAME SDL input harness", 30, 30, 960, 540, SDL_WINDOW_SHOWN);
        if (!window) throw std::runtime_error(SDL_GetError());
        SDL_SysWMinfo wm{}; SDL_VERSION(&wm.version);
        if (!SDL_GetWindowWMInfo(window, &wm)) throw std::runtime_error(SDL_GetError());
        hwnd = wm.info.win.window;
        SDL_RaiseWindow(window);
        SetFocus(hwnd);
        drain();
        state.bind(window);
        // SDL 2 Windows uses GetForegroundWindow for keyboard windowID. A
        // non-input desktop cannot become the user's foreground desktop. Keep
        // native WM->SDL edge evidence separate, then feed ordinary SDL events
        // with this fixture's ID through the exact production state machine.
        focus(true);
    }
    ~Harness() { if (window) SDL_DestroyWindow(window); SDL_Quit(); }
    void drain(bool allowed = true) {
        SDL_Event e{};
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_KEYDOWN) { ++downs; last_scan = e.key.keysym.scancode; }
            if (e.type == SDL_KEYUP) { ++ups; last_scan = e.key.keysym.scancode; }
            state.handle(e, allowed, false, frame);
        }
    }
    void native_key(UINT key, UINT scan, bool down) {
        const LPARAM lp = 1 | (static_cast<LPARAM>(scan) << 16) | (down ? 0 : (static_cast<LPARAM>(3) << 30));
        if (!PostMessageW(hwnd, down ? WM_KEYDOWN : WM_KEYUP, key, lp)) throw std::runtime_error("PostMessageW key failed");
    }
    void key(SDL_Scancode scan, bool down, bool repeat = false, SDL_Keycode symbol = SDLK_UNKNOWN, bool allowed = true) {
        SDL_Event e{}; e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
        e.key.windowID = SDL_GetWindowID(window); e.key.keysym.scancode = scan; e.key.keysym.sym = symbol;
        e.key.repeat = repeat; e.key.state = down ? SDL_PRESSED : SDL_RELEASED;
        if (SDL_PushEvent(&e) != 1) throw std::runtime_error("SDL_PushEvent key failed");
        drain(allowed);
    }
    void mouse(int x, int y, Uint8 button = SDL_BUTTON_LEFT, bool down = true, Uint32 id = 0) {
        SDL_Event e{}; e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
        e.button.windowID = id ? id : SDL_GetWindowID(window); e.button.button = button;
        e.button.x = x; e.button.y = y; e.button.state = down ? SDL_PRESSED : SDL_RELEASED;
        if (SDL_PushEvent(&e) != 1) throw std::runtime_error("SDL_PushEvent mouse failed");
        drain();
    }
    void focus(bool value) {
        SDL_Event e{}; e.type = SDL_WINDOWEVENT; e.window.windowID = SDL_GetWindowID(window);
        e.window.event = value ? SDL_WINDOWEVENT_FOCUS_GAINED : SDL_WINDOWEVENT_FOCUS_LOST;
        SDL_PushEvent(&e); drain();
    }
    std::uint16_t sample() { return desktop_input::buttons(config, state.sample(frame)); }
    void reset() { state.set_focus(false); state.set_focus(true); state.publish_environment(false,false,true); ++frame; }
};
void cases() {
    wchar_t desktop[256]{}; DWORD length = 0;
    GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desktop, sizeof desktop, &length);
    check(std::wstring(desktop).find(L"ArTonelicoInput_") == 0, "private_desktop_identity");
    HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    wchar_t input_name[256]{};
    if (input) { GetUserObjectInformationW(input, UOI_NAME, input_name, sizeof input_name, &length); CloseDesktop(input); }
    check(input && std::wstring(input_name) != desktop, "not_user_input_desktop");
    Harness h;
    h.state.publish_environment(false, false, true);
    auto environment = desktop_input::pointer_bridge().environment();
    check(environment.published && environment.focused && environment.viewport_revision, "host_environment_has_focused_real_viewport");
    const auto revision = environment.viewport_revision;
    h.state.publish_environment(false, false, true);
    check(desktop_input::pointer_bridge().environment().viewport_revision == revision, "unchanged_geometry_keeps_viewport_revision");
    h.state.publish_environment(false, false, false);
    check(!desktop_input::pointer_bridge().environment().focused, "host_menu_disables_coordinate_context");
    h.state.publish_environment(true, false, true);
    check(desktop_input::pointer_bridge().environment().external, "external_renderer_policy_is_explicit");
    h.state.publish_environment(false, true, true);
    check(desktop_input::pointer_bridge().environment().widescreen && desktop_input::pointer_bridge().environment().viewport_revision > revision, "aspect_change_revises_pointer_transform");
    h.state.publish_environment(false, false, true);
    const auto before_resize = desktop_input::pointer_bridge().environment().viewport_revision;
    SDL_SetWindowSize(h.window, 1000, 600);
    h.state.publish_environment(false, false, true);
    check(desktop_input::pointer_bridge().environment().viewport_revision > before_resize, "logical_or_physical_resize_revises_pointer_transform");
    h.state.set_focus(false);
    check(!desktop_input::pointer_bridge().environment().focused, "focus_loss_immediately_revokes_host_pointer_context");
    SDL_SetWindowSize(h.window, 960, 540); h.drain(); h.focus(true);
    h.state.publish_environment(false, false, true);
    constexpr std::uint16_t circle = 1u<<13, cross = 1u<<14, square = 1u<<15;
    h.native_key(VK_RETURN, 0x1c, true); h.drain();
    check(h.downs > 0 && h.last_scan == SDL_SCANCODE_RETURN && SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_RETURN], "Win32_WM_KEYDOWN_to_real_SDL_scancode_and_state");
    h.key(SDL_SCANCODE_RETURN, true);
    check(h.sample() == circle, "SDL_window_event_to_production_Circle");
    h.native_key(VK_RETURN, 0x1c, false); h.drain();
    check(h.ups > 0 && !SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_RETURN], "Win32_WM_KEYUP_to_real_SDL_state");
    h.key(SDL_SCANCODE_RETURN, false);
    check(h.ups > 0 && h.sample() == circle, "release_does_not_overwrite_press_in_same_EE_frame");
    ++h.frame;
    check(h.sample() == 0, "SDL_KEYUP_releases_at_next_EE_frame");
    const auto nd = h.downs, nu = h.ups;
    h.native_key(VK_RETURN, 0x1c, true); h.native_key(VK_RETURN, 0x1c, false); h.drain();
    check(h.downs == nd + 1 && h.ups == nu + 1, "Win32_short_tap_delivered_both_SDL_edges_in_one_poll");
    check(SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_RETURN] == 0, "RED_control_old_SDL_snapshot_loses_short_tap");
    h.key(SDL_SCANCODE_RETURN, true); h.key(SDL_SCANCODE_RETURN, false);
    check(h.sample() == circle, "GREEN_production_event_latch_preserves_short_tap");
    bool stable = true;
    for (int i=0; i<25; ++i) stable = stable && h.sample() == circle;
    check(stable, "25_same_frame_repolls_preserve_tap");
    ++h.frame; check(h.sample() == 0, "short_tap_has_no_later_chatter");
    h.key(SDL_SCANCODE_SPACE, true); check(h.sample() == circle, "Space_JA_confirm");
    h.key(SDL_SCANCODE_SPACE, false); ++h.frame; check(h.sample() == 0, "Space_release");
    h.key(SDL_SCANCODE_BACKSPACE, true); check(h.sample() == cross, "Backspace_JA_cancel_not_Select");
    h.reset();
    h.key(SDL_SCANCODE_E, true, false, static_cast<SDL_Keycode>(0x443));
    check(h.sample() == circle, "RU_symbol_uses_physical_E_scancode");
    h.focus(false); check(h.sample() == 0, "focus_loss_clears_held_and_latched_keys");
    h.focus(true); h.key(SDL_SCANCODE_E, true, true);
    check(h.sample() == 0, "focus_gain_repeat_cannot_resurrect_stale_key");
    h.key(SDL_SCANCODE_E, false); h.key(SDL_SCANCODE_E, true);
    check(h.sample() == circle, "fresh_key_after_focus_gain_works");
    h.reset(); h.key(SDL_SCANCODE_RETURN, true, false, SDLK_RETURN, false);
    check(h.sample() == 0, "menu_consumed_key_not_sent_to_game");
    h.key(SDL_SCANCODE_RETURN, true, true); check(h.sample() == 0, "menu_resume_held_repeat_blocked");
    h.key(SDL_SCANCODE_RETURN, false); h.key(SDL_SCANCODE_RETURN, true);
    check(h.sample() == circle, "menu_resume_requires_release_then_fresh_press");
    h.state.suppress(); check(h.sample() == 0, "menu_open_discards_prior_pending_tap");
    h.reset();
    std::vector<std::string> problems;
    keymap::parse("circle = Q\ncross = Enter\nsquare = none\nmouse_stick = right\n", h.config, problems);
    h.key(SDL_SCANCODE_RETURN, true); check(problems.empty() && h.sample() == cross, "explicit_keys_ini_remap_overrides_desktop_profile");
    h.reset(); h.config = keymap::desktop_defaults();
    h.key(SDL_SCANCODE_RETURN, true); ++h.frame;
    check(h.sample() == circle, "held_key_survives_EE_frame_advance");
    ++h.frame; h.key(SDL_SCANCODE_RETURN, true, true);
    check(h.sample() == circle, "key_repeat_does_not_invent_a_release_edge");
    h.reset();
    auto roundtrip = keymap::defaults();
    keymap::parse(keymap::default_file_text(), roundtrip, problems);
    check(problems.empty() && roundtrip.inputs[keymap::Circle] == h.config.inputs[keymap::Circle] &&
          roundtrip.inputs[keymap::Cross] == h.config.inputs[keymap::Cross], "new_keys_ini_matches_desktop_defaults");
    check(keymap::defaults().inputs[keymap::Cross][0] == SDL_SCANCODE_SPACE, "upstream_raw_defaults_remain_available");
    auto stock = keymap::defaults();
    stock.mouse_invert = 2;
    check(keymap::upgrade_stock_desktop(stock) && stock.inputs[keymap::Circle] == h.config.inputs[keymap::Circle] && stock.mouse_invert == 2,
          "complete_legacy_stock_upgraded_in_memory_without_other_setting_changes");
    auto custom = keymap::defaults(); custom.inputs[keymap::Square] = {SDL_SCANCODE_Z};
    check(!keymap::upgrade_stock_desktop(custom) && custom.inputs[keymap::Cross] == keymap::defaults().inputs[keymap::Cross],
          "any_custom_binding_prevents_legacy_stock_upgrade");
    desktop_input::Surface s{};
    s.kind = desktop_input::SurfaceKind::dialogue; s.generation = 55; s.frame = h.frame;
    s.can_advance = s.can_cancel = true;
    desktop_input::pointer_bridge().publish(s);
    h.mouse(480, 400);
    check(h.sample() == circle, "dialogue_LMB_is_Circle_not_Square");
    ++h.frame; check(h.sample() == 0, "held_dialogue_mouse_does_not_auto_advance");
    h.mouse(480, 400, SDL_BUTTON_LEFT, false);
    s.frame = h.frame; desktop_input::pointer_bridge().publish(s);
    h.mouse(480, 400, SDL_BUTTON_RIGHT);
    check(h.sample() == cross, "dialogue_RMB_is_Cross_not_Triangle");
    ++s.generation; desktop_input::pointer_bridge().publish(s);
    check(h.sample() == 0, "dialogue_generation_change_cancels_unconsumed_pulse");
    h.reset(); s.frame = h.frame; desktop_input::pointer_bridge().publish(s);
    h.mouse(10, 300); check(h.sample() == 0, "letterbox_bar_click_rejected");
    h.mouse(10, 300, SDL_BUTTON_LEFT, false);
    h.mouse(480, 400, SDL_BUTTON_LEFT, true, SDL_GetWindowID(h.window) + 999);
    check(h.sample() == 0, "foreign_window_mouse_rejected");
    h.focus(false); h.mouse(480, 400); check(h.sample() == 0, "unfocused_mouse_rejected");
    h.reset(); s.frame = h.frame - 3; desktop_input::pointer_bridge().publish(s);
    h.mouse(480, 400); check(h.sample() == 0, "stale_UI_surface_fails_closed_without_raw_button_fallback");
    h.reset(); s.kind = desktop_input::SurfaceKind::menu; s.frame = h.frame; s.generation = 90;
    desktop_input::pointer_bridge().publish(s);
    h.mouse(300, 200);
    desktop_input::PointerCommand cmd{};
    check(h.sample() == 0 && desktop_input::pointer_bridge().take(h.frame, 90, cmd) && cmd.x > 0 && cmd.x < 32768 &&
          cmd.action == desktop_input::PointerAction::activate, "menu_click_transports_viewport_coordinates_without_guessing_selection");
    h.mouse(300, 200, SDL_BUTTON_LEFT, false); h.mouse(300, 200);
    s.generation = 91; desktop_input::pointer_bridge().publish(s);
    check(!desktop_input::pointer_bridge().take(h.frame, 91, cmd), "new_menu_generation_discards_stale_commands");
    h.mouse(300, 200, SDL_BUTTON_LEFT, false); h.mouse(300, 200);
    check(!desktop_input::pointer_bridge().take(h.frame, 92, cmd), "wrong_consumer_generation_refuses_command");
    for (int i = 0; i < 20; ++i) {
        h.mouse(300, 200, SDL_BUTTON_LEFT, false); h.mouse(300, 200);
    }
    int queued = 0;
    while (desktop_input::pointer_bridge().take(h.frame, 91, cmd)) ++queued;
    check(queued == 16 && h.sample() == 0, "pointer_queue_overflow_bounded_and_no_pad_leak");
    h.mouse(300, 200, SDL_BUTTON_LEFT, false); h.mouse(300, 200);
    h.focus(false); h.focus(true);
    check(!desktop_input::pointer_bridge().take(h.frame, 91, cmd), "focus_loss_discards_pending_pointer_queue");
    h.reset(); h.mouse(480, 200); check(h.sample() == 0, "unknown_native_UI_has_no_global_mouse_confirm_or_action");
    h.reset(); h.key(SDL_SCANCODE_Z, true); check(h.sample() == square, "desktop_Square_remains_available_on_physical_Z");
    h.reset(); h.key(SDL_SCANCODE_T, true); check(h.sample() == (1u << 12), "desktop_Triangle_remains_available_on_physical_T");
    h.reset();
    const int device = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER, SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
    check(device >= 0 && SDL_IsGameController(device), "SDL_virtual_gamepad_available");
    SDL_GameController *pad = SDL_GameControllerOpen(device);
    if (!pad) throw std::runtime_error(SDL_GetError());
    SDL_JoystickSetVirtualButton(SDL_GameControllerGetJoystick(pad), SDL_CONTROLLER_BUTTON_A, 1);
    h.drain(); SDL_GameControllerUpdate();
    check(SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_A) == 1 && h.sample() == 0, "gamepad_input_unmodified_and_not_reinterpreted_as_keyboard");
    SDL_GameControllerClose(pad); SDL_JoystickDetachVirtual(device);
}
void snapshot_cases(const std::filesystem::path &folder) {
    const auto path = folder / L"native snapshot \u0442\u0435\u0441\u0442.ppm";
    const auto u8 = path.u8string(); const std::string target(u8.begin(), u8.end());
    std::uint32_t width = 0, height = 0;
    std::string error;
    bool called = false;
    const auto reader = [&](std::vector<std::uint32_t> &pixels, std::uint32_t &w, std::uint32_t &h) {
        called = true; w = h = 2; pixels = {0xff0000ff, 0xff00ff00, 0xffff0000, 0xffffffff}; return true;
    };
    check(native_snapshot::capture(target, false, reader, error, width, height) && called && width == 2 && height == 2,
          "snapshot_native_adapter_writes_exclusive_UTF8_P6");
    const auto read = [&] { std::ifstream in(path, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
    const auto bytes = read();
    const std::string expected = std::string("P6\n2 2\n255\n") + std::string("\xff\0\0\0\xff\0\0\0\xff\xff\xff\xff",12);
    check(bytes == expected, "snapshot_exact_P6_RGB_channel_order_and_payload");
    check(!native_snapshot::capture(target, false, reader, error, width, height) && read() == bytes,
          "snapshot_never_overwrites_existing_target");
    called = false;
    check(!native_snapshot::capture(target + ".external", true, reader, error, width, height) && !called &&
          !std::filesystem::exists(path.native()+L".external"), "snapshot_external_GS_refused_without_fake_readback");
    check(!native_snapshot::capture("relative.ppm", false, reader, error, width, height) && !called,
          "snapshot_relative_path_rejected_before_adapter");
    auto absent = folder / L"absent-parent" / L"frame.ppm"; const auto au8 = absent.u8string();
    check(!native_snapshot::capture(std::string(au8.begin(),au8.end()), false, reader, error, width, height) && !called,
          "snapshot_missing_parent_rejected_without_mkdir");
    check(!native_snapshot::capture(std::string("C:\\invalid-")+char(0xff)+".ppm", false, reader, error, width, height) && !called,
          "snapshot_invalid_UTF8_refused");
    const auto fail = [](std::vector<std::uint32_t> &, std::uint32_t &, std::uint32_t &) { return false; };
    check(!native_snapshot::capture(target+".adapter-fail", false, fail, error, width, height) &&
          !std::filesystem::exists(path.native()+L".adapter-fail"), "snapshot_adapter_failure_does_not_create_zero_image");
    const auto empty = [](std::vector<std::uint32_t> &, std::uint32_t &, std::uint32_t &) { return true; };
    check(!native_snapshot::capture(target+".empty", false, empty, error, width, height) &&
          !std::filesystem::exists(path.native()+L".empty"), "snapshot_empty_success_refused");
}
int worker(const wchar_t *report) {
    std::string failure;
    try { cases(); snapshot_cases(std::filesystem::path(report).parent_path()); } catch (const std::exception &e) { failure = e.what(); }
    std::FILE *out = _wfopen(report, L"wb");
    if (!out) return 7;
    std::fprintf(out, "{\"schema\":1,\"game_launched\":false,\"private_desktop\":true,\"status\":\"%s\",\"cases\":[", failure.empty()?"passed":"failed");
    for (std::size_t i=0; i<passed.size(); ++i) std::fprintf(out, "%s\"%s\"", i?",":"", passed[i].c_str());
    std::fprintf(out, "],\"failure\":\"%s\"}\n", failure.c_str()); std::fclose(out);
    return failure.empty() ? 0 : 1;
}
} // namespace
int wmain(int argc, wchar_t **argv) {
    if (argc == 3 && std::wstring(argv[1]) == L"--worker") return worker(argv[2]);
    if (argc != 2) return 2;
    wchar_t self[32768]{}; if (!GetModuleFileNameW(nullptr, self, 32768)) return 3;
    const auto name = L"ArTonelicoInput_" + std::to_wstring(GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) return 4;
    std::wstring desktop_name = L"WinSta0\\" + name;
    std::wstring command = L"\"" + std::wstring(self) + L"\" --worker \"" + argv[1] + L"\"";
    STARTUPINFOW si{}; si.cb = sizeof si; si.lpDesktop = desktop_name.data();
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(self, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) { CloseDesktop(desktop); return 5; }
    CloseHandle(pi.hThread);
    const DWORD wait = WaitForSingleObject(pi.hProcess, 30000);
    DWORD code = 6;
    if (wait == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else { TerminateProcess(pi.hProcess, 6); WaitForSingleObject(pi.hProcess, 3000); }
    CloseHandle(pi.hProcess); CloseDesktop(desktop);
    return static_cast<int>(code);
}
