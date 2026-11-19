// The runner inserts the actual common PC-menu consumer from window.cpp.
#include "native_action_queue.hpp"
#include <cassert>
#include <cstdio>

namespace quickmenu { enum class Command { choose,side,keys }; }
struct Menu {
    bool opened=true,child=false,settings=false;
    int movement=0;
    bool is_open()const{return opened;}
    void move(int n){movement+=n;}
    quickmenu::Command side(){return quickmenu::Command::side;}
    quickmenu::Command choose(){return quickmenu::Command::choose;}
    bool on_settings_page()const{return settings;}
    bool back(){if(child){child=false;return true;}return false;}
} g_menu;
bool set_player_video(){return true;}
struct Settings { bool allow=true; bool cancel(bool(*)()){return allow;} } g_settings;
int choices=0,sides=0,helps=0;
void menu_command(quickmenu::Command c,int step){
    if(c==quickmenu::Command::choose)++choices;
    if(c==quickmenu::Command::side)sides+=step;
    if(c==quickmenu::Command::keys)++helps;
}
void menu_paint(){}
void open_menu(const char*){g_menu.opened=true;}
void close_menu(const char*){g_menu.opened=false;}
/*NATIVE_MENU_CONSUMER*/
int main(){
    using namespace at1_host_input;
    ActionQueue queue;
    auto deliver=[&](Action action,Source source,bool repeat=false){
        queue.menu(action,Edge::press,0,repeat,source);
        queue.menu(action,Edge::release,0,false,source);
        queue.drain(native_menu_action);
    };
    for(auto source:{Source::desktop,Source::controller,Source::pointer}) {
        deliver(Action::up,source);deliver(Action::down,source);
        deliver(Action::left,source);deliver(Action::right,source);
        deliver(Action::confirm,source);deliver(Action::confirm,source,true);
        deliver(Action::help,source);
    }
    assert(choices==3 && helps==3 && sides==0 && g_menu.movement==0);
    g_menu.child=true;deliver(Action::cancel,Source::desktop);
    assert(!g_menu.child&&g_menu.opened);
    g_menu.settings=true;g_settings.allow=false;
    deliver(Action::cancel,Source::controller);assert(g_menu.opened);
    g_settings.allow=true;deliver(Action::cancel,Source::controller);assert(!g_menu.opened);
    deliver(Action::confirm,Source::desktop);assert(choices==3);
    deliver(Action::menu,Source::controller);assert(g_menu.opened);
    deliver(Action::menu,Source::desktop);assert(!g_menu.opened);
    std::puts("actual PC menu action consumer PASS: three devices, both edges, repeat, cancel/rollback, open/close");
}
