#pragma once
#include "at1_items_pointer.hpp"
#include "at1_shop_pointer.hpp"
#include <variant>

namespace ps2::at1_confirmation {
using Ram=::at1::source_ui::SourceRamView;
using Binding=std::variant<at1_items_pointer::Binding,at1_shop_pointer::Binding>;
using at1_pointer::Viewport;
using at1_pointer::Rect;

// Both callers use the same two-row 417C30 widget. Selection may change
// between hover and activation. All other state must still match the draw.
struct Identity {
    Binding binding;
    std::array<std::uint8_t,2> enabled{};
    std::uint16_t selector_flags{},selector_status{};
    std::array<std::uint32_t,2> layout{};
    std::array<std::uint32_t,3> item{};
    std::array<std::uint16_t,2> results{};
    std::array<std::uint8_t,16> labels{};
    std::array<std::uint8_t,88> quantity{};
    bool operator==(const Identity &) const = default;
};
struct Snapshot : Identity {
    Viewport viewport{};
    std::uint64_t frame{};
    int selected{};
    std::array<Rect,2> rows{};
};
bool active(Ram,at1_items_pointer::Binding);
bool matches(Ram,const Snapshot &,int selected=-1);
bool same_surface(const Snapshot &,const Snapshot &);
unsigned widget(const Binding &);
inline unsigned update_return(at1_shop_pointer::Binding b) {
    return b.phase==1 ? 0x2dbfe8u : b.phase==7 ? 0x2dc788u : 0x2dd13cu;
}
class Bridge {
public:
    explicit Bridge(std::string_view hash={}):supported_(hash==at1_pointer::retail_sha256){}
    void cancel() { staged_.frame=0; }
    bool begin(Ram,Binding,std::uint64_t,Viewport,unsigned object,unsigned caller);
    bool row(Ram,unsigned stack,unsigned descriptor);
    bool finish(Ram,unsigned stack,unsigned object,Snapshot &);
    int hit(Ram,Binding,const Snapshot &,double x,double y,std::uint64_t revision) const;
private:
    bool supported_{};
    Snapshot staged_{};
};
}
