#include "at1_host_input.hpp"
#include "controller_button_state.hpp"
#include "input_dispatcher.hpp"
#include "../../native/at1_input_prompts.cpp"
#include "../native_prompt_draw_capture.hpp"
#include <cassert>
#include <iostream>
namespace ps2 {
// The real action timeline is the game boundary; no simulation or renderer runs.
at1::input::Timeline<> input;
std::uint64_t frames_run(){return 1;}
bool native_input_replaying(){return false;}
void submit_native_input(at1::input::Event event){input.submit(event);}
void revoke_native_input(at1::input::Source source,int port){input.revoke(source,unsigned(port));}
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
std::uint8_t slow_ld8(std::uint32_t){throw std::runtime_error("slow");}
std::uint32_t slow_ld32(std::uint32_t){throw std::runtime_error("slow");}
void slow_st8(std::uint32_t,std::uint8_t){throw std::runtime_error("slow");}
void slow_st16(std::uint32_t,std::uint16_t){throw std::runtime_error("slow");}
void slow_st32(std::uint32_t,std::uint32_t){throw std::runtime_error("slow");}
void slow_st64(std::uint32_t,std::uint64_t){throw std::runtime_error("slow");}
}
at1_host_input::InputDispatcher g_input_dispatcher;
at1_host_input::ControllerButtons g_pad_buttons[2];
at1_host_input::PortGate g_port_gate[2],g_connection_gate[2];
std::uint16_t g_pad_triggers[2]{};
SDL_GameController *g_pads[2]{};
desktop_input::State g_desktop;
keymap::Config g_keys;
void native_menu_action(const at1_host_input::RoutedAction&){throw std::runtime_error("unexpected PC menu");}
// Exact window.cpp producer and consumer, inserted by the runner. Physical
// connection/focus are already admitted; the quick menu is outside this fixture.
#include "joycon-host.inc"

