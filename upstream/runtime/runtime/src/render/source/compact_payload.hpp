#pragma once

// Lossless transport encoding only. Material authors and render-state owners
// continue to use WorldMaterialValues and screen_source::Primitive.
#include "at1_screen_source.hpp"
#include <array>
#include <cassert>
#include <tuple>
#include <utility>
#include <vector>
#include <optional>
#include <type_traits>

namespace ps2::renderer::source {

struct SmallGlobals {
    using Globals=scene_source::WorldMaterialGlobals;
    std::uint64_t value{};
    std::uint32_t fields{};
    std::optional<bool> second_context;

    // For material commands, only the explicitly written fields can affect
    // their consumer. The separate screen shape still uses exact packing.
    static std::optional<SmallGlobals> pack_write(const Globals &source) noexcept {
        SmallGlobals result{0,source.fields,source.second_context};
        switch(source.fields) {
        case 0: break;
        case Globals::scan_mask: result.value=source.scan_mask_value;break;
        case Globals::texture_alpha: result.value=source.texture_alpha_value;break;
        case Globals::fog_color: result.value=source.fog_color_value;break;
        case Globals::dither_matrix: result.value=source.dither_matrix_value;break;
        case Globals::dither: result.value=source.dither_value;break;
        case Globals::color_clamp: result.value=source.color_clamp_value;break;
        case Globals::alpha_blend: result.value=source.alpha_blend_value;break;
        default: return {};
        }
        return result;
    }
    static std::optional<SmallGlobals> pack(const Globals &source) noexcept {
        const auto result=pack_write(source);
        // For plain primitive equality, preserve the complete value,
        // including inactive fields. A noncanonical author uses the full row.
        return result && result->expand()==source ? result : std::nullopt;
    }
    Globals expand() const noexcept {
        Globals result;
        result.fields=fields;result.second_context=second_context;
        switch(fields) {
        case 0:break;
        case Globals::scan_mask:result.scan_mask_value=value;break;
        case Globals::texture_alpha:result.texture_alpha_value=value;break;
        case Globals::fog_color:result.fog_color_value=value;break;
        case Globals::dither_matrix:result.dither_matrix_value=value;break;
        case Globals::dither:result.dither_value=value;break;
        case Globals::color_clamp:result.color_clamp_value=value;break;
        case Globals::alpha_blend:result.alpha_blend_value=value;break;
        default:assert(false);break;
        }
        return result;
    }
};

// A field placement run owns a prefix of immutable geometry. Scalar material
// setters occurring between its placements belong at their original ordinal;
// including a trailing setter whose next consumer is outside this run. The
// producer only adds to an unpublished run, and the renderer alone advances
// the edit cursor after publication. An exact observer still closes the run.
class FieldGlobalEdits {
    struct Edit {std::size_t before;SmallGlobals value;};
    // Many authored room batches consist of just two adjacent placements.
    // Own their first scalar setter within this allocation, not in a second
    // single-element vector. Longer ordered prefixes allocate only on growth.
    std::optional<Edit> first_;
    std::vector<Edit> following_;
    std::size_t next_{};
    std::size_t size() const noexcept {return first_ ? 1+following_.size() : 0;}
    const Edit &at(std::size_t n) const noexcept {return n ? following_[n-1] : *first_;}
public:
    static constexpr std::size_t limit=256;
    bool append(std::size_t before,SmallGlobals value) {
        const auto count=size();
        if(count==limit)return false;
        assert(!count || at(count-1).before<=before);
        if(!count)first_=Edit{before,value};
        else following_.push_back({before,value});
        return true;
    }
    template<class Apply> void visit_before(std::size_t ordinal,std::size_t &next,Apply &&apply) const {
        while(next<size() && at(next).before==ordinal)apply(at(next++).value.expand());
        assert(next==size() || at(next).before>ordinal);
    }
    template<class Apply> void apply_before(std::size_t ordinal,Apply &&apply) {
        visit_before(ordinal,next_,std::forward<Apply>(apply));
    }
};

// A structured binding names every member of the canonical source aggregate.
// A future added/removed member fails the binding count at compile time. No
// serialized offsets, padding reads or compiler-specific layouts cross the
// render boundary. The material itself continues to have its canonical type.
template<class Primitive>
auto primitive_shape(Primitive &primitive) noexcept {
    auto &[topology,context,smooth,textured,fog,blend,antialias,fixed_uv,vertices,count,
           material_only,projection,texture,material,sample_u,sample_v,frame]=primitive;
    (void)material;
    return std::tie(topology,context,smooth,textured,fog,blend,antialias,fixed_uv,vertices,count,
                    material_only,projection,texture,sample_u,sample_v,frame);
}
struct CopyPrimitiveShape {
    template<class... T>
    auto operator()(const T&... values) const noexcept {return std::make_tuple(values...);}
};
struct CompactScreenPrimitive {
    using Primitive=screen_source::Primitive;
    using Shape=decltype(std::apply(CopyPrimitiveShape{},primitive_shape(std::declval<const Primitive &>())));
    Shape shape{};
    SmallGlobals globals;

    static std::optional<CompactScreenPrimitive> pack(const Primitive &source) noexcept {
        // Do not discard any material contexts, not even unselected values.
        if(source.material.contexts!=std::array<scene_source::WorldMaterialContext,2>{})return {};
        const auto values=SmallGlobals::pack(source.material);
        if(!values)return {};
        return CompactScreenPrimitive{std::apply(CopyPrimitiveShape{},primitive_shape(source)),*values};
    }
    Primitive expand() const noexcept {
        Primitive result;
        primitive_shape(result)=shape;
        static_cast<SmallGlobals::Globals &>(result.material)=globals.expand();
        return result;
    }
    bool operator==(const CompactScreenPrimitive &other) const noexcept {
        return shape==other.shape && globals.expand()==other.globals.expand();
    }
};

} // namespace ps2::renderer::source
