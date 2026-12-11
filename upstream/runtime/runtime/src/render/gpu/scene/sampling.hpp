#pragma once

#include "history.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

namespace local {
template<class T>
bool equal_raster_bytes(const T &a,const T &b) noexcept {
    static_assert(std::is_trivially_copyable_v<T>);
    return std::memcmp(&a,&b,sizeof(T))==0;
}
struct SampledCamera {
    std::optional<::at1::vulkan_scene::VisualCamera> camera;
    std::optional<OwnedScene::CameraInputs> validated;
    bool consistent=true;
    void observe(const scene_source::Camera &c,float projection) {
        // Most World parts share one finite view. Transient sample slots
        // can change at the same address, so compare values, never pointers.
        if(!consistent || (validated && validated->matches(c)))return;
        if(!scene_source::valid(c)) { consistent=false; return; }
        if(camera) {
            if(camera->identity!=c.identity || camera->generation!=c.generation) {
                consistent=false;return;
            }
            if(validated->view==c.view && validated->projection==c.projection) {
                validated.emplace(c);
                return;
            }
        }
        const auto matrix=scene_camera::multiply(c.projection,c.view);
        const auto words=std::bit_cast<std::array<float,16>>(matrix);
        if(!camera)camera=::at1::vulkan_scene::VisualCamera{c.identity,c.generation,c.sample,words,projection};
        else consistent=camera->world_to_screen==words;
        validated.emplace(c);
    }
    std::optional<::at1::vulkan_scene::VisualCamera> result() const {
        return consistent ? camera : std::nullopt;
    }
};
}

// Numerical execution is independent of every output image that it probes.
// Values are addressed by the immutable action ordinal; they borrow resources
// from this scene and own only a selected pose/camera and sampled coefficients.
struct OwnedScene::Execution final : ::at1::vulkan_scene::VisualScene::Sample {
    static constexpr auto absent=std::numeric_limits<std::size_t>::max();
    struct WorldValue : World::Selection {
        std::variant<std::monostate,scene_source::Camera,scene_source::WorldSample> value;
        // The evaluator writes directly into value. Every later consumer
        // borrows this one view, including the final consume-only suffix.
        std::optional<SampledWorld> sampled;
        mutable std::size_t model{absent};
        bool source_program{};
        WorldValue()=default;
        WorldValue(WorldValue &&) noexcept;
        WorldValue(const WorldValue &)=delete;
        WorldValue &operator=(const WorldValue &)=delete;
        void clear() noexcept {
            sampled.reset();value.emplace<std::monostate>();
            node=author=nullptr;model=absent;source_program=false;
        }
        const SampledWorld &sample() const;
    };
    using EffectValue=screen_source::EffectCameraSample;
    const OwnedScene &scene;
    const bool physical,authored_samples;
    std::unique_ptr<visual_state::SceneSampler> local_sampler;
    visual_state::SceneSampler *sampler{};
    template<class Value>
    class SampleValues {
        // A failed reuse probe usually observes only the opening World
        // actions. Grow stable storage for those observations, not for the
        // whole scene, and keep pages for the next execution.
        static constexpr std::size_t page_size=16;
        std::vector<std::unique_ptr<std::array<Value,page_size>>> pages_;
        std::size_t size_{};
    public:
        bool empty() const noexcept {return !size_;}
        std::size_t size() const noexcept {return size_;}
        std::size_t capacity() const noexcept {return pages_.size()*page_size;}
        Value &operator[](std::size_t index) const noexcept {
            return (*pages_[index/page_size])[index%page_size];
        }
        Value &emplace_back() {
            if(size_==capacity())pages_.push_back(std::make_unique<std::array<Value,page_size>>());
            return (*this)[size_++];
        }
        void push_back(Value value) {emplace_back()=std::move(value);}
        void clear() noexcept {
            if constexpr(std::is_same_v<Value,WorldValue>)
                for(std::size_t i=0;i<size_;++i)(*this)[i].clear();
            size_=0;
        }
    };
    struct Storage {
        struct Index {std::size_t observation{},value{};};
        std::vector<Index> world_indices;
        std::size_t observation{1};
        SampleValues<WorldValue> worlds;
        SampleValues<WorldModelUniform> models;
        SampledModelCamera model_camera;
        WorldValue transient;
        WorldModelUniform transient_model;
        void clear() noexcept {
            if(!++observation) {world_indices.clear();observation=1;}
            worlds.clear();models.clear();
            model_camera={};transient.clear();
        }
        std::size_t capacity_bytes() const noexcept {
            return world_indices.capacity()*sizeof(Index)+worlds.capacity()*sizeof(WorldValue)+
                models.capacity()*sizeof(WorldModelUniform);
        }
    };
    mutable std::unique_ptr<Storage> storage;
    mutable Work sampled_work;
    Work work() const noexcept override {return sampled_work;}
    Storage &workspace() const;
    Execution(const OwnedScene &,std::int64_t,bool physical=false);
    ~Execution() override;
    const WorldValue &world(std::size_t action,bool sample_pose=true,bool retain=true) const;
    const WorldModelUniform &model(const WorldValue &) const;
    const EffectValue &effect(const std::shared_ptr<const screen_source::EffectGeometry> &) const;
    std::optional<::at1::vulkan_scene::VisualReuse> reuse_recording(
        const ::at1::vulkan_scene::VisualScene &,const ::at1::vulkan_scene::VisualTarget &) const override;
    bool record_at(At1VkEncoder,const ::at1::vulkan_scene::VisualTarget &) const override;
    bool record_over(const ::at1::vulkan_scene::VisualScene &,At1VkEncoder,
        const ::at1::vulkan_scene::VisualTarget &) const override;
};

