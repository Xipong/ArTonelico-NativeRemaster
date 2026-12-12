#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <type_traits>

namespace at1::display_resources {

// Render surfaces are objects. Their identities contain neither an address in
// emulated video memory nor a renderer allocation, and outlive a bank switch.
struct SurfaceId {
    std::uint64_t value{};
    explicit operator bool() const noexcept { return value!=0; }
    bool operator==(const SurfaceId &) const = default;
};
// rgb8_alpha1 is offscreen-only: RGB888 with original GS destination alpha.
enum class ColorFormat : std::uint8_t { rgba8, rgb8, rgba5551, rgb8_alpha1 };
enum class DepthFormat : std::uint8_t { unsigned32, unsigned24, unsigned16 };
struct SurfaceSpec {
    std::uint32_t width{},height{};
    ColorFormat color{};
    DepthFormat depth{};
    bool operator==(const SurfaceSpec &) const = default;
};
struct Scanout {
    std::uint32_t width{},height{};
    bool interlaced{},frame_mode{};
    bool operator==(const Scanout &) const = default;
};
struct Viewport {
    std::int32_t left{},top{};
    std::uint32_t width{},height{};
    bool operator==(const Viewport &) const = default;
};
struct Clear {
    bool enabled{};
    // Unscaled authored color bytes: alpha 128 remains 128. The renderer owns
    // the surface's storage conversion, just as for other source colors.
    std::uint32_t rgba{},depth{};
    bool operator==(const Clear &) const = default;
};
struct DisplayResources {
    std::uint64_t object{},epoch{},lifetime{};
    std::array<SurfaceId,2> colors{};
    SurfaceId depth{};
    SurfaceSpec spec{};
    Scanout scanout{};
};
using Lease=std::shared_ptr<const DisplayResources>;
struct Turn {
    Lease resources;
    std::uint64_t serial{};
    std::uint32_t source_counter{};
    std::uint8_t draw_bank{},present_bank{};
    Viewport viewport{};
    Clear clear{};
    bool initializing{};
    SurfaceId draw_color() const noexcept { return resources->colors[draw_bank]; }
    SurfaceId present_color() const noexcept { return resources->colors[present_bank]; }
};

namespace detail {
inline std::atomic<std::uint64_t> next_surface{1},next_lifetime{1};
inline std::uint64_t take(std::atomic<std::uint64_t> &counter,unsigned count) {
    auto value=counter.load(std::memory_order_relaxed);
    for (;;) {
        if (!value || value>std::numeric_limits<std::uint64_t>::max()-count)
            throw std::overflow_error("native display resource identity exhausted");
        if (counter.compare_exchange_weak(value,value+count,std::memory_order_relaxed)) return value;
    }
}
inline void reserve(std::atomic<std::uint64_t> &counter,std::uint64_t used) {
    if (used==std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("restored native display identity exhausted");
    auto next=counter.load(std::memory_order_relaxed);
    while (next<=used && !counter.compare_exchange_weak(next,used+1,std::memory_order_relaxed)) {}
}
}

struct Snapshot {
    DisplayResources resources{};
    std::uint64_t serial{};
    Clear last_clear{};
    bool active{};
    std::array<SurfaceId,2> texture_colors{};
};
static_assert(std::is_trivially_copyable_v<Snapshot>);

// The game's display author has one active two-color/one-depth set. Submitted
// turns retain the previous set across reinitialization and source retirement.
// All mutation is on the source thread; consumers receive immutable leases.
class Owner {
    Lease current_;
    std::uint64_t serial_{};
    Clear last_clear_{};
    std::array<SurfaceId,2> texture_colors_{};
public:
    const Lease &current() const noexcept { return current_; }
    void reset() noexcept { current_.reset();texture_colors_={}; }
    SurfaceId texture_color(unsigned selection) const noexcept {
        return selection<texture_colors_.size() ? texture_colors_[selection] : SurfaceId{};
    }
    void bind_texture_color(unsigned selection,unsigned bank) {
        if(!current_ || selection>=texture_colors_.size() || bank>=current_->colors.size())
            throw std::invalid_argument("invalid native display texture selection");
        texture_colors_[selection]=current_->colors[bank];
    }
    Snapshot snapshot() const noexcept {
        return {current_ ? *current_ : DisplayResources{},serial_,last_clear_,bool(current_),texture_colors_};
    }
    void restore(const Snapshot &saved,std::uint64_t epoch) {
        if (!saved.active) { reset();return; }
        auto resources=saved.resources;
        if (!epoch || !resources.object || !resources.lifetime ||
            !resources.colors[0] || !resources.colors[1] || !resources.depth ||
            resources.colors[0]==resources.colors[1] || resources.colors[0]==resources.depth ||
            resources.colors[1]==resources.depth || !resources.spec.width || !resources.spec.height ||
            resources.spec.width>4096 || resources.spec.height>4096 ||
            resources.spec.color>ColorFormat::rgba5551 || resources.spec.depth>DepthFormat::unsigned16 ||
            !resources.scanout.width || !resources.scanout.height ||
            resources.scanout.width>4096 || resources.scanout.height>8192)
            throw std::invalid_argument("invalid native display snapshot");
        for(auto id:saved.texture_colors)
            if(id && id!=resources.colors[0] && id!=resources.colors[1])
                throw std::invalid_argument("restored display texture belongs to another lifetime");
        resources.epoch=epoch;
        for (auto id:resources.colors) detail::reserve(detail::next_surface,id.value);
        detail::reserve(detail::next_surface,resources.depth.value);
        detail::reserve(detail::next_lifetime,resources.lifetime);
        current_=std::make_shared<const DisplayResources>(resources);
        if (serial_<saved.serial) serial_=saved.serial;
        last_clear_=saved.last_clear;
        texture_colors_=saved.texture_colors;
    }
    Lease initialize(std::uint64_t object,std::uint64_t epoch,SurfaceSpec spec,Scanout scanout) {
        if (!object || !epoch || !spec.width || !spec.height ||
            spec.width>4096 || spec.height>4096 ||
            spec.color>ColorFormat::rgba5551 || spec.depth>DepthFormat::unsigned16 ||
            !scanout.width || !scanout.height || scanout.width>4096 || scanout.height>8192)
            throw std::invalid_argument("invalid native display dimensions or owner");
        const auto first=detail::take(detail::next_surface,3);
        current_=std::make_shared<const DisplayResources>(DisplayResources{
            object,epoch,detail::take(detail::next_lifetime,1),
            {{{first},{first+1}}},{first+2},spec,scanout});
        last_clear_={true,0x80000000u,0};
        texture_colors_={};
        return current_;
    }
    Turn turn(std::uint32_t source_counter,Clear clear,bool initializing=false) {
        if (!current_) throw std::logic_error("native display has no source owner");
        if (serial_==std::numeric_limits<std::uint64_t>::max())
            throw std::overflow_error("native display publication serial exhausted");
        if (clear.enabled) last_clear_=clear;
        else { clear.rgba=last_clear_.rgba;clear.depth=last_clear_.depth; }
        const auto bank=std::uint8_t(source_counter&1u);
        return {current_,++serial_,source_counter,bank,std::uint8_t(bank^1u),
            {0,0,current_->spec.width,current_->spec.height},clear,initializing};
    }
};

// Installed by the ordered graphics command owner. There is one publication
// for each completed source bank selection, including both initial clears.
using Consumer=bool (*)(const Turn &);
inline std::atomic<Consumer> consumer{};

}
