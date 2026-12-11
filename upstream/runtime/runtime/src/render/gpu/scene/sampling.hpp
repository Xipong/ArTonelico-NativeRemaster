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
    scene_source::Matrix view{},projection_matrix{};
    bool consistent=true;
    void observe(const scene_source::Camera &c,float projection) {
        if(!consistent)return;
        if(!scene_source::valid(c)) { consistent=false; return; }
        if(camera) {
            if(camera->identity!=c.identity || camera->generation!=c.generation) {
                consistent=false;return;
            }
            if(view==c.view && projection_matrix==c.projection)return;
        }
        const auto matrix=scene_camera::multiply(c.projection,c.view);
        const auto words=std::bit_cast<std::array<float,16>>(matrix);
        if(!camera)camera=::at1::vulkan_scene::VisualCamera{c.identity,c.generation,c.sample,words,projection};
        else consistent=camera->world_to_screen==words;
        view=c.view;projection_matrix=c.projection;
    }
    std::optional<::at1::vulkan_scene::VisualCamera> result() const {
        return consistent ? camera : std::nullopt;
    }
};
}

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

// A room's mutable camera channel can publish at the same timestamp. Keep
// the exact observation used to choose a cached visual background for its
// subsequent raster and presentation receipt.
struct PrefixWorldSample {
    const scene_source::WorldDraw *author{};
    const scene_source::WorldPose *pose{};
    const scene_source::WorldModelState *program{};
    std::unique_ptr<scene_source::WorldSample> evaluated;
    scene_source::Camera camera;
    bool camera_driven{};
    SampledWorld sample() const {
        SampledWorld result(*author,evaluated ? *evaluated : *pose,camera,evaluated.get());
        result.program=program;result.camera_driven=camera_driven;
        return result;
    }
};

