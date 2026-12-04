#include "input_dispatcher.hpp"
#include "desktop_pointer.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

using namespace at1_host_input;
static void verify_dispatch_ownership() {
    InputDispatcher dispatcher;
    keymap::Config keys;
    keys.inputs[keymap::Circle]={10};
    at1::input::Timeline<> game;
    std::vector<char> order;
    bool accept_pointer=false;
    InputDispatcher::Sinks sinks{
        [&](const RoutedAction &) {
            order.push_back('M');
            dispatcher.revoke_gameplay(); // opening a menu cancels the pending batch
        },
        [&](const desktop_input::PointerDispatch &) {
            order.push_back('P'); return accept_pointer;
        },
        [&](Source source,unsigned port) { order.push_back('R'); game.revoke(source,port); },
        [&](const at1::input::Event &event) { order.push_back('G'); game.submit(event); },
        [&](Source,unsigned) { order.push_back('A'); }
    };
    dispatcher.desktop(keys,10,true);
    dispatcher.dispatch(sinks);
    assert((order==std::vector<char>{'G','A'}));
    assert(game.latch().buttons(0)==(1u<<13));
    order.clear();
    dispatcher.menu(Action::menu,Edge::press);
    dispatcher.desktop(keys,10,false);
    dispatcher.controller(1,1u<<14);
    dispatcher.pointer({});
    dispatcher.dispatch(sinks);
    assert(order.front()=='M' && order[1]=='A');
    assert(std::count(order.begin(),order.end(),'G')==0);
    assert(std::count(order.begin(),order.end(),'P')==0);
    const auto released=game.latch();
    assert(!released.buttons(0) && !released.buttons(1));
    order.clear();
    dispatcher.pointer({});dispatcher.dispatch(sinks);
    assert((order==std::vector<char>{'P'})); // stale/replay pointer cannot take prompt ownership
    order.clear();accept_pointer=true;
    dispatcher.pointer({});dispatcher.dispatch(sinks);
    assert((order==std::vector<char>{'P','A'}));
    order.clear();
    dispatcher.controller(1,1u<<13);dispatcher.dispatch(sinks);
    assert((order==std::vector<char>{'G'})); // second player cannot switch first-player prompts
    assert(game.latch().buttons(1)==(1u<<13));
}

static void verify_revocation_survives_repoll() {
    InputDispatcher dispatcher;
    keymap::Config keys;
    keys.inputs[keymap::DpadUp] = {10};
    at1::input::Timeline<> game;
    InputDispatcher::Sinks sinks{};
    sinks.game = [&](const auto &event) { game.submit(event); };
    sinks.reset = [&](Source source, unsigned port) { game.revoke(source, port); };

    dispatcher.set_menu_navigation(keys, true);
    dispatcher.desktop(keys, 10, true);
    dispatcher.controller(1, 1u << 13); // confirm
    dispatcher.dispatch(sinks);
    auto frame = game.latch();
    assert(frame.down[0] == at1::input::bit(Action::up));
    assert(frame.down[1] == at1::input::bit(Action::confirm));

    // Opening the host menu and polling a disconnected controller can both
    // revoke an owner before the action stream reaches the EE.
    dispatcher.revoke_gameplay();
    dispatcher.revoke(Source::controller, 1);
    dispatcher.dispatch(sinks);
    frame = game.latch();
    assert(!frame.down[0] && frame.released[0] == at1::input::bit(Action::up));
    assert(!frame.down[1] && frame.released[1] == at1::input::bit(Action::confirm));
    assert(frame.count == 2);

    // A new physical press after the reset must still reach the game.
    dispatcher.controller(1, 1u << 13);
    dispatcher.dispatch(sinks);
    frame = game.latch();
    assert(frame.down[1] == at1::input::bit(Action::confirm) && frame.count == 1);

    // Overflow schedules resets for every lane, including currently inactive
    // ones. A focus loss before delivery must preserve those barriers as well.
    for (unsigned i = 0; i < 257; ++i) dispatcher.menu(Action::menu, Edge::press);
    dispatcher.revoke_gameplay();
    dispatcher.dispatch(sinks);
    frame = game.latch();
    assert(!frame.down[1] && frame.released[1] == at1::input::bit(Action::confirm));
}

