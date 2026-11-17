#pragma once
#include "at1_items_pointer.hpp"
namespace ps2::at1_items_categories {
using Binding=at1_items_pointer::Binding;
using Rect=at1_pointer::Rect;
using Viewport=at1_pointer::Viewport;
struct Snapshot {
    Binding binding{}; Viewport viewport{}; std::uint64_t frame{};
    int selected{}; std::uint16_t selector_flags{};
    std::array<std::uint8_t,8> enabled{};
    std::array<Rect,8> tabs{};
    std::array<std::uint32_t,5> layout{};
};
bool active(std::span<const std::uint8_t>,Binding);
bool matches(std::span<const std::uint8_t>,const Snapshot&);
bool same_surface(const Snapshot&,const Snapshot&);
class Bridge {
public:
    explicit Bridge(std::string_view hash={}):supported_(hash==at1_pointer::retail_sha256){}
    void cancel();
    bool begin(std::span<const std::uint8_t>,Binding,std::uint64_t,Viewport,std::uint32_t object,std::uint32_t caller);
    bool row(std::span<const std::uint8_t>,std::uint32_t stack,std::uint32_t descriptor);
    bool finish(std::span<const std::uint8_t>,std::uint32_t stack,std::uint32_t object,Snapshot&);
    int hit(std::span<const std::uint8_t>,Binding,const Snapshot&,double x,double y,std::uint64_t viewport) const;
private:
    bool supported_{},drawing_{},failed_{};
    Snapshot staged_{};std::array<bool,8> seen_{};
};
}
