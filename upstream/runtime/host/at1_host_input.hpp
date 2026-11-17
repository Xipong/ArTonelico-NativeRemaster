#pragma once
// Ar tonelico-specific semantic profile layered on the existing keymap owner.
// Keep keymap's frozen stock profiles intact for exact whole-map migration.
#include "desktop_input.hpp"
#include "at1_input_prompts.hpp"
#include <algorithm>
#include <cctype>

namespace at1_host_input {
namespace prompts=ps2::at1_input_prompts;
inline keymap::Config defaults() {
    auto c=keymap::desktop_defaults();
    c.inputs[keymap::Cross]={SDL_SCANCODE_ESCAPE,SDL_SCANCODE_BACKSPACE};
    c.inputs[keymap::Triangle]={SDL_SCANCODE_TAB,SDL_SCANCODE_T};
    c.inputs[keymap::Start]={SDL_SCANCODE_P};
    c.inputs[keymap::Select]={SDL_SCANCODE_F3};
    return c;
}
inline bool same_inputs(const keymap::Config &a,const keymap::Config &b) {
    for(int i=0;i<keymap::ActionCount;++i)if(a.inputs[i]!=b.inputs[i])return false;
    return true;
}
inline bool upgrade_stock(keymap::Config &c) {
    if(!same_inputs(c,keymap::defaults()) && !same_inputs(c,keymap::desktop_defaults()))return false;
    const auto replacement=defaults();
    for(int i=0;i<keymap::ActionCount;++i)c.inputs[i]=replacement.inputs[i];
    return true; // settings retained, existing file NEVER rewritten
}
inline std::string default_file_text() {
    auto text=keymap::default_file_text();const auto c=defaults();
    for(int i=0;i<keymap::ActionCount;++i)text=keymap::with_inputs(text,i,c.inputs[i]);
    return text;
}
// An explicit binding edit settles a legacy whole-map migration. Otherwise a
// single edited line would make the next load reject migration and silently
// revert every unedited gameplay binding. Ordinary custom files retain all
// unrelated lines, including edits made externally while the game is running.
inline std::string edited_file_text(const std::string &text,const keymap::Config &effective,
                                    const std::vector<int> &changed) {
    auto disk=defaults();std::vector<std::string> problems;keymap::parse(text,disk,problems);
    const bool migrated=problems.empty() && upgrade_stock(disk);
    auto out=text;
    if(migrated)for(int a=0;a<keymap::ActionCount;++a)out=keymap::with_inputs(out,a,effective.inputs[a]);
    else for(int a:changed)out=keymap::with_inputs(out,a,effective.inputs[a]);
    return out;
}
// Public Ar tonelico controls expose physical pad actions only. The two
// upstream synthetic Roll/Rage macros remain loadable and debug-editable.
inline constexpr int public_action_count=keymap::Select+1;
inline void restore(keymap::Config &c,std::vector<int> &changed,int count=keymap::kChangeableCount) {
    const auto d=defaults();changed.clear();
    for(int i=0;i<std::clamp(count,0,keymap::kChangeableCount);++i)if(c.inputs[i]!=d.inputs[i]){c.inputs[i]=d.inputs[i];changed.push_back(i);}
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
    case SDL_SCANCODE_BACKSPACE:s="BKSP";mark=prompts::Mark::backspace;break;
    case SDL_SCANCODE_ESCAPE:s="ESC";break;
    case SDL_SCANCODE_LSHIFT:s="LSHIFT";mark=prompts::Mark::shift;break;
    case SDL_SCANCODE_RSHIFT:s="RSHIFT";mark=prompts::Mark::shift;break;
    case SDL_SCANCODE_LCTRL:s="LCTRL";break;
    case SDL_SCANCODE_RCTRL:s="RCTRL";break;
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
    prompts::publish_bindings({key_label(c,keymap::Circle),key_label(c,keymap::Cross)});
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
#if SDL_VERSION_ATLEAST(2, 24, 0)
    // SDL combines both Joy-Cons through the Switch driver's button-label
    // remapper. Singles deliberately retain fallback: rotated/vertical modes
    // have different printed controls and are not interchangeable with a pair.
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
#endif
        return labels?prompts::Device::nintendo_labels:prompts::Device::nintendo_position;
    default:return prompts::Device::unknown_pad;
    }
}
// Each physical controller lifetime owns its deferred Select state. A detached
// pad must never leave an 80 ms tap or 300 ms hold for its replacement.
class SelectGate {
public:
    bool poll(bool select, bool start, std::uint32_t now) {
        bool held = false;
        if (select) {
            if (!down_) { since_ = now; down_ = true; }
            if (start) combo_ = true;
            held = !combo_ && std::uint32_t(now - since_) >= 300;
        } else {
            if (down_ && !combo_) { tap_at_ = now; tapping_ = true; }
            down_ = combo_ = false;
        }
        if (tapping_ && std::uint32_t(now - tap_at_) >= 80) tapping_ = false;
        // A new Select+Start combo cancels any previous pending short tap too.
        if (combo_) tapping_ = false;
        return held || tapping_;
    }
    void reset() { *this = {}; }
private:
    std::uint32_t since_{}, tap_at_{};
    bool down_{}, combo_{}, tapping_{};
};
// Only called under the authenticated, render-acknowledged menu lease. Keep
// held inputs and original game repeat timing; do not inject OS repeat pulses.
inline std::uint16_t menu_keyboard_buttons(const keymap::Config &config,const desktop_input::Snapshot &state) {
    const auto down=[&](int action){return desktop_input::action_down(config,state,action);};
    auto buttons=desktop_input::buttons(config,state);
    buttons&=~std::uint16_t((1u<<4)|(1u<<5)|(1u<<6)|(1u<<7));
    const int x=int(down(keymap::DpadRight)||down(keymap::LeftRight))-int(down(keymap::DpadLeft)||down(keymap::LeftLeft));
    const int y=int(down(keymap::DpadDown)||down(keymap::LeftDown))-int(down(keymap::DpadUp)||down(keymap::LeftUp));
    if(x)buttons|=1u<<(x>0?5:7);
    if(y)buttons|=1u<<(y>0?6:4);
    return buttons;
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
    // Called AFTER State::handle and the menu/focus/blocked-input guards. Raw
    // clicks, connection events, repeat keys and neutral jitter don't select a UI.
    void event(const SDL_Event &e,const keymap::Config &c,const desktop_input::Snapshot &accepted,
               SDL_JoystickID port0,prompts::Device kind,bool allowed,const desktop_input::Snapshot &before={}) {
        if(!allowed)return;
        if((e.type==SDL_KEYDOWN && !e.key.repeat)||e.type==SDL_MOUSEBUTTONDOWN||e.type==SDL_MOUSEWHEEL) {
            bool meaningful=false;
            if(e.type==SDL_KEYDOWN || e.type==SDL_MOUSEBUTTONDOWN) {
                int input=e.type==SDL_KEYDOWN?int(e.key.keysym.scancode):desktop_input::mouse_input(e.button.button);
                if(input>0 && input<desktop_input::kInputCount && accepted.test(input))
                    for(int a=0;a<=keymap::Rage;++a)
                        if(std::find(c.inputs[a].begin(),c.inputs[a].end(),input)!=c.inputs[a].end())meaningful=true;
                if(e.type==SDL_MOUSEBUTTONDOWN && ((accepted.test(desktop_input::kPointerConfirm)&&!before.test(desktop_input::kPointerConfirm)) ||
                    (accepted.test(desktop_input::kPointerCancel)&&!before.test(desktop_input::kPointerCancel))))meaningful=true;
            } else {
                for(int input:{keymap::kWheelUp,keymap::kWheelDown})if(accepted.test(input))
                    for(int a=0;a<=keymap::Rage;++a)if(std::find(c.inputs[a].begin(),c.inputs[a].end(),input)!=c.inputs[a].end())meaningful=true;
            }
            if(meaningful)prompts::accepted_input(prompts::Device::keyboard_mouse);
        } else if(e.type==SDL_MOUSEMOTION && c.mouse_stick && (e.motion.xrel||e.motion.yrel)) {
            prompts::accepted_input(prompts::Device::keyboard_mouse);
        } else if(e.type==SDL_CONTROLLERBUTTONDOWN && e.cbutton.which==port0 && pad_mask(SDL_GameControllerButton(e.cbutton.button)) && e.cbutton.button!=SDL_CONTROLLER_BUTTON_BACK) {
            prompts::accepted_input(kind);
        } else if(e.type==SDL_CONTROLLERAXISMOTION && e.caxis.which==port0 && e.caxis.axis<SDL_CONTROLLER_AXIS_MAX) {
            const auto a=e.caxis.axis;const int value=e.caxis.value;
            // Hysteresis: only entering a meaningful deflection from neutral or
            // changing direction switches device. A held stick cannot steal it
            // back after a keyboard press; small idle drift never selects a pad.
            int side=value>16000?1:(a<SDL_CONTROLLER_AXIS_TRIGGERLEFT && value<-16000?-1:0);
            if(!side && std::abs(value)<8000)axis_side_[a]=0;
            if(side && side!=axis_side_[a]){axis_side_[a]=side;prompts::accepted_input(kind);}
        }
    }
    void select_delivered(bool down,prompts::Device kind,bool allowed) {
        if(allowed && down && !select_down_)prompts::accepted_input(kind);
        select_down_=down;
    }
    void disconnected() {
        axis_side_={}; select_down_=false;
        // Port 0 disappeared: only the PC controls remain usable. Connecting an
        // idle replacement does not steal mode; its first accepted action does.
        prompts::accepted_input(prompts::Device::keyboard_mouse);
    }
private:
    std::array<int,SDL_CONTROLLER_AXIS_MAX> axis_side_{};
    bool select_down_{};
};
}