std::optional<PhysicalWorldOperand> physical_world_operand(
        OwnedScene::WorldPose &pose,const OwnedScene::World &world,const Gen &target,std::int64_t time,const auto &room_outside,
        const PhysicalWorldOperand *prior=nullptr,std::vector<PrefixWorldSample> *samples=nullptr,
        bool physical=false,bool authored_samples=false) {
    if (time<0 || !world.object || !world.visible(time,authored_samples)) return {};
    const auto &node=world.resource_at(time,authored_samples);
    if (!node.mesh || !node.mesh->source || !node.material || node.sampled_surface ||
        !node.source.object.geometry) return {};
#ifdef _WIN32
    if (node.player_qa_source && at1_input_response::enabled()) return {};
#endif
    const auto sample=OwnedScene::sample_world(pose,world,node,time,physical,true);
    if (samples) {
        auto &saved=samples->emplace_back();
        saved.author=&sample.author;saved.pose=&node.source.object;
        saved.program=sample.program;saved.camera=sample.camera;saved.camera_driven=sample.camera_driven;
        if (&sample.pose!=saved.pose) saved.evaluated=std::make_unique<scene_source::WorldSample>(pose.sampled);
    }
    // A culled member contributes no samples to any attachment. The recording
    // shares this exact sampled aperture with the remaining World actions.
    if(room_outside(node.source,sample))return PhysicalWorldOperand{};
    const auto &authored=sample.author;
    if (sample.program) {
        // The selector observes the prefix before the commands are recorded.
        // A live pose can be republished at the same timestamp between them.
        const auto live_camera=[](const auto &state){return state && state->camera_updates;};
        if (sample.program->uv || authored.animation || authored.visual_updates || authored.placement_updates ||
            live_camera(authored.visual) || live_camera(authored.placement_visual) ||
            (sample.program->skin && sample.program->skin->animated()))
            return {};
    }
    resolve_world_texture(node);
    const auto &material=*node.material;
    const auto &texture=material.replacement ? material.replacement->texture : node.sampled_texture();
    if ((material.replacement || node.source.native_image) && !texture) return {};
    std::optional<WorldDrawParameters> evaluated;
    const auto &parameters=sampled_world_uniform(evaluated,node,sample,target,physical);
    const auto &camera=sample.camera;
    // A pose can change the compiled coverage/depth recipe even when it
    // keeps the same material. Snapshot the chosen recipe by value.
    std::shared_ptr<const WorldModelUniform> program;
    static const WorldModelUniform field{};
    if (sample.program) {
        const auto current=world_model_uniform(sample.model());
        program=prior && prior->program && *prior->program==current ? prior->program :
            std::make_shared<const WorldModelUniform>(current);
    }
    const auto &plan=world_pc_material(node,sample,parameters,program ? *program : field,physical);
    return PhysicalWorldOperand{node.mesh,node.material,texture,parameters,
        {camera.view,camera.projection},plan.material,node.scissor,std::move(program)};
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
        std::vector<PrefixWorldSample> samples;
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

    Selection select(const OwnedScene &scene,const Gen &target,std::int64_t time,const auto &room_outside,
                     bool visual,const PhysicalPrefixCache &other) {
        // Three copies can cost more than a short batch. Bound speculative
        // storage and only capture a substantial World layer after it recurs.
        constexpr unsigned minimum_worlds=8;
        if (scene.actions.size()<minimum_worlds || std::uint64_t(scene.width)*scene.height*12>(128ull<<20))
            return {};
        const auto actions=std::span(scene.actions);
        std::size_t first_world=0;
        // Time-dependent effect draws terminate the static prefix.
        while(first_world<actions.size() && std::holds_alternative<OwnedScene::Draw>(actions[first_world]) &&
              !std::get<OwnedScene::Draw>(actions[first_world]).run.effect)++first_world;
        if(first_world==actions.size() || first_world>16)return {};
        const auto *opening=std::get_if<OwnedScene::World>(&actions[first_world]);
        if(!opening || !opening->object)return {};
        const auto kind=(*opening)->source.object.source.kind;
        const bool room=kind==scene_source::qmap_rectangle || kind==scene_source::qmap_quad;
        if (visual && !room && !(*opening)->source.object.program)return {};

        // Stop at any external/dynamic dependency. A prefix may include
        // separated World runs, but bound the retained Screen operands.
        std::size_t last_world=first_world,world_count=0,screen_count=first_world;
        for(std::size_t i=first_world;i<actions.size();++i) {
            if(std::holds_alternative<OwnedScene::World>(actions[i])) {
                ++world_count;last_world=i+1;
            } else if(std::holds_alternative<OwnedScene::Draw>(actions[i])) {
                if(std::get<OwnedScene::Draw>(actions[i]).run.effect || ++screen_count>64)break;
            } else break;
        }
        if(world_count<minimum_worlds)return {};
        std::vector<PrefixWorldSample> samples;
        auto key=std::make_shared<PhysicalPrefixKey>();
        key->base=physical_paint_base(scene);key->leading_screen=first_world;
        const auto raster=std::span(scene.raster_vertices());
        using Operand=PhysicalPrefixKey::Operand;
        using Screen=PhysicalPrefixKey::Screen;
        const auto screen=[&](const OwnedScene::Draw &draw)->std::optional<Operand> {
            const auto &setup=scene.setup_for(draw);
            // Live source-bank reads are not immutable texture leases.
            if(draw.run.effect || draw.self_source || draw.source || draw.run.look.reads_fork_alpha ||
                ((setup[0]&2u) && !draw.texture))return {};
            const auto vertices=raster.subspan(draw.run.first_vertex,draw.run.vertices);
            OwnedScene::RasterSetup words;
            std::ranges::copy(setup,words.begin());
            return Operand{Screen{draw,words,{vertices.begin(),vertices.end()}}};
        };
        for(std::size_t i=0;i<first_world;++i) {
            auto operand=screen(std::get<OwnedScene::Draw>(actions[i]));
            if(!operand)return {};
            key->actions.push_back(std::move(*operand));
        }
        const auto same_start=[&](const Key &old) {
            return old && key->base==old->base && old->leading_screen==first_world &&
                std::ranges::equal(std::span(key->actions).first(first_world),
                                   std::span(old->actions).first(first_world));
        };
        // Both recorders run the same tape into RGBA8, R32Uint and D32. Only
        // a submitted capture can be consumed by the other recorder.
        const auto ready=[&](const PhysicalPrefixCache &cache) -> CaptureLease {
            auto captured=std::atomic_load_explicit(&cache.published,std::memory_order_acquire);
            if(captured && captured->submitted->load(std::memory_order_acquire) && same_start(captured->key))
                return captured;
            return {};
        };
        auto cached=ready(*this);
        if(!cached)cached=ready(other);
        const bool comparable=same_start(previous);
        const bool authored_samples=!visual || scene.authored_only();
        auto *capture_samples=room && (cached || (comparable && !previous_probe)) ? &samples : nullptr;
        if(!cached)key->actions.reserve(comparable ? first_world+minimum_worlds : last_world);
        OwnedScene::WorldPose pose;
        std::size_t restored=first_world,seen_worlds=0;
        const auto leave_cached=[&] {
            key->actions.insert(key->actions.end(),cached->key->actions.begin()+first_world,
                                cached->key->actions.begin()+restored);
            cached.reset();
        };
        for(std::size_t i=first_world;i<last_world;++i) {
            std::optional<Operand> operand;
            const auto &prior=cached ? cached->key : previous;
            const bool world=std::holds_alternative<OwnedScene::World>(actions[i]);
            if(world) {
                ++seen_worlds;
                const auto *value=prior && i<prior->end() ? std::get_if<PhysicalWorldOperand>(&prior->actions[i]) : nullptr;
                if(auto sampled=physical_world_operand(pose,std::get<OwnedScene::World>(actions[i]),target,time,
                    room_outside,value,capture_samples,!visual,authored_samples))
                    operand=Operand{std::move(*sampled)};
            } else operand=screen(std::get<OwnedScene::Draw>(actions[i]));
            if(!operand)break;
            if(cached && cached->key->actions[i]==*operand) {
                restored=i+1;
                if(restored==cached->key->end()) {
                    ++restores;
                    return {cached->key,cached->planes,false,std::move(samples)};
                }
                continue;
            }
            if(cached)leave_cached();
            key->actions.push_back(std::move(*operand));
            // The first eight World draws are still a bounded opening probe.
            // If that opening moves, don't inspect the remaining suffix.
            if(world && seen_worlds==minimum_worlds && comparable) {
                if(previous->end()<key->end() ||
                   !std::ranges::equal(key->actions,std::span(previous->actions).first(key->end()))) {
                    key->finish();previous=std::move(key);previous_probe=true;return {};
                }
                key->actions.reserve(last_world);
            }
        }
        if(cached)leave_cached();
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
                return {std::move(key),{},true,std::move(samples)};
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

void paint_source_bank(At1VkEncoder encoder,Gen &surface,bool observed);

// A Z-dependent color reader finishes preceding owners through its bank.
// Independent color recipes leave both shared depth planes untouched.
void materialize_visual_surface(At1VkEncoder encoder,Gen &surface,bool observed);

void materialize_shared_depth(At1VkEncoder encoder,SceneDepth &depth);

} // namespace live

} // namespace ps2::renderer::gpu::hw
