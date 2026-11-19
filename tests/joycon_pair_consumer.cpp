#include "at1_host_input.hpp"
#include "../native/at1_input_prompts.cpp"
#include <cassert>
#include <iostream>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("watch");}
std::uint8_t slow_ld8(std::uint32_t){throw std::runtime_error("slow");}
std::uint32_t slow_ld32(std::uint32_t){throw std::runtime_error("slow");}
void slow_st8(std::uint32_t,std::uint8_t){throw std::runtime_error("slow");}
void slow_st16(std::uint32_t,std::uint16_t){throw std::runtime_error("slow");}
void slow_st32(std::uint32_t,std::uint32_t){throw std::runtime_error("slow");}
void slow_st64(std::uint32_t,std::uint64_t){throw std::runtime_error("slow");}
}
int main(){
    namespace host=at1_host_input;namespace ip=ps2::at1_input_prompts;
    SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
    assert(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_GAMECONTROLLER)==0);
    SDL_VirtualJoystickDesc desc{};desc.version=SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type=SDL_JOYSTICK_TYPE_GAMECONTROLLER;desc.naxes=SDL_CONTROLLER_AXIS_MAX;
    desc.nbuttons=SDL_CONTROLLER_BUTTON_MAX;desc.vendor_id=0x057e;desc.product_id=0x2008;
    desc.name="Ar tonelico NO GAME paired Joy-Con fixture";
    desc.button_mask=(1u<<SDL_CONTROLLER_BUTTON_A)|(1u<<SDL_CONTROLLER_BUTTON_B);
    const int index=SDL_JoystickAttachVirtualEx(&desc);assert(index>=0);
    auto *pad=SDL_GameControllerOpen(index);assert(pad);
    auto *joystick=SDL_GameControllerGetJoystick(pad);assert(joystick);
    const auto id=SDL_JoystickInstanceID(joystick);
    // SDL itself classifies the virtual device's real VID/PID metadata. This
    // tests production GetType -> family -> Activity, not a hand-fed type enum.
    assert(SDL_GameControllerGetType(pad)==SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR);
    auto keys=keymap::defaults();host::publish(keys);host::Activity activity;
    desktop_input::Snapshot accepted;unsigned accepted_events=0;
    for(bool labels:{true,false}){
        SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS,labels?"1":"0");
        const auto family=host::family(SDL_GameControllerGetType(pad),
            SDL_GetHintBoolean(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS,SDL_TRUE));
        for(auto button:{SDL_CONTROLLER_BUTTON_A,SDL_CONTROLLER_BUTTON_B}){
            SDL_Event event{};while(SDL_PollEvent(&event)){}
            ip::accepted_input(ip::Device::keyboard_mouse);
            assert(SDL_JoystickSetVirtualButton(joystick,button,1)==0);SDL_JoystickUpdate();
            assert(SDL_GameControllerGetButton(pad,button));
            bool seen=false;
            while(SDL_PollEvent(&event))if(event.type==SDL_CONTROLLERBUTTONDOWN&&event.cbutton.which==id){
                activity.event(event,keys,accepted,id,family,true);seen=true;++accepted_events;
            }
            assert(seen && ip::snapshot().device==family);
            const auto mask=host::pad_mask(button);assert(mask==(button==SDL_CONTROLLER_BUTTON_A?8192:16384));
            const unsigned prompt=mask==8192?0:1;
            const auto legend=ip::label(ip::snapshot(),prompt);
            assert(legend.mark==ip::Mark::letter);
            const auto expected=labels?(prompt?"B":"A"):(prompt?"A":"B");
            assert(legend.text==expected && ip::drawable(legend) && !ip::rectangles(legend).empty());
            SDL_JoystickSetVirtualButton(joystick,button,0);SDL_JoystickUpdate();
        }
    }
    // A keyboard action takes ownership again; a detached pair leaves no stale
    // Nintendo prompt. Singles/unknown devices still refuse guessed symbols.
    SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.scancode=SDL_SCANCODE_RETURN;
    accepted.set(SDL_SCANCODE_RETURN);activity.event(key,keys,accepted,id,ip::Device::nintendo_labels,true);
    assert(ip::snapshot().device==ip::Device::keyboard_mouse && ip::label(ip::snapshot(),0).mark==ip::Mark::enter);
    assert(host::family(SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT)==ip::Device::unknown_pad);
    assert(host::family(SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT)==ip::Device::unknown_pad);
    ip::accepted_input(ip::Device::nintendo_labels);activity.disconnected();
    assert(ip::snapshot().device==ip::Device::keyboard_mouse);
    SDL_GameControllerClose(pad);SDL_JoystickDetachVirtual(index);SDL_Quit();
    std::cout<<"PASS SDL paired Joy-Con identity -> SDL button event -> native prompt family/geometry, "<<accepted_events<<" accepted events; no physical hardware/game claim\n";
}