// A new EE publication may acquire a fresh instance for the same rigid draw
// while its preceding image is in flight. Compare the retained raster inputs
// separately from the local pose and camera sampled at presentation time.
bool same_rigid_world_draw(const WorldInstance &a,const WorldInstance &b);

bool same_raster_state(const OwnedScene::Draw &left,const OwnedScene::Draw &right);

inline bool same_raster_draw(const OwnedScene::Draw &left,const OwnedScene::Draw &right) {
    return left.setup_index==right.setup_index && left.run.first_vertex==right.run.first_vertex &&
        same_raster_state(left,right);
}

// Inputs of one physical World draw, in an ordered run whose caller owns the
// starting color/depth and depth representation. WorldInstance objects are
// republished independently of their immutable mesh and material resources.
struct PhysicalWorldOperand {
    std::shared_ptr<const WorldMesh> mesh;
    std::shared_ptr<const WorldSkinPrefix> skin_prefix;
    std::shared_ptr<const WorldMaterial> material;
    std::shared_ptr<const DecodedTexture> texture;
    WorldDrawParameters parameters;
    WorldCameraUniform camera;
    pc_material::Material recipe;
    std::array<std::uint32_t,4> scissor;
    // Keep sampled model constants out of ordinary field entries. The program
    // includes the final camera, normal, skin and light values read by shaders.
    std::shared_ptr<const WorldModelUniform> program;
    bool operator==(const PhysicalWorldOperand &) const = default;
};

