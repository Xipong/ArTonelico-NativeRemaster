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
    const scene_source::CameraKey field=visual_state::active_scene_sampler ?
        visual_state::active_scene_sampler->field_camera : scene_source::CameraKey{};
    std::optional<::at1::vulkan_scene::VisualCamera> camera;
    std::optional<OwnedScene::CameraInputs> validated;
    bool consistent=true;
    void observe(const scene_source::Camera &c,float projection) {
        // Effects can use a separate camera in the same picture. Only the
        // field owner can nominate the shot used by the click and its marker.
        if(field.identity && c.identity!=field.identity)return;
        if(field.identity && c.generation!=field.generation) {consistent=false;return;}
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
        const auto matrix=model_camera_product(c);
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
    struct WorldValue : World::Selection {
        std::variant<std::monostate,scene_source::Camera,scene_source::WorldSample> value;
        // The evaluator writes directly into value. Every later consumer
        // borrows this one view, including the final consume-only suffix.
        std::optional<SampledWorld> sampled;
        mutable const WorldModelUniform *model{};
        bool source_program{};
        WorldValue()=default;
        WorldValue(WorldValue &&)=delete; // sampled borrows its owner in a stable page
        WorldValue(const WorldValue &)=delete;
        WorldValue &operator=(const WorldValue &)=delete;
        void clear() noexcept {
            sampled.reset();value.emplace<std::monostate>();
            node=author=nullptr;model=nullptr;source_program=false;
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
        std::size_t capacity() const noexcept {return pages_.size()*page_size;}
        Value &operator[](std::size_t index) const noexcept {
            return (*pages_[index/page_size])[index%page_size];
        }
        Value &emplace_back() {
            if(size_==capacity())pages_.push_back(std::make_unique<std::array<Value,page_size>>());
            return (*this)[size_++];
        }
        void clear() noexcept {
            if constexpr(std::is_same_v<Value,WorldValue>)
                for(std::size_t i=0;i<size_;++i)(*this)[i].clear();
            size_=0;
        }
    };
    struct Storage {
        struct Index {std::size_t observation{};WorldValue *value{};};
        std::vector<Index> world_indices;
        std::size_t observation{1};
        SampleValues<WorldValue> worlds;
        SampleValues<WorldModelUniform> models;
        SampledModelCamera model_camera;
        WorldValue transient;
        WorldModelUniform transient_model;
        const scene_source::WorldModelState *last_program{};
        const WorldModelUniform *last_model{};
        std::optional<std::uint64_t> last_model_key;
        void clear() noexcept {
            if(!++observation) {world_indices.clear();observation=1;}
            worlds.clear();models.clear();
            model_camera={};transient.clear();
            last_program=nullptr;last_model=nullptr;last_model_key.reset();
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
    std::uint64_t world_visual_key(const WorldValue &,const WorldModelUniform &) const noexcept;
    const EffectValue &effect(const std::shared_ptr<const screen_source::EffectGeometry> &) const;
    std::optional<::at1::vulkan_scene::VisualReuse> reuse_recording(
        const ::at1::vulkan_scene::VisualScene &,const ::at1::vulkan_scene::VisualTarget &) const override;
    bool record_at(At1VkEncoder,const ::at1::vulkan_scene::VisualTarget &) const override;
    bool record_over(const ::at1::vulkan_scene::VisualScene &,At1VkEncoder,
        const ::at1::vulkan_scene::VisualTarget &) const override;
};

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
        const auto &selected=node->resolved_texture();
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
    const auto &texture=node.resolved_texture();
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
        Screen(const OwnedScene &scene,const OwnedScene::Draw &current):draw(current) {
            std::ranges::copy(scene.setup_for(draw),setup.begin());
            const auto v=scene.raster_vertices().subspan(draw.run.first_vertex,draw.run.vertices);
            vertices.assign(v.begin(),v.end());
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
    // Present only for an opening consisting entirely of local field layers.
    // These are the conservative footprints in the captured camera.
    std::vector<scene_snapshot_batch::Rect> layer_bounds;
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
        scene_snapshot_batch::Rect repair{};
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

    std::optional<Selection> select_layers(const OwnedScene &,const Gen &,const OwnedScene::Execution &,
        const auto &room_outside,const PhysicalPaintBase &,const CaptureLease &cached);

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
        if (!first_world && !scene.seed && kind==scene_source::qmap_quad &&
            (*opening)->source.object.space==scene_source::WorldSpace::world) {
            if (auto result=select_layers(scene,target,execution,room_outside,base,cached))
                return *result;
        }
        const bool same_opening=same_start(previous);
        const bool comparable=same_opening && previous->end()>first_world;

        // A successful restore borrows immutable operands. Build a new key
        // only after the last submitted candidate fails, copying its already
        // validated prefix exactly once.
        std::shared_ptr<PhysicalPrefixKey> key;
        const auto prepare=[&](std::size_t count) {
            if(key)return;
            key=std::make_shared<PhysicalPrefixKey>();
            key->base=base;
            key->leading_screen=first_world;
            key->actions.reserve(std::max(count,opening_end));
            if(cached) {
                const auto &prior=cached->key->actions;
                key->actions.assign(prior.begin(),prior.begin()+count);
                cached.reset();
            } else for(std::size_t i=0;i<first_world;++i)
                key->actions.emplace_back(std::in_place_type<Screen>,scene,std::get<OwnedScene::Draw>(actions[i]));
        };
        // When the clear, seed or leading Screen changes every frame, a
        // full World key can never match on the next turn. Keep just the
        // opening until it repeats. A submitted capture still takes priority.
        if(previous && !same_opening && !cached) {
            prepare(first_world);
            key->finish();
            previous=std::move(key);
            previous_probe=true;
            return {};
        }
        const auto restore=[&](const CaptureLease &capture) {
            ++restores;
            return Selection{capture->key,capture->planes,false};
        };
        std::size_t seen_worlds=0,known_world_end=opening_end,confirmed=first_world;
        screen_count=first_world;
        // A visual model trial may otherwise sample and retain thousands of
        // poses twice to discover a common opening of only a few draws. Bound
        // the speculative operand + pose working set. A submitted capture,
        // physical reader or non-model room still gets its complete proof.
        constexpr auto trial_worlds=std::max<std::size_t>(minimum_worlds,
            (128u<<10)/(sizeof(Operand)+sizeof(WorldModelUniform)));
        const bool model_trial=visual && (*opening)->source.object.program;
        auto i=first_world;
        for(;i<actions.size();++i) {
            if(model_trial && !cached && !alternate && seen_worlds>=trial_worlds)break;
            const auto *draw=std::get_if<OwnedScene::Draw>(&actions[i]);
            std::optional<PhysicalWorldObservation> sampled;
            if(draw) {
                if(++screen_count>64 || !screen_eligible(*draw))break;
                if(i>=known_world_end) {
                    // A capture ends on World. Never retain a trailing HUD.
                    auto next=i+1,remaining=64-screen_count;
                    while(next<actions.size() && remaining) {
                        const auto *following=std::get_if<OwnedScene::Draw>(&actions[next]);
                        if(!following || following->run.effect)break;
                        --remaining;++next;
                    }
                    if(next==actions.size() || !std::holds_alternative<OwnedScene::World>(actions[next]))break;
                    known_world_end=next+1;
                }
            } else {
                if(!std::holds_alternative<OwnedScene::World>(actions[i]))break;
                sampled=physical_world_observation(execution,i,target,room_outside);
                if(!sampled)break;
                ++seen_worlds;
            }
            const auto matches=[&](const Operand &op) {
                if(const auto *screen=std::get_if<Screen>(&op))
                    return draw && screen->matches(scene,*draw);
                return sampled && sampled->matches(std::get<PhysicalWorldOperand>(op));
            };
            // A shorter completed prefix survives a mismatch in the longer
            // candidate. The two recorders can submit different captures.
            if(alternate && i<alternate->key->end() && !matches(alternate->key->actions[i]))alternate.reset();
            const bool hit=cached && matches(cached->key->actions[i]);
            if(hit || alternate) {
                if(!hit)cached=std::exchange(alternate,{});
                if(i+1>=cached->key->end())return restore(cached);
                continue;
            }
            prepare(i);
            const auto *before=comparable && i<previous->end() ? &previous->actions[i] : nullptr;
            // Once the opening is confirmed, neither a Screen nor a World
            // mismatch can extend the ordered prefix. Leave the suffix to
            // the normal draw loop, without even retaining the mismatch.
            if(model_trial && confirmed>first_world && !previous_probe && before && !matches(*before))break;
            if(draw)key->actions.emplace_back(std::in_place_type<Screen>,scene,*draw);
            else {
                const auto *model=before ? std::get_if<PhysicalWorldOperand>(before) : nullptr;
                if(!model && !key->actions.empty())model=std::get_if<PhysicalWorldOperand>(&key->actions.back());
                key->actions.emplace_back(sampled->retain(model));
            }
            // A moving opening cannot earn a capture. Stop at its first
            // changed model or after the minimum structural opening.
            if(sampled && comparable && seen_worlds<=minimum_worlds) {
                if(before && std::holds_alternative<PhysicalWorldOperand>(*before) && !matches(*before)) {
                    key->finish();previous=std::move(key);previous_probe=true;return {};
                }
                if(seen_worlds==minimum_worlds) {
                    if(previous->end()<key->end() ||
                       !std::ranges::equal(key->actions,std::span(previous->actions).first(key->end()))) {
                        key->finish();previous=std::move(key);previous_probe=true;return {};
                    }
                    confirmed=key->end();
                }
            }
        }
        if(alternate && alternate->key->end()<=i)return restore(alternate);
        if(cached)prepare(i);
        if(!key)return {};
        key->finish();
        if(key->end()-key->screen_count<minimum_worlds)return {};
        if(comparable && !previous_probe) {
            const auto prior=std::span(previous->actions).subspan(confirmed);
            const auto current=std::span(key->actions).subspan(confirmed);
            const auto common=std::ranges::mismatch(prior,current);
            const auto matched=confirmed+std::size_t(common.in2-current.begin());
            const auto draws=[](const Operand &op) {
                const auto *world=std::get_if<PhysicalWorldOperand>(&op);
                return world && world->mesh && (!world->recipe.hardware() || world->recipe.pass_count!=0);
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
// Only for the ordered, stock Qmap fan run. A writer may republish all its
// fans when a single row scrolls. Compare the sampled rows before deciding
// which pixels of the old run can survive that publication.
inline bool same_field_sample(const PhysicalWorldObservation &now,const PhysicalWorldOperand &old) {
    if (now.matches(old))return true;
    const auto &node=*now.node;
    if (now.program || old.program || node.skin_prefix || old.skin_prefix ||
        node.scissor!=old.scissor || now.recipe!=old.recipe || now.parameters!=old.parameters ||
        !equal_raster_bytes(now.camera->view,old.camera.view) ||
        !equal_raster_bytes(now.camera->projection,old.camera.projection)) return false;

    const auto &a=*node.material,&b=*old.material;
    if (now.texture!=old.texture.get() || a.native_image!=b.native_image) return false;
    if (node.material!=old.material &&
        (a.setup!=b.setup || a.atlas_taps!=b.atlas_taps || a.look!=b.look ||
         a.look.hardware_z!=b.look.hardware_z || a.look.live_exact_depth!=b.look.live_exact_depth ||
         a.look.fused_afail!=b.look.fused_afail || a.look.reads_fork_alpha!=b.look.reads_fork_alpha)) return false;


    if (node.mesh==old.mesh) return true;
    const auto &x=*node.mesh->source,&y=*old.mesh->source;
    return x.topology==scene_source::WorldTopology::fan && x.topology==y.topology &&
        x.count==4 && !x.vertex_view && !y.vertex_view && !x.normal_plan && !y.normal_plan &&
        !x.repeat_surface && !y.repeat_surface && x.variant==y.variant &&
        x.same_guards(y,false) && x.same_vertices(y,false);
}

// A local ordered stack can be repaired from its original clear. Restrict
// this to immutable field fans with one unconditional native depth domain.
// No feedback, arbitrary shader, external UV producer or actor can enter it.
std::optional<PhysicalPrefixCache::Selection> PhysicalPrefixCache::select_layers(
        const OwnedScene &scene,const Gen &target,const OwnedScene::Execution &execution,
        const auto &room_outside,const PhysicalPaintBase &base,const CaptureLease &cached) {
    using Box=scene_snapshot_batch::Rect;
    constexpr unsigned max_layers=128;
    std::size_t count=0;
    for (const auto &action:scene.actions) {
        const auto *world=std::get_if<OwnedScene::World>(&action);
        if (!world || !world->object)break;
        const auto &source=world->object->source.object;
        if (source.source.kind!=scene_source::qmap_quad || source.space!=scene_source::WorldSpace::world ||
            !source.geometry || source.geometry->topology!=scene_source::WorldTopology::fan ||
            source.geometry->count!=4 || source.program)break;
        if (++count>max_layers)return {};
    }
    if (count<8)return {};
    const auto compatible=[&](const Key &key) {
        return key && key->base==base && key->layer_bounds.size()==count && key->end()==count;
    };
    const bool ready=cached && compatible(cached->key);
    const auto &reference=ready ? cached->key : previous;
    const bool comparable=compatible(reference);
    const auto frame=std::uint64_t(scene.width)*scene.height;
    const auto sample_layer=[&](std::size_t i) {
        return physical_world_observation(execution,i,target,room_outside);
    };
    Box damage{};
    std::uint64_t covered=0;
    unsigned depth_mask=0;
    std::array<Box,max_layers> bounds;
    for(std::size_t i=0;i<count;++i) {
        const auto item=sample_layer(i);
        if (!item || !item->node)return {};
        const auto &node=*item->node;
        const auto &art=*node.material;
        const auto &geo=*node.mesh->source;
        const auto &pc=item->recipe;
        const auto &p=item->parameters;
        if (!i)depth_mask=art.setup[23];
        if (!g_native_color_state || !pc.hardware() || pc.depth!=pc_material::DepthCompare::always ||
            pc.pass_count!=1 || !pc.passes[0].depth_write || pc.passes[0].gate!=pc_material::Gate::all ||
            (depth_mask!=0xffffu && depth_mask!=0xffffffu) || art.setup[23]!=depth_mask ||
            !node.mesh->unit_w || geo.topology!=scene_source::WorldTopology::fan || geo.count!=4 ||
            geo.vertex_view || geo.normal_plan || geo.repeat_surface || geo.guard_count ||
            p.parameters[2] || p.floor_info[0] || p.floor_info[1] || p.xy_kind[3]>=2.f ||
            item->program || node.program_state().info[0] || node.program_state().info[1] ||
            node.skin_prefix || !node.resident_material() ||
            art.replacement || art.qmap_chart || art.qmap_support ||
            ((art.setup[0]&2u) && (!art.native_image || !item->texture)))return {};
        const bool unchanged=comparable && same_field_sample(*item,
            std::get<PhysicalWorldOperand>(reference->actions[i]));
        bounds[i]=unchanged ? reference->layer_bounds[i] :
            world_sample_bounds(node,p,*item->camera);
        covered+=bounds[i].area();
        if (comparable && !unchanged) {
            for (auto part:{reference->layer_bounds[i],bounds[i]})
                if(part.area())damage=scene_snapshot_batch::unite(damage,part);
        }
    }
    if (covered<2*frame)return {};
    const bool worthwhile=comparable && damage.area()*3<=frame*2;
    if (ready && worthwhile) {
        ++restores;
        return Selection{reference,cached->planes,false,damage};
    }
    // Keep an immutable reference. A scroll within a stable screen band
    // needs no new capture or per-frame replacement of its resource leases.
    auto key=std::make_shared<PhysicalPrefixKey>();
    key->base=base;
    key->layer_bounds.assign(bounds.begin(),bounds.begin()+count);
    key->actions.reserve(count);
    for(std::size_t i=0;i<count;++i)key->actions.emplace_back(sample_layer(i)->retain());
    const bool capture=!ready && worthwhile;
    // A previous camera's published image can survive while the new
    // camera settles. Compare against the immediately preceding sample too.
    bool settled=false;
    if (ready && !worthwhile && compatible(previous)) {
        Box changes{};
        for(std::size_t i=0;i<count;++i) {
            if (same_field_sample(*sample_layer(i),std::get<PhysicalWorldOperand>(previous->actions[i])))continue;
            for (auto part:{previous->layer_bounds[i],bounds[i]})
                if (part.area())changes=scene_snapshot_batch::unite(changes,part);
        }
        settled=changes.area()*3<=frame*2;
    }
    previous=key;
    previous_probe=false;
    if (capture || settled)return Selection{std::move(key),{},true};
    return Selection{};
}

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

} // namespace live

} // namespace ps2::renderer::gpu::hw
