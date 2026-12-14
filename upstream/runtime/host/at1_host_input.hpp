#pragma once
// Ar tonelico semantic actions and prompts use keymap's single PC profile.
#include "desktop_input.hpp"
#include "input_dispatcher.hpp"
#include "ps2/system.hpp"
#include "at1_input_prompts.hpp"
#include "at1_input_lifecycle.hpp"
#include <algorithm>
#include <cctype>

namespace at1_host_input {
namespace prompts=ps2::at1_input_prompts;
inline void connect_desktop(desktop_input::State &desktop, const keymap::Config &keys,
                            InputDispatcher &dispatcher) {
    desktop_input::pointer_bridge().set_event_sink([&dispatcher](const desktop_input::PointerDispatch &command) {
        dispatcher.pointer(command, SDL_GetTicks());
    });
    using Change=desktop_input::State::Change;
    desktop.set_event_sink([&keys, &dispatcher](int input, Change change,unsigned count) {
        const auto environment = desktop_input::pointer_bridge().environment();
        auto &keyboard = desktop_input::keyboard_navigation();
        const auto ticks = SDL_GetTicks();
        if(!dispatcher.set_menu_navigation(keys, keyboard.active(ps2::frames_run(), environment), ticks))return false;
        if (input == SDL_SCANCODE_ESCAPE) {
            if (change==Change::press && !ps2::native_input_replaying() && !keyboard.request_settings_finish(environment))
                return dispatcher.cancel_game_menu(ticks);
            return true;
        }
        if(change!=Change::tap)return dispatcher.desktop(keys,input,change==Change::press,ticks);
        for(unsigned n=0;n<count;++n)
            if(!dispatcher.desktop(keys,input,true,ticks) || !dispatcher.desktop(keys,input,false,ticks))return false;
        return true;
    }, [&dispatcher] { dispatcher.revoke(Source::pointer, 0); });
}
// Change only the requested bindings. Preserve all unrelated lines, including
// bindings edited externally while the game is running.
inline std::string edited_file_text(const std::string &text,const keymap::Config &effective,
                                    const std::vector<int> &changed) {
    auto out=text;
    for(int a:changed)out=keymap::with_inputs(out,a,effective.inputs[a]);
    return out;
}
inline prompts::Label key_label(const keymap::Config &c,int action) {
    // Display the actual first bound input, not a hardcoded action synonym.
    if(c.inputs[action].empty())return {};
    const auto input=c.inputs[action].front();std::string s;
    auto mark=prompts::Mark::keycap;
    switch(input) {
    case SDL_SCANCODE_RETURN:s="ENTER";mark=prompts::Mark::enter;break;
    case SDL_SCANCODE_SPACE:s="SPACE";mark=prompts::Mark::space;break;
    case SDL_SCANCODE_TAB:s="TAB";mark=prompts::Mark::tab;break;
    case SDL_SCANCODE_KP_ENTER:s="KPENT";break;
    case SDL_SCANCODE_KP_0:s="KP0";break;
    case SDL_SCANCODE_KP_1:case SDL_SCANCODE_KP_2:case SDL_SCANCODE_KP_3:
    case SDL_SCANCODE_KP_4:case SDL_SCANCODE_KP_5:case SDL_SCANCODE_KP_6:
    case SDL_SCANCODE_KP_7:case SDL_SCANCODE_KP_8:case SDL_SCANCODE_KP_9:
        s="KP"+std::to_string(1+input-SDL_SCANCODE_KP_1);break;
    case SDL_SCANCODE_KP_PLUS:s="KP+";break;
    case SDL_SCANCODE_KP_MINUS:s="KP-";break;
    case SDL_SCANCODE_KP_DIVIDE:s="KP/";break;
    case SDL_SCANCODE_KP_MULTIPLY:s="KP*";break;
    case SDL_SCANCODE_KP_PERIOD:s="KP.";break;
    case SDL_SCANCODE_BACKSPACE:s="BKSP";mark=prompts::Mark::backspace;break;
    case SDL_SCANCODE_ESCAPE:s="ESC";break;
    case SDL_SCANCODE_LSHIFT:s="LSHIFT";mark=prompts::Mark::shift;break;
    case SDL_SCANCODE_RSHIFT:s="RSHIFT";mark=prompts::Mark::shift;break;
    case SDL_SCANCODE_LCTRL:s="LCTRL";break;
    case SDL_SCANCODE_RCTRL:s="RCTRL";break;
    // Use recognizable labels that fit the original icon. SDL's full names
    // can be wider than the rasterizer accepts, despite being valid bindings.
    case SDL_SCANCODE_LALT:s="LALT";break;
    case SDL_SCANCODE_RALT:s="RALT";break;
    case SDL_SCANCODE_PAGEUP:s="PGUP";break;
    case SDL_SCANCODE_PAGEDOWN:s="PGDN";break;
    case SDL_SCANCODE_DELETE:s="DEL";break;
    case SDL_SCANCODE_INSERT:s="INS";break;
    case SDL_SCANCODE_CAPSLOCK:s="CAPS";break;
    case SDL_SCANCODE_NUMLOCKCLEAR:s="NUMLK";break;
    case SDL_SCANCODE_SCROLLLOCK:s="SCRLK";break;
    case SDL_SCANCODE_PRINTSCREEN:s="PRTSC";break;
    case keymap::kMouseLeft:s="M1";mark=prompts::Mark::mouse_left;break;
    case keymap::kMouseMiddle:s="M3";mark=prompts::Mark::mouse_middle;break;
    case keymap::kMouseRight:s="M2";mark=prompts::Mark::mouse_right;break;
    case keymap::kMouseX1:s="MX1";mark=prompts::Mark::mouse_x1;break;
    case keymap::kMouseX2:s="MX2";mark=prompts::Mark::mouse_x2;break;
    case keymap::kWheelUp:s="WUP";mark=prompts::Mark::wheel_up;break;
    case keymap::kWheelDown:s="WDOWN";mark=prompts::Mark::wheel_down;break;
    default:s=keymap::input_name(input);for(auto &ch:s)ch=char(std::toupper(static_cast<unsigned char>(ch)));break;
    }
    return {mark,s}; // exact binding; rasterizer refuses unknown/overlong names
}
inline void publish(const keymap::Config &c) {
    auto confirm=key_label(c,keymap::Circle);
    const auto title=prompts::title_key(confirm.text);
    prompts::title_keyboard.store(title ? title : prompts::title_key(key_label(c,keymap::Start).text),
                                  std::memory_order_relaxed);
    prompts::publish_bindings({std::move(confirm),key_label(c,keymap::Cross),
                               key_label(c,keymap::Square),key_label(c,keymap::Triangle)});
}
// One canonical SDL logical mapping, shared by polling and prompt consequence
// tests: JP game's Circle is confirm; a modern SDL A/Cross must produce Circle.
inline std::uint16_t pad_mask(SDL_GameControllerButton b) {
    switch(b){
    case SDL_CONTROLLER_BUTTON_A:return 1u<<13;
    case SDL_CONTROLLER_BUTTON_B:return 1u<<14;
    case SDL_CONTROLLER_BUTTON_X:return 1u<<15;
    case SDL_CONTROLLER_BUTTON_Y:return 1u<<12;
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:return 1u<<10;
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:return 1u<<11;
    case SDL_CONTROLLER_BUTTON_LEFTSTICK:return 1u<<1;
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK:return 1u<<2;
    case SDL_CONTROLLER_BUTTON_BACK:return 1u<<0;
    case SDL_CONTROLLER_BUTTON_START:return 1u<<3;
    case SDL_CONTROLLER_BUTTON_DPAD_UP:return 1u<<4;
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:return 1u<<6;
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:return 1u<<7;
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:return 1u<<5;
    default:return 0;
    }
}
inline prompts::Device family(SDL_GameControllerType t,bool labels=true) {
    switch(t){
    case SDL_CONTROLLER_TYPE_XBOX360:case SDL_CONTROLLER_TYPE_XBOXONE:return prompts::Device::xbox;
    case SDL_CONTROLLER_TYPE_PS3:case SDL_CONTROLLER_TYPE_PS4:case SDL_CONTROLLER_TYPE_PS5:return prompts::Device::playstation;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
    // SDL combines both Joy-Cons through the Switch driver's button-label
    // remapper. Singles deliberately retain fallback: rotated/vertical modes
    // have different printed controls and are not interchangeable with a pair.
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return labels?prompts::Device::nintendo_labels:prompts::Device::nintendo_position;
    default:return prompts::Device::unknown_pad;
    }
}
using PortGate = ::at1::input::PortGate;
// Only called under the authenticated, render-acknowledged menu lease. Keep
// held inputs and original game repeat timing; do not inject OS repeat pulses.
inline std::uint16_t menu_keyboard_buttons(desktop_input::ActionSnapshot actions) {
    actions.down=(actions.down.to_ulong()&~desktop_input::ActionSnapshot::dpad)|actions.menu_directions();
    return desktop_input::project_source_pad(actions);
}
inline bool neutral(std::uint16_t pressed, std::uint8_t lx, std::uint8_t ly,
                    std::uint8_t rx, std::uint8_t ry) {
    // Same ~8000 raw-axis neutral band as prompt hysteresis, not exact
    // center: real sticks jitter and rarely rest at precisely 32768/256.
    const auto centered=[](std::uint8_t v) { return v >= 97 && v <= 159; };
    return !pressed && centered(lx) && centered(ly) && centered(rx) && centered(ry);
}
class Activity {
public:
    // Digital device activity belongs to the ordered InputDispatcher consumer.
    // Only continuous motion, which has no digital edge, is observed here.
    void motion(const SDL_Event &e,SDL_JoystickID port0,
                prompts::Device kind,bool allowed) {
        if(!allowed)return;
        if(e.type==SDL_CONTROLLERAXISMOTION && e.caxis.which==port0 && e.caxis.axis<SDL_CONTROLLER_AXIS_MAX) {
            const auto a=e.caxis.axis;const int value=e.caxis.value;
            // A held stick cannot steal active-device prompts after a digital
            // action; only crossing the deflection band or reversing can.
            int side=value>16000?1:(a<SDL_CONTROLLER_AXIS_TRIGGERLEFT && value<-16000?-1:0);
            if(!side && std::abs(value)<8000)axis_side_[a]=0;
            if(side && side!=axis_side_[a]){
                axis_side_[a]=side;
                desktop_input::pointer_bridge().cancel_hover();
                prompts::accepted_input(kind);
            }
        }
    }
    void rearm_motion() { axis_side_={}; }
    void disconnected() {
        rearm_motion();
        // Port 0 disappeared: only the PC controls remain usable. Connecting an
        // idle replacement does not steal mode; its first accepted action does.
        prompts::accepted_input(prompts::Device::keyboard_mouse);
    }
private:
    std::array<int,SDL_CONTROLLER_AXIS_MAX> axis_side_{};
};
}