// A probe borrows the execution's pinned observation. Acquire resource and
// model leases only when retaining a new prefix, not on every cache hit.
struct PhysicalWorldObservation {
    const WorldInstance *node{};
    const DecodedTexture *texture{};
    WorldDrawParameters parameters;
    const scene_source::Camera *camera{};
    pc_material::Material recipe;
    const WorldModelUniform *program{};
    bool matches(const PhysicalWorldOperand &prior) const {
        if(!node)return prior==PhysicalWorldOperand{};
        return prior.mesh==node->mesh && prior.skin_prefix==node->skin_prefix &&
            prior.material==node->material && prior.texture.get()==texture &&
            prior.parameters==parameters && equal_raster_bytes(prior.camera.view,camera->view) &&
            equal_raster_bytes(prior.camera.projection,camera->projection) &&
            prior.recipe==recipe && prior.scissor==node->scissor &&
            bool(prior.program)==bool(program) && (!program || *prior.program==*program);
    }
    PhysicalWorldOperand retain(const PhysicalWorldOperand *prior=nullptr) const {
        if(!node)return {};
        std::shared_ptr<const WorldModelUniform> held_program;
        if(program)held_program=prior && prior->program && *prior->program==*program ? prior->program :
            std::make_shared<const WorldModelUniform>(*program);
        const auto &selected=node->material->replacement ? node->material->replacement->texture : node->sampled_texture();
        return {node->mesh,node->skin_prefix,node->material,selected,parameters,{camera->view,camera->projection},recipe,
            node->scissor,std::move(held_program)};
    }
};

std::optional<PhysicalWorldObservation> physical_world_observation(
        const OwnedScene::Execution &execution,std::size_t action,const Gen &target,const auto &room_outside) {
    const auto &world=std::get<OwnedScene::World>(execution.scene.actions[action]);
    if (execution.time_ns<0 || !world.object) return {};
    const auto &observed=execution.world(action,false);
    if(!observed.node)return {};
    const auto &node=*observed.node;
    if (!node.mesh || !node.mesh->source || !node.material || node.sampled_surface ||
        !node.source.object.geometry) return {};
#ifdef _WIN32
    if (node.player_qa_source && at1_input_response::enabled()) return {};
#endif
    const auto &sample=execution.world(action).sample();
    // A culled member contributes no samples to any attachment. The recording
    // shares this exact sampled aperture with the remaining World actions.
    if(room_outside(node.source,sample))return PhysicalWorldObservation{};
    // Execution pins this action's pose, camera and sampled skin through
    // prefix selection and recording. Live authors therefore participate in
    // the same exact operand comparison as an immutable source model. A UV
    // producer still has an ordered GPU dependency outside those operands.
    if(sample.program && sample.program->uv)return {};
    resolve_world_texture(node);
    const auto &material=*node.material;
    const auto &texture=material.replacement ? material.replacement->texture : node.sampled_texture();
    if ((material.replacement || node.source.native_image) && !texture) return {};
    std::optional<WorldDrawParameters> evaluated;
    const auto &parameters=sampled_world_uniform(evaluated,node,sample,target,execution.physical);
    // A pose can change the compiled coverage/depth recipe even when it
    // keeps the same material. Snapshot the chosen recipe by value.
    const auto *program=sample.program ? &execution.model(observed) : nullptr;
    // The borrowed observation keeps the canonical source program for
    // material proofs, without retaining empty constants in the prefix key.
    const auto &plan=world_pc_material(node,sample,parameters,program ? *program : node.program_state(),execution.physical);
    return PhysicalWorldObservation{&node,texture.get(),parameters,&sample.camera,plan.material,program};
}

std::optional<PhysicalWorldOperand> physical_world_operand(
        const OwnedScene::Execution &execution,std::size_t action,const Gen &target,const auto &room_outside,
        const PhysicalWorldOperand *prior=nullptr) {
    if(auto observed=physical_world_observation(execution,action,target,room_outside))return observed->retain(prior);
    return {};
}

// The display content key describes numeric inputs only. Feed one packed
// record to the existing bulk digest; source pointers, optional storage and
// padding from the C++ WorldDraw never enter the identity.
std::uint64_t world_visual_key(const WorldInstance &node,const SampledWorld &sample,
        const WorldModelUniform *program) noexcept;