static void verify_wrapped_revoke() {
    InputDispatcher queue;
    for(unsigned t=0;t<253;++t) queue.menu(Action::up,Edge::press,t);
    std::uint32_t t=0;
    queue.drain([&](const RoutedAction &e) { assert(e.event.timestamp==t++); });
    assert(t==253);

    // With only three slots left before physical wrap, interleave targets.
    // The first consumer can revoke already-queued pointer work, and append
    // more menu work. All surviving events keep their original sequence.
    queue.menu(Action::menu,Edge::press,253);
    queue.pointer({},254);
    queue.menu(Action::confirm,Edge::release,255);
    queue.controller(1,1u<<13,256);
    queue.pointer({},257);
    queue.menu(Action::up,Edge::press,258);
    std::vector<std::uint32_t> seen;
    std::uint64_t sequence=0;
    queue.drain([&](const RoutedAction &e) {
        seen.push_back(e.event.timestamp);
        assert(e.event.sequence>sequence); sequence=e.event.sequence;
        if(e.event.timestamp==253) {
            queue.revoke(Source::pointer,0,259);
            queue.menu(Action::up,Edge::release,260);
            assert(e.event.timestamp==253); // callback still owns its popped event
        } else if(e.event.timestamp==259) {
            assert(e.event.source==Source::pointer && e.event.edge==Edge::reset);
        }
    });
    assert((seen==std::vector<std::uint32_t>{253,255,256,258,259,260}));
}
int main() {
    verify_dispatch_ownership();
    verify_revocation_survives_repoll();
    verify_wrapped_revoke();
    InputDispatcher queue;
    at1::input::Timeline<> game;
    std::vector<RoutedAction> menu;
    const auto drain=[&] {
        queue.drain([&](RoutedAction event) {
            if(event.target==Target::menu)menu.push_back(event);
            else if(event.event.edge==Edge::reset)game.revoke(event.event.source,event.event.port);
            else game.submit(event.event);
        });
    };
    keymap::Config keys;
    keys.inputs[keymap::Circle]={10,11};keys.inputs[keymap::Cross]={keymap::kMouseRight};
    queue.desktop(keys,10,true);queue.desktop(keys,11,true);drain();
    auto frame=game.latch();assert(frame.count==1 && frame.down[0]==at1::input::bit(Action::confirm));
    queue.desktop(keys,10,false);drain();assert(game.latch().down[0]==at1::input::bit(Action::confirm));
    queue.desktop(keys,11,false);drain();assert(!game.latch().down[0]);
    // Keyboard, mapped mouse and controller all reach the same ordered stream.
    queue.desktop(keys,10,true);queue.desktop(keys,10,false);
    queue.desktop(keys,keymap::kMouseRight,true);queue.desktop(keys,keymap::kMouseRight,false);
    queue.controller(0,1u<<15);queue.controller(0,0);drain();
    frame=game.latch();assert(frame.count==6 && frame.buttons(0)==((1u<<13)|(1u<<14)|(1u<<15)));
    assert(!game.latch().buttons(0));
    // Semantic pointer intent has its own revocable lifetime, preserving keys.
    queue.desktop(keys,10,true);
    queue.desktop(keys,desktop_input::kPointerCancel,true);queue.desktop(keys,desktop_input::kPointerCancel,false);
    queue.revoke(Source::pointer,0);drain();frame=game.latch();
    assert(frame.buttons(0)==(1u<<13));
    queue.revoke(Source::desktop,0);drain();assert(!game.latch().buttons(0));
    // Identical menu actions from each device retain both edges and order.
    for(const auto source:{Source::desktop,Source::controller,Source::pointer}) {
        queue.menu(Action::confirm,Edge::press,9,false,source);
        queue.menu(Action::confirm,Edge::release,10,false,source);
    }
    drain();assert(menu.size()==6);
    for(std::size_t i=0;i<menu.size();++i) {
        assert(menu[i].event.edge==(i%2?Edge::release:Edge::press));
        if(i)assert(menu[i].event.sequence>menu[i-1].event.sequence);
    }
    // Regression: overflow midway through a multi-action update must abort the
    // whole update. A surviving press after the reset would have no tracked
    // owner and its later physical release could never clear it.
    for(int i=0;i<255;++i)queue.menu(Action::up,Edge::press);
    queue.controller(0,(1u<<14)|(1u<<13)|(1u<<15));drain();game.latch();
    queue.controller(0,0);drain();assert(!game.latch().buttons(0));
    queue.controller(0,1u<<13);drain();assert(game.latch().buttons(0)==(1u<<13));
    queue.revoke(Source::controller,0);drain();assert(!game.latch().buttons(0));
    // The authenticated source menu projects walking keys into directions;
    // closing the lease retires an unconsumed menu tap without moving gameplay.
    keys.inputs[keymap::LeftUp]={20};keys.inputs[keymap::LeftDown]={21};
    keys.inputs[keymap::DpadUp]={22};
    queue.set_menu_navigation(keys,true);
    queue.desktop(keys,20,true);drain();frame=game.latch();assert(frame.buttons(0)==(1u<<4));
    queue.desktop(keys,21,true);drain();frame=game.latch();assert(frame.buttons(0)==0);
    queue.desktop(keys,21,false);drain();assert(game.latch().buttons(0)==(1u<<4));
    queue.set_menu_navigation(keys,false);drain();assert(game.latch().buttons(0)==0);
    queue.desktop(keys,20,false);drain();game.latch();
    queue.set_menu_navigation(keys,true);queue.desktop(keys,20,true);queue.desktop(keys,20,false);drain();
    queue.set_menu_navigation(keys,false);drain();assert(!game.latch().buttons(0));
    queue.desktop(keys,22,true);drain();game.latch();
    queue.set_menu_navigation(keys,true);drain();frame=game.latch();
    assert(frame.down[0]==at1::input::bit(Action::up) && !frame.pressed[0] && !frame.released[0]);
    queue.set_menu_navigation(keys,false);drain();frame=game.latch();
    assert(frame.down[0]==at1::input::bit(Action::up) && !frame.pressed[0] && !frame.released[0]);
    queue.revoke(Source::desktop,0);drain();game.latch();
    // A conventional menu-back key never jumps in the field. Closing the
    // lease between the host edge and next game tick retires the pending tap.
    queue.cancel_game_menu();drain();assert(!game.latch().buttons(0));
    queue.set_menu_navigation(keys,true);
    queue.cancel_game_menu();drain();frame=game.latch();
    assert(frame.buttons(0)==(1u<<14) && !frame.down[0]);
    assert(!game.latch().buttons(0));
    queue.cancel_game_menu();queue.set_menu_navigation(keys,false);drain();assert(!game.latch().buttons(0));
    // One SDL event can update both navigation and desktop ownership. An
    // overflow in the first update must discard the second one's stale keys.
    queue.set_menu_navigation(keys,true);
    queue.desktop(keys,10,true);drain();
    assert(game.latch().down[0]==at1::input::bit(Action::confirm));
    for(int i=0;i<256;++i)queue.menu(Action::up,Edge::press);
    queue.desktop(keys,20,true);drain();frame=game.latch();
    assert(!frame.buttons(0) && frame.released[0]==at1::input::bit(Action::confirm));
    assert(!queue.held(Source::desktop,0) && !queue.held(Source::navigation,0));
    queue.desktop(keys,10,false);queue.desktop(keys,20,false);drain();
    assert(!game.latch().buttons(0));
    queue.desktop(keys,10,true);queue.desktop(keys,10,false);drain();
    assert(game.latch().buttons(0)==(1u<<13) && !game.latch().buttons(0));
    queue.set_menu_navigation(keys,false);drain();
    // Delayed pointer dispatch retains the old two-frame acceptance window and
    // the source-owned drag retarget rule, while focus/owner resets stay final.
    desktop_input::PointerBridge bridge;
    bridge.publish_environment({true,true,false,1});
    desktop_input::Surface surface{desktop_input::SurfaceKind::menu,77,10,true,true};
    bridge.publish(surface);
    bridge.set_event_sink([&](const desktop_input::PointerDispatch &dispatch){queue.pointer(dispatch);});
    bridge.click(10,1000,2000,false);
    surface.frame=11;bridge.publish(surface);
    queue.drain([&](const RoutedAction &action){assert(bridge.submit(action.pointer,11));});
    desktop_input::PointerCommand command;
    assert(bridge.take(11,77,command)&&command.frame==10);
    bridge.click(11,1000,2000,false);bridge.clear();bridge.publish(surface);
    queue.drain([&](const RoutedAction &action){assert(!bridge.submit(action.pointer,11));});
    surface.frame=12;surface.generation=78;surface.drag_owner=9;
    surface.drag_regions[0]={42,{0,0,65536,65536}};bridge.publish(surface);
    bridge.click(12,100,100,false);bridge.drag(12,50000,100,true);
    surface.frame=13;surface.generation=79;bridge.publish(surface);
    queue.drain([&](const RoutedAction &action){assert(bridge.submit(action.pointer,13));});
    assert(bridge.take(13,79,command)&&command.action==desktop_input::PointerAction::position&&command.x==50000);
    bridge.click(13,100,100,false);bridge.cancel_drag();
    queue.drain([&](const RoutedAction &action){assert(!bridge.submit(action.pointer,13));});
    // Space is a keyboard-only edge even when another Confirm key is held.
    static constexpr int space=44;
    InputDispatcher movies(space);
    at1::input::Timeline<> movie_events;
    keys.inputs[keymap::Circle]={10,space,keymap::kMouseMiddle};
    const auto latch_movie = [&] {
        movies.drain([&](const RoutedAction &action) {
            assert(action.target==Target::game);
            const auto &e=action.event;
            if(e.edge==Edge::reset)movie_events.revoke(e.source,e.port);else movie_events.submit(e);
        });
        return movie_events.latch();
    };
    const auto skip=at1::input::bit(Action::skip_movie);
    assert(!(at1::input::source_buttons(skip)));
    movies.desktop(keys,10,true);
    assert(!(latch_movie().pressed[0]&skip));
    movies.desktop(keys,space,true);movies.desktop(keys,space,true);movies.desktop(keys,space,false);
    frame=latch_movie();assert(frame.pressed[0]==skip && frame.buttons(0)==(1u<<13));
    movies.desktop(keys,10,false);latch_movie();
    movies.controller(0,(1u<<13)|(1u<<3));frame=latch_movie();
    assert(!(frame.pressed[0]&skip) && frame.buttons(0)==((1u<<13)|(1u<<3)));
    movies.controller(0,0);latch_movie();
    movies.desktop(keys,keymap::kMouseMiddle,true);assert(!(latch_movie().pressed[0]&skip));
    movies.desktop(keys,keymap::kMouseMiddle,false);latch_movie();
    movies.desktop(keys,space,true);movies.revoke(Source::desktop,0);assert(!(latch_movie().pressed[0]&skip));
    keys.inputs[keymap::Square]={space};
    movies.desktop(keys,space,true);assert(!(latch_movie().pressed[0]&skip));
    movies.desktop(keys,space,false);latch_movie();
    keys.inputs[keymap::Circle]={10};
    movies.desktop(keys,space,true);frame=latch_movie();
    assert(!(frame.pressed[0]&skip) && frame.buttons(0)==(1u<<15));
    std::puts("native action queue PASS: keyboard/mouse/pad, duplicate bindings, pointer leases, menu edges and overflow");
}
