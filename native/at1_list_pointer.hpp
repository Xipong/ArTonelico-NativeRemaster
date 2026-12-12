#pragma once
#include "at1_pointer.hpp"
#include "at1_source_item_list.hpp"
#include <utility>

namespace ps2::at1_pointer {

// Observations made at the shared retail list renderer and selector.
struct RowDraw { std::uint32_t pc{}, stack{}, sprite{}; };
struct FinishDraw { std::uint32_t pc{}, widget{}, stack{}; };
struct Read { std::uint32_t pc{}, selector{}, stack{}, return_pc{}; };

struct Update { std::uint32_t pc{},owner{},stack{},return_pc{}; };

// The source setter at 142F00 takes a filtered ordinal, not an item ID.
// The caller still owns the original continuation and selected-ID mapping.
struct ListAction {
    ActionKind kind{};
    int ordinal{-1}, item_id{-1};
    std::uint32_t setter_pc{},widget{};
};
struct ListReturns { unsigned list, owner; };

template<class Binding> struct ListState {
    Binding binding{};
    int count{}, scroll{}, visible{}, selected{}, mode{}, category{};
    std::uint16_t selector_flags{};
    std::array<std::uint32_t,7> layout{};
};
template<class Binding,std::size_t Rows>
struct ListSnapshot : ListState<Binding> {
    Viewport viewport{};
    std::uint64_t frame{};
    ::at1::source_ui::ListRecords records;
    std::array<ListRow,Rows> rows{};
};

// The original selector and focus setter are shared by Items, Recipe and Shop.
// Each adapter authenticates its own owner, call site and current list records.
template<class Binding> struct InventoryView : ListState<Binding> {
    ::at1::source_ui::ListRecordView records;
};
template<class Binding>
bool same_header(const ListState<Binding> &a,const ListState<Binding> &b) {
    return a.binding==b.binding && a.category==b.category && a.mode==b.mode &&
        a.count==b.count && a.scroll==b.scroll && a.visible==b.visible &&
        a.selector_flags==b.selector_flags && a.layout==b.layout;
}
template<class Binding,std::size_t Rows>
bool same_surface(const ListSnapshot<Binding,Rows> &a,const ListSnapshot<Binding,Rows> &b) {
    return same_header(a,b) && same_list_surface(a,b);
}
template<class Snapshot,class Binding>
bool matches(const Snapshot &snapshot,const InventoryView<Binding> &live) {
    return same_header(snapshot,live) && snapshot.records.matches(live.records);
}

template<class OwnerBinding,std::size_t Rows,unsigned WidgetOffset>
class ListBridge {
    using LiveView=InventoryView<OwnerBinding>;
    using State=ListState<OwnerBinding>;
    using ListRam=::at1::source_ui::SourceRamView;
    using Action=ListAction;
protected:
    using Snapshot=ListSnapshot<OwnerBinding,Rows>;
    struct Intent : State { ::at1::source_ui::ListRecords records; };
public:
    explicit ListBridge(std::string_view sha = {}) : supported_(sha == retail_sha256) {}

    OwnerBinding binding() const { return live_; }
    unsigned list_address() const { return live_.owner+WidgetOffset; }
    void bind(OwnerBinding b) {
        if (live_==b) return;
        cancel();
        staged_.records={};
        live_=b;
    }
    void reset() { bind({}); }

    void cancel_actions() {
        pending_row_ = -1;
        pending_.records = {};
    }

    void cancel() {
        cancel_actions();
        drawing_ = false;
    }

    bool pending() const { return pending_row_!=-1; }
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

    bool row_draw(ListRam ram,RowDraw draw) {
        if (!drawing_ || draw_failed_) return false;
        LiveView state{};
        unsigned index{};
        draw_failed_=!read_list(ram,live_,state) ||
            !::at1::source_ui::item_list::rendered_row(ram,state,list_address(),draw.pc,draw.stack,draw.sprite,index) ||
            !observe_row(index,state);
        return !draw_failed_;
    }

    // Only the selected highlight is emitted. Authenticate its caller before
    // deriving the remaining visible bounds from the same live row records.
    bool finish_draw(ListRam ram,FinishDraw call,Snapshot &out) {
        out={};
        const auto returns=draw_returns(live_);
        LiveView state{};
        if (!std::exchange(drawing_,false) || draw_failed_ || !observed_ ||
            call.pc!=0x142704 || call.widget!=list_address() || !ram.range(call.stack,116) ||
            ram.u32(call.stack+64)!=0x14278c || ram.u32(call.stack+96)!=returns.list ||
            ram.u32(call.stack+112)!=returns.owner || !read_list(ram,live_,state) ||
            !matches(staged_,state) || !seen_[state.selected-state.scroll]) return false;
        for (int i=0;i<state.visible;++i) {
            Rect rect{};
            if (!::at1::source_ui::item_list::rectangle(ram,state,i,rect)) return false;
            const int ordinal=state.scroll+i;
            staged_.rows[i]={rect,ordinal,state.records.id(ordinal)};
        }
        out=staged_;
        return true;
    }

    Action handle(Event e,const Snapshot &shown,OwnerBinding live,ListRam ram,Update call) {
        LiveView now{};
        if (!std::isfinite(e.x) || !std::isfinite(e.y) ||
            !current(e,shown,live,ram,call,now)) return refuse();
        return handle_row(e,shown,now.records,live.owner+WidgetOffset);
    }

    // A burst runs synchronously on the EE thread. Validate the live record
    // spans once and keep them local until the caller applies the last focus.
    template<class Next=bool(*)(Event &,int &)>
    Action scroll(Event e,int direction,const Snapshot &shown,OwnerBinding live,ListRam ram,
                  Update call,Next next=[](Event &,int &){return false;}) {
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

    bool cancel_input(Event e,const Snapshot &shown,OwnerBinding live,ListRam ram,Update call) {
        cancel();
        LiveView now{};
        if (e.kind!=EventKind::cancel || !current(e,shown,live,ram,call,now,shown.count==0) ||
            now.selected!=shown.selected || !(now.selector_flags&0x400)) return false;
        pending_={shown,shown.records};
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
            now.selected!=(cancelling ? pending_.selected : pending_.scroll+row) ||
            !selector_ready(ram,live,read,now,cancelling,original)) return original;
        if (cancelling) return (now.selector_flags&0x400) ? original|0x4000 : original;
        if (!(now.records.flags[now.selected]&2) || !(now.selector_flags&0x200)) return original;
        return original|0x2000;
    }

protected:
    bool current(Event e,const Snapshot &p,OwnerBinding live,ListRam ram,Update call,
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
            pending_={p,p.records};
            pending_row_ = hit;
            action.kind = ActionKind::confirm;
        }
        return action;
    }

    bool supported_{}, drawing_{}, draw_failed_{}, observed_{};
    OwnerBinding live_{};
    Snapshot staged_{};
    Intent pending_{};
    std::array<bool,Rows> seen_{};
    int pending_row_{-1};
};
}