// A discrete scene often repaints the same room before its actors and HUD.
// A capture owns the exact three attachment planes at the prefix boundary.
// Source objects, captures, and display tickets retain independent lifetimes.
struct PhysicalPaintBase {
    std::array<std::uint32_t,6> layout;
    std::array<std::uint8_t,4> clear;
    std::shared_ptr<const OwnedScene::Seed> seed;
    std::uint64_t seed_revision{};
    bool operator==(const PhysicalPaintBase &) const = default;
};
PhysicalPaintBase physical_paint_base(const OwnedScene &scene);

std::shared_ptr<const OwnedScene::Seed> capture_physical_planes(At1VkDevice device,At1VkEncoder encoder,
        const ::at1::vulkan_scene::VisualTarget &target,SceneDepth &depth);

struct PhysicalPrefixKey {
    struct Screen {
        OwnedScene::Draw draw;
        OwnedScene::RasterSetup setup;
        std::vector<Vtx> vertices;
        bool operator==(const Screen &other) const {
            return same_raster_draw(draw,other.draw) && setup==other.setup &&
                vertices.size()==other.vertices.size() &&
                (vertices.empty() || !std::memcmp(vertices.data(),other.vertices.data(),vertices.size()*sizeof(Vtx)));
        }
        bool matches(const OwnedScene &scene,const OwnedScene::Draw &current) const {
            if(!same_raster_draw(draw,current))return false;
            const auto right=std::span(scene.raster_vertices()).subspan(current.run.first_vertex,current.run.vertices);
            return std::ranges::equal(setup,scene.setup_for(current)) && vertices.size()==right.size() &&
                (vertices.empty() || !std::memcmp(vertices.data(),right.data(),right.size_bytes()));
        }
    };
    PhysicalPaintBase base;
    // The dependency frontier is an ordered stream, not a World-only batch.
    // Immutable Screen draws may lie between World runs; no command is moved.
    using Operand=std::variant<Screen,PhysicalWorldOperand>;
    std::vector<Operand> actions;
    std::size_t leading_screen{},screen_count{};
    std::size_t end() const {return actions.size();}
    void finish() {
        // Only capture after World. Screen batching may consume multiple
        // adjacent Draws in one iteration and cannot cross this boundary.
        while(actions.size()>leading_screen && std::holds_alternative<Screen>(actions.back()))
            actions.pop_back();
        screen_count=std::ranges::count_if(actions,[](const Operand &op){return std::holds_alternative<Screen>(op);});
    }
};

struct PhysicalPrefixCache {
    using Key=std::shared_ptr<const PhysicalPrefixKey>;
    using Planes=std::shared_ptr<const OwnedScene::Seed>;
    using Receipt=std::shared_ptr<std::atomic_bool>;
    struct Selection {
        Key key;
        Planes restore;
        bool capture{};
    };
    struct Capture {
        Key key;
        Planes planes;
        Receipt submitted;
    };
    using CaptureLease=std::shared_ptr<const Capture>;
    Key previous;
#if defined(__cpp_lib_atomic_shared_ptr) && __cpp_lib_atomic_shared_ptr >= 201711L
    std::atomic<CaptureLease> published;
#else
    // The pinned Windows libc++ has the shared_ptr atomic operations, not the C++20 specialization.
    CaptureLease published;
#endif
    std::uint64_t restores{},captures{};
    bool previous_probe{};

