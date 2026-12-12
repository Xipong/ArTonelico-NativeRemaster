#pragma once
#include "at1_list_pointer.hpp"
#include "at1_source_item_list.hpp"
#include <cmath>

namespace ps2::at1_pointer {
template<class State> struct InventoryView : State { ::at1::source_ui::ListRecordView records; };
template<class Snapshot,class State>
bool matches(const Snapshot &snapshot,const InventoryView<State> &live) {
    return same_header(snapshot,live) && snapshot.records.matches(live.records);
}
struct InventorySites { unsigned widget_offset, draw_return, update; };

// Items and Recipe share the retail list renderer and focus setter. The source
// adapter supplies its allocation, list state and update continuation.
template<class State,class Snapshot,class Action,InventorySites sites>
class InventoryBridge : public ListBridge<Snapshot,Action> {
protected:
    using Parent=ListBridge<Snapshot,Action>;
    using Binding=decltype(State::binding);
    using Ram=::at1::source_ui::SourceRamView;
    using View=InventoryView<State>;
    std::uint64_t serial_{};

public:
    using Parent::Parent;
    Binding binding() const { return this->live_; }
    auto list_address() const { return this->live_.owner+sites.widget_offset; }
    void reset() {
        this->cancel();
        this->staged_.records={};
        this->live_={};
    }
    bool row_draw(Ram ram,RowDraw draw) {
        namespace list=::at1::source_ui::item_list;
        if (!this->drawing_ || this->draw_failed_) return false;
        View state{};
        unsigned index{};
        this->draw_failed_=!read_list(ram,this->live_,state) ||
            !list::rendered_row(ram,state,list_address(),draw.pc,draw.stack,draw.sprite,index) ||
            !this->observe_row(index,state,+[](const State &a,const State &b){return same_header(a,b);});
        return !this->draw_failed_;
    }
    bool finish_draw(Ram ram,FinishDraw draw,Snapshot &out) {
        out={};
        View state{};
        if (!this->finish_call(ram,draw,list_address(),0x31ae04,sites.draw_return) ||
            !read_list(ram,this->live_,state) || !matches(this->staged_,state)) return false;
        return this->finish_rows(state,[&](int row,Rect &rect) {
            return ::at1::source_ui::item_list::rectangle(ram,state,row,rect);
        },out);
    }
    Action handle(Event event,const Snapshot &shown,Binding live,Ram ram,Update call) {
        View now{};
        if (!this->current_event(event,shown,live) || call.pc!=sites.update || call.owner!=live.owner ||
            !std::isfinite(event.x) || !std::isfinite(event.y) || !read_list(ram,live,now) || !matches(shown,now)) return this->refuse();
        return this->handle_row(event,shown,now.records,live.owner+sites.widget_offset);
    }
    Action scroll(Event event,int direction,const Snapshot &shown,Binding live,Ram ram,Update call,int from=-1) {
        this->cancel();
        View now{};
        if ((direction!=-1 && direction!=1) || !shown.frame || !this->current_event(event,shown,live) ||
            call.pc!=sites.update || call.owner!=live.owner || !read_list(ram,live,now) || !matches(shown,now)) return {};
        return this->scroll_row(event,direction,shown,now,from,live.owner+sites.widget_offset);
    }
};
}
