#include "at1_input_events.hpp"
#include <cassert>
#include <cstdio>

using namespace at1::input;
void check_published_frame() {
    Timeline<4> input;
    const auto confirm = bit(Action::confirm);
    const auto movie = bit(Action::skip_movie);
    const auto cancel = bit(Action::cancel);
    input.replace(Source::desktop, 0, movie | confirm | (1u << 31), 10);
    input.replace(Source::controller, 1, cancel, 11);
    const auto snapshot = input.latch();
    assert(snapshot.count == 3 && snapshot.events[0].action == Action::confirm);
    assert(snapshot.events[1].action == Action::skip_movie && snapshot.events[2].port == 1);
    assert(input.take_press(Action::skip_movie, 0) && !input.take_press(Action::skip_movie, 0));
    assert(input.current().pressed[0] == confirm && input.current().pressed[1] == cancel);

    input.replace(Source::desktop, 0, movie | confirm, 12);
    const auto &idle = input.latch();
    assert(idle.count == 0 && !idle.pressed[0] && !idle.pressed[1]);
    assert(idle.down[0] == (movie | confirm) && idle.down[1] == cancel);
    assert(idle.buttons(0) == (1u << 13) && idle.buttons(1) == (1u << 14));
    input.reset_all(13);
    assert(input.current().down[0] == (movie | confirm));
    const auto &reset = input.latch();
    assert(reset.count == 1 && reset.events[0].edge == Edge::reset_all);
    assert(reset.released[0] == (movie | confirm) && reset.released[1] == cancel);
    assert(!reset.buttons(0) && !reset.buttons(1));
    assert(snapshot.pressed[0] == (movie | confirm) && snapshot.events[0].timestamp == 10);
}

int main() {
    check_published_frame();
    Timeline<> input;
    const auto confirm=bit(Action::confirm),cancel=bit(Action::cancel);
    auto send=[&](Action action,Edge edge,Source source=Source::desktop,unsigned port=0) {
        return input.submit({action,edge,source,std::uint8_t(port),0,123});
    };
    // Both edges arrive before a game tick: native consumers see their order,
    // while the original controller sees the short press for exactly one tick.
    assert(send(Action::confirm,Edge::press));
    assert(!send(Action::confirm,Edge::press));
    assert(send(Action::confirm,Edge::release));
    auto frame=input.latch();
    assert(frame.count==2 && frame.events[0].edge==Edge::press && frame.events[1].edge==Edge::release);
    assert(frame.events[0].sequence<frame.events[1].sequence);
    assert(frame.down[0]==0 && frame.pressed[0]==confirm && frame.released[0]==confirm);
    assert(frame.buttons(0)==(1u<<13));
    assert(input.latch().buttons(0)==0);
    // A second device cannot release an action which the first still holds.
    send(Action::confirm,Edge::press); send(Action::confirm,Edge::press,Source::controller);
    input.latch(); send(Action::confirm,Edge::release);
    frame=input.latch(); assert(frame.down[0]==confirm && !frame.released[0]);
    input.revoke(Source::controller,0);
    frame=input.latch(); assert(!frame.down[0] && frame.released[0]==confirm);
    // Focus/menu retirement discards pending complete clicks as well as holds.
    send(Action::cancel,Edge::press);send(Action::cancel,Edge::release);
    input.revoke(Source::desktop,0);frame=input.latch();
    assert(!frame.pressed[0] && !frame.buttons(0));
    send(Action::cancel,Edge::press);frame=input.latch(); assert(frame.down[0]==cancel);
    input.reset_all();send(Action::confirm,Edge::press,Source::controller,1);
    frame=input.latch();assert(frame.released[0]==cancel && frame.down[0]==0 && frame.down[1]==confirm);
    assert(frame.events[0].edge==Edge::reset_all && frame.events[0].sequence<frame.events[1].sequence);
    // All original encodings round-trip through native actions.
    for(unsigned mask=0;mask<65536;++mask)assert(source_buttons(native_actions(std::uint16_t(mask)))==mask);
    // Every edge remains visible to native consumers, even multiple taps in one tick.
    input.reset_all(); input.latch();
    for(int n=0;n<8;++n){send(Action::confirm,Edge::press);send(Action::confirm,Edge::release);}
    frame=input.latch(); assert(frame.count==16 && frame.buttons(0)==(1u<<13));
    for(std::size_t n=1;n<frame.count;++n)assert(frame.events[n-1].sequence<frame.events[n].sequence);
    for(int n=1;n<8;++n) {
        assert(input.latch().buttons(0)==0);
        const auto next=input.latch();
        assert(next.buttons(0)==(1u<<13) && next.count==0);
    }
    assert(!input.latch().buttons(0));
    // Adjacent ticks used to turn two taps into a continuous hold.
    send(Action::confirm,Edge::press);send(Action::confirm,Edge::release);
    assert(input.latch().buttons(0)==(1u<<13));
    send(Action::confirm,Edge::press);send(Action::confirm,Edge::release);
    send(Action::cancel,Edge::press,Source::controller);
    assert(input.latch().buttons(0)==(1u<<14));
    assert(input.latch().buttons(0)==((1u<<13)|(1u<<14)));
    assert(input.latch().buttons(0)==(1u<<14));
    send(Action::cancel,Edge::release,Source::controller);input.latch();
    // Revoking one source removes its deferred presses, not another port.
    for(int n=0;n<3;++n) {
        send(Action::confirm,Edge::press);send(Action::confirm,Edge::release);
        send(Action::cancel,Edge::press,Source::controller,1);
        send(Action::cancel,Edge::release,Source::controller,1);
    }
    frame=input.latch();assert(frame.buttons(0)==(1u<<13)&&frame.buttons(1)==(1u<<14));
    input.revoke(Source::desktop,0);
    frame=input.latch();assert(!frame.buttons(0)&&!frame.buttons(1));
    frame=input.latch();assert(!frame.buttons(0)&&frame.buttons(1)==(1u<<14));
    input.reset_all();frame=input.latch();assert(!frame.buttons(0)&&!frame.buttons(1));
    assert(!input.latch().buttons(1));
    // A rapid re-press that becomes a hold still has a visible rising edge.
    send(Action::confirm,Edge::press);assert(input.latch().buttons(0)==(1u<<13));
    send(Action::confirm,Edge::release);send(Action::confirm,Edge::press);
    assert(!input.latch().buttons(0));
    assert(input.latch().buttons(0)==(1u<<13));
    assert(input.latch().buttons(0)==(1u<<13));
    send(Action::confirm,Edge::release);assert(!input.latch().buttons(0));
    // Overflow is an explicit neutral barrier, never a dropped release.
    Timeline<4> small;
    small.submit({Action::confirm,Edge::press,Source::desktop});small.latch();
    for(int n=0;n<4;++n)small.submit({Action::cancel,n%2?Edge::release:Edge::press,Source::desktop});
    assert(!small.submit({Action::confirm,Edge::release,Source::desktop}));
    auto reset=small.latch();assert(!reset.down[0] && reset.released[0]==confirm && reset.overflow_count==1);
    small.reset_all();
    for(int n=0;n<4;++n)small.submit({Action::cancel,n%2?Edge::release:Edge::press,Source::desktop});
    reset=small.latch();assert(reset.count==5); // barrier plus a full batch
    assert(!input.submit({Action::confirm,Edge::press,Source::desktop,2}));
    std::puts("native input timeline PASS: ordered edges, short taps, multi-device ownership, reset, overflow and 65536 source encodings");
}
