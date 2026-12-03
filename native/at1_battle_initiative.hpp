#pragma once

#include "at1_battle_admission.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace ps2::at1_battle_initiative {

inline constexpr unsigned capacity = 23;
inline constexpr std::uint32_t queue_offset = 0xccee0;
inline constexpr std::uint32_t battle_pointer = 0x863dd0;

inline std::int32_t add(std::int32_t lhs, std::int32_t rhs) {
    return std::bit_cast<std::int32_t>(std::uint32_t(lhs) + std::uint32_t(rhs));
}

struct Icon {
    std::int32_t x{}, y{}, destination_x{}, destination_y{};
    std::int32_t alternate{};
};

struct Turn {
    std::int32_t remaining{}, actions{}, actor{-1};
    std::int32_t portrait{};
    Icon icon{};
};

class Timeline {
public:
    unsigned size() const { return count_; }
    const Turn &row(unsigned index) const { return turns_[index]; }
    std::int32_t acting() const { return acting_; }
    void force(std::int32_t actor) { acting_ = actor; }
    void reset() {
        for (auto &row : turns_) {
            const auto upper_alternate = row.icon.alternate & ~255;
            row = {};
            row.icon.alternate = upper_alternate;
        }
        count_ = 0;
        acting_ = -1;
    }

    void clear_gauge() { gauge_override_ = -1; }

    void choose_ready() {
        acting_ = count_ && turns_.front().remaining <= 0 ? turns_.front().actor : -1;
    }

    std::int32_t time(std::int32_t actor) const {
        const auto index = find(actor);
        return index == count_ ? 0 : turns_[index].remaining;
    }

    std::int32_t actions(std::int32_t actor) const {
        const auto index = find(actor);
        return index == count_ ? 0 : turns_[index].actions;
    }

    void complete(std::int32_t actor) {
        const auto index = find(actor);
        if (index != count_) turns_[index].actions = add(turns_[index].actions, 1);
    }

    unsigned insert(std::int32_t actor, std::int32_t portrait, std::int32_t remaining) {
        if (count_ == capacity) throw std::runtime_error("battle initiative capacity");
        unsigned index = 0;
        // A newly scheduled turn goes first among equal remaining times.
        while (index < count_ && turns_[index].actor >= 0 && turns_[index].remaining < remaining)
            ++index;
        const auto upper_alternate = turns_[index].icon.alternate & ~255;
        std::move_backward(turns_.begin() + index, turns_.begin() + count_, turns_.begin() + count_ + 1);
        turns_[index] = Turn{remaining, 0, actor, portrait, {}};
        turns_[index].icon.alternate = upper_alternate;
        ++count_;
        return index;
    }

    std::int32_t remove(std::int32_t actor, bool keep_icon_positions = false) {
        const auto index = find(actor);
        if (index == count_) return -1;
        --count_;
        for (auto i = index; i < count_; ++i) {
            const auto old_icon = turns_[i].icon;
            turns_[i] = turns_[i + 1];
            if (keep_icon_positions) {
                turns_[i].icon = old_icon;
                turns_[i].icon.alternate = turns_[i + 1].icon.alternate;
            }
        }
        return count_;
    }

    std::int32_t rename(std::int32_t actor, std::int32_t replacement) {
        const auto index = find(actor);
        if (index == count_) return -1;
        turns_[index].actor = replacement;
        return index;
    }

    std::int32_t retime(std::int32_t actor, std::int32_t time, bool relative) {
        const auto index = find(actor);
        if (index == count_) return -1;
        auto turn = turns_[index];
        turn.remaining = relative ? add(turn.remaining, time) : time;
        remove(actor);
        const auto replacement = insert(turn.actor, turn.portrait, turn.remaining);
        turns_[replacement] = turn;
        place_icons(true, false);
        return replacement;
    }

