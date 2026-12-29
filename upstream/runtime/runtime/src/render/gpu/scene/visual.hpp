#pragma once

#include "world.hpp"
#include "effect_raster.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

struct HeldFieldWave {
    using Box=scene_snapshot_batch::Rect;
    struct Binding {
        std::size_t offset{}, size{};
        unsigned index{};
    };
    // Shapes are contiguous both in the tape and in its raster bounds.
    // The fold arena starts at pixel_offset within this wave.
    struct Batch {
        std::size_t action,raster,first,count;
        std::uint64_t pixel_offset;
        Box bounds;
        Binding binding;
    };
    std::vector<Batch> batches;
    std::size_t size() const { return batches.empty() ? 0 : batches.back().first+batches.back().count; }
    std::uint64_t pixels{};
    Binding binding;
};

// Source text owners can resubmit the very same immutable outline while a
// dialogue remains visible. The projected ink also depends on placement,
// clipping, alpha policy and drawable size, including edits at scene_prepare.
struct OutlineCapture {
    std::weak_ptr<const at1::native_ui::InkGeometry> geometry;
    std::uint32_t tint{},width{},height{};
    ScenePartyParam params{};
    std::shared_ptr<std::atomic_bool> submitted;
    bool matches(const OutlineCapture &other) const {
        return submitted && submitted->load(std::memory_order_acquire) &&
            !geometry.owner_before(other.geometry) && !other.geometry.owner_before(geometry) &&
            geometry.lock()==other.geometry.lock() && tint==other.tint &&
            width==other.width && height==other.height && params==other.params;
    }
};

struct HeldCanvasInk {
    std::unique_ptr<OutlineCapture> outline;
    At1VkTexture texture{};
    bool preserve_alpha{};
    At1VkDescriptorSet capture{};
    std::uint32_t width{},height{};
    std::uint64_t content_key{};
    std::uint64_t bytes() const noexcept { return std::uint64_t(width)*height*4; }
    ~HeldCanvasInk() {
        if (capture) at1VkDescriptorSetRelease(capture);
        if (texture) at1VkTextureRelease(texture);
    }
};

struct OwnedScene final : ::at1::vulkan_scene::VisualScene {
    struct Draw {
        Run run;
        std::uint32_t setup_index{};
        std::shared_ptr<DecodedTexture> texture;
        bool self_source{}, destination{}, blends_previous_sprite{};
        // Ordered source execution can read another already resolved bank.
        // The source tape pins that bank through this synchronous recording.
        At1VkTexture source{};
        At1VkDescriptorSet material{};
        // Admission proved one constant rectangle replacing both depth planes
        // over this scene's complete chart. Keep it with the immutable draw.
        bool full_depth_overwrite{};
        // Assigned with effect_ordinals during preparation, before any cache hit.
        mutable std::uint32_t effect_slot{};
    };
    struct Copy {
        scene_snapshot_batch::Rect source;
        bool operator==(const Copy &) const = default;
    };
    using Authored=std::shared_ptr<const ::at1::vulkan_scene::EffectRenderer::Recording>;
    using Buffer=std::shared_ptr<std::remove_pointer_t<At1VkBuffer>>;
    // Divide the dynamic tape into bounded immutable vertex pages. A source
    // tick can replace every EffectRaster object without invalidating pages
    // whose compiler inputs and selected vertices remain identical.
    struct EffectUpload {
        static constexpr std::size_t page_shapes=32;
        using Box=scene_snapshot_batch::Rect;
        struct Entry {
            std::size_t action{},raster{};
            std::shared_ptr<const internal::EffectRaster> source;
            std::uint32_t setup{};
            screen_source::EffectSample sample;
            Box scissor{};
            bool endpoint{};
            unsigned first{},vertices{};
            Box bounds{};
            bool field_triangle{};
            std::optional<std::uint32_t> translation;
            std::optional<internal::EffectRaster::Morph> morph;
            std::optional<screen_source::EffectCameraInput> camera;
            std::uint32_t projector_index{};

            unsigned gpu_mode() const noexcept {return camera ? 4u : morph ? morph->perspective ? 3u : 2u : translation ? 1u : 0u;}
            std::uint32_t parameter() const noexcept {return camera ? projector_index : morph ? morph->phase : translation.value_or(0u);}
            void clear_gpu() noexcept {translation.reset();morph.reset();}

            static Entry select(std::size_t action,std::size_t raster,const Draw &draw,
                                const screen_source::EffectSample &sample) {
                const auto &effect=*draw.run.effect;
                const auto *sc=draw.run.scissor;
                auto setup=draw.setup_index|(effect.authored_vertices.front().si&0xc0000000u);
                const auto endpoint=screen_source::same_effect_upload(sample,{effect.geometry->endpoint,effect.geometry->count});
                if(!endpoint && effect.geometry->slide && effect.cell_centers) {
                    const auto delta=effect.geometry->slide;
                    const auto &first=sample.vertices[0],&last=effect.geometry->endpoint[0];
                    const auto at=[&](int x,int y){return first.x+16*x==last.x && first.y+16*y==last.y;};
                    setup-=at(delta.x,delta.y)?2:at(delta.x+delta.prior_x,delta.y+delta.prior_y)?3:1;
                }
                return {action,raster,draw.run.effect,setup,sample,{sc[0],sc[1],sc[2],sc[3]},endpoint};
            }

