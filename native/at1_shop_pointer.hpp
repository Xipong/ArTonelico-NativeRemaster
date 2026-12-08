#pragma once
#include "at1_pointer.hpp"
#include "at1_list_records.hpp"
namespace ps2::at1_shop_pointer {
using at1_pointer::Rect; using at1_pointer::Viewport; using at1_pointer::Event;
using at1_pointer::EventKind; using at1_pointer::ActionKind;
inline constexpr auto retail_sha256=at1_pointer::retail_sha256;
// Issued only by the source framework owner ledger, never by a host UI event.
struct Binding {
 std::uint32_t owner{}, stack{}, phase{}, shop_id{};
 std::uint64_t generation{}, scope{};
 bool active{};
 bool operator==(const Binding&) const = default;
};
struct RowDraw {std::uint32_t pc{},stack{},sprite{};};
struct FinishDraw {std::uint32_t pc{},widget{},stack{};};
struct Update {std::uint32_t pc{},owner{},stack{},return_pc{};};
struct Read {std::uint32_t pc{},selector{},stack{},return_pc{};};
struct Row {Rect rect{};int ordinal{-1},item_id{-1};};
struct ListState {
    Binding binding{};
    int count{}, scroll{}, visible{}, selected{};
    std::uint16_t selector_flags{};
    std::array<std::uint32_t, 2> layout{};
};
struct Snapshot : ListState {
    Viewport viewport{};
    std::uint64_t frame{};
    ::at1::source_ui::ListRecords records;
    std::array<Row, 5> rows{};
};
bool same_surface(const Snapshot&,const Snapshot&);
struct Action {ActionKind kind{};int ordinal{-1},item_id{-1};std::uint32_t setter_pc{},widget{};};
class Bridge {
public:
 explicit Bridge(std::string_view computed_boot_elf_sha256={});
 void bind(Binding);void cancel_actions();void cancel();
 bool active(std::span<const std::uint8_t>) const;
 bool begin_draw(Binding,std::uint64_t,Viewport);
 bool row_draw(std::span<const std::uint8_t>,RowDraw);
 bool finish_draw(std::span<const std::uint8_t>,FinishDraw,Snapshot&);
 Action handle(Event,const Snapshot&,Binding,std::span<const std::uint8_t>,Update);
 bool cancel_pending() const {return pending_row_==-2;}
 bool cancel_input(Event,const Snapshot&,Binding,std::span<const std::uint8_t>,Update);
 Action scroll(Event,int,const Snapshot&,Binding,std::span<const std::uint8_t>,Update, int from=-1);
 std::uint32_t pressed_read(std::span<const std::uint8_t>,Binding,Read,std::uint32_t);
private:
 bool supported_{},drawing_{},draw_failed_{};Binding live_{};
 Snapshot staged_{},armed_{},pending_{};std::array<bool,5> seen_{};
 int armed_row_{-1},pending_row_{-1};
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
bool quantity_matches(std::span<const std::uint8_t>,const QuantitySnapshot&);
bool same_quantity(const QuantitySnapshot&,const QuantitySnapshot&);
class QuantityBridge {
public:
 explicit QuantityBridge(std::string_view hash={}):supported_(hash==retail_sha256){}
 void cancel();
 bool begin(std::span<const std::uint8_t>,Binding,std::uint64_t,Viewport,unsigned object,unsigned caller);
 bool row(std::span<const std::uint8_t>,unsigned stack,unsigned descriptor);
 bool finish(std::span<const std::uint8_t>,unsigned stack,unsigned object,QuantitySnapshot&);
 // action=0 click, +1 wheel up, -1 wheel down. Return source direction only.
 unsigned direction(std::span<const std::uint8_t>,const QuantitySnapshot&,double x,double y,int action,std::uint64_t revision) const;
private:
 bool supported_{},drawing_{},seen_{},failed_{};QuantitySnapshot staged_{};
};
}

namespace ps2::at1_shop_pointer {
struct ConfirmationSnapshot {
 Binding binding{};Viewport viewport{};std::uint64_t frame{};
 int selected{};std::uint16_t selector_flags{},selector_status{};
 std::array<std::uint8_t,2> enabled{};
 std::array<std::uint16_t,2> results{};
 std::array<std::uint8_t,88> quantity{};
 std::array<std::uint8_t,16> labels{};
 std::array<std::uint32_t,3> item{};
 std::array<std::uint32_t,2> layout{};
 std::array<Rect,2> rows{};
};
bool confirmation_rows_match(std::span<const std::uint8_t>,const ConfirmationSnapshot&);
bool confirmation_matches(std::span<const std::uint8_t>,const ConfirmationSnapshot&,int selected);
bool same_confirmation(const ConfirmationSnapshot&,const ConfirmationSnapshot&);
class ConfirmationBridge {
public:
 explicit ConfirmationBridge(std::string_view hash={}):supported_(hash==retail_sha256){}
 void cancel();
 bool begin(std::span<const std::uint8_t>,Binding,std::uint64_t,Viewport,unsigned object,unsigned caller);
 bool row(std::span<const std::uint8_t>,unsigned stack,unsigned descriptor);
 bool finish(std::span<const std::uint8_t>,unsigned stack,unsigned object,ConfirmationSnapshot&);
 int hit(std::span<const std::uint8_t>,const ConfirmationSnapshot&,double x,double y,std::uint64_t revision) const;
private:
 bool supported_{},drawing_{},failed_{};std::array<bool,2> seen_{};ConfirmationSnapshot staged_{};
};
}