    Selection select(const OwnedScene &scene,const Gen &target,const OwnedScene::Execution &execution,const auto &room_outside,
                     bool visual,const PhysicalPrefixCache &other) {
        // Three copies can cost more than a short batch. Bound speculative
        // storage and only capture a substantial World layer after it recurs.
        constexpr unsigned minimum_worlds=8;
        if (scene.actions.size()<minimum_worlds ||
            (scene.geometry_current && !scene.source_raster && scene.world_actions<minimum_worlds) ||
            std::uint64_t(scene.width)*scene.height*12>(128ull<<20))
            return {};
        const auto actions=std::span(scene.actions);
        std::size_t first_world=0;
        // Time-dependent effect draws terminate the static prefix.
        while(first_world<actions.size() && first_world<=16 &&
              std::holds_alternative<OwnedScene::Draw>(actions[first_world]) &&
              !std::get<OwnedScene::Draw>(actions[first_world]).run.effect)++first_world;
        if(first_world==actions.size() || first_world>16)return {};
        const auto *opening=std::get_if<OwnedScene::World>(&actions[first_world]);
        if(!opening || !opening->object)return {};
        const auto kind=(*opening)->source.object.source.kind;
        const bool room=kind==scene_source::qmap_rectangle || kind==scene_source::qmap_quad;
        if (visual && !room && !(*opening)->source.object.program)return {};

        // Admit only the minimum structural opening. A cache hit or a
        // moving opening must not first scan the rest of the action tape.
        std::size_t opening_end=first_world,world_count=0,screen_count=first_world;
        for(;opening_end<actions.size();) {
            const auto &action=actions[opening_end++];
            if(std::holds_alternative<OwnedScene::World>(action)) {
                if(++world_count==minimum_worlds)break;
            } else if(const auto *draw=std::get_if<OwnedScene::Draw>(&action)) {
                if(draw->run.effect || ++screen_count>64)break;
            } else break;
        }
        if(world_count<minimum_worlds)return {};
        const auto base=physical_paint_base(scene);
        using Operand=PhysicalPrefixKey::Operand;
        using Screen=PhysicalPrefixKey::Screen;
        const auto screen_eligible=[&](const OwnedScene::Draw &draw) {
            const auto &setup=scene.setup_for(draw);
            // Live source-bank reads are not immutable texture leases.
            return !draw.run.effect && !draw.self_source && !draw.source && !draw.run.look.reads_fork_alpha &&
                (!(setup[0]&2u) || bool(draw.texture));
        };
        const auto retain_screen=[&](const OwnedScene::Draw &draw) {
            // A new key owns only its CPU prefix bytes. Retaining the entire
            // Geometry would also pin an unrelated suffix and its GPU pages.
            OwnedScene::RasterSetup setup;
            std::ranges::copy(scene.setup_for(draw),setup.begin());
            const auto vertices=std::span(scene.raster_vertices()).subspan(draw.run.first_vertex,draw.run.vertices);
            return Screen{draw,setup,{vertices.begin(),vertices.end()}};
        };
        for(std::size_t i=0;i<first_world;++i)
            if(!screen_eligible(std::get<OwnedScene::Draw>(actions[i])))return {};
        const auto same_start=[&](const Key &old) {
            if(!old || base!=old->base || old->leading_screen!=first_world)return false;
            for(std::size_t i=0;i<first_world;++i)
                if(!std::get<Screen>(old->actions[i]).matches(scene,std::get<OwnedScene::Draw>(actions[i])))return false;
            return true;
        };
        // Both recorders run the same tape into RGBA8, R32Uint and D32. Only
        // a submitted capture can be consumed by the other recorder.
        const auto ready=[&](const PhysicalPrefixCache &cache) -> CaptureLease {
            auto captured=std::atomic_load_explicit(&cache.published,std::memory_order_acquire);
            if(captured && captured->submitted->load(std::memory_order_acquire) && same_start(captured->key))
                return captured;
            return {};
        };
        auto cached=ready(*this),alternate=ready(other);
        if(!cached)cached=std::exchange(alternate,{});
        if(alternate && alternate->key==cached->key)alternate.reset();
        const bool comparable=same_start(previous);

        // A successful restore reads existing operands without allocating a
        // replacement key or copying Screen geometry.
        std::shared_ptr<PhysicalPrefixKey> key;
        const auto prepare_key=[&] {
            if(key)return;
            key=std::make_shared<PhysicalPrefixKey>();
            key->base=base;key->leading_screen=first_world;
            key->actions.reserve(opening_end);
            for(std::size_t i=0;i<first_world;++i)
                key->actions.emplace_back(retain_screen(std::get<OwnedScene::Draw>(actions[i])));
        };
        std::size_t restored=first_world,seen_worlds=0,known_world_end=opening_end;
        screen_count=first_world;
        const auto leave_cached=[&] {
            prepare_key();
            key->actions.insert(key->actions.end(),cached->key->actions.begin()+first_world,
                                cached->key->actions.begin()+restored);
            cached.reset();
        };
        const auto restore=[&](const CaptureLease &capture) {
            ++restores;
            return Selection{capture->key,capture->planes,false};
        };
        const auto matches_cached=[&](std::size_t i,const auto &matches) {
            // Both recorders may retain a different useful prefix. Prune
            // each candidate only after observing its first disagreement;
            // a completed shorter prefix remains a valid fallback.
            if(alternate && i<alternate->key->end() && !matches(alternate->key->actions[i]))
                alternate.reset();
            if(cached && i<cached->key->end() && matches(cached->key->actions[i]))return true;
            if(!alternate)return false;
            cached=std::exchange(alternate,{});return true;
        };
        for(std::size_t i=first_world;i<actions.size();++i) {
            std::optional<Operand> operand;
            const auto &prior=cached ? cached->key : previous;
            const bool world=std::holds_alternative<OwnedScene::World>(actions[i]);
            if(world) {
                ++seen_worlds;
                const auto *value=prior && i<prior->end() ? std::get_if<PhysicalWorldOperand>(&prior->actions[i]) : nullptr;
                if(auto sampled=physical_world_observation(execution,i,target,room_outside)) {
                    if(matches_cached(i,[&](const Operand &operand) {
                        const auto *candidate=std::get_if<PhysicalWorldOperand>(&operand);
                        return candidate && sampled->matches(*candidate);
                    })) {
                        restored=i+1;
                        if(restored>=cached->key->end())return restore(cached);
                        continue;
                    }
                    if(comparable && seen_worlds<=minimum_worlds && i<previous->end()) {
                        const auto *before=std::get_if<PhysicalWorldOperand>(&previous->actions[i]);
                        if(before && !sampled->matches(*before)) {
                            // No resident prefix survived this opening, and
                            // fewer than eight unchanged World draws cannot
                            // earn a new capture. Retain only the changed
                            // opening probe; recording still samples every
                            // required suffix action through this Execution.
                            if(cached)leave_cached();else prepare_key();
                            key->actions.emplace_back(sampled->retain(before));
                            key->finish();previous=std::move(key);previous_probe=true;return {};
                        }
                    }
                    // The initial prefix has no prior slots. Adjacent parts
                    // with identical coefficients can share one immutable
                    // numerical block without pinning a program's GPU slice.
                    if(!value && key && !key->actions.empty())
                        value=std::get_if<PhysicalWorldOperand>(&key->actions.back());
                    operand=Operand{sampled->retain(value)};
                }
            } else if(const auto *draw=std::get_if<OwnedScene::Draw>(&actions[i])) {
                if(++screen_count>64 || !screen_eligible(*draw))break;
                if(i>=known_world_end) {
                    // A capture ends on World. Look through just this Screen
                    // run before retaining any bytes, not the entire suffix.
                    auto next=i+1,remaining=64-screen_count;
                    while(next<actions.size()) {
                        const auto *following=std::get_if<OwnedScene::Draw>(&actions[next]);
                        if(!following || following->run.effect || !remaining)break;
                        --remaining;++next;
                    }
                    if(next==actions.size() || !std::holds_alternative<OwnedScene::World>(actions[next]))break;
                    known_world_end=next+1;
                }
                if(matches_cached(i,[&](const Operand &operand) {
                    const auto *candidate=std::get_if<Screen>(&operand);
                    return candidate && candidate->matches(scene,*draw);
                })) {
                    restored=i+1;
                    if(restored>=cached->key->end())return restore(cached);
                    continue;
                }
                operand=Operand{retain_screen(*draw)};
            } else break;
            if(!operand)break;
            if(cached)leave_cached();
            else prepare_key();
            key->actions.push_back(std::move(*operand));
            // The first eight World draws are still a bounded opening probe.
            // If that opening moves, don't inspect the remaining suffix.
            if(world && seen_worlds==minimum_worlds && comparable) {
                if(previous->end()<key->end() ||
                   !std::ranges::equal(key->actions,std::span(previous->actions).first(key->end()))) {
                    key->finish();previous=std::move(key);previous_probe=true;return {};
                }
            }
        }
        if(alternate && alternate->key->end()<=restored)return restore(alternate);
        if(cached)leave_cached();
        if(!key)return {};
        key->finish();
        const auto worlds=key->end()-key->screen_count;
        if(worlds<minimum_worlds)return {};
        if(comparable && !previous_probe) {
            const auto common=std::ranges::mismatch(previous->actions,key->actions);
            auto matched=std::size_t(common.in2-key->actions.begin());
            while(matched>first_world && std::holds_alternative<Screen>(key->actions[matched-1]))--matched;
            // Count real World draws, not culled entries or Screen gaps.
            const auto draws=[](const Operand &operand) {
                const auto *op=std::get_if<PhysicalWorldOperand>(&operand);
                return op && op->mesh && (!op->recipe.hardware() || op->recipe.pass_count!=0);
            };
            if(std::ranges::count_if(std::span(key->actions).first(matched),draws)>=minimum_worlds) {
                key->actions.erase(key->actions.begin()+matched,key->actions.end());
                key->finish();
                previous=key;
                return {std::move(key),{},true};
            }
        }
        previous=std::move(key);
        previous_probe=false;
        return {};
    }

