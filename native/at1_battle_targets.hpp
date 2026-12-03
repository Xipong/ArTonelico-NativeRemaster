#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace ps2::at1_battle_targets {

inline constexpr std::uint32_t guest_plan_offset = 0xcce70;
inline constexpr unsigned roster_capacity = 23;
using Id = std::int16_t;
inline constexpr Id no_target = -1;

enum class Order { ascending_x, descending_z };
enum class Result : int { moved = 4, unavailable = 5 };
enum class Scope {
    one_opponent, one_ally, marked_opponents, marked_allies,
    unmarked_opponents, unmarked_allies, opponents, allies,
    both_sides, self, authored_opponents,
};

struct Combatant {
    Id id{no_target};
    int side{};
    std::uint8_t spawn_mark{};
    bool participating{}, targetable{};
    std::int32_t x_key{}, z_key{};
};

// Selection order and the list already handed to battle actions have separate
// lifetimes. Effects can replace the committed list without moving the cursor.
class Plan {
public:
    std::span<const Id> ordered(Order order) const { return list(order); }
    std::span<const Id> committed() const { return committed_; }
    int ordinal(Order order) const { return selected_[index(order)]; }
    Id actor() const { return actor_; }

    Id selected() const {
        const auto i = ordinal(Order::ascending_x);
        const auto &ids = list(Order::ascending_x);
        return i >= 0 && unsigned(i) < ids.size() ? ids[i] : no_target;
    }

    Id committed_at(unsigned index) const {
        return index < committed_.size() ? committed_[index] : no_target;
    }

    void clear() {
        actor_ = no_target;
        selected_.fill(-1);
        for (auto &ids : screen_order_) ids.clear();
        clear_committed();
    }

    void clear_committed() { committed_.clear(); }
    void append(Id id) { committed_.push_back(id); }

    void focus(int id) {
        for (unsigned order = 0; order < screen_order_.size(); ++order) {
            const auto &ids = screen_order_[order];
            const auto position = std::find(ids.begin(), ids.end(), id);
            if (position != ids.end()) selected_[order] = int(position - ids.begin());
        }
    }

    Result move(Order order, int direction) {
        const auto &ids = list(order);
        if (ids.size() < 2) return Result::unavailable;
        const int next = ordinal(order) + direction;
        const int size = int(ids.size());
        focus(ids[next < 0 ? size - 1 : next >= size ? 0 : next]);
        return Result::moved;
    }

    unsigned build(const Combatant &actor, Scope scope, std::span<const Combatant> roster) {
        if (roster.size() > roster_capacity)
            throw std::runtime_error("battle roster exceeds encounter capacity");
        clear();
        actor_ = actor.id;
        const int opponent = actor.side ^ 1;
        switch (scope) {
        case Scope::one_opponent:
            select(roster, actor.side, opponent, Marks::unmarked);
            if (screen_order_[0].empty()) select(roster, actor.side, opponent, Marks::marked);
            break;
        case Scope::one_ally:
            select(roster, actor.side, actor.side, Marks::any);
            break;
        case Scope::marked_opponents:
            commit(roster, actor.side, opponent, Marks::marked);
            break;
        case Scope::marked_allies:
            commit(roster, actor.side, actor.side, Marks::marked);
            break;
        case Scope::unmarked_opponents:
            commit(roster, actor.side, opponent, Marks::unmarked);
            if (committed_.empty()) commit(roster, actor.side, opponent, Marks::any);
            break;
        case Scope::unmarked_allies:
            commit(roster, actor.side, actor.side, Marks::unmarked);
            if (committed_.empty()) commit(roster, actor.side, actor.side, Marks::any);
            break;
        case Scope::opponents:
        case Scope::authored_opponents:
            commit(roster, actor.side, opponent, Marks::any);
            break;
        case Scope::allies:
            commit(roster, actor.side, actor.side, Marks::any);
            break;
        case Scope::both_sides:
            commit(roster, actor.side, -1, Marks::both_side_policy);
            break;
        case Scope::self:
            screen_order_[0].push_back(actor.id);
            screen_order_[1].push_back(actor.id);
            append(actor.id);
            break;
        }
        if (!screen_order_[1].empty()) focus(screen_order_[1].back());
        return unsigned(screen_order_[0].size() + (scope == Scope::self ? 0 : committed_.size()));
    }

