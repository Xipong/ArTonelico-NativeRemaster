#pragma once
#include "at1_source_ram_view.hpp"
#include "at1_list_pointer.hpp"
namespace ps2::at1_shop_pointer {
using ::at1::source_ui::SourceRamView;
using at1_pointer::Rect; using at1_pointer::Viewport; using at1_pointer::Event;
using at1_pointer::EventKind; using at1_pointer::ActionKind;
inline constexpr auto retail_sha256=at1_pointer::retail_sha256;
enum class Widget { none, list, confirmation, quantity };
constexpr Widget widget(unsigned phase) {
    switch (phase) {
    case 3: case 10: return Widget::list;
    case 1: case 7: case 14: return Widget::confirmation;
    case 6: case 13: return Widget::quantity;
    default: return Widget::none;
    }
}
// Issued only by the source framework owner ledger, never by a host UI event.
struct Binding {
 std::uint32_t owner{}, stack{}, phase{}, shop_id{};
 std::uint64_t generation{}, scope{};
 bool active{};
 bool operator==(const Binding&) const = default;
};
// All three Shop widgets belong to the same live framework invocation.
inline bool owns(SourceRamView ram,const Binding &b,Widget expected) {
    const auto o=b.owner;
    return b.active && b.generation && b.scope && b.stack && !(b.stack&15) &&
        !(o&15) && ram.range(o,73584) && widget(b.phase)==expected &&
        ram.u16(o)==b.phase && ram.u16(o+2)==b.phase && !(ram.u32(o+4)&1) && ram.u32(o+8)==o &&
        ram.u16(o+1038)==b.shop_id && ram.u32(o+28)==17 && ram.u32(o+24)==0x2dbba8;
}
inline bool read_item(SourceRamView ram,unsigned o,std::array<std::uint32_t,3> &item) {
    item={ram.u16(o+1044),ram.u16(o+3312),ram.u16(o+70750)};
    return item[0]<566 && item[2]<=566 && item[1]<item[2] && ram.u16(o+63376+item[1]*2)==item[0];
}
using at1_pointer::RowDraw;
using at1_pointer::FinishDraw;
struct Update {std::uint32_t pc{},owner{},stack{},return_pc{};};
using at1_pointer::Read;
using Row = at1_pointer::ListRow;
struct ListState {
    Binding binding{};
    int count{}, scroll{}, visible{}, selected{};
    std::uint16_t selector_flags{};
    std::array<std::uint32_t, 2> layout{};
};
struct Snapshot : at1_pointer::ListSnapshot<ListState,5> {};
bool same_surface(const Snapshot&,const Snapshot&);
struct Action {ActionKind kind{};int ordinal{-1},item_id{-1};std::uint32_t setter_pc{},widget{};};
using LiveList=at1_pointer::InventoryView<ListState>;
bool read_list(SourceRamView,Binding,LiveList &,bool allow_empty=false);
bool same_header(const ListState &,const ListState &);
bool valid_update(Binding,Update);
bool selector_ready(SourceRamView,Binding,Read,const LiveList &,bool cancelling,unsigned original);
class Bridge : public at1_pointer::ListBridge<ListState,Snapshot,Action,Update,2224> {
public:
    using ListBridge::ListBridge;
 void bind(Binding);
 bool active(SourceRamView) const;
 bool row_draw(SourceRamView,RowDraw);
 bool finish_draw(SourceRamView,FinishDraw,Snapshot&);
};
}

namespace ps2::at1_shop_pointer {
// Modal quantity adjustment only. This never accepts a purchase or sale.
struct QuantitySnapshot {
 Binding binding{};Viewport viewport{};std::uint64_t frame{};
 std::array<std::uint8_t,88> widget{};
 std::array<std::uint32_t,3> item{};
 Rect panel{},decrement{},increment{};
};
bool quantity_matches(SourceRamView,const QuantitySnapshot&);
bool same_surface(const QuantitySnapshot&,const QuantitySnapshot&);
class QuantityBridge {
public:
 explicit QuantityBridge(std::string_view hash={}):supported_(hash==retail_sha256){}
 void cancel();
 bool begin(SourceRamView,Binding,std::uint64_t,Viewport,unsigned object,unsigned caller);
 bool row(SourceRamView,unsigned stack,unsigned descriptor);
 bool finish(SourceRamView,unsigned stack,unsigned object,QuantitySnapshot&);
 // action=0 click, +1 wheel up, -1 wheel down. Return source direction only.
 unsigned direction(SourceRamView,const QuantitySnapshot&,double x,double y,int action,std::uint64_t revision) const;
private:
 bool supported_{},drawing_{},seen_{},failed_{};QuantitySnapshot staged_{};
};
}
