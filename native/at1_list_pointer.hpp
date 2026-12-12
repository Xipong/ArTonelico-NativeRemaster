#pragma once
#include "at1_pointer.hpp"
#include "at1_list_records.hpp"
#include <utility>

namespace ps2::at1_pointer {

// Observations made at the shared retail list renderer and selector.
struct RowDraw { std::uint32_t pc{}, stack{}, sprite{}; };
struct FinishDraw { std::uint32_t pc{}, widget{}, stack{}; };
struct Read { std::uint32_t pc{}, selector{}, stack{}, return_pc{}; };

struct Update { std::uint32_t pc{},owner{}; };

template<class State,std::size_t Rows>
struct ListSnapshot : State {
    Viewport viewport{};
    std::uint64_t frame{};
    ::at1::source_ui::ListRecords records;
    std::array<ListRow,Rows> rows{};
};

// The original selector and focus setter are shared by Items, Recipe and Shop.
// Each adapter authenticates its own owner, call site and current list records.
template<class State> struct InventoryView : State { ::at1::source_ui::ListRecordView records; };
template<class Snapshot,class State>
bool matches(const Snapshot &snapshot,const InventoryView<State> &live) {
    return same_header(snapshot,live) && snapshot.records.matches(live.records);
}

template<class State,class Snapshot,class Action,class UpdateCall,unsigned WidgetOffset>
class ListBridge {
    using LiveView=InventoryView<State>;
    using ListRam=::at1::source_ui::SourceRamView;
    using OwnerBinding = decltype(Snapshot::binding);
public:
    explicit ListBridge(std::string_view sha = {}) : supported_(sha == retail_sha256) {}

    void cancel_actions() {
        pending_row_ = -1;
        pending_.records = {};
    }

    void cancel() {
        cancel_actions();
        drawing_ = false;
    }

    bool cancel_pending() const { return pending_row_ == -2; }

    bool begin_draw(OwnerBinding binding, std::uint64_t frame, Viewport view) {
        drawing_ = draw_failed_ = false;
        observed_ = false;
        seen_.fill(false);
        staged_.rows = {};
        if (!supported_ || binding != live_ || !binding.active || !frame || !valid(view)) return false;
        staged_.binding = binding;
        staged_.frame = frame;
        staged_.viewport = view;
        drawing_ = true;
        return true;
    }

    Action handle(Event e,const Snapshot &shown,OwnerBinding live,ListRam ram,UpdateCall call) {
        LiveView now{};
        if (!std::isfinite(e.x) || !std::isfinite(e.y) ||
            !current(e,shown,live,ram,call,now)) return refuse();
        return handle_row(e,shown,now.records,live.owner+WidgetOffset);
    }

    // A burst runs synchronously on the EE thread. Validate the live record
    // spans once and keep them local until the caller applies the last focus.
    template<class Next=bool(*)(Event &,int &)>
    Action scroll(Event e,int direction,const Snapshot &shown,OwnerBinding live,ListRam ram,
                  UpdateCall call,Next next=[](Event &,int &){return false;}) {
        cancel();
        LiveView now{};
        if (!current(e,shown,live,ram,call,now)) return {};
        Action action{};
        int ordinal=now.selected;
        do {
            if (direction!=-1 && direction!=1) break;
            const int target=ordinal+direction;
            if (target>=0 && target<now.count &&
                (now.records.flags[target]&1) && list_scroll_hit(shown,e)) {
                ordinal=target;
                action={ActionKind::focus,ordinal,now.records.id(ordinal),0x142f00,live.owner+WidgetOffset};
            }
        } while (action.kind==ActionKind::focus && next(e,direction));
        return action;
    }

    bool cancel_input(Event e,const Snapshot &shown,OwnerBinding live,ListRam ram,UpdateCall call) {
        cancel();
        LiveView now{};
        if (e.kind!=EventKind::cancel || !current(e,shown,live,ram,call,now,shown.count==0) ||
            now.selected!=shown.selected || !(now.selector_flags&0x400)) return false;
        pending_=shown;
        pending_row_=-2;
        return true;
    }

