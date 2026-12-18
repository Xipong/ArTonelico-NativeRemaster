from native_fixture_build import NativeProgram, ROOT, SANITIZERS, WARNINGS, run_native


def test_retired_shortcut_does_not_claim_keyboard_bindings(tmp_path):
    source=tmp_path/'controls.cpp'
    source.write_text(r'''
#include "at1_host_input.hpp"
#include <cassert>
namespace ps2 {
std::uint64_t frames_run(){return 10;}
bool native_input_replaying(){return false;}
}
int main() {
    using namespace at1::input;
    assert(SDL_Init(SDL_INIT_VIDEO)==0);
    auto *window=SDL_CreateWindow("Controls",0,0,800,600,0);
    assert(window);
    auto keys=keymap::defaults();
    std::vector<std::string> problems;
    keymap::parse("menu=U\nhelp=H\n",keys,problems);
    assert(problems.empty());
    at1_host_input::InputDispatcher dispatcher;
    desktop_input::State state;
    state.bind(window);state.set_focus(true);
    at1_host_input::connect_desktop(state,keys,dispatcher);
    const auto tap=[&](SDL_Scancode code) {
        SDL_Event e{};
        e.key.windowID=SDL_GetWindowID(window);e.key.keysym.scancode=code;
        for(auto type:{SDL_KEYDOWN,SDL_KEYUP}) {
            e.type=type;
            assert(SDL_PushEvent(&e)==1);
        }
        while(SDL_PollEvent(&e))if(e.type==SDL_KEYDOWN || e.type==SDL_KEYUP)
            state.handle(e,true,false,10);
        std::vector<Event> received;
        dispatcher.drain([&](const auto &action){received.push_back(action.event);});
        return received;
    };
    assert(tap(SDL_SCANCODE_F1).empty());
    assert(tap(SDL_SCANCODE_U).empty());
    const auto help=tap(SDL_SCANCODE_H);
    assert(help.size()==2 && help[0].action==Action::help);
    keymap::parse("triangle=U, F1\n",keys,problems);
    assert(problems.empty());
    for(const auto key:{SDL_SCANCODE_F1,SDL_SCANCODE_U}) {
        const auto game=tap(key);
        assert(game.size()==2 && game[0].action==Action::triangle && game[1].action==Action::triangle);
        assert(game[0].edge==Edge::press && game[1].edge==Edge::release);
    }
    SDL_DestroyWindow(window);SDL_Quit();
}
''')
    host=ROOT/'upstream/runtime/host'
    exe=NativeProgram((source,host/'keymap.cpp'),(host,'native','upstream/runtime/runtime/include'),
                      (*WARNINGS,*SANITIZERS),sdl=True).build(tmp_path/'controls')
    run_native(exe,environment={'SDL_VIDEODRIVER':'dummy','ASAN_OPTIONS':'detect_leaks=0'})
