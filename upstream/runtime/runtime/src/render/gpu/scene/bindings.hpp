#pragma once

#include "field.hpp"

namespace ps2::renderer::gpu::hw {

namespace live {
// Reuse complete descriptors within one encoding invocation. No pointer key
// outlives the bind group holding its buffers/views, or the current layout.
struct SceneBindingKey {
    At1VkBuffer setup{}, arena{}, view{};
    At1VkTexture image{};
    At1VkSampler sampler{};
    At1VkTexture source{}, destination{}, depth{};
    std::uint64_t world{};
    At1VkBuffer program{};
    At1VkBuffer uv_left{},uv_right{};
    std::uint64_t setup_offset{},setup_size{UINT64_MAX};
    std::uint64_t view_offset{};
    bool operator==(const SceneBindingKey &) const = default;
};

// Bindings that sample real depth retire at source handoff. Keep the
// transient, persistent and paired-vertex budgets independent.
using SourceSceneBindings=DescriptorBindings<4,8>;
// Each scope retains the same descriptor and operand leases. Reset and
// texture retirement use this owner for source, World and visual programs.
extern std::unique_ptr<SceneBindings> world_uv_output_bindings;

SourceSceneBindings &source_scene_bindings();
SourceSceneBindings &world_scene_bindings();
// Prepared paired vertices bind one group per pose page, material page and
// image. Its own index keeps the World material sets from evicting them.
using WorldVertexBindings=DescriptorBindings<4,32>;
WorldVertexBindings &world_vertex_bindings();
// A cached descriptor is a lookup aid. Once the source retires and no
// recorded scene owns this decoded value, drop just its cached descriptors.
// Encoded and in-flight Vulkan work still retains its own sets and image.
void release_retired_texture_bindings(const std::shared_ptr<DecodedTexture> &texture);
SourceSceneBindings &world_candidate_bindings();
FieldMetadataGroups &source_field_metadata_groups();
void reset_scene_binding_caches();

At1VkDescriptorSet create_scene_material_group(const SceneBindingKey &key);

At1VkDescriptorSet create_fork_alpha_group(std::uint64_t view_offset,At1VkTexture retained);

inline WorldParameters own_world_uv_slice(NativeBufferSlice slice) {
    at1VkBufferAddRef(slice.buffer);
    return {slice,SceneBuffer(slice.buffer,[](At1VkBuffer buffer){at1VkBufferRelease(buffer);})};
}

std::shared_ptr<const WorldUvResident> resolve_world_uv_value(const std::shared_ptr<scene_source::WorldUvValue> &value);

std::shared_ptr<const WorldUvResident> retained_world_uv_value(
        const std::shared_ptr<scene_source::WorldUvValue> &value);

// A sampled UV expression may write a new value on this encoder. Only the
// other draws in this recording can consume that value before submission.
using WorldUvSamples=std::unordered_map<std::shared_ptr<const WorldUvResident>,std::shared_ptr<const WorldUvResident>>;
std::shared_ptr<const WorldUvResident> sample_world_uv_value(At1VkEncoder encoder,
        const std::shared_ptr<scene_source::WorldUvValue> &value,std::int64_t time_ns,
        WorldUvSamples &samples,const std::function<void()> &before_compute);

// One raster contract for ordinary sources and sampled poses. Variants
// resolve once per run; color and conditional depth finish in authored order per shape.
struct RasterPipelines {
    At1VkRenderPipeline color{},depth{};
};

RasterPipelines prepare_raster_pipelines(const Look &look,WorldPath path=WorldPath::none);

template<class Draw>
void record_split_shapes(const Run &run,const Look &look,std::uint32_t at,Draw &&draw,
                         WorldPath path=WorldPath::none,const RasterPipelines *prepared=nullptr) {
    if (!run.shapes) return;
    const bool fixed=run.counts.empty();
    const auto stride=fixed ? run.vertices/run.shapes : 0;
    const auto [color,depth]=prepared ? *prepared : prepare_raster_pipelines(look,path);
    for (unsigned i=0;i<run.shapes;++i) {
        const auto count=fixed ? stride : run.counts[i];
        draw(color,look,false,at,count);
        if (look.two_pass) draw(depth,look,true,at,count);
        at+=count;
    }
}

} // namespace live
} // namespace ps2::renderer::gpu::hw
