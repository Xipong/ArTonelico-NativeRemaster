#pragma once

#include "field.hpp"

namespace ps2::renderer::gpu::hw {

namespace live {
// Separate from scene admission/selection: this observer runs only after an
// actual native sampler draw is encoded. Multiple compatible strips can share
// one source binding and yield one line. No output outside the scene QA range.

// Reuse complete descriptors within one encoding invocation. No pointer key
// outlives the bind group holding its buffers/views, or the current layout.
struct SceneBindingKey {
    At1VkBuffer setup{}, arena{}, view{};
    At1VkTexture image{};
    At1VkSampler sampler{};
    At1VkTexture source{}, destination{}, depth{};
    bool world{};
    At1VkBuffer program{};
    At1VkBuffer uv_left{},uv_right{};
    std::uint64_t setup_offset{},setup_size{AT1_VK_WHOLE_SIZE};
    std::uint64_t view_offset{};
    bool operator==(const SceneBindingKey &) const = default;
};

struct SceneBindingKeyHash {
    std::size_t operator()(const SceneBindingKey &k) const noexcept {
        auto mix = [](std::size_t h, std::uintptr_t v) noexcept {
            h ^= static_cast<std::size_t>(v) + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
            return h;
        };
        std::size_t h = static_cast<std::size_t>(k.world);
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.setup));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.arena));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.view));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.image));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.sampler));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.source));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.destination));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.depth));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.program));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.uv_left));
        h = mix(h, reinterpret_cast<std::uintptr_t>(k.uv_right));
        h = mix(h,k.setup_offset);
        h = mix(h,k.setup_size);
        h = mix(h,k.view_offset);
        std::uint64_t z = static_cast<std::uint64_t>(h);
        z ^= z >> 30;
        z *= 0xbf58476d1ce4e5b9ull;
        z ^= z >> 27;
        z *= 0x94d049bb133111ebull;
        z ^= z >> 31;
        return static_cast<std::size_t>(z);
    }
};

class SceneBindings {
    struct Entry { SceneBindingKey key{}; At1VkDescriptorSet group{}; std::uint64_t used{}; };
    std::array<Entry,8> entries_{};
    std::uint64_t serial_{};
    unsigned recent_{};
public:
    SceneBindings() = default;
    SceneBindings(const SceneBindings &) = delete;
    ~SceneBindings() { for (auto &entry:entries_) if (entry.group) at1VkDescriptorSetRelease(entry.group); }

    template<class Create>
    At1VkDescriptorSet get(const SceneBindingKey &key, Create create, bool &hit) {
        hit=true;
        const auto use=[&](unsigned i) {
            recent_=i; entries_[i].used=++serial_; return entries_[i].group;
        };
        if (const auto &last=entries_[recent_]; last.group && last.key==key) return use(recent_);
        unsigned victim=0;
        for (unsigned i=0;i<entries_.size();++i) {
            const auto &entry=entries_[i];
            if (entry.group && entry.key==key) return use(i);
            if (!entry.group || (entries_[victim].group && entry.used<entries_[victim].used)) victim=i;
        }
        hit=false;
        const auto group=create();
        if (!group) return nullptr;
        auto &entry=entries_[victim];
        if (entry.group) at1VkDescriptorSetRelease(std::exchange(entry.group,nullptr));
        entry={key,group,0};
        return use(victim);
    }
};

// Output descriptors retain their storage pages and Vulkan device. Their
// cache shares the scene lifetime, including explicit renderer restarts.
extern std::unique_ptr<SceneBindings> world_uv_output_bindings;

