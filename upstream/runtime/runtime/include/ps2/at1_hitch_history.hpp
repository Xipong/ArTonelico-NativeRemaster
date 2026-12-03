#pragma once

#include "at1_session_timing.hpp"

#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string_view>

namespace ps2::hitch_history {

using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
using namespace std::chrono_literals;

inline std::chrono::milliseconds threshold() {
    static const auto value = [] {
        const char *setting = std::getenv("AT1_HITCH_HISTORY_MS");
        if (!setting) return 0ms;
        const std::string_view text(setting);
        unsigned ms{};
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), ms);
        return error == std::errc{} && end == text.data() + text.size() && ms >= 20 && ms <= 5000
            ? std::chrono::milliseconds(ms) : 0ms;
    }();
    return value;
}

inline bool enabled() { return threshold() != 0ms; }

enum class Counter { ee, original_ack, source_publish };

struct Event {
    const char *phase{}, *route{};
    std::uint64_t frame{}, a{}, b{}, id{};
    Time begin{}, end{};
};

// Completed intervals retain their original begin timestamp. In-flight work
// has a separate bounded registry so a trigger on another thread can include
// a blocker even if it is still inside a wait or driver call.
class History {
    static constexpr auto context = 125ms;
    static constexpr std::size_t history_capacity = 4096;
    static constexpr std::size_t capture_capacity = 2048;
    static constexpr std::size_t capture_limit = 16;
    static constexpr std::size_t active_capacity = 64;

    struct Capture {
        std::array<Event, capture_capacity> events{};
        Time from{}, through{};
        Clock::duration severity{};
        std::size_t size{}, omitted{};
        bool history_wrapped{};

        void add(const Event &event) {
            if (size == events.size()) ++omitted;
            else events[size++] = event;
        }
    };

    std::mutex mutex_;
    std::array<Event, active_capacity> active_{};
    std::array<Event, history_capacity> recent_{};
    std::array<Capture, capture_limit> captures_{};
    std::array<Time, 3> last_{};
    Time overwritten_through_{};
    std::size_t recent_next_{}, recent_size_{}, capture_count_{}, active_omitted_{}, capture_omitted_{};
    std::uint64_t next_id_{};

    void add(const Event &event) {
        if (recent_size_ == recent_.size()) {
            if (recent_[recent_next_].end > overwritten_through_) overwritten_through_ = recent_[recent_next_].end;
        } else {
            ++recent_size_;
        }
        recent_[recent_next_] = event;
        recent_next_ = (recent_next_ + 1) % recent_.size();
        for (std::size_t i = 0; i != capture_count_; ++i) {
            auto &capture = captures_[i];
            if (event.begin <= capture.through && event.end >= capture.from) capture.add(event);
        }
    }

    void capture(const Event &trigger) {
        for (std::size_t i = 0; i != capture_count_; ++i) {
            auto &capture = captures_[i];
            if (trigger.end < capture.from || trigger.end > capture.through) continue;
            const auto from = trigger.begin - context;
            if (from < capture.from) {
                for (std::size_t i = 0; i != recent_size_; ++i) {
                    const auto &event = recent_[(recent_next_ + recent_.size() - recent_size_ + i) % recent_.size()];
                    if (event.end >= from && event.end < capture.from) capture.add(event);
                }
                capture.from = from;
                capture.history_wrapped = overwritten_through_ >= from;
            }
            capture.severity = std::max(capture.severity, trigger.end - trigger.begin);
            add(trigger);
            return;
        }
        std::size_t slot = capture_count_;
        if (capture_count_ == captures_.size()) {
            ++capture_omitted_;
            slot = 0;
            for (std::size_t i = 1; i != capture_count_; ++i)
                if (captures_[i].severity < captures_[slot].severity) slot = i;
            if (trigger.end - trigger.begin <= captures_[slot].severity) return;
        } else {
            ++capture_count_;
        }
        auto &capture = captures_[slot];
        capture.size = capture.omitted = 0;
        capture.severity = trigger.end - trigger.begin;
        capture.from = trigger.begin - context;
        capture.through = trigger.end + context;
        capture.history_wrapped = overwritten_through_ >= capture.from;
        capture.add(trigger);
        for (std::size_t i = 0; i != recent_size_; ++i) {
            const auto &event = recent_[(recent_next_ + recent_.size() - recent_size_ + i) % recent_.size()];
            if (event.end >= capture.from && event.begin <= capture.through) capture.add(event);
        }
        for (const auto &event : active_) {
            if (event.id) capture.add(event);
        }
    }

public:
    static constexpr std::size_t invalid_slot = active_capacity;

