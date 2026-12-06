// A discrete scene often repaints the same room before its actors and HUD.
// A capture owns the exact three attachment planes at the prefix boundary.
// Source objects, captures, and display tickets retain independent lifetimes.
struct PhysicalPaintBase {
    std::array<std::uint32_t,7> layout;
    std::array<std::uint8_t,4> clear;
    std::shared_ptr<const OwnedScene::Seed> seed;
    std::uint64_t seed_revision{};
    bool operator==(const PhysicalPaintBase &) const = default;
};
PhysicalPaintBase physical_paint_base(const OwnedScene &scene) {
    PhysicalPaintBase out;
    out.layout={scene.width,scene.height,scene.logical_w,scene.logical_h,scene.scale,
        std::bit_cast<std::uint32_t>(scene.projection),std::bit_cast<std::uint32_t>(g_round)};
    out.clear=scene.clear;
    out.seed=scene.seed;
    out.seed_revision=scene.seed ? scene.seed->revision : 0;
    return out;
}

std::shared_ptr<const OwnedScene::Seed> capture_physical_planes(At1VkDevice device,At1VkEncoder encoder,
        const ::at1::vulkan_scene::VisualTarget &target,SceneDepth &depth) {
    const At1VkExtent3D extent{target.layout().width,target.layout().height,1};
    auto value=std::make_shared<OwnedScene::Seed>();
    const bool derive=depth.raster_supplies_integer();
    if (!value->prepare(device,extent,{{},derive}))return {};
    // D32 alone owns a derivable raw plane. A later integer reader exports
    // it on demand. A saturated history still needs its exact integer bytes.
    if (!derive)depth.ensure_integer(encoder,extent.width,extent.height,target.depth());
    copy_seed_attachments(encoder,extent,{{{target.color(),value->color},
        {value->exact ? depth.integer : nullptr,value->exact},{target.depth(),value->depth}}});
    value->exact_float_view=depth.exact_float_view;
    value->z16_range=depth.z16_range;
    value->z24_range=depth.z24_range;
    value->authority=derive ? DepthAuthority::raster : depth.authority;
    return value;
}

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
    std::vector<Screen> screen;
    std::vector<PhysicalWorldOperand> world;
    bool operator==(const PhysicalPrefixKey &) const =default;
    std::size_t end() const {return screen.size()+world.size();}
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
        auto it=scene.actions.begin();
        while (it!=scene.actions.end() && std::holds_alternative<OwnedScene::Draw>(*it))++it;
        const auto first_world=it;
        while (it!=scene.actions.end() && std::holds_alternative<OwnedScene::World>(*it))++it;
        if (it-first_world<minimum_worlds || first_world-scene.actions.begin()>16)return {};
        const auto &opening=std::get<OwnedScene::World>(*first_world);
        if (!opening.object)return {};
        const auto kind=opening->source.object.source.kind;
        const bool room=kind==scene_source::qmap_rectangle || kind==scene_source::qmap_quad;
        if (visual && !room && !opening->source.object.program)return {};
        std::vector<PrefixWorldSample> samples;
        auto key=std::make_shared<PhysicalPrefixKey>();
        key->base=physical_paint_base(scene);
        const auto raster=std::span(scene.raster_vertices());
        for (auto action=scene.actions.begin();action!=first_world;++action) {
            const auto &draw=std::get<OwnedScene::Draw>(*action);
            const auto &setup=scene.setup_for(draw);
            if (draw.self_source || draw.run.look.reads_fork_alpha || ((setup[0]&2u) && !draw.texture))return {};
            const auto vertices=raster.subspan(draw.run.first_vertex,draw.run.vertices);
            key->screen.push_back({draw,setup,{vertices.begin(),vertices.end()}});
        }
        const auto same_start=[&](const Key &old) {
            return old && key->base==old->base && key->screen==old->screen;
        };
        // Both recorders run the same tape into RGBA8, R32Uint and D32. The
        // authored surface formats belong to each draw's material. Only a
        // submitted three-plane capture can be consumed by the other recorder.
        const auto ready=[&](const PhysicalPrefixCache &cache) -> CaptureLease {
            auto captured=std::atomic_load_explicit(&cache.published,std::memory_order_acquire);
            if (captured && captured->submitted->load(std::memory_order_acquire) && same_start(captured->key))
                return captured;
            return {};
        };
        auto cached=ready(*this);
        if (!cached)cached=ready(other);
        const auto full_size=std::size_t(it-first_world);
        const bool comparable=same_start(previous);
        const auto opening_size=comparable ? minimum_worlds : full_size;
        const bool authored_samples=!visual || scene.authored_only();
        // Observation-only probes cannot yield a replay plan. Only retain a
        // sampled pose when this draw could supply a restored or new capture.
        auto *capture_samples=room && (cached || (comparable && !previous_probe)) ? &samples : nullptr;
        if (!cached)key->world.reserve(opening_size);
        OwnedScene::WorldPose pose;
        std::size_t restored=0;
        for (auto action=first_world;action!=it;++action) {
            const auto index=std::size_t(action-first_world);
            const auto &prior=cached ? cached->key : previous;
            const auto *value=prior && index<prior->world.size() ? &prior->world[index] : nullptr;
            auto operand=physical_world_operand(pose,std::get<OwnedScene::World>(*action),target,time,
                room_outside,value,capture_samples,!visual,authored_samples);
            if (!operand)break;
            if(cached && cached->key->world[index]==*operand) {
                if(++restored==cached->key->world.size()) {
                    ++restores;
                    return {cached->key,cached->planes,false,std::move(samples)};
                }
                continue;
            }
            if(cached) {
                key->world.reserve(index<minimum_worlds ? opening_size : full_size);
                key->world.assign(cached->key->world.begin(),cached->key->world.begin()+index);
                cached=nullptr;
            }
            key->world.push_back(std::move(*operand));
            // When the opening itself moves, no suffix could form a useful
            // prefix. Recheck only the minimum opening on the next frame.
            if (key->world.size()==minimum_worlds && comparable) {
                if (!std::ranges::equal(key->world,std::span(previous->world).first(minimum_worlds))) {
                    previous=std::move(key);
                    previous_probe=true;
                    return {};
                }
                key->world.reserve(full_size);
            }
        }
        if(cached) {
            // The new tape ended before the cached prefix did. Only the
            // comparable leading operands can become a shorter capture.
            key->world.assign(cached->key->world.begin(),cached->key->world.begin()+restored);
        }
        if(key->world.size()<minimum_worlds)return {};
        // A stable opening after a moving spell gets one complete observation
        // before capture, so recovery can retain the entire room.
        if(comparable && !previous_probe) {
            const auto common=std::ranges::mismatch(previous->world,key->world);
            const auto matched=std::size_t(common.in2-key->world.begin());
            const auto visible=std::span(key->world).first(matched);
            // Clipped members and fully faded native materials submit no
            // raster work. Restoring whole attachments would only add copies.
            const auto draws=[](const auto &op) {
                return op.mesh && (!op.recipe.hardware() || op.recipe.pass_count!=0);
            };
            if(matched>=minimum_worlds && std::ranges::count_if(visible,draws)>=minimum_worlds) {
                key->world.resize(matched);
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
PhysicalPrefixCache physical_prefix,visual_model_prefix;
void reset_physical_prefix() noexcept {physical_prefix.reset();visual_model_prefix.reset();}