            static Entry select_camera(std::size_t action,std::size_t raster,const Draw &draw,
                    screen_source::EffectCameraInput input) {
                const auto &key=input.key(*draw.run.effect->geometry);
                auto entry=select(action,raster,draw,{key.endpoint,key.count});
                entry.endpoint=false;
                entry.camera=std::move(input);
                return entry;
            }

            bool same_camera_vertices(const Entry &other) const noexcept {
                return camera && other.camera && source->recipe()==other.source->recipe() &&
                    screen_source::same_effect_camera_vertices(camera->first(*source->geometry),
                                                                other.camera->first(*other.source->geometry)) &&
                    screen_source::same_effect_camera_vertices(camera->last(*source->geometry),
                                                                other.camera->last(*other.source->geometry));
            }

            bool same_base(const Entry &other) const noexcept {
                return source==other.source || (source->recipe()==other.source->recipe() &&
                    std::ranges::equal(source->authored_vertices,other.source->authored_vertices,
                        [](const Vtx &a,const Vtx &b){return !std::memcmp(&a,&b,offsetof(Vtx,si));}));
            }

            // A GPU-translated page contains the exact authored vertices,
            // independent of the selected output shift. Its receipt still
            // compares the actual selected sample using matches().
            bool same_upload(const Entry &other) const noexcept {
                if(gpu_mode()!=other.gpu_mode())return false;
                if(!gpu_mode())return matches(other);
                if(action!=other.action || raster!=other.raster || setup!=other.setup || scissor!=other.scissor)return false;
                if(camera)return same_camera_vertices(other);
                if(morph)return morph->segment==other.morph->segment && source->recipe()==other.source->recipe() &&
                    (!morph->perspective || morph->perspective==other.morph->perspective ||
                     *morph->perspective==*other.morph->perspective);
                return same_base(other);
            }

