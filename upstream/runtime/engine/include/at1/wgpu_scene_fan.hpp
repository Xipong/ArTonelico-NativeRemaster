#pragma once

#include "at1/effect_author.hpp"
#include "at1/wgpu_scene.hpp"

namespace at1::wgpu_scene::fan {
// The actual pair at the render owner's ordered insertion point. Views are
// borrowed only during admission; a successful append must retain the pair.
struct Pair {
    At1HalTextureView color{}, depth{};
    std::uint64_t generation{}, layout{}, recording_epoch{};
    std::uint32_t width{}, height{}, logical_w{}, logical_h{}, depth_max{};
    float x_scale{};
    bool operator==(const Pair &) const = default;
};

enum class Use : std::uint8_t {
    native_depth_test, native_color_copy, native_depth_copy, native_seal,
    packed_color, packed_depth, unresolved,
};
struct Reader {
    std::uint64_t order{};
    Pair pair{};
    Use use{Use::unresolved};
};
struct Closure {
    Pair pair;
    std::uint64_t order{};
    std::uint64_t writes{}; // renderer's closure revision at this boundary
    // Complete ordered list of target-dependent operations in this owned
    // generation, including selection at seal; omissions are not a proof.
    // Packed GS reads/aliases, possible fallback and unresolved writes must
    // be supplied as such. Only the render owner can construct this list.
    std::span<const Reader> following;
};

// Only one complete source mesh on the initialized native color/depth pair.
// The source binding owns effective material equivalence; this is not a GS
// material classifier, a packed-VRAM writer, or permission to drop a reader.
inline bool can_publish(const effect_author::Group &source, std::uint32_t source_depth_max,
                        const Pair &live, std::uint64_t order, const Closure &proof) noexcept {
    if (proof.pair!=live || proof.order!=order || !live.color || !live.depth || live.color==live.depth ||
        !live.generation || !live.layout || !live.recording_epoch || live.recording_epoch==UINT64_MAX ||
        !proof.writes || !live.width || !live.height || !live.logical_w || !live.logical_h ||
        !(live.x_scale>0.f && live.x_scale<=1.f) || !source_depth_max || source_depth_max!=live.depth_max ||
        source.surfaces.size()!=1 || source.images.size()!=1 || source.passes.size()!=1) return false;
    const auto &chart=source.surfaces.front().clip;
    const auto *draw=std::get_if<effect_author::MeshDraw>(&source.passes.front());
    if (chart.width!=live.logical_w || chart.height!=live.logical_h || !draw || draw->target ||
        !draw->geometry || draw->image!=source.images.front().ordinal || !source.images.front().generation ||
        !draw->material.valid() || draw->first || !draw->count || draw->count%3 ||
        draw->count!=draw->geometry->indices.size()) return false;

    bool sealed=false;
    for (const auto &reader:proof.following) {
        if (sealed || reader.order<=order || reader.pair!=live) return false;
        switch (reader.use) {
        case Use::native_depth_test:
        case Use::native_color_copy:
        case Use::native_depth_copy: break;
        case Use::native_seal: sealed=true; break;
        default: return false;
        }
        order=reader.order;
    }
    return sealed;
}
} // namespace at1::wgpu_scene::fan