    // Only the original selector can consume the intent, once, after its
    // focus setter and owner-specific selected-ID mapping have completed.
    std::uint32_t pressed_read(ListRam ram,OwnerBinding live,Read read,std::uint32_t original) {
        const int row=std::exchange(pending_row_,-1);
        const bool cancelling=row==-2;
        if ((!cancelling && (row<0 || row>=pending_.visible)) ||
            live!=live_ || pending_.binding!=live || !live.active ||
            read.pc!=(cancelling?0x11e900u:0x11e870u) ||
            read.selector!=live.owner+WidgetOffset+58 || read.return_pc!=0x1422b0) return original;
        LiveView now{};
        if (!read_list(ram,live,now,cancelling && pending_.count==0) || !matches(pending_,now) ||
            now.selected!=(cancelling ? pending_.selected : pending_.rows[row].ordinal) ||
            !selector_ready(ram,live,read,now,cancelling,original)) return original;
        if (cancelling) return (now.selector_flags&0x400) ? original|0x4000 : original;
        if (!(now.records.flags[now.selected]&2) || !(now.selector_flags&0x200)) return original;
        return original|0x2000;
    }

protected:
    bool current(Event e,const Snapshot &p,OwnerBinding live,ListRam ram,UpdateCall call,
                 LiveView &now,bool allow_empty=false) const {
        return supported_ && live==live_ && live.active && p.binding==live && p.frame &&
            valid(p.viewport) && e.frame==p.frame && e.viewport_revision==p.viewport.revision &&
            call.owner==live.owner && valid_update(live,call) &&
            read_list(ram,live,now,allow_empty) && matches(p,now);
    }

    bool observe_row(unsigned index, const LiveView &state) {
        if (index >= seen_.size() || seen_[index]) return false;
        if (observed_) {
            if (!matches(staged_,state)) return false;
        } else {
            if (!staged_.records.retain(state.records)) return false;
            static_cast<State &>(staged_) = state;
            observed_ = true;
        }
        seen_[index] = true;
        return true;
    }

    bool finish_call(::at1::source_ui::SourceRamView ram, FinishDraw call, unsigned widget,
                     unsigned list_return, unsigned owner_return) {
        const bool active = drawing_;
        drawing_ = false;
        return active && !draw_failed_ && call.pc == 0x142704 && call.widget == widget &&
            ram.range(call.stack,116) &&
            ram.u32(call.stack + 64) == 0x14278c && ram.u32(call.stack + 96) == list_return &&
            ram.u32(call.stack + 112) == owner_return;
    }

    // The guest emits only the selected highlight. Its draw authenticates the
    // frame, then native layout records supply bounds for all visible rows.
    template<class Rectangle>
    bool finish_rows(const LiveView &state, Rectangle rectangle, Snapshot &out) {
        if (!observed_ || !seen_[state.selected - state.scroll]) return false;
        for (int i = 0; i < state.visible; ++i) {
            Rect rect{};
            if (!rectangle(i, rect)) return false;
            const int ordinal = state.scroll + i;
            staged_.rows[i] = {rect, ordinal, state.records.id(ordinal)};
        }
        out = staged_;
        return true;
    }

    Action refuse() {
        cancel();
        return {};
    }

    Action handle_row(Event e, const Snapshot &p, const ::at1::source_ui::ListRecordView &records,
                      std::uint32_t widget) {
        pending_row_ = -1;
        if (e.kind != EventKind::move && e.kind != EventKind::primary_down) return refuse();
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
        if (e.kind == EventKind::primary_down) {
            if (!(records.flags[row.ordinal] & 2) || !(p.selector_flags & 0x200)) return refuse();
            cancel();
            pending_ = p;
            pending_row_ = hit;
            action.kind = ActionKind::confirm;
        }
        return action;
    }

    bool supported_{}, drawing_{}, draw_failed_{}, observed_{};
    OwnerBinding live_{};
    Snapshot staged_{}, pending_{};
    std::array<bool, std::tuple_size_v<decltype(Snapshot::rows)>> seen_{};
    int pending_row_{-1};
};
}
