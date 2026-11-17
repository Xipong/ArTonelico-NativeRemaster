#pragma once
#include "at1_items_pointer.hpp"
namespace ps2::at1_items_target {
using Parent=at1_items_pointer::Binding;
using Rect=at1_pointer::Rect;
using Viewport=at1_pointer::Viewport;
struct Binding {
 Parent parent{};std::uint32_t owner{};std::uint64_t generation{};
 bool operator==(const Binding&) const=default;
};
// The original selector is row-major; the eight rendered cards are column-major.
constexpr int physical_card(int ordinal){return ordinal>=0&&ordinal<8?(ordinal%2)*4+ordinal/2:-1;}
constexpr int selector_ordinal(int card){return card>=0&&card<8?(card%4)*2+card/4:-1;}
struct Card {
 std::int16_t actor{-1};std::uint8_t visible{},enabled{},opacity{};
 std::uint32_t x{},y{};std::array<std::uint8_t,48> descriptor{};Rect rect{};
};
struct Snapshot {
 Binding binding{};Viewport viewport{};std::uint64_t frame{};
 std::uint32_t item{};std::uint16_t phase{};int selected{};std::uint16_t flags{};
 std::array<Card,8> cards{};
};
bool active(std::span<const std::uint8_t>,Binding);
bool matches_after_focus(std::span<const std::uint8_t>,const Snapshot&,int ordinal);
bool same_surface(const Snapshot&,const Snapshot&);
class Bridge {
public:
 explicit Bridge(std::string_view hash={}):supported_(hash==at1_pointer::retail_sha256){}
 bool lifetime(std::span<const std::uint8_t>,Parent,std::uint32_t pc,std::uint32_t owner);
 Binding binding()const{return live_;}
 void reset();void cancel();
 bool begin(std::span<const std::uint8_t>,std::uint64_t,Viewport,std::uint32_t object,std::uint32_t caller);
 // PRE 11715c, after original type14 fill and frame; never accepts another card/owner.
 bool row(std::span<const std::uint8_t>,std::uint32_t stack,std::uint32_t descriptor);
 bool finish(std::span<const std::uint8_t>,std::uint32_t stack,std::uint32_t object,Snapshot&);
 int hit(std::span<const std::uint8_t>,const Snapshot&,double,double,std::uint64_t viewport)const;
private:
 bool supported_{},drawing_{},failed_{};std::uint64_t serial_{};Binding live_{};
 Snapshot staged_{};std::array<bool,8> seen_{};
};
}

