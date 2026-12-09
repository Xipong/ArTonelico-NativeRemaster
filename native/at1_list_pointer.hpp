#pragma once
#include "at1_pointer.hpp"
#include "at1_list_records.hpp"

namespace ps2::at1_pointer {

// The original selector and focus setter are shared by Items, Recipe and Shop.
// Each adapter authenticates its own owner, call site and current list records.
template<class Snapshot, class Action>
class ListBridge {
    using OwnerBinding = decltype(Snapshot::binding);
public:
    explicit ListBridge(std::string_view sha = {}) : supported_(sha == retail_sha256) {}

    void cancel_actions() {
        armed_row_ = pending_row_ = -1;
        armed_.records = {};
        pending_.records = {};
    }

    void cancel() {
        cancel_actions();
        drawing_ = false;
    }

    bool cancel_pending() const { return pending_row_ == -2; }

    bool begin_draw(OwnerBinding binding, std::uint64_t frame, Viewport view) {
        drawing_ = draw_failed_ = false;
        seen_.fill(false);
        staged_.rows = {};
        if (!supported_ || binding != live_ || !binding.active || !frame || !valid(view)) return false;
        staged_.binding = binding;
        staged_.frame = frame;
        staged_.viewport = view;
        drawing_ = true;
        return true;
    }

protected:
    bool current_event(Event e, const Snapshot &p, OwnerBinding live) const {
        return supported_ && live == live_ && live.active && p.binding == live &&
            valid(p.viewport) && e.frame == p.frame && e.viewport_revision == p.viewport.revision;
    }

    Action refuse() {
        cancel();
        return {};
    }

    Action handle_row(Event e, const Snapshot &p, const ::at1::source_ui::ListRecordView &records,
                      std::uint32_t widget) {
        pending_row_ = -1;
        if (e.kind == EventKind::cancel) return refuse();
        const auto point = ::at1::ui_coordinates::source::to_logical(p.viewport, {e.x, e.y});
        int hit = -1;
        for (int i = 0; i < p.visible; ++i) {
            if (!contains(p.rows[i].rect, point)) continue;
            if (hit != -1) return refuse();
            hit = i;
        }
        if (hit < 0) return refuse();
        const ListRow &row = p.rows[hit];
        if (row.ordinal != p.scroll + hit || row.id != records.id(row.ordinal) ||
            !(records.flags[row.ordinal] & 1)) return refuse();

        Action action{ActionKind::focus, row.ordinal, row.id, 0x142f00, widget};
        switch (e.kind) {
        case EventKind::primary_up:
            if (armed_row_ != hit || !same_surface(armed_, p) ||
                !(records.flags[row.ordinal] & 2) || !(p.selector_flags & 0x200)) return refuse();
            cancel();
            pending_ = p;
            pending_row_ = hit;
            action.kind = ActionKind::confirm;
            break;
        case EventKind::primary_down:
            if (armed_row_ != -1) return refuse();
            armed_ = p;
            armed_row_ = hit;
            break;
        case EventKind::move:
            break;
        default:
            return refuse();
        }
        return action;
    }

    template<class LiveList>
    static Action scroll_row(Event event, int direction, const Snapshot &p, const LiveList &now,
                             int from, std::uint32_t widget) {
        if (!list_scroll_hit(p, event)) return {};
        const int selected = from < 0 ? now.selected : from;
        if (selected < 0 || selected >= now.count) return {};
        const int ordinal = selected + direction;
        if (ordinal < 0 || ordinal >= now.count || !(now.records.flags[ordinal] & 1)) return {};
        return {ActionKind::focus, ordinal, now.records.id(ordinal), 0x142f00, widget};
    }

    bool supported_{}, drawing_{}, draw_failed_{};
    OwnerBinding live_{};
    Snapshot staged_{}, pending_{};
    std::array<bool, std::tuple_size_v<decltype(Snapshot::rows)>> seen_{};
    int pending_row_{-1};

private:
    Snapshot armed_{};
    int armed_row_{-1};
};
}
