#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace at1::input {
// Native action identities. The source-controller encoding exists only in
// source_buttons(), at the original game's frame boundary.
enum class Action : std::uint8_t {
    up, down, left, right, left_up, left_down, left_left, left_right,
    right_up, right_down, right_left, right_right,
    cancel, confirm, square, triangle, l1, r1, l2, r2, l3, r3, start, select,
    help, menu, skip_movie, count
};
enum class Source : std::uint8_t { desktop, controller, automation, pointer, navigation, count };
enum class Edge : std::uint8_t { press, release, reset, reset_all };
struct Event {
    Action action{};
    Edge edge{};
    Source source{};
    std::uint8_t port{};
    std::uint64_t sequence{};
    std::uint32_t timestamp{};
};
constexpr std::uint32_t bit(Action action) {
    return unsigned(action) < unsigned(Action::count) ? 1u << unsigned(action) : 0;
}
// Original controller-port bit order, shared by keyboard projection, controller
// polling and recorded input. Stick directions and host-only intents have no bit.
inline constexpr std::array<Action,16> pad_actions{
    Action::select, Action::l3, Action::r3, Action::start,
    Action::up, Action::right, Action::down, Action::left,
    Action::l2, Action::r2, Action::l1, Action::r1,
    Action::triangle, Action::confirm, Action::cancel, Action::square
};
constexpr std::uint16_t source_buttons(std::uint32_t actions) {
    std::uint16_t buttons = 0;
    for (unsigned i = 0; i < pad_actions.size(); ++i)
        if (actions & bit(pad_actions[i])) buttons |= 1u << i;
    return buttons;
}
constexpr std::uint32_t native_actions(std::uint16_t buttons) {
    std::uint32_t actions = 0;
    while (buttons) {
        actions |= bit(pad_actions[std::countr_zero(buttons)]);
        buttons &= buttons - 1;
    }
    return actions;
}

