#pragma once
#include "at1_pointer.hpp"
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
struct Snapshot {
 Binding binding{};Viewport viewport{};std::uint64_t frame{};
 int count{},scroll{},visible{},selected{};
 std::uint16_t selector_flags{};
 std::array<std::int16_t,566> ids{};
 std::array<std::uint8_t,566> flags{};
 std::array<std::uint8_t,58864> customization{};
 std::array<Row,5> rows{};
 std::array<std::uint32_t,2> layout{};
};
bool same_surface(const Snapshot&,const Snapshot&);
struct Action {ActionKind kind{};int ordinal{-1},item_id{-1};std::uint32_t setter_pc{},widget{};};
class Bridge {
public:
 explicit Bridge(std::string_view computed_boot_elf_sha256={});
 void bind(Binding);void cancel();
 bool active(std::span<const std::uint8_t>) const;
 bool begin_draw(Binding,std::uint64_t,Viewport);
 bool row_draw(std::span<const std::uint8_t>,RowDraw);
 bool finish_draw(std::span<const std::uint8_t>,FinishDraw,Snapshot&);
 Action handle(Event,const Snapshot&,Binding,std::span<const std::uint8_t>,Update);
 Action scroll(Event,int,const Snapshot&,Binding,std::span<const std::uint8_t>,Update);
 std::uint32_t pressed_read(std::span<const std::uint8_t>,Binding,Read,std::uint32_t);
private:
 bool supported_{},drawing_{},draw_failed_{};Binding live_{};
 Snapshot staged_{},armed_{},pending_{};std::array<bool,5> seen_{};
 int armed_row_{-1},pending_row_{-1};
};
}