            bool matches(const Entry &other) const noexcept {
                if(action!=other.action || raster!=other.raster || setup!=other.setup || scissor!=other.scissor)return false;
                if(camera || other.camera)
                    return same_camera_vertices(other) &&
                        std::bit_cast<std::uint32_t>(camera->phase)==std::bit_cast<std::uint32_t>(other.camera->phase) &&
                        std::bit_cast<std::array<std::uint32_t,16>>(camera->projector)==
                        std::bit_cast<std::array<std::uint32_t,16>>(other.camera->projector);
                if(endpoint!=other.endpoint || !screen_source::same_effect_upload(sample,other.sample))return false;
                // Interior compilation is completely determined by recipe
                // and sample. The endpoint also retains authored rounding.
                return endpoint ? same_base(other) : source==other.source || source->recipe()==other.source->recipe();
            }
        };
        // A paint can outlive the upload cache. It retains the numerical
        // samples and their bounds, but never the pages' GPU allocations.
        using Inputs=std::vector<Entry>;
        std::shared_ptr<const Inputs> inputs;
        struct Page {
            std::size_t first,count;
            Buffer buffer;
            bool operator==(const Page &) const = default;
        };
        std::vector<Page> pages;
    };
    // UI raster is held at its source pose. Persistent world
    // meshes and authored effect states never enter this vertex allocation.
    struct Geometry {
        Buffer vertices,setups,view,metadata;
        // Renderer-owned weak lookup: the retained scene pins the pages.
        mutable std::weak_ptr<const EffectUpload> sampled_effects;
        // These immutable upload operands have their own identity, independent
        // of the World/Canvas action roster and the indices of its consumers.
        std::array<float,4> view_words{};
        std::shared_ptr<const std::vector<std::uint32_t>> metadata_words;
        std::uint64_t raster_content{};
        std::vector<std::size_t> sampled_source_copies,canvas_actions;
        std::vector<std::uint32_t> topology;
        std::vector<Vtx> source_vertices;
        std::vector<std::array<std::uint32_t,kHwSetup>> source_setups;
        std::size_t zero_depth_sprite_end{};
        scene_snapshot_batch::Rect screen_writes{};
        std::optional<std::array<std::uint8_t,3>> opening_rgb;
        std::size_t black_clear_prefix{};
        struct SpriteSpan { std::size_t first,end;scene_snapshot_batch::Rect area; };
        std::vector<SpriteSpan> local_sprite_spans,ordered_sprite_spans;
        // One past the last surviving Screen attachment consumer, for the
        // ordinary and storage-sprite routes. A fresh clear can prepare a
        // known later reader without rescanning the tape at visual time.
        std::array<std::size_t,2> raw_screen_end{};
        bool bounded_writers{true},pixel_local_screen{},raster_only{};
        std::vector<scene_snapshot_batch::Rect> bounds;
        std::vector<HeldFieldWave> fields;
        std::vector<std::uint8_t> field_admission; // frozen inputs for sampled ordered waves
        std::size_t field_prefix{},prefix_waves{},prefix_draws{};
        scene_snapshot_batch::Rect prefix_patch{};
        // Share identity only after comparing the frozen operands of a complete
        // Screen prefix. The token owns no mesh, descriptor or image.
        std::shared_ptr<const char> prefix_identity;
        std::size_t prefix_words{},prefix_vertices{},prefix_setups{};
        bool same_field_prefix(const Geometry &other) const {
            if (!prefix_words || prefix_words!=other.prefix_words || prefix_draws!=other.prefix_draws ||
                prefix_vertices!=other.prefix_vertices || prefix_setups!=other.prefix_setups ||
                field_prefix!=other.field_prefix || prefix_waves!=other.prefix_waves ||
                prefix_patch!=other.prefix_patch) return false;
            if (!std::equal(topology.begin(),topology.begin()+prefix_words,other.topology.begin()) ||
                !std::equal(bounds.begin(),bounds.begin()+prefix_draws,other.bounds.begin()) ||
                !std::equal(source_setups.begin(),source_setups.begin()+prefix_setups,other.source_setups.begin()) ||
                std::memcmp(source_vertices.data(),other.source_vertices.data(),prefix_vertices*sizeof(Vtx)))
                return false;
            for (std::size_t i=0;i<prefix_waves;++i) {
                const auto &a=fields[i], &b=other.fields[i];
                if (!std::ranges::equal(a.batches,b.batches,[](const auto &x,const auto &y) {
                    return x.action==y.action && x.raster==y.raster && x.count==y.count && x.bounds==y.bounds;
                })) return false;
            }
            return true;
        }
        // A bounded CPU description lets the replay recognize returning terrain
        // after its GPU geometry has retired. Every variable-length range has
        // its length in the stream. Compare the complete bytes on a cold hit.
        using PrefixBytes=std::vector<std::byte>;
        mutable std::shared_ptr<const PrefixBytes> saved_prefix;
        std::shared_ptr<const PrefixBytes> describe_prefix() const {
            if (saved_prefix || !prefix_words) return saved_prefix;
            constexpr std::size_t limit=256*1024;
            auto bytes=std::make_shared<PrefixBytes>();
            const auto append=[&](const auto &range) {
                const auto data=std::as_bytes(std::span(range));
                const std::uint64_t size=data.size();
                if (sizeof(size)>limit-bytes->size() || size>limit-bytes->size()-sizeof(size)) return false;
                const auto length=std::as_bytes(std::span(&size,1));
                bytes->insert(bytes->end(),length.begin(),length.end());
                bytes->insert(bytes->end(),data.begin(),data.end());
                return true;
            };
            if (!append(std::array{field_prefix,prefix_waves}) || !append(std::array{prefix_patch}) ||
                !append(std::span(topology).first(prefix_words)) || !append(std::span(bounds).first(prefix_draws)) ||
                !append(std::span(source_setups).first(prefix_setups)) ||
                !append(std::span(source_vertices).first(prefix_vertices))) return {};
            for (const auto &wave:std::span(fields).first(prefix_waves)) {
                if (!append(std::array{wave.batches.size()})) return {};
                for (const auto &batch:wave.batches)
                    if (!append(std::array{batch.action,batch.raster,batch.count}) ||
                        !append(std::array{batch.bounds})) return {};
            }
            saved_prefix=bytes;
            return bytes;
        }
    };
    mutable std::shared_ptr<const Geometry> geometry;
    mutable bool geometry_current{};
    mutable std::size_t world_actions{}; // actual roster, not the frozen Screen plan
    // Time-dependent consumers of this exact action tape. The shared Screen
    // geometry can collapse a terminal World range, so it cannot own these
    // ordinals. Immutable raster/copy operands need no same-owner resampling.
    mutable std::vector<std::size_t> sample_actions;
    struct EffectOrdinal {std::size_t action,raster;};
    mutable std::vector<EffectOrdinal> effect_ordinals;
    mutable std::shared_ptr<const EffectUpload> effect_upload;
    mutable std::vector<std::uint32_t> topology;
    mutable std::uint64_t static_content_key{};
    // Geometry/material resources are prepared at publication. Visual time
    // only changes the parameters supplied by the owning object channels.
    void prepare_source() const;
    struct CanvasEvent {
        std::int64_t activation_ns{};
        std::shared_ptr<const HeldCanvasInk> ink; // empty is an authored visibility event
        scene_snapshot_batch::Rect bounds;
    };
    using CanvasEvents=std::vector<CanvasEvent>;
    static std::shared_ptr<const CanvasEvents> canvas_event(
        const std::shared_ptr<const CanvasEvents> &,std::shared_ptr<const HeldCanvasInk>,
        scene_snapshot_batch::Rect,std::int64_t);
    struct Canvas {
        std::shared_ptr<const HeldCanvasInk> ink;
        scene_snapshot_batch::Rect bounds;
        at1::native_ui::VisualOwner owner{};
        std::shared_ptr<const CanvasEvents> events;
        bool authored=true;
        struct Sample {
            std::shared_ptr<const HeldCanvasInk> ink;
            scene_snapshot_batch::Rect bounds{};
            explicit operator bool() const noexcept { return bool(ink); }
        };
        Sample sample(std::int64_t time_ns,bool authored_only=false) const noexcept {
            // Ordered source reads and discrete scanout can record the tape
            // before the independent visual clock publishes its event roster.
            // There is no event history to query yet; use the captured ink.
            if(authored_only)return authored ? Sample{ink,bounds} : Sample{};
            if(!events)return {ink,bounds};
            const auto next=std::upper_bound(events->begin(),events->end(),time_ns,
                [](auto time,const auto &event){return time<event.activation_ns;});
            if(next==events->begin())return {};
            const auto &event=*std::prev(next);
            return {event.ink,event.bounds};
        }
    };
    // The current resource lives on the draw itself. Only a change within
    // the sampling window needs a history, ordered by exclusive end time.
    struct PastResource {
        std::shared_ptr<const WorldInstance> value;
        std::int64_t until_ns{};
        std::int64_t since_ns{};
    };
    using PastResources=std::vector<PastResource>;
    using WorldLifetime=visual_state::WorldLifetime;
    struct World {
        std::shared_ptr<const WorldInstance> object;
        std::shared_ptr<const PastResources> resources;
        std::int64_t chart_since{};
        std::int64_t placement_seal{-1};
        // Membership is an independently published owner channel. Every
        // composition holding this instance observes its exact death event.
        std::shared_ptr<WorldLifetime> lifetime;
        struct Membership {
            std::shared_ptr<WorldLifetime> life;
            std::shared_ptr<const PastResources> resources;
            std::shared_ptr<const WorldInstance> object;
        };
        std::shared_ptr<const std::vector<Membership>> prior_memberships;
        bool authored=true;
        World(std::shared_ptr<const WorldInstance> value) :object(std::move(value)) {}
        const WorldInstance *operator->() const {return object.get();}
        const WorldInstance &operator*() const {return *object;}
        // A resumed owner may have a new numerical trajectory even when
        // the mesh and local chart are unchanged. Select both from the same
        // membership interval, including samples before a gap.
        struct Selection {
            const WorldInstance *node{},*author{};
        };
        Selection select(std::int64_t time,bool authored_only=false) const {
            if(authored_only)return authored ? Selection{object.get(),object.get()} : Selection{};
            auto past=resources.get();
            auto author=object.get();
            if(lifetime && !visual_state::world_visible(lifetime,time)) {
                if(!prior_memberships)return {};
                const auto prior=std::ranges::find_if(*prior_memberships,[&](const auto &entry) {
                    return visual_state::world_visible(entry.life,time);
                });
                if(prior==prior_memberships->end())return {};
                past=prior->resources.get();
                author=prior->object.get();
            }
            if(past && time<past->back().until_ns) {
                const auto event=std::ranges::upper_bound(*past,time,{},&PastResource::until_ns);
                return {event->value.get(),author};
            }
            return {author,author};
        }
        void initialize_lifetime(bool fixed=false) {
            if(lifetime && (fixed || !lifetime->fixed_source))return;
            const auto &source=object->source.object;
            const auto birth=source.birth_time;
            const auto time=source.placement_visual ? source.placement_visual->time :
                source.visual ? source.visual->time : source.source.camera.time;
            lifetime=std::make_shared<WorldLifetime>(birth.epoch ? birth.epoch : time.epoch,
                birth.time_ns>=0 ? birth.time_ns : 0,lifetime ? lifetime->retirement() : INT64_MAX,
                fixed,lifetime && lifetime->explicit_retirement);
        }
    };
    using Action=std::variant<Draw,Copy,Authored,Canvas,World>;
    At1VkDevice device{}; // render owner's device; reset retires this tape first
    std::uint64_t continuity{}, layout_generation{}, picture{};
    std::uint64_t depth_revision{}; // shared Z frontier while the tape is writable
    std::int64_t source_time_ns{};
    std::vector<visual_state::CameraBinding> camera_sources;
    std::uint64_t roster_revision{};
    bool events_published{},fixed_lifetimes{};
    // A fresh fixed-rate author publishes one immutable tape, not a second
    // copy of it and not another cross-publication object roster.
    std::optional<std::int64_t> authored_frame_ns;
    bool authored_only() const noexcept {return authored_frame_ns || (fixed_lifetimes && !events_published);}
    // A fixed source can later enter the live roster. Preserve the fixed
    // recording's action order and membership while the source is promoted.
    std::shared_ptr<const OwnedScene> fixed_publication;
    void publish_events(std::int64_t);
    bool trace{};
    std::uint32_t width{},height{},logical_w{},logical_h{},scale{};
    float projection{};
    struct Chart {
        ResourcePrefixStamp owner;
        std::uint32_t width,height,logical_w,logical_h,scale;
        float projection;
        bool operator==(const Chart &) const = default;
    };
    Chart chart() const noexcept {
        return {{continuity,layout_generation},width,height,logical_w,logical_h,scale,projection};
    }
    std::array<std::uint8_t,4> clear{};
    struct Seed {
        At1VkTexture color{},depth{},exact{};
        std::uint64_t content_key{},revision{};
        bool exact_float_view{},z16_range{},z24_range{};
        DepthAuthority authority=DepthAuthority::paired;
        std::optional<SeedDepthValue> known_depth;
        ~Seed() {
            for (auto t:{color,depth,exact}) if(t) at1VkTextureRelease(t);
        }
        struct PlanePlan {
            std::optional<SeedDepthValue> known;
            bool derive{};
            bool exact() const { return !known && !derive; }
            bool depth() const { return !known || !known->float_known; }
            unsigned pixel_bytes() const { return 4*(1u+exact()+depth()); }
        };
        unsigned pixel_bytes() const { return 4*(bool(color)+bool(exact)+bool(depth)); }
        // A feedback consumer owns a fresh or uniquely reusable slot. Allocate
        // all required planes before replacing the previous resource backing.
        bool prepare(At1VkDevice device,At1VkImageSize extent,PlanePlan plan) {
            using Texture=std::unique_ptr<std::remove_pointer_t<At1VkTexture>,decltype(&at1VkTextureRelease)>;
            auto desc=At1VkTextureDescriptor{};
            desc.size=extent;
            desc.usage=At1VkTextureUsage_TransferSrc|At1VkTextureUsage_TransferDst;
            const auto allocate=[&](bool missing,At1VkTextureFormat format) {
                desc.format=format;
                return Texture{missing ? at1VkDeviceCreateTexture(device,&desc) : nullptr,at1VkTextureRelease};
            };
            const bool copy_exact=plan.exact(),copy_depth=plan.depth();
            Texture next_color(nullptr,at1VkTextureRelease),next_exact(nullptr,at1VkTextureRelease),next_depth(nullptr,at1VkTextureRelease);
            next_color=allocate(!color,At1VkTextureFormat_RGBA8Unorm);
            next_exact=allocate(copy_exact && !exact,At1VkTextureFormat_R32Uint);
            next_depth=allocate(copy_depth && !depth,At1VkTextureFormat_D32Float);
            if(!(color || next_color) || (copy_exact && !(exact || next_exact)) ||
               (copy_depth && !(depth || next_depth)))
                return false;
            if(next_color) color=next_color.release();
            if(next_exact) exact=next_exact.release();
            if(next_depth) depth=next_depth.release();
            if(!copy_exact && exact) at1VkTextureRelease(std::exchange(exact,nullptr));
            if(!copy_depth && depth) at1VkTextureRelease(std::exchange(depth,nullptr));
            known_depth=plan.known;
            // Rewriting a pooled allocation starts a new content version
            // before any transfer is recorded, even if the encoder is dropped.
            ++revision;
            return true;
        }
    };
    std::shared_ptr<Seed> seed;
    // The seed or clear reconstructs the original Z for independent visual
    // output. Source Z can already be stored when that prefix is captured
    // from a physical bank or written by a complete paired clear.
    bool source_depth_initialized{};
    bool authored_depth_actions{};
    bool uses_shared_source_depth() const noexcept {
        return !source_depth_initialized || authored_depth_actions;
    }
    struct FieldPrefix {
        // An observation must not keep an obsolete atlas, feedback seed or
        // geometry alive. Compare both address and ownership to exclude
        // aliased subobjects and allocator address reuse.
        struct Operand {
            std::weak_ptr<const void> owner;
            const void *address{};
            Operand()=default;
            template<class T> Operand(const std::shared_ptr<T> &value):owner(value),address(value.get()) {}
            bool matches(const auto &value) const {
                return value.get()==address && !owner.owner_before(value) && !value.owner_before(owner);
            }
        };
        const ::at1::vulkan_scene::VisualTarget *recorder{};
        Operand prefix,initial;
        std::shared_ptr<const Geometry::PrefixBytes> description;
        std::array<std::uint8_t,4> clear;
        std::vector<Operand> textures;
        // Output receipts borrow this exact capture weakly, so a cache
        // eviction still releases its storage budget immediately.
        std::shared_ptr<Seed> planes;
        std::uint64_t pixels{},seed_revision{};
        bool speculative{};
        bool matches(const OwnedScene &scene) {
            if(clear!=scene.clear || !initial.matches(scene.seed) ||
                (scene.seed && seed_revision!=scene.seed->revision))return false;
            const bool same_owner=prefix.matches(scene.geometry->prefix_identity);
            if(!same_owner) {
                if(!prefix.owner.expired() || !description) return false;
                const auto returning=scene.geometry->describe_prefix();
                if(!returning || *returning!=*description) return false;
            }
            std::size_t texture=0;
            for(const auto &action:std::span(scene.actions).first(scene.geometry->field_prefix))
                if(const auto *draw=std::get_if<Draw>(&action); draw && !textures[texture++].matches(draw->texture))return false;
            if(!same_owner)prefix=scene.geometry->prefix_identity;
            return true;
        }
    };
    void recording_submitted(const ::at1::vulkan_scene::VisualTarget &) const override;
    std::vector<Action> actions;
    using RasterSetup=std::array<std::uint32_t,kHwSetup>;
    struct RasterInputs {
        std::span<const Vtx> vertices;
        std::span<const std::uint32_t> setups;
        At1VkBuffer vertex_buffer{},setup_buffer{};
        std::uint64_t setup_bytes{},view_offset{};
        SceneBindings *bindings{};
        std::shared_ptr<Geometry> plan;
        bool clear_color{},clear_depth{};
        scene_snapshot_batch::Rect render_area{};
    };
    struct RasterStats {
        std::uint64_t passes{},draws{},joined{},snapshot_groups{},snapshot_shapes{},field_groups{},field_shapes{},field_bytes{};
        std::uint64_t binding_creates{},binding_hits{};
        std::uint64_t effect_upload_pages{},effect_reused_pages{},effect_upload_bytes{},effect_culled{},damage_pixels{},effect_ordered_shapes{},effect_translated_shapes{},effect_morphed_shapes{},effect_perspective_shapes{},effect_camera_shapes{},effect_camera_bytes{},effect_camera_groups{};
        std::array<std::uint64_t,3> copies{},copy_bytes{};
        std::function<void(std::size_t,unsigned,unsigned)> snapshot;
    };
    // Both ordered and retained programs name the same raster operands. An
    // ordered program borrows the sealed source upload for its encoder turn;
    // a published program owns the immutable input ranges below.
    std::optional<RasterInputs> source_raster;
    std::vector<RasterSetup> held_setups;
    std::vector<Vtx> held_vertices;
    std::span<const Vtx> raster_vertices() const {
        return source_raster ? source_raster->vertices : geometry_current ?
            std::span(geometry->source_vertices) : std::span(held_vertices);
    }
    const auto &raster_setups() const { return geometry_current ? geometry->source_setups : held_setups; }
    std::span<const std::uint32_t,kHwSetup> setup_for(const Draw &draw) const {
        return source_raster ? std::span<const std::uint32_t,kHwSetup>(source_raster->setups.data()+std::size_t(draw.setup_index)*kHwSetup,kHwSetup) :
            std::span<const std::uint32_t,kHwSetup>(raster_setups()[draw.setup_index]);
    }
    void capture_fixed(const OwnedScene &source);
    void actions_changed() {
        paint_owner.lifetime.reset();paint_owner.submitted_output.reset();
        geometry_current=false;
        effect_upload.reset();effect_ordinals.clear();
        fixed_publication.reset();
        authored_frame_ns.reset();fixed_lifetimes=false;
    }
    static bool same_setup(std::span<const std::uint32_t,kHwSetup> stored,const std::uint32_t *words,unsigned source_mode) {
        return stored[raster_word::attachment]==source_mode && std::equal(stored.begin(),stored.begin()+raster_word::attachment,words) &&
            std::equal(stored.begin()+raster_word::mip_policy,stored.end(),words+raster_word::mip_policy);
    }
    // Compare the sample independently of the blend alpha and the index
    // of an otherwise identical setup in the retained buffer.
    const Draw *opaque_predecessor(const Draw &draw,const std::uint32_t *setup,std::span<const Vtx> vertices) const {
        const auto *last=actions.empty() ? nullptr : std::get_if<Draw>(&actions.back());
        if (!last || last->run.effect || !last->run.look.ct24_sprite || !last->run.look.direct_color ||
            last->run.vertices!=vertices.size() || !std::ranges::equal(last->run.scissor,draw.run.scissor) ||
            !same_setup(setup_for(*last),setup,2)) return nullptr;
        const auto painted=std::span(held_vertices).subspan(last->run.first_vertex,vertices.size());
        return std::ranges::equal(painted,vertices,[](Vtx before,Vtx after) {
            before.a=after.a;
            before.si &= 0xc0000000u;after.si &= 0xc0000000u;
            return !std::memcmp(&before,&after,sizeof(Vtx));
        }) ? last : nullptr;
    }
    // Flat CT24 source-over touches RGB at the covered sample and writes both
    // depth planes even when the source is transparent.
    static bool ct24_depth_draw(const Draw &draw,const std::uint32_t *s,std::span<const Vtx> vertices) {
        const auto &look=draw.run.look;
        if (!look.zwrite || look.ztest || look.sloped_depth || !look.native_compose || look.scene_rgba8 ||
            !draw.destination || draw.self_source || !draw.texture || draw.run.shapes!=1 || vertices.size()!=6 ||
            !g_native_color_state || look.mask!=7 || s[3]!=PSMCT24 || s[4] ||
            s[raster_word::sloped_depth] || s[raster_word::attachment] || s[raster_word::mip_policy]) return false;
        constexpr unsigned fixed_uv_over=2u|8u|16u|512u|2048u|8192u;
        constexpr unsigned charts=4u|32u|64u|1024u|8192u|16384u;
        return (s[0]&~(16384u|32768u))==fixed_uv_over && (s[7]&0xf0ffffffu)==0x44100u && !(s[raster_word::source_flags]&~charts);
    }
    void hold_draw(Draw draw,const std::uint32_t *setup,std::span<const Vtx> vertices,
                   bool full_depth_overwrite=false) {
        draw.full_depth_overwrite=(draw.full_depth_overwrite || full_depth_overwrite) && !draw.run.effect;
        unsigned source_mode=0;
        auto &look=draw.run.look;
        const bool sprite=!draw.run.effect && look.ct24_sprite && !setup[raster_word::attachment] &&
            draw.texture && !draw.self_source && draw.run.shapes==1;
        const auto *under=sprite ? opaque_predecessor(draw,setup,vertices) : nullptr;
        if (sprite && (setup[0]&2u) && !vertices.empty()) {
            // With the same RGB, (Cs-Cd)*As/128+Cd leaves every byte
            // unchanged, even for As greater than one. Neither Z nor alpha writes.
            if (under && under->texture==draw.texture) return;
            const auto vertex=vertices.front().a;
            if (vertex>=0 && vertex<=255 && std::trunc(vertex)==vertex &&
                std::ranges::all_of(vertices,[&](const Vtx &v){return v.a==vertex;})) {
                const auto opacity=pc_material::shaded_alpha(pc_material::decode(setup),draw.texture->alpha,
                    pc_material::AlphaRange::constant(static_cast<unsigned>(vertex)),128);
                if (opacity==pc_material::AlphaRange::constant(0)) return;
                if (opacity==pc_material::AlphaRange::constant(128)) source_mode=2;
                else if (!(setup[0]&16384u) && vertex==128.f && draw.texture->binary_level_zero)
                    source_mode=5; // a point sample either preserves the destination or replaces RGB
            }
        }
        if (sprite && !source_mode && draw.destination)
            draw.blends_previous_sprite=under && !under->self_source && under->texture &&
                under->run.shapes==1 && vertices.size()==6 && !(setup[0]&16384u);
        if (!draw.run.effect && !source_mode && ct24_depth_draw(draw,setup,vertices)) {
            look.ct24_depth_sprite=true;
            if (draw.texture->alpha==pc_material::AlphaRange::constant(128) &&
                std::ranges::all_of(vertices,[](const Vtx &v){return v.a==128.f;}))
                source_mode=2;
        }
        if (source_mode) {
            draw.destination=false;
            look.direct_color=true;
            look.blend=false;look.src=kOne;look.dst=kZero;look.op=0;
        }
        const unsigned effective_mode=source_mode ? source_mode : setup[raster_word::attachment];
        // The integer source-cell chart is tied to the original destination.
        // Immediately before the immutable row keep both earlier integer
        // offsets, then the centered, bounded point samples used in between.
        if(draw.run.effect && draw.run.effect->geometry->slide && draw.run.effect->cell_centers) {
            const auto delta=draw.run.effect->geometry->slide;
            const auto prior_cells=[&](int x,int y){
                auto &previous=held_setups.emplace_back();
                std::copy_n(setup,kHwSetup,previous.begin());
                previous[raster_word::chart+2]+=x;
                previous[raster_word::chart+3]+=y;
            };
            prior_cells(delta.x+delta.prior_x,delta.y+delta.prior_y);
            prior_cells(delta.x,delta.y);
            auto &middle=held_setups.emplace_back();
            std::copy_n(setup,kHwSetup,middle.begin());
            middle[raster_word::source_flags]=4u;
        }
        if (held_setups.empty() || !same_setup(held_setups.back(),setup,effective_mode)) {
            auto &row=held_setups.emplace_back();
            std::copy_n(setup,kHwSetup,row.begin());
            row[raster_word::attachment]=effective_mode;
        }
        draw.setup_index=static_cast<std::uint32_t>(held_setups.size()-1);
        draw.run.first_vertex=static_cast<std::uint32_t>(held_vertices.size());
        // A retained effect already owns its authored vertices. Its selected
        // range comes from the effect page, never the static Screen buffer.
        if (!draw.run.effect) {
            const auto first=held_vertices.insert(held_vertices.end(),vertices.begin(),vertices.end());
            for (auto v=first;v!=held_vertices.end();++v)
                v->si=(v->si&0xc0000000u)|draw.setup_index;
        }
        authored_depth_actions |= look.ztest || look.zwrite || look.two_pass ||
            look.sloped_depth || look.live_exact_depth || look.ct24_depth_sprite;
        actions.emplace_back(std::move(draw));actions_changed();
    }