// An ordered, bounded stream, shared by all device adapters. No SDL, clock,
// guest memory, or consumer-side edge reconstruction is required.
template<std::size_t Capacity=512> class Timeline {
public:
    static_assert(Capacity>=2);
    struct Frame {
        std::array<std::uint32_t,2> down{}, pressed{}, released{};
        std::array<Event,Capacity+1> events{};
        std::size_t count{};
        std::uint64_t overflow_count{};
        // Native consumers retain every edge. The original controller
        // samples one state per tick, including queued taps and release gaps.
        std::array<std::uint16_t,2> pad{};
        std::uint16_t buttons(unsigned port) const {
            return port<2 ? pad[port] : 0;
        }
    };
    bool submit(Event event) {
        if(event.edge==Edge::reset_all) { reset_all(event.timestamp); return true; }
        if (event.port>=2 || unsigned(event.edge)>unsigned(Edge::reset) || unsigned(event.source)>=unsigned(Source::count) ||
            (event.edge!=Edge::reset && !bit(event.action))) return false;
        auto &held=producer_[unsigned(event.source)][event.port];
        const auto mask=bit(event.action);
        if (event.edge!=Edge::reset) {
            const bool down=(held&mask)!=0;
            if (down==(event.edge==Edge::press)) return false;
        }
        if (size_==Capacity) {
            // Never silently drop a release. Retire the whole pending batch and
            // neutralize all owners; subsequent fresh edges can resume input.
            reset_all(event.timestamp);
            ++overflow_count_;
            return false;
        }
        if (event.edge==Edge::reset) held=0;
        else if (event.edge==Edge::press) held|=mask;
        else held&=~mask;
        event.sequence=++sequence_;
        pending_[size_++]=event;
        return true;
    }
    void replace(Source source,unsigned port,std::uint32_t actions,std::uint32_t time=0) {
        if (port>=2 || unsigned(source)>=unsigned(Source::count)) return;
        auto changed = producer_[unsigned(source)][port] ^ actions;
        while (changed) {
            const auto action = Action(std::countr_zero(changed));
            if (action >= Action::count) break;
            const auto edge = (actions & bit(action)) ? Edge::press : Edge::release;
            if (!submit({action, edge, source, std::uint8_t(port), 0, time})) return;
            changed &= changed - 1;
        }
    }
    void revoke(Source source,unsigned port,std::uint32_t time=0) {
        if (port>=2 || unsigned(source)>=unsigned(Source::count)) return;
        // A focus/menu/disconnect boundary invalidates even a completed tap
        // which the simulation has not yet consumed.
        std::size_t keep=0;
        const auto before=size_;
        retire_pad_presses(source,port);
        for(std::size_t i=0;i<size_;++i)
            if(pending_[i].source!=source || pending_[i].port!=port) pending_[keep++]=pending_[i];
        size_=keep;
        if(before==keep && !producer_[unsigned(source)][port] && !consumer_[unsigned(source)][port])return;
        submit({Action{},Edge::reset,source,std::uint8_t(port),0,time});
    }
    void reset_all(std::uint32_t time=0) {
        size_=0; producer_={};
        pad_size_=0; last_pad_={};
        // A reset is a stream barrier, not a synthetic button press. Keep the
        // old consumer state until latch() can expose its release edges.
        reset_pending_=true; reset_timestamp_=time; reset_sequence_=++sequence_;
    }
    // Load and replay transitions withdraw the published sample immediately.
    // Ordinary producer resets leave it visible until the next tick.
    void reset_session() {
        reset_all();
        frame_ = {};
    }
    // The timeline owns one live frame. Copy it under the producer lock to
    // retain a snapshot across another tick, reset or press consumption.
    const Frame &current() const { return frame_; }
    bool take_press(Action action, unsigned port) {
        const auto mask = bit(action);
        if (port >= frame_.pressed.size() || !(frame_.pressed[port] & mask)) return false;
        frame_.pressed[port] &= ~mask;
        return true;
    }
    const Frame &latch() {
        const auto previous_count = frame_.count;
        frame_.count = 0;
        frame_.pressed = {};
        frame_.released = {};
        if (reset_pending_) {
            for (unsigned p = 0; p < 2; ++p) frame_.released[p] = aggregate(p);
            consumer_ = {};
            frame_.down = {};
            reset_pending_ = false;
            // The extra slot accommodates a full batch after the barrier.
            frame_.events[frame_.count++] = {Action{}, Edge::reset_all, Source::automation, 0,
                                             reset_sequence_, reset_timestamp_};
        }
        for (std::size_t i = 0; i < size_; ++i) {
            consume(pending_[i]);
            frame_.events[frame_.count++] = pending_[i];
        }
        size_ = 0;
        // Clear only the retired suffix, even when the previous batch was full.
        for (auto i = frame_.count; i < previous_count; ++i) frame_.events[i] = {};
        project_pad();
        frame_.overflow_count = overflow_count_;
        return frame_;
    }
    std::uint32_t held(Source source,unsigned port) const {
        return port<2 && unsigned(source)<unsigned(Source::count) ? producer_[unsigned(source)][port] : 0;
    }
private:
    struct PadPress { Action action; Source source; std::uint8_t port; };
    void consume(const Event &event) {
        const auto port = event.port;
        auto &held = consumer_[unsigned(event.source)][port];
        if (event.edge == Edge::reset) {
            held = 0;
            retire_pad_presses(event.source, port);
        } else if (event.edge == Edge::press) held |= bit(event.action);
        else held &= ~bit(event.action);

        // down already holds the combined state after the preceding edge.
        const auto before = frame_.down[port];
        const auto after = aggregate(port);
        frame_.down[port] = after;
        const auto rising = after & ~before;
        frame_.pressed[port] |= rising;
        frame_.released[port] |= before & ~after;

        constexpr auto pad_mask = native_actions(UINT16_MAX);
        if (!(rising & pad_mask)) return;
        if (pad_size_ < pad_presses_.size())
            pad_presses_[pad_size_++] = {event.action, event.source, port};
        else ++overflow_count_; // bounded pad backlog; native edges remain intact
    }
    void retire_pad_presses(Source source,unsigned port) {
        std::size_t keep=0;
        for(std::size_t i=0;i<pad_size_;++i)
            if(pad_presses_[i].source!=source || pad_presses_[i].port!=port)
                pad_presses_[keep++]=pad_presses_[i];
        pad_size_=keep;
    }
    void project_pad() {
        // A repeated press on the same legacy button needs a sampled release
        // between its rising edges. Other buttons/ports remain independent.
        std::array<std::uint32_t,2> emitted{}, waiting{};
        std::size_t keep=0;
        for(std::size_t i=0;i<pad_size_;++i) {
            const auto press=pad_presses_[i];
            const auto mask=bit(press.action);
            const auto p=press.port;
            if ((last_pad_[p]|emitted[p])&mask) {
                waiting[p]|=mask;
                pad_presses_[keep++]=press;
            } else emitted[p]|=mask;
        }
        pad_size_=keep;
        for(unsigned p=0;p<2;++p) {
            last_pad_[p]=emitted[p] | (frame_.down[p]&~(waiting[p]&last_pad_[p]));
            frame_.pad[p]=source_buttons(last_pad_[p]);
        }
    }
    std::uint32_t aggregate(unsigned port) const {
        std::uint32_t out=0;
        for(const auto &source:consumer_) out|=source[port];
        return out;
    }
    std::array<std::array<std::uint32_t,2>,unsigned(Source::count)> producer_{},consumer_{};
    Frame frame_;
    std::array<Event,Capacity> pending_{};
    std::array<PadPress,Capacity> pad_presses_{};
    std::array<std::uint32_t,2> last_pad_{};
    std::size_t size_{},pad_size_{};
    std::uint64_t sequence_{},overflow_count_{},reset_sequence_{};
    std::uint32_t reset_timestamp_{};
    bool reset_pending_{};
};
using Frame=Timeline<>::Frame;
} // namespace at1::input