// Raster bindings shared by compatible resources. Decoded images stay visible
// to TextureDecoder::cache_usage. A source descriptor that samples a real
// depth plane is released at handoff so it cannot pin a retired attachment.
// Fixed four-way sets avoid heap churn and a full-cache scan on every miss.
class SourceSceneBindings {
    struct Entry {
        SceneBindingKey key{};
        std::shared_ptr<DecodedTexture> texture;
        At1VkDescriptorSet group{};
        std::uint64_t used{};
    };
    static constexpr unsigned ways=4, sets=8;
    std::array<Entry,ways*sets> entries_{};
    std::uint64_t serial_{},render_gen_{};
    Entry *recent_{};
    bool has_surface_inputs_{};
public:
    SourceSceneBindings()=default;
    SourceSceneBindings(const SourceSceneBindings &)=delete;
    ~SourceSceneBindings(){clear();}
    void clear() {
        if(!recent_)return;
        for(auto &entry:entries_) {
            if(entry.group)at1VkDescriptorSetRelease(entry.group);
            entry={};
        }
        recent_=nullptr;serial_=0;has_surface_inputs_=false;
    }
    void release_surface_inputs(At1VkTexture unused_depth) {
        if(!std::exchange(has_surface_inputs_,false))return;
        for(auto &entry:entries_) if(entry.group && entry.key.depth!=unused_depth) {
            at1VkDescriptorSetRelease(entry.group);
            entry={};
        }
    }
    long pins(const DecodedTexture *texture) const {
        return std::ranges::count_if(entries_,[&](const Entry &entry) {return entry.texture.get()==texture;});
    }
    void release_texture(const DecodedTexture *texture) {
        for(auto &entry:entries_) if(entry.texture.get()==texture) {
            at1VkDescriptorSetRelease(entry.group);
            entry={};
        }
    }
    void begin_source(std::uint64_t render_gen) {
        if(render_gen_!=render_gen) {clear();render_gen_=render_gen;}
    }
    template<class Create>
    At1VkDescriptorSet get(const SceneBindingKey &key,const std::shared_ptr<DecodedTexture> &texture,
                         Create create,bool &hit,bool surface_input=false) {
        hit=true;
        const auto use=[&](Entry &entry) {
            recent_=&entry;entry.used=++serial_;return entry.group;
        };
        if(recent_ && recent_->group && recent_->key==key)return use(*recent_);
        auto *set=entries_.data()+(SceneBindingKeyHash{}(key)&(sets-1))*ways;
        auto *victim=set;
        for(unsigned i=0;i<ways;++i) {
            auto &entry=set[i];
            if(entry.group && entry.key==key)return use(entry);
            if(!entry.group || (victim->group && entry.used<victim->used))victim=&entry;
        }
        hit=false;
        // A failed admission must neither corrupt the old cache entry nor
        // release its group twice on a later clear.
        const auto group=create();
        if(!group)return nullptr;
        if(victim->group)at1VkDescriptorSetRelease(victim->group);
        *victim={key,texture,group,0};
        has_surface_inputs_|=surface_input;
        return use(*victim);
    }
};
inline static SourceSceneBindings &source_scene_bindings() {
    static SourceSceneBindings instance;
    return instance;
}
SourceSceneBindings &world_scene_bindings();
// A cached descriptor is a lookup aid. Once the source retires and no
// recorded scene owns this decoded value, drop just its cached descriptors.
// Encoded and in-flight Vulkan work still retains its own sets and image.
void release_retired_texture_bindings(const std::shared_ptr<DecodedTexture> &texture);
SourceSceneBindings &world_candidate_bindings();
FieldMetadataGroups &source_field_metadata_groups();
void reset_scene_binding_caches();

// An ordered draw has one pose and one setup. Both resident poses and
// replay slices obey storage binding alignment. Bind the pose at that exact
// slice so a zero candidate selects it through the ordinary rigid shader.
At1VkDescriptorSet ordered_rigid_pose(const NativeBufferSlice &pose,SceneBindings &bindings);

At1VkDescriptorSet create_scene_material_group(const SceneBindingKey &key);

At1VkDescriptorSet create_fork_alpha_group(std::uint64_t view_offset,At1VkTexture retained);

inline WorldParameters own_world_uv_slice(NativeBufferSlice slice) {
    at1VkBufferAddRef(slice.buffer);
    return {slice,SceneBuffer(slice.buffer,[](At1VkBuffer buffer){at1VkBufferRelease(buffer);})};
}

std::shared_ptr<WorldUvResident> resident_world_uv_words(std::array<std::uint32_t,2> words,bool source_visible=false);

std::shared_ptr<WorldUvResident> materialize_world_uv(At1VkEncoder encoder,
        const scene_source::WorldUvExpression &expression,WorldModelUniform program,
        const scene_source::Matrix &model,const std::shared_ptr<const WorldUvResident> &dependency,
        const std::function<void()> &before_compute);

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
    bool complete(const Look &look) const {
        return color && (!look.two_pass || depth);
    }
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