namespace {
using PromptPixels=std::array<bool,20*22>;

// Stand in for the stock text object and control descriptors. The production
// scope resolves the accepted device, then emits the actual glyph through the
// native screen consumer.
PromptPixels draw_prompt(unsigned action) {
    using namespace ps2;
    namespace ip=at1_input_prompts;
    constexpr std::uint32_t text=0x1600000,object=0x1610000,context=0x1620000,stack=0x1e00000;
    constexpr unsigned char footer[]{0x8c,0x88,0x92,0xe8,'I','M','0','0',0x81,0x40,
        0x96,0xdf,0x82,0xe9,'I','M','0','1',0}; // 決定 IM00 / 戻る IM01
    constexpr std::array<std::uint32_t,2> descriptors{0x413430,0x413458};
    st32(0x132af0,0x27bdf780);st32(0x13233c,0x27bdf790);st32(0x133400,0x3c0f0080);
    for(unsigned i=0;i<descriptors.size();++i) {
        st32(0x58dfc8+i*4,descriptors[i]);st16(descriptors[i]+10,20);st16(descriptors[i]+12,22);
    }
    std::copy(std::begin(footer),std::end(footer),g_ram+text);
    st32(object,text);st32(context+36,text+(action?14:4));
    Cpu cpu{};
    cpu.r[28].w[0]=0xa7ea70;cpu.r[29].w[0]=stack;cpu.r[5].w[0]=object;
    ip::observe(cpu,0x13233c,{text,footer});
    cpu.r[29].w[0]-=2496;cpu.r[20].w[0]=object;cpu.r[17].w[0]=context;
    cpu.r[23].w[0]=descriptors[action];cpu.r[21].w[0]=320;cpu.r[18].w[0]=352;cpu.r[2].d[0]=0x80000000;
    screen_source::submit.store(native_prompt_capture::receive);
    native_prompt_capture::spans.clear();
    assert(ip::observe(cpu,0x133400));
    cpu.r[29].w[0]=stack-2160;cpu.r[16].w[0]=object;ip::observe(cpu,0x1324fc);

    PromptPixels pixels{};
    for(const auto &span:native_prompt_capture::spans) {
        const auto x0=(span[0]+15)/16,y0=(span[1]+15)/16,x1=(span[4]+15)/16,y1=(span[5]+15)/16;
        assert(x0<=x1&&x1<=20&&y0<=y1&&y1<=22);
        for(auto y=y0;y<y1;++y)for(auto x=x0;x<x1;++x)pixels[y*20+x]=true;
    }
    assert(std::any_of(pixels.begin(),pixels.end(),[](bool lit){return lit;}));
    return pixels;
}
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
    g_pads[0]=pad;
    auto *joystick=SDL_GameControllerGetJoystick(pad);assert(joystick);
    const auto id=SDL_JoystickInstanceID(joystick);
    // SDL itself classifies the virtual device's real VID/PID metadata. This
    // tests production GetType -> ordered actions -> native prompts.
    assert(SDL_GameControllerGetType(pad)==SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR);
    g_keys=keymap::defaults();host::publish(g_keys);host::Activity activity;
    const auto keyboard_prompt=draw_prompt(0);
    unsigned accepted_events=0;
    std::array<std::array<PromptPixels,2>,2> visible_prompts{};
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
                controller_button_event(event,true);seen=true;++accepted_events;
            }
            assert(seen && ip::snapshot().device==ip::Device::keyboard_mouse);
            drain_native_actions(); // only accepted, consumed presses own prompt activity
            assert(seen && ip::snapshot().device==family);
            const auto mask=host::pad_mask(button);assert(mask==(button==SDL_CONTROLLER_BUTTON_A?8192:16384));
            const auto down=ps2::input.latch();assert(down.count==1 && down.buttons(0)==mask);
            const unsigned prompt=mask==8192?0:1;
            const auto legend=ip::label(ip::snapshot(),prompt);
            const auto expected=labels?(prompt?"B":"A"):(prompt?"A":"B");
            assert(legend.text==expected);
            visible_prompts[labels?0:1][prompt]=draw_prompt(prompt);
            assert(SDL_JoystickSetVirtualButton(joystick,button,0)==0);SDL_JoystickUpdate();
            bool released=false;
            while(SDL_PollEvent(&event))if(event.type==SDL_CONTROLLERBUTTONUP&&event.cbutton.which==id){
                controller_button_event(event,true);released=true;
            }
            assert(released);drain_native_actions();
            const auto up=ps2::input.latch();assert(up.count==1 && !up.buttons(0));
            assert(ip::snapshot().device==family);
        }
    }
    // Printed labels and positional mode must actually swap the two visible
    // glyphs. A missing or identical A/B bitmap would be indistinguishable.
    assert(visible_prompts[0][0]!=visible_prompts[0][1]);
    assert(visible_prompts[0][0]==visible_prompts[1][1]);
    assert(visible_prompts[0][1]==visible_prompts[1][0]);
    // A keyboard action takes ownership again; a detached pair leaves no stale
    // Nintendo prompt. Singles/unknown devices still refuse guessed symbols.
    auto *window=SDL_CreateWindow("NO GAME Joy-Con prompts",0,0,640,448,0);assert(window);
    g_desktop.bind(window);g_desktop.set_focus(true);
    at1_host_input::connect_desktop(g_desktop, g_keys, g_input_dispatcher);
    SDL_Event key{};key.type=SDL_KEYDOWN;key.key.windowID=SDL_GetWindowID(window);key.key.keysym.scancode=SDL_SCANCODE_RETURN;
    const auto before=ip::snapshot().device;
    g_desktop.handle(key,true,false,ps2::frames_run());assert(ip::snapshot().device==before);
    drain_native_actions();assert(ps2::input.latch().buttons(0)==8192);
    assert(ip::snapshot().device==ip::Device::keyboard_mouse && draw_prompt(0)==keyboard_prompt);
    assert(keyboard_prompt!=visible_prompts[0][0] && keyboard_prompt!=visible_prompts[0][1]);
    key.type=SDL_KEYUP;g_desktop.handle(key,true,false,ps2::frames_run());drain_native_actions();
    assert(!ps2::input.latch().buttons(0));
    assert(host::family(SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT)==ip::Device::unknown_pad);
    assert(host::family(SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT)==ip::Device::unknown_pad);
    ip::accepted_input(ip::Device::nintendo_labels);activity.disconnected();
    assert(ip::snapshot().device==ip::Device::keyboard_mouse);
    assert(accepted_events==4);
    SDL_DestroyWindow(window);SDL_GameControllerClose(pad);g_pads[0]=nullptr;SDL_JoystickDetachVirtual(index);SDL_Quit();
    std::cout<<"PASS SDL paired Joy-Con identity -> ordered action queue -> distinct native prompt pixels, "<<accepted_events<<" accepted events; no physical hardware/game claim\n";
}
