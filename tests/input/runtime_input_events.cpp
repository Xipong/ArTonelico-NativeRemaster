// Advance the game clock without booting a campaign. Input travels through the
// window-facing API, the replay reader and the controller visible to game code.
#include "system.cpp"
#include <cassert>

using namespace ps2;
using namespace at1::input;
using at1_native_controller::sample;

void tap(Action action, Source source, unsigned port = 0) {
    submit_native_input({action, Edge::press, source, static_cast<std::uint8_t>(port)});
    submit_native_input({action, Edge::release, source, static_cast<std::uint8_t>(port)});
}

void live_input() {
    tap(Action::confirm, Source::desktop);
    latch_pads_now();
    assert(sample(0).buttons == (1u << 13));
    const auto frame = native_input_frame();
    assert(frame.count == 2 && frame.released[0] == bit(Action::confirm));
    latch_pads_now();
    assert(!sample(0).buttons);

    tap(Action::skip_movie, Source::desktop);
    latch_pads_now();
    assert(!sample(0).buttons && take_native_movie_skip() && !take_native_movie_skip());
    assert(!native_input_frame().pressed[0]);
    assert(frame.pressed[0] == bit(Action::confirm) && frame.events[0].action == Action::confirm);
    submit_native_input({Action::skip_movie, Edge::press, Source::controller});
    latch_pads_now();
    assert(!take_native_movie_skip());
    submit_native_input({Action::skip_movie, Edge::press, Source::desktop});
    latch_pads_now();
    revoke_native_input(Source::desktop, 0);
    assert(!take_native_movie_skip());

    set_pad_buttons(1u << 14, 0);
    set_pad_buttons(0, 0);
    latch_pads_now();
    assert(sample(0).buttons == (1u << 14));
    latch_pads_now();
    assert(!sample(0).buttons);

    tap(Action::confirm, Source::controller);
    revoke_native_input(Source::controller, 0);
    latch_pads_now();
    assert(!sample(0).buttons);

    submit_native_input({Action::confirm, Edge::press, Source::controller, 1});
    set_pad_connected(1, true);
    set_pad_axis(0, 200, 1);
    latch_pads_now();
    assert(sample(1).connected && sample(1).buttons == (1u << 13) && sample(1).axes[0] == 200);
    set_pad_connected(1, false);
    latch_pads_now();
    assert(!sample(1).connected && !sample(1).buttons);

    submit_native_input({Action::confirm, Edge::press, Source::desktop});
    latch_pads_now();
    assert(native_input_frame().down[0] == bit(Action::confirm));
    tap(Action::cancel, Source::desktop);
    auto &bridge = desktop_input::pointer_bridge();
    bridge.publish_environment({true, true, false, 1});
    bridge.publish({desktop_input::SurfaceKind::menu, 77, 20, true, true});
    bridge.click(20, 1000, 1000, false);
    desktop_input::keyboard_navigation().publish(20, 1);
    reset_native_input();
    desktop_input::PointerCommand old_click;
    assert(!bridge.take(20, 77, old_click));
    assert(!desktop_input::keyboard_navigation().active(20, bridge.environment()));
    assert(!native_input_frame().count && !native_input_frame().down[0]);
    latch_pads_now();
    assert(sample(1).axes[0] == 128 && !sample(0).buttons);
}

void replay_input(const char *path) {
    submit_native_input({Action::square, Edge::press, Source::desktop});
    submit_native_input({Action::skip_movie, Edge::press, Source::desktop});
    g_options.replay_path = path;
    assert(replay_begin());
    g_frames = 1;
    latch_pads_now();
    assert(native_input_replaying() && !take_native_movie_skip());
    auto frame = native_input_frame();
    assert(frame.down[0] == bit(Action::confirm) && frame.down[1] == bit(Action::cancel));
    assert(sample(0).buttons == (1u << 13) && sample(0).axes[0] == 211);

    // The physical controller disconnects during a recorded hold. Live presses,
    // axes and triggers must not override the recording on subsequent ticks.
    std::thread host([] {
        for (int i = 0; i < 1000; ++i) {
            tap(Action::square, Source::desktop);
            set_pad_buttons(1u << 15, 0);
            set_pad_axis(0, 17, 0);
            set_pad_pressure(8, 12, 0);
            set_pad_connected(0, false);
            revoke_native_input(Source::automation, 0);
        }
    });
    host.join();
    ++g_frames;
    latch_pads_now();
    frame = native_input_frame();
    assert(!frame.count && frame.down[0] == bit(Action::confirm) && frame.down[1] == bit(Action::cancel));
    assert(sample(0).connected && sample(0).buttons == (1u << 13) && sample(0).axes[0] == 211);
    ++g_frames;
    latch_pads_now();
    frame = native_input_frame();
    assert(!frame.down[1] && frame.released[1] == bit(Action::cancel) && frame.down[0] == bit(Action::confirm));
    ++g_frames;
    latch_pads_now();
    frame = native_input_frame();
    assert(!frame.down[0] && frame.released[0] == bit(Action::confirm));

    quick::g_rep.active = false;
    ++g_frames;
    latch_pads_now();
    assert(!native_input_replaying() && !native_input_frame().pressed[0]);
    assert(!sample(0).connected && !sample(0).buttons && sample(0).axes[0] == 128);
    set_pad_connected(0, true);
    submit_native_input({Action::square, Edge::press, Source::desktop});
    latch_pads_now();
    assert(native_input_frame().pressed[0] == bit(Action::square));
}

int main(int argc, char **argv) {
    if (argc == 3 && std::string_view(argv[1]) == "read-polls") {
        std::promise<void> pending, done;
        auto cold = pending.get_future(), warm = done.get_future();
        done.set_value();
        quick::record_start(argv[2], {}, quick::CardAt::own);
        latch_pads_now();
        assert(!disc::read_ready(cold) && !disc::read_ready(cold));
        assert(disc::read_ready(warm));
        assert(!disc::read_ready(cold));
        quick::record_stop();
        assert(disc::read_ready(warm) && !disc::read_ready(cold));
        g_options.replay_path = argv[2];
        assert(replay_begin());
        // Reverse host readiness. The replay still sees the recorded polls.
        assert(!disc::read_ready(warm) && !disc::read_ready(warm));
        assert(disc::read_ready(cold));
        assert(!disc::read_ready(warm) && disc::read_ready(cold));
        return 0;
    }
    assert(argc == 2);
    live_input();
    reset_native_input();
    replay_input(argv[1]);
}