    bool has_source_copy{};
    // Exact inputs actually painted, not a hash of the old source or a
    // resample of it. Live coefficient channels can write at the same time.
    struct CameraInputs {
        scene_source::Matrix view,projection;
        scene_source::Vector eye,bias_zoom;
        scene_source::Basis axes;
        std::uint64_t identity,generation,available;
        explicit CameraInputs(const scene_source::Camera &c):view(c.view),projection(c.projection),
            eye(c.eye),bias_zoom(c.bias_zoom),axes(c.axes),identity(c.identity),generation(c.generation),available(bool(c.sample)) {}
        // Compare the actual sampled camera, including signed zeros. Its
        // publication sequence matters only when it changes availability.
        bool matches(const scene_source::Camera &c) const noexcept {
            return identity==c.identity && generation==c.generation && available==bool(c.sample) &&
                !std::memcmp(&view,&c.view,sizeof(view)) && !std::memcmp(&projection,&c.projection,sizeof(projection)) &&
                !std::memcmp(&axes,&c.axes,sizeof(axes)) && !std::memcmp(&eye,&c.eye,sizeof(eye)) &&
                !std::memcmp(&bias_zoom,&c.bias_zoom,sizeof(bias_zoom));
        }
    };
    static_assert(sizeof(CameraInputs)==128+32+48+24);
    // Retain the numerical inputs observed at this output. An unchanged
    // local/program already lives in the immutable node. Adjacent meshes
    // often share a sampled camera and a single set of HiP coefficients.
    struct WorldSamples {
        static constexpr std::size_t source=std::numeric_limits<std::size_t>::max();
        struct Entry {
            const WorldInstance *node{};
            std::uint64_t resource{},lifetime{},instance{};
            std::size_t camera{},local{source},program{source};
            bool programmed{};
        };
        std::vector<Entry> entries;
        std::vector<CameraInputs> cameras;
        std::vector<scene_source::WorldPose> locals;
        std::vector<WorldModelUniform> programs;
        void clear() {
            entries.clear();cameras.clear();locals.clear();programs.clear();
        }
        void append(const WorldInstance &,const SampledWorld &,
                    const WorldModelUniform &,bool source_program,bool shared_pose=false);
        bool matches(const Entry &,const SampledWorld &) const;
    };
    struct RoomPaint {
        std::weak_ptr<const Seed> background;
        scene_snapshot_batch::Rect suffix;
        std::uint64_t seed_revision{};
        bool color_only_seed{};
    };
    struct RecordingBindings {
        using Group=std::shared_ptr<std::remove_pointer_t<At1VkDescriptorSet>>;
        std::weak_ptr<const Geometry> geometry;
        std::shared_ptr<SceneBindings> materials;
        std::vector<Group> field_ranges;
        Group field_inputs;
        std::shared_ptr<NativeDepthSync::CachedGroup> field_depth_import;
        At1VkTexture color{},depth{},field_raster{};
        void use(const std::shared_ptr<const Geometry> &next);
    };
    struct TargetPaint final : ::at1::vulkan_scene::VisualTarget::Recording {
        // All three planes describe this exclusive output. A neighboring
        // display slot must not overwrite its raw Z or invalidate its repair
        // evidence. Allocate only when this target is actually recorded.
        std::shared_ptr<Gen> planes;
        RecordingBindings bindings;
        std::weak_ptr<const void> lifetime;
        std::int64_t time{};
        ::at1::vulkan_scene::VisualReuse sample;
        std::vector<Canvas::Sample> canvases;
        std::shared_ptr<const EffectUpload::Inputs> effects;
        std::span<const EffectUpload::Entry> sampled_effects() const {
            return effects ? std::span(*effects) : std::span<const EffectUpload::Entry>{};
        }
        WorldSamples worlds;
        std::shared_ptr<const Seed> seed;
        std::shared_ptr<std::atomic_bool> model_capture;
        std::optional<std::array<std::uint32_t,4>> bounds;
        scene_snapshot_batch::Rect damage;
        RoomPaint room;
        bool reusable{},submitted{},screen_depth_current{};
    };
    // A copied or recycled composition owns new source geometry. Even an
    // identical scene address cannot claim a previous composition's paint.
    struct PaintOwner {
        mutable std::shared_ptr<const void> lifetime;
        mutable std::weak_ptr<const ::at1::vulkan_scene::VisualTarget> submitted_output;
        PaintOwner()=default;
        PaintOwner(const PaintOwner &) noexcept {}
        PaintOwner &operator=(const PaintOwner &) noexcept { lifetime.reset(); submitted_output.reset(); return *this; }
    } paint_owner;
    TargetPaint *paint_for(const ::at1::vulkan_scene::VisualTarget &target) const noexcept {
        auto *paint=dynamic_cast<TargetPaint *>(target.recording.get());
        return paint && paint_owner.lifetime && paint->lifetime.lock()==paint_owner.lifetime ? paint : nullptr;
    }
    struct SourcePaint {
        RecordingBindings bindings;
        std::weak_ptr<const OwnedScene> scene;
        ::at1::vulkan_scene::VisualTarget::Lease recording;
        std::uint64_t content{};
        bool raster_current{};
    };
    std::optional<std::array<std::uint32_t,4>> black_content_bounds(
            const ::at1::vulkan_scene::VisualTarget &target) const noexcept override {
        if (const auto *paint=paint_for(target)) return paint->bounds;
        return {};
    }
    struct Execution;
    std::unique_ptr<::at1::vulkan_scene::VisualScene::Sample> sample_at(std::int64_t) const override;
    bool reusable_recording(const ::at1::vulkan_scene::VisualTarget &target) const noexcept override {
        const auto *paint=paint_for(target);
        return paint && paint->submitted && paint->reusable;
    }
    ::at1::vulkan_scene::VisualReuse recorded_sample(const ::at1::vulkan_scene::VisualTarget &target,
            std::int64_t time) const noexcept override {
        const auto *paint=paint_for(target);
        return paint && paint->time==time ? paint->sample : ::at1::vulkan_scene::VisualReuse{};
    }
    std::optional<::at1::vulkan_scene::VisualReuse> reuse_recording(const ::at1::vulkan_scene::VisualScene &,
        const ::at1::vulkan_scene::VisualTarget &,std::int64_t) const override;
    std::optional<::at1::vulkan_scene::VisualReuse> match_paint(const OwnedScene &,
        const ::at1::vulkan_scene::VisualTarget &,std::int64_t,bool physical,const Execution *execution=nullptr) const;
    bool record_at(std::int64_t time,At1VkEncoder encoder,
        const ::at1::vulkan_scene::VisualTarget &output) const override {
        return record(time,encoder,output,nullptr);
    }
    std::optional<std::array<std::uint32_t,4>> changed_bounds(const ::at1::vulkan_scene::VisualTarget &target) const noexcept override {
        const auto *paint=paint_for(target);
        if (!paint || !paint->reusable || !paint->damage.area())return {};
        return std::array{paint->damage.x,paint->damage.y,paint->damage.w,paint->damage.h};
    }
    bool record_over(const ::at1::vulkan_scene::VisualScene &prior,std::int64_t time,At1VkEncoder encoder,
            const ::at1::vulkan_scene::VisualTarget &output) const override {
        return record(time,encoder,output,nullptr,{},dynamic_cast<const OwnedScene *>(&prior));
    }
    scene_snapshot_batch::DisjointRects screen_damage(const OwnedScene &prior,const TargetPaint &paint,
        std::span<const scene_snapshot_batch::Rect> selected_bounds,std::span<const EffectUpload::Entry> effects,
        std::int64_t time) const;
    bool record(std::int64_t,At1VkEncoder,const ::at1::vulkan_scene::VisualTarget &,Gen *physical,
        std::optional<std::size_t> applied={},const OwnedScene *prior=nullptr,SourcePaint *source_paint=nullptr,
        RasterStats *stats=nullptr,bool source_seed_current=false,const Execution *execution=nullptr) const;

};

} // namespace live
} // namespace ps2::renderer::gpu::hw
