#pragma once

#include "native_model_tex2d.hpp"
#include "scene_transport.hpp"

namespace at1::native_model::cut {

// Render/load owners carry these identities across the queue. Frame alone,
// guest address alone, and a successful Shadow draw are not authority.
struct Invocation {
    scene_transport::Stamp stamp;
    std::uint64_t resource_generation{}, geometry_revision{}, invocation{}, order{};
    bool operator==(const Invocation &) const = default;
};
struct Attachment {
    std::uint64_t color{}, depth{}, generation{}; // resolved GPU attachment versions, not VRAM offsets
    std::uint16_t logical_w{}, logical_h{};
    std::uint32_t raster_w{}, raster_h{};
    bool operator==(const Attachment &) const = default;
};

enum class Depth { small_f32, large_f32, guest16, guest24, guest32 };
enum class Reader { color, depth, seal, guest_read, guest_texture, independent_target };
struct Read {
    Reader reader;
    std::uint64_t order;
    Attachment source;
};
struct Destination {
    scene_transport::Stamp stamp;
    Attachment target;
    std::span<const Read> readers;
    Depth depth{};
    bool rgba8_linear{}, single_sample{}, load_preserves_color_depth{};
    // Set only by the render owner after resolving every color/depth alias,
    // later legacy submission, feedback, and seal until this version retires.
    bool closed{};
};
struct Source {
    Invocation id;
    effect_author::Group group;
    // Owner's source comparison, not inferred from the HiP texture or from a
    // preview Material. These assert equality for a precisely bounded job.
    Depth depth{};
    bool opaque_replace{}, full_color_write{}, nearest_clamp{};
    bool coverage_and_depth_exact{};
    // Source SDK: the identified original call is all of this raster job,
    // and suppressing it preserves setup/transfer, state and other readers.
    bool raster_only_call{};
};
struct Reservation {
    Invocation id;
    Attachment target;
    // All fallible encoding is prepared but invisible. The reserved insertion
    // point belongs to the exact target; commit rechecks it atomically.
    enum class State { queued, shadow, prepared } state{};
};
enum class Refusal { none, source, draws, material, destination, reader, delivery };

namespace detail {
inline bool opaque(const effect_author::Image &image) noexcept {
    const auto *p=std::get_if<effect_author::Image::Rgba>(&image.pixels);
    return p && *p && (*p)->width && (*p)->height &&
        std::uint64_t((*p)->width)*(*p)->height==(*p)->pixels.size() &&
        image.sampling==effect_author::Image::Sampling::premultiplied && !image.linear &&
        std::ranges::all_of((*p)->pixels,[](const auto &pixel) { return pixel[3]==255; });
}
}

// First cut class deliberately refuses non-opaque color, alpha tests/fail-write
// routing and integer-Z equivalence. RGBA8 linear output with alpha 1 makes
// premultiplied source-over a replace. A D32 comparison (including its tie
// rule) must be agreed explicitly; small- and large-near values cannot mix.
// Complete geometry comes only from the source owner, before native admission.
inline Refusal verify(const Source &source,const Destination &dest) noexcept {
    using namespace effect_author;
    const auto &id=source.id;
    const auto &group=source.group;
    if (!id.stamp || !id.resource_generation || !id.geometry_revision || !id.invocation || !id.order ||
        !source.coverage_and_depth_exact || !source.raster_only_call) return Refusal::source;
    if (group.surfaces.size()!=1 || group.images.size()!=1 || group.passes.size()!=1) return Refusal::draws;
    const auto &image=group.images.front();
    const auto *draw=std::get_if<MeshDraw>(&group.passes.front());
    if (!draw || draw->target || draw->image!=image.ordinal || image.generation!=id.resource_generation ||
        !draw->geometry || draw->first || !draw->count || draw->count%3 ||
        draw->count!=draw->geometry->indices.size() || draw->scissor) return Refusal::draws;
    const auto &vertices=draw->geometry->vertices;
    for (const auto index:draw->geometry->indices) {
        if (index>=vertices.size()) return Refusal::draws;
        const auto &v=vertices[index];
        if (!std::ranges::all_of(v.clip,[](float f) { return std::isfinite(f); }) || v.clip[3]<=0.f ||
            v.clip[2]<0.f || v.clip[2]>v.clip[3] || !std::ranges::all_of(v.uv,::at1::native_model::detail::unit) ||
            v.color!=std::array<float,4>{1,1,1,1}) return Refusal::draws;
    }
    const auto &mat=draw->material;
    if (!source.opaque_replace || !source.full_color_write || !source.nearest_clamp || !detail::opaque(image) ||
        !mat.valid() || mat.tint!=std::array<float,4>{1,1,1,1} || mat.blend!=Material::Blend::source_over ||
        mat.alpha.compare!=Material::AlphaCompare::always || !mat.depth_write) return Refusal::material;
    const auto &t=dest.target;
    const auto &clip=group.surfaces.front().clip;
    if (id.stamp!=dest.stamp || (source.depth!=Depth::small_f32 && source.depth!=Depth::large_f32) ||
        dest.depth!=source.depth ||
        !t.generation || !t.color || !t.depth || t.color==t.depth || !t.raster_w || !t.raster_h ||
        !clip.width || !clip.height || t.logical_w!=clip.width || t.logical_h!=clip.height ||
        !dest.rgba8_linear || !dest.single_sample ||
        !dest.load_preserves_color_depth || !dest.closed) return Refusal::destination;
    std::uint64_t last=id.order;
    bool sealed=false;
    for (const auto &r:dest.readers) {
        if (sealed || r.order<=last || r.source!=t) return Refusal::reader;
        switch (r.reader) {
        case Reader::color: case Reader::depth: break;
        case Reader::seal: sealed=true; break;
        default: return Refusal::reader;
        }
        last=r.order;
    }
    return sealed ? Refusal::none : Refusal::reader;
}

// Integration seam: invoke at the original pre-VIF caller *before* changing
// any branch. A render owner stages this exact immutable group in its ordered
// scene. A prepared insertion is not visible until commit. Commit is the
// render owner's atomic insertion at this position: false leaves the main
// target untouched; true makes this the only writer of this raster job. The
// producer invokes this synchronously before deciding whether to issue the old
// call. A stray receipt, queue acknowledgement or shadow cannot change it.
template<class Stage,class Commit>
Refusal deliver(const Source &source,const Destination &dest,Stage &&stage,Commit &&commit) {
    if (const auto result=verify(source,dest); result!=Refusal::none) return result;
    const auto receipt=stage(source.id,dest.target,source.group);
    if (!receipt || receipt->state!=Reservation::State::prepared ||
        receipt->id!=source.id || receipt->target!=dest.target) return Refusal::delivery;
    return commit(*receipt) ? Refusal::none : Refusal::delivery;
}

} // namespace at1::native_model::cut
