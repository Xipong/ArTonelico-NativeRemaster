#pragma once
#include "at1_list_pointer.hpp"
#include "at1_source_item_list.hpp"

namespace ps2::at1_pointer {
struct InventorySites { unsigned widget_offset, draw_return; };

// Items and Recipe share the retail list renderer and focus setter. The source
// adapter supplies its allocation, list state and update continuation.
template<class State,class Snapshot,class Action,InventorySites sites>
class InventoryBridge : public ListBridge<State,Snapshot,Action,Update,sites.widget_offset> {
protected:
    using Parent=ListBridge<State,Snapshot,Action,Update,sites.widget_offset>;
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
            !this->observe_row(index,state);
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
};
}