    CaptureLease capture(Key key,At1VkDevice device,At1VkEncoder encoder,const ::at1::vulkan_scene::VisualTarget &target,
                    SceneDepth &depth,bool source) {
        auto value=capture_physical_planes(device,encoder,target,depth);
        if (!value)return {};
        ++captures;
        auto receipt=source ? LV.pending_capture() : std::make_shared<std::atomic_bool>(false);
        auto captured=std::make_shared<const Capture>(Capture{std::move(key),std::move(value),std::move(receipt)});
        std::atomic_store_explicit(&published,captured,std::memory_order_release);
        return captured;
    }
    void reset() noexcept {
        std::atomic_store_explicit(&published,CaptureLease{},std::memory_order_release);
        previous.reset();previous_probe=false;restores=captures=0;
    }
};
extern PhysicalPrefixCache physical_prefix;
extern PhysicalPrefixCache visual_model_prefix;
void reset_physical_prefix() noexcept;

// All these draws read immutable texels and at most the destination at their
// own pixel. Replaying the full ordered stack inside the union of changed
// footprints therefore reconstructs its color without touching any other pixel.

inline bool has_clear_only(const Gen &surface) {
    const auto &scene=surface.pending_visual;
    return surface.depth_owner && surface.visual_dirty && scene && !scene->seed && scene->actions.empty();
}

// The submitted slot owns color and D32. When the source also needs depth,
// its R32 must still belong to that same replay recording.

void paint_source_bank(At1VkEncoder encoder,Gen &surface,bool observed,bool depth_requested=false,
                       const OwnedScene::Execution *prepared=nullptr,bool allow_restore=true);

// Color and Z have independent pending recipes. A color reader may share
// a necessary replay with its current Z owner, but not with older banks.
void materialize_visual_surface(At1VkEncoder encoder,Gen &surface,bool observed);

void materialize_shared_depth(At1VkEncoder encoder,SceneDepth &depth);

} // namespace live

} // namespace ps2::renderer::gpu::hw