    std::size_t begin(const char *phase, const char *route, std::uint64_t frame,
                      std::uint64_t a, std::uint64_t b, Time now) {
        std::lock_guard lock(mutex_);
        for (std::size_t i = 0; i != active_.size(); ++i) {
            if (active_[i].id) continue;
            active_[i] = {phase, route, frame, a, b, ++next_id_, now, {}};
            return i;
        }
        ++active_omitted_;
        return invalid_slot;
    }

    void end(std::size_t slot, Time now, Clock::duration minimum) {
        std::lock_guard lock(mutex_);
        auto &event = active_[slot];
        event.end = now;
        if (now - event.begin >= minimum) add(event);
        event = {};
    }

    void mark(const char *phase, const char *route, std::uint64_t frame,
              std::uint64_t a, std::uint64_t b, Time now) {
        std::lock_guard lock(mutex_);
        add({phase, route, frame, a, b, 0, now, now});
    }

    void observe(Counter counter, std::uint64_t frame, Time now, Clock::duration limit) {
        std::lock_guard lock(mutex_);
        auto &last = last_[static_cast<std::size_t>(counter)];
        const auto index = static_cast<std::size_t>(counter);
        static constexpr const char *phases[]{"ee-frame", "original-ack", "source-publish"};
        static constexpr const char *gaps[]{"ee-gap", "original-ack-gap", "source-publish-gap"};
        const char *route = counter == Counter::original_ack ? "present" : "ee";
        const Event point{phases[index], route, frame, 0, 0, 0, now, now};
        if (last != Time{} && now - last >= limit)
            capture({gaps[index], route, frame, 0, 0, 0, last, now});
        last = now;
        add(point);
    }

    void write(std::FILE *out) {
        std::lock_guard lock(mutex_);
        const auto ns = [](Time t) {
            return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count());
        };
        for (std::size_t i = 0; i != capture_count_; ++i) {
            const auto &capture = captures_[i];
            std::fprintf(out, "[at1-hitch-window] id=%zu from=%lld through=%lld events=%zu omitted=%zu history_wrapped=%d\n",
                i + 1, ns(capture.from), ns(capture.through), capture.size, capture.omitted, int(capture.history_wrapped));
            for (std::size_t n = 0; n != capture.size; ++n) {
                const auto &event = capture.events[n];
                std::fprintf(out, "[at1-hitch] window=%zu phase=%s route=%s frame=%llu a=%llu b=%llu span=%llu begin=%lld end=%lld\n",
                    i + 1, event.phase, event.route, static_cast<unsigned long long>(event.frame),
                    static_cast<unsigned long long>(event.a), static_cast<unsigned long long>(event.b),
                    static_cast<unsigned long long>(event.id), ns(event.begin), ns(event.end));
            }
        }
        std::fprintf(out, "[at1-hitch-history] windows=%zu windows_omitted=%zu active_omitted=%zu collected_until=%lld\n",
            capture_count_, capture_omitted_, active_omitted_, ns(Clock::now()));
    }
};

inline History &history() {
    static History storage;
    return storage;
}

class Scope {
    std::size_t slot_ = History::invalid_slot;
    Clock::duration minimum_;
    session_timing::Scope session_;

public:
    Scope(const char *phase, const char *route, std::uint64_t frame = 0, std::uint64_t a = 0,
          std::uint64_t b = 0, Clock::duration minimum = {}) : minimum_(minimum), session_(phase, route, frame, a, b) {
        if (phase && enabled()) slot_ = history().begin(phase, route, frame, a, b, Clock::now());
    }
    Scope(const Scope &) = delete;
    ~Scope() {
        if (slot_ != History::invalid_slot) history().end(slot_, Clock::now(), minimum_);
    }
};

inline void mark(const char *phase, const char *route, std::uint64_t frame,
                 std::uint64_t a = 0, std::uint64_t b = 0) {
    if (enabled()) history().mark(phase, route, frame, a, b, Clock::now());
}

inline void observe(Counter counter, std::uint64_t frame) {
    if (counter == Counter::ee) session_timing::session.observe(session_timing::Metric::ee_gap, frame);
    if (const auto limit = threshold(); limit != 0ms) history().observe(counter, frame, Clock::now(), limit);
}

inline void write(std::FILE *out) {
    session_timing::session.write(out);
    if (enabled()) history().write(out);
}

} // namespace ps2::hitch_history