    template <typename Stream>
    void state(Stream &stream) {
        stream.pod(actor_);
        for (unsigned order = 0; order < screen_order_.size(); ++order) {
            stream.vec(screen_order_[order]);
            stream.pod(selected_[order]);
        }
        stream.vec(committed_);
        if (stream.loading()) {
            for (unsigned order = 0; order < screen_order_.size(); ++order) {
                if (screen_order_[order].size() > roster_capacity || selected_[order] < -1 ||
                    selected_[order] >= int(screen_order_[order].size()))
                    throw std::runtime_error("invalid battle target selection in checkpoint");
            }
        }
    }

private:
    enum class Marks { unmarked, any, marked, both_side_policy };
    static unsigned index(Order order) { return order == Order::ascending_x ? 0 : 1; }
    const std::vector<Id> &list(Order order) const { return screen_order_[index(order)]; }

    static bool eligible(const Combatant &candidate, int actor_side, int side, Marks marks) {
        if ((side >= 0 && candidate.side != side) || !candidate.targetable ||
            (candidate.side != actor_side && !candidate.participating))
            return false;
        switch (marks) {
        case Marks::unmarked: return candidate.spawn_mark == 0;
        case Marks::any: return true;
        case Marks::marked: return candidate.spawn_mark != 0;
        case Marks::both_side_policy: return candidate.spawn_mark == 0 || candidate.side == 1;
        }
        return false;
    }

    void commit(std::span<const Combatant> roster, int actor_side, int side, Marks marks) {
        for (const auto &candidate : roster)
            if (eligible(candidate, actor_side, side, marks)) append(candidate.id);
    }

    void select(std::span<const Combatant> roster, int actor_side, int side, Marks marks) {
        std::array<Combatant, roster_capacity> candidates{};
        unsigned count = 0;
        for (const auto &candidate : roster)
            if (eligible(candidate, actor_side, side, marks)) candidates[count++] = candidate;
        const auto ordered = [&](unsigned axis, auto precedes) {
            auto order = candidates;
            // Strict comparisons preserve the authored order effects of equal
            // coordinates through intervening swaps.
            for (unsigned i = 0; i < count; ++i)
                for (unsigned j = i + 1; j < count; ++j)
                    if (precedes(order[j], order[i])) std::swap(order[i], order[j]);
            for (unsigned i = 0; i < count; ++i) screen_order_[axis].push_back(order[i].id);
        };
        ordered(0, [](const Combatant &a, const Combatant &b) { return a.x_key < b.x_key; });
        ordered(1, [](const Combatant &a, const Combatant &b) { return a.z_key > b.z_key; });
    }

    std::array<std::vector<Id>, 2> screen_order_;
    std::array<int, 2> selected_{-1, -1};
    std::vector<Id> committed_;
    Id actor_{no_target};
};

class Encounter {
public:
    void begin(std::uint32_t owner) {
        if (!owner || owner_)
            throw std::runtime_error("invalid battle target plan lifetime");
        owner_ = owner;
    }

    void end(std::uint32_t owner) {
        if (!owner || owner != owner_)
            throw std::runtime_error("invalid battle target plan release");
        clear();
    }

    void clear() {
        owner_ = 0;
        plan_.clear();
    }

    const Plan *find(std::uint32_t guest_plan) const {
        return owner_ && guest_plan >= owner_ && guest_plan - owner_ == guest_plan_offset ? &plan_ : nullptr;
    }

    Plan &require(std::uint32_t guest_plan) {
        if (!find(guest_plan)) throw std::runtime_error("invalid battle target plan address");
        return plan_;
    }

    template <typename Stream>
    void state(Stream &stream, std::uint32_t live_owner) {
        stream.tag("btgtplan");
        stream.pod(owner_);
        plan_.state(stream);
        if (stream.loading() && owner_ != live_owner)
            throw std::runtime_error("battle target plan owner does not match checkpoint");
    }

private:
    std::uint32_t owner_{};
    Plan plan_;
};

// The game thread mutates the plan and the desktop bridge captures it on that
// same thread. Presentation carries a copy of the selection and bindings.
inline Encounter encounter;
}