    template <typename Stopped>
    void tick(Stopped stopped) {
        const auto ready_before = [](const Turn &a, const Turn &b) { return a.remaining < b.remaining; };
        if (turns_.front().remaining == std::numeric_limits<std::int32_t>::min() ||
            !std::is_sorted(turns_.begin(), turns_.begin() + count_, ready_before)) {
            for (unsigned i = 0; i < count_; ++i)
                if (!stopped(turns_[i].actor)) turns_[i].remaining = add(turns_[i].remaining, -1);
            if (exchange_order()) place_icons(true, false);
            return;
        }
        bool reordered = false;
        for (unsigned i = 0; i < count_;) {
            const auto remaining = turns_[i].remaining;
            unsigned end = i + 1;
            while (end < count_ && turns_[end].remaining == remaining) ++end;
            // Groups stay ordered when each live timer loses at most one tick.
            // Within one group exchange each running timer with the foremost
            // paused timer, preserving the original equal-time permutation.
            auto first_stopped = i;
            for (auto j = i; j < end; ++j) {
                if (stopped(turns_[j].actor)) continue;
                --turns_[j].remaining;
                if (first_stopped < j) {
                    std::swap(turns_[first_stopped], turns_[j]);
                    reordered = true;
                }
                ++first_stopped;
            }
            i = end;
        }
        if (reordered) place_icons(true, false);
    }

    template <typename Priority, typename Random>
    void initial_order(Priority priority, Random random) {
        auto candidates = turns_;
        std::array<std::int32_t, capacity> priorities{};
        for (unsigned i = 0; i < count_; ++i) priorities[i] = priority(candidates[i].actor);
        // The source's initial-priority scratch overlaps its first two copied
        // turns at index 8. Preserve that authored selection for large groups.
        // No visual or battle state beyond these rows needs to be copied.
        const auto score = [&](unsigned i) -> std::int32_t & {
            if (i < 8) return priorities[i];
            auto &turn = candidates[(i - 8) / 9];
            switch ((i - 8) % 9) {
            case 0: return turn.remaining;
            case 1: return turn.actions;
            case 2: return turn.actor;
            case 3: return turn.portrait;
            case 4: return turn.icon.x;
            case 5: return turn.icon.y;
            case 6: return turn.icon.destination_x;
            case 7: return turn.icon.destination_y;
            default: return turn.icon.alternate;
            }
        };
        unsigned selected = 0;
        for (unsigned i = 0; i < count_; ++i) {
            std::int32_t best = -1;
            for (unsigned j = 0; j < count_; ++j) {
                const auto p = score(j);
                if (p > best) { selected = j; best = p; }
            }
            const auto variation = (random() >> 8) % 21;
            const auto extra = (random() >> 8) % 11;
            candidates[selected].remaining = 25 + 15 * i + variation + extra;
            score(selected) = -1;
            turns_[i] = candidates[selected];
        }
        if (exchange_order()) place_icons(true, false);
    }

    void place_icons(bool inset, bool snap) {
        gauge_override_ = -1;
        for (unsigned i = 0; i < count_; ++i) {
            auto &icon = turns_[i].icon;
            icon.destination_x = (i + unsigned(inset)) * 35;
            icon.destination_y = 0;
            if (snap) { icon.x = icon.destination_x; icon.y = 0; }
        }
    }

    void start_forced_icon() {
        gauge_override_ = -1;
        auto &icon = turns_.front().icon;
        icon.x = icon.destination_x = icon.destination_y = 0;
        icon.y = -20;
    }

    static int gauge(std::int32_t time) {
        return time < 0 ? 40 : (300 - std::min(time, 300)) * 40 / 300;
    }

    int displayed_gauge(unsigned index) const {
        const auto &turn = turns_[index];
        return turn.actor == acting_ && gauge_override_ >= 0 ? gauge_override_ : gauge(turn.remaining);
    }

    void preview(std::int32_t delay) {
        const auto predicted = add(turns_.front().remaining, delay);
        unsigned i = 1;
        while (i < count_ && turns_[i].remaining < predicted) {
            turns_[i].icon.destination_x = i * 35;
            ++i;
        }
        // The lifted display position belongs to the acting turn.
        auto &icon = turns_.front().icon;
        icon.x = icon.destination_x = i * 35;
        icon.destination_y = -10;
        icon.y = -30;
        gauge_override_ = gauge(predicted);
        for (; i < count_; ++i) turns_[i].icon.destination_x = (i + 1) * 35;
    }

    void mark(std::int32_t actor) {
        const auto index = find(actor);
        if (index != count_) turns_[index].icon.alternate = (turns_[index].icon.alternate & ~255) | 1;
    }

    void clear_marks() {
        for (unsigned i = 0; i < count_; ++i) turns_[i].icon.alternate &= ~255;
    }

    void advance_icons() {
        for (unsigned i = 0; i < count_; ++i) {
            auto &icon = turns_[i].icon;
            icon.x = step(icon.x, icon.destination_x);
            icon.y = step(icon.y, icon.destination_y);
        }
    }

    template <typename Stream>
    void state(Stream &stream) {
        stream.pod(count_);
        stream.pod(acting_);
        stream.pod(gauge_override_);
        for (auto &row : turns_) {
            stream.pod(row.remaining); stream.pod(row.actions); stream.pod(row.actor); stream.pod(row.portrait);
            stream.pod(row.icon.x); stream.pod(row.icon.y); stream.pod(row.icon.destination_x);
            stream.pod(row.icon.destination_y); stream.pod(row.icon.alternate);
        }
        if (stream.loading() && (count_ > capacity || gauge_override_ < -1 || gauge_override_ > 40))
            throw std::runtime_error("invalid battle initiative checkpoint");
    }

private:
    unsigned find(std::int32_t actor) const {
        unsigned i = 0;
        while (i < count_ && turns_[i].actor != actor) ++i;
        return i;
    }

    bool exchange_order() {
        bool moved = false;
        for (unsigned i = 0; i < count_; ++i)
            for (unsigned j = i + 1; j < count_; ++j)
                if (turns_[j].remaining < turns_[i].remaining) {
                    std::swap(turns_[i], turns_[j]);
                    moved = true;
                }
        return moved;
    }

    static std::int32_t step(std::int32_t now, std::int32_t destination) {
        if (now == destination) return destination;
        const auto distance = std::int64_t(std::max(now, destination)) - std::min(now, destination);
        return std::int32_t(now + (now > destination ? -1 : 1) * std::max<std::int64_t>(distance / 10, 1));
    }

    std::uint32_t count_{};
    std::int32_t acting_{-1};
    std::int32_t gauge_override_{-1};
    std::array<Turn, capacity> turns_{};
};

class Encounter {
public:
    void begin(std::uint32_t owner) {
        if (!owner || owner_) throw std::runtime_error("invalid battle initiative allocation");
        owner_ = owner;
        timeline_ = {};
        admission_ = {};
    }

    void end(std::uint32_t owner) {
        if (owner_ && owner_ != owner) throw std::runtime_error("invalid battle initiative retirement");
        clear();
    }

    void clear() { owner_ = 0; timeline_ = {}; admission_ = {}; }

    std::int32_t acting(std::uint32_t owner) const {
        return owner_ && owner_ == owner ? timeline_.acting() : -1;
    }

    Timeline &require(std::uint32_t queue) {
        if (!owner_ || queue != owner_ + queue_offset)
            throw std::runtime_error("battle initiative has no live encounter");
        return timeline_;
    }

    Admission &admission(std::uint32_t owner) {
        if (!owner_ || owner != owner_)
            throw std::runtime_error("battle admission has no live encounter");
        return admission_;
    }

    template <typename Stream>
    void state(Stream &stream, std::uint32_t live_owner) {
        admission_.state(stream);
        stream.tag("batorder");
        stream.pod(owner_);
        timeline_.state(stream);
        if (stream.loading() && ((owner_ && owner_ != live_owner) ||
                                (!owner_ && (timeline_.size() || timeline_.acting() != -1))))
            throw std::runtime_error("battle initiative owner does not match checkpoint");
    }

private:
    std::uint32_t owner_{};
    Timeline timeline_;
    Admission admission_;
};

inline Encounter encounter;
}
