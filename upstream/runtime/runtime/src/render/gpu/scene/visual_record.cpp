// Retained visual command recording and surface materialization.
#include "sampling.hpp"
#include "raster_record.hpp"
#include "world_projection.hpp"
#include "at1_cel_motion.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

// Bound both the CPU correspondence maps and decoded intermediate textures.
// Lifetime follows the visual device. Keys use sealed pixel + palette identity.
struct CelCache {
    using Motion=scene_source::CelMotion;
    struct Pair {
        native_image::Texture::Key key;
        Motion::Cell from,to;
        bool single_part;
        std::shared_ptr<const hse_motion::Pair> field;
    };
    struct View {
        std::shared_ptr<const hse_motion::Pair> field;
        unsigned step;
        std::shared_ptr<DecodedTexture> texture;
    };
    std::vector<Pair> pairs;
    std::vector<View> views;
    std::size_t next_pair{},next_view{};
    std::shared_ptr<DecodedTexture> frame(const native_image::Texture &image,const Motion &motion,unsigned step) {
        const auto key=image.key(native_image::Texture::Identity::pixels);
        const auto a=motion.from,b=motion.to;
        auto pair=std::ranges::find_if(pairs,[&](const auto &p){
            return p.key==key && p.from==a && p.to==b && p.single_part==motion.single_part;
        });
        std::shared_ptr<const hse_motion::Pair> field;
        if(pair!=pairs.end())field=pair->field;
        else {
            auto pixels=native_image::decode(*image.images[0],image.palette.get(),
                (image.texa&255u)|(std::uint64_t((image.texa>>8)&255u)<<32),image.aem,
                image.width,image.height,image.palette_format);
            if(!pixels)return {};
            using hse_motion::Plane;
            field=std::make_shared<hse_motion::Pair>(
                Plane::sample(*pixels,image.width,a,a.w,a.h),Plane::sample(*pixels,image.width,b,a.w,a.h),
                motion.single_part);
            Pair entry{key,a,b,motion.single_part,field};
            if(pairs.size()<20)pairs.push_back(std::move(entry));
            else pairs[next_pair++%pairs.size()]=std::move(entry);
        }
        for(auto &view:views)if(view.field==field && view.step==step)return view.texture;
        auto data=std::make_shared<::at1::image::Data>();
        data->width=image.width;data->height=image.height;data->format=4;
        std::vector<std::uint32_t> pixels(image.width*image.height);
        field->render(pixels,image.width,a.x,a.y,float(step)/Motion::steps);
        data->blocks=std::move(pixels);
        auto texture=native_texture_decoder.prepare_replacement(data,true,true);
        View entry{field,step,texture};
        if(views.size()<96)views.push_back(std::move(entry));
        else views[next_view++%views.size()]=std::move(entry);
        return texture;
    }
};

bool replay_held_canvas(At1VkEncoder encoder,At1VkTexture color,const HeldCanvasInk &ink,
                               scene_snapshot_batch::Rect bounds,std::span<const scene_snapshot_batch::Rect> regions) {
    if (!g_gpu.canvas_replay) return false;
    At1VkDescriptorSetEntry entries[]{At1VkDescriptorSetEntry{},At1VkDescriptorSetEntry{},
                                     At1VkDescriptorSetEntry{}};
    entries[0].binding=7;entries[0].textureView=color;
    entries[1].binding=8;entries[1].textureView=ink.texture;
    entries[2].binding=10;
    const auto release=[](At1VkDescriptorSet group) { at1VkDescriptorSetRelease(group); };
    using Group=std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,decltype(release)>;
    constexpr auto capacity=scene_snapshot_batch::DisjointRects::capacity;
    std::array<Group,capacity> groups{};
    std::array<At1VkComputeDispatch,capacity> dispatches;
    std::size_t count=0;
    for (const auto region:regions) {
        canvas_replay_params.upload(LV.ctx.device,{region.x,region.y,region.w,region.h,
            region.x-bounds.x,region.y-bounds.y,ink.preserve_alpha,0}).bind(entries[2]);
        auto &group=groups[count];
        group.reset(make_group(LV.ctx.device,g_gpu.canvas_replay_layout,entries));
        if (!group) return false;
        auto &dispatch=dispatches[count++];
        dispatch={};
        dispatch.pipeline=g_gpu.canvas_replay;
        dispatch.sets[0]={group.get(),0,nullptr};
        dispatch.workgroups[0]=(region.w+7)/8;
        dispatch.workgroups[1]=(region.h+7)/8;
        dispatch.workgroups[2]=1;
    }
    const At1VkComputeUse uses[]{
        {.image=color,.writable=true}, {.image=ink.texture}};
    // Regions of this layer write disjoint pixels. The one resource frontier
    // still orders it against the preceding and following Canvas layers.
    at1VkEncoderDispatch(encoder,dispatches.data(),count,uses,std::size(uses));
    return true;
}

bool record_motion_seed(At1VkEncoder encoder,const OwnedScene::Seed &seed,
        const ::at1::vulkan_scene::VisualTarget &output,SceneDepth &scratch,scene_snapshot_batch::Rect area,
        std::optional<scene_snapshot_batch::Rect> previous_suffix,bool retained_depth,bool seed_depth_current) {
    const bool retain_exact=retained_depth && seed.exact_float_view && seed.z24_range;
    // A clipped Field seed is stored at image origin. A previously painted
    // target needs only the intersection of its disturbed area and that
    // seed; its remaining dirty pixels are restored by the authored clear.
    const auto patch=area;
    if(previous_suffix) {
        area=*previous_suffix;
        if(patch.area())area=scene_snapshot_batch::intersection(area,patch);
    } else if(!area.area())area={0,0,output.layout().width,output.layout().height};
    const At1VkImageSize extent{area.w,area.h,1};
    const At1VkImageOffset destination{area.x,area.y};
    // The completed exclusive visual target already owns all of this seed's
    // depth. Its previous suffix consumed and wrote color only. Preserve
    // that exact owner, including a deferred integer clear or export state.
    if (seed_depth_current) {
        if (!previous_suffix || patch.area() || !retained_depth)
            throw std::logic_error("Invalid retained source depth certificate");
        if(area.area())
            copy_seed_attachments(encoder,extent,{{{seed.color,output.color()}}},destination,destination);
        return true;
    }
    if(seed.exact && !scratch.integer) {
        // A clipped import preserves the initialized surroundings. A whole
        // independent raw seed overwrites the new allocation completely.
        if(patch.area() || previous_suffix)
            scratch.materialize_integer(encoder,output.layout().width,output.layout().height,output.depth());
        else if(!scratch.allocate_integer(output.layout().width,output.layout().height,0,encoder))
            throw std::runtime_error("Cannot allocate independent output depth");
    }
    if (area.area()) {
        // Screen patch seeds store their rectangle at the origin. A World
        // background instead owns full-size planes in target coordinates.
        const auto source=previous_suffix ? At1VkImageOffset{
            destination.x-(patch.area() ? patch.x : 0u),
            destination.y-(patch.area() ? patch.y : 0u)} : At1VkImageOffset{};
        const bool copy_exact=seed.exact && (!previous_suffix || retain_exact);
        copy_seed_attachments(encoder,extent,{{{seed.color,output.color()},
            {copy_exact ? seed.exact : nullptr,copy_exact ? scratch.integer : nullptr},
            {seed.depth,seed.depth ? output.depth() : nullptr}}},source,destination);
    }
    // A saturated/noncanonical history needs all of its independent raw
    // values unless this output still owns the preceding exact plane.
    if (seed.exact && previous_suffix && !retain_exact) {
        if(patch.area())throw std::logic_error("A clipped prefix repair requires the same exact depth owner");
        copy_seed_attachments(encoder,{output.layout().width,output.layout().height,1},{{{seed.exact,scratch.integer}}});
    }
    scratch.exact_float_view=seed.exact_float_view;
    scratch.z16_range=seed.z16_range;
    scratch.z24_range=seed.z24_range;
    scratch.deferred_integer_clear=!scratch.integer && seed.known_depth ?
        std::optional<std::uint32_t>{seed.known_depth->raw} : std::nullopt;
    // A full-size D32-only seed defines raw depth by conversion. With
    // the same output R32 owner, pixels outside both the old pending range
    // and the restored suffix still contain exactly that conversion.
    const bool partial_export=previous_suffix && retained_depth && scratch.integer && !patch.area() &&
        !seed.exact && !seed.known_depth && seed.authority==DepthAuthority::raster &&
        (!scratch.integer_pending() || scratch.dirty_integer_.area());
    const auto export_area=partial_export && scratch.integer_pending() ?
        scene_snapshot_batch::unite(area,scratch.dirty_integer_) : area;
    scratch.reset_dirty_integer(partial_export ? export_area : scene_snapshot_batch::Rect{});
    scratch.authority=partial_export && !export_area.area() ? DepthAuthority::paired_from_raster : seed.authority;
    if(!seed.known_depth) return true;

    // Keep the copied RGBA out of this pass. The Z-only targets are the
    // existing exclusive output and raw replay scratch, never the sources.
    if (previous_suffix && retain_exact && !area.area()) return true;
    const auto known=*seed.known_depth;
    return clear_depth_planes(encoder,scratch.integer,known.float_known ? output.depth() : nullptr,known.raw,
                              previous_suffix && retain_exact ? area : scene_snapshot_batch::Rect{});
}

// Adjacent parts with the same motion and immutable pose may borrow the
// evaluated transform. Each part still owns its mesh, clip, material and receipt.
static bool sample_rigid_sibling(OwnedScene::Execution::WorldValue &value,
        const OwnedScene::Execution::WorldValue &anchor,const OwnedScene::World &entry,
        const OwnedScene::Execution &execution,std::size_t action) {
    if(!entry.authored || !entry.object || !anchor.node || anchor.node!=anchor.author || !anchor.model)return false;
    const auto &work=*execution.storage;
    if(action<work.world_indices.size() && work.world_indices[action].observation==work.observation)return false;
    const auto selection=entry.select(execution.time_ns,execution.authored_samples);
    if(selection.node!=entry.object.get() || selection.author!=selection.node)return false;
    const auto &node=*entry;
    const auto &source=node.source.object;
    const auto &prior=anchor.sample();
    const auto &other=prior.author;
    const auto &program=*anchor.model;
    const auto id=program.info[0];
    if(!program.info[1] || (id!=6 && id!=7 && id!=9 && id!=10) ||
       !source.program || source.program!=other.program || source.program->skin || source.program->uv ||
       !source.animation || !prior.normal || source.animation!=other.animation ||
       source.animation_joint!=other.animation_joint ||
       source.visual!=other.visual || source.placement_visual!=other.placement_visual ||
       source.visual_updates || other.visual_updates || source.placement_updates || other.placement_updates ||
       source.actor_local_revision || other.actor_local_revision || source.actor_opacity!=other.actor_opacity ||
       source.space!=scene_source::WorldSpace::world || node.skin_prefix || node.sampled_surface ||
       node.source.room_visibility || node.mesh->arity!=3 || prior.pose.floor_plane_count ||
       source.panorama_edge!=scene_source::PanoramaEdge::none ||
       !equal_raster_bytes(static_cast<const scene_source::WorldPose &>(source),
                           static_cast<const scene_source::WorldPose &>(other)) ||
       !equal_raster_bytes(source.source.camera,other.source.camera))return false;
    value.node=value.author=&node;
    value.sampled.emplace(source,prior.pose,prior.camera);
    value.sampled->normal=prior.normal;
    value.model=&program;
    return true;
}

bool OwnedScene::record(std::int64_t game_time_ns,At1VkEncoder encoder,
        const ::at1::vulkan_scene::VisualTarget &output,Gen *physical,std::optional<std::size_t> applied,
        const OwnedScene *prior,SourcePaint *source_paint,RasterStats *stats,bool source_seed_current,
        const Execution *execution) const try {
    const bool authored_samples=physical || authored_only();
    const bool preserve_source_depth=physical && !uses_shared_source_depth();
    std::optional<Execution> standalone;
    if(!execution && !source_raster)execution=&standalone.emplace(*this,game_time_ns,bool(physical));
    std::optional<ps2::visual_state::SceneSampleScope> sample_scope;
    if (execution)sample_scope.emplace(*execution->sampler);
    const auto *prior_paint=!physical && prior ? prior->paint_for(output) : nullptr;
    const auto prior_room=prior_paint && prior_paint->submitted && prior_paint->reusable ? prior_paint->room : RoomPaint{};
    const bool retained_depth=prior_paint && prior_paint->submitted && prior_paint->reusable && prior_paint->planes;
    if (!physical) {
        LV.replay_scratch.prefixes.pending.reset();
        LV.replay_scratch.prefixes.restored_by=nullptr;
    }
    auto first=applied.value_or(0);
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::record,{scene_trace::ns(game_time_ns),picture,layout_generation,
            continuity,output.generation(),bool(physical),first,seed ? seed->content_key : 0});
    if (!encoder) throw std::logic_error("Missing recording encoder");
    auto geometry_reads=world_geometry_pages.read(encoder);
    if (game_time_ns<0) throw std::logic_error("Negative visual sample time");
    if (device!=LV.ctx.device) throw std::logic_error("Scene belongs to a different Vulkan device");
    if (layout_generation && output.layout().generation!=layout_generation)
        throw std::logic_error("Output layout generation differs from the retained scene generation "+
            std::to_string(layout_generation));
    if (output.layout().width!=width || output.layout().height!=height || output.views().x_scale!=projection)
        throw std::logic_error("Output chart differs from the scene chart");
    prepare_source();
    // A physical bank can be read before its retained scene gets a picture ID.
    // Charge its raster work to the source consuming it, independently of the
    // admission counters in the enclosing scope.
    const auto source_tick=draw_trace::current ? draw_trace::current->id().source : 0;
    const auto draw_frame=source_raster ? std::shared_ptr<draw_trace::Frame>{} :
        draw_trace::open(physical ? "physical" : "visual",physical ? source_tick : picture,0,game_time_ns,0);
    const bool trace_visual=draw_frame && !physical;
    std::optional<draw_trace::Current> draw_scope;
    if (!source_raster) draw_scope.emplace(draw_frame);
    draw_trace::watch(encoder);
    using Box=scene_snapshot_batch::Rect;
    const auto begin=trace && !source_raster ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    const auto actions=std::span(this->actions);
    std::optional<Box> content_bounds;
    const auto pixels=std::uint64_t(width)*height;
    ::at1::VisualContent content;content.add(static_content_key);
    bool content_known=!seed || seed->content_key;
    if(seed)content.add(seed->content_key);
    SampledCamera camera;
    TargetPaint *paint=nullptr;
    const bool capture_paint=!physical || source_paint;
    bool can_reuse=!trace && !trace_visual;
#ifdef _WIN32
    can_reuse &= !at1_input_response::enabled();
#endif
    struct EffectDrawSample {Run run;At1VkBuffer buffer;std::uint32_t first_instance{};};
    // Ordered source draws borrow the already sealed vertex upload. Only
    // retained scenes have a sampler, effect ordinals and output receipts.
    const auto effect_actions=effect_ordinals.size();
    assert(!effect_actions || (execution && !source_raster));
    std::vector<EffectDrawSample> effect_draws;
    effect_draws.reserve(effect_actions);
    EffectUpload::Inputs pending_effects;
    pending_effects.reserve(effect_actions);
    const auto same_material=[](const Draw &x,const Draw &y) {
        return !y.self_source && x.destination==y.destination && x.texture==y.texture &&
            x.source==y.source && x.material==y.material &&
            !std::memcmp(x.run.scissor,y.run.scissor,sizeof x.run.scissor);
    };
    const auto direct_neighbors=[&](std::size_t a,std::size_t b) {
        const auto &x=std::get<Draw>(actions[a]),&y=std::get<Draw>(actions[b]);
        return a+1==b && !x.destination && !x.self_source && !x.run.look.two_pass &&
            x.run.look==y.run.look && same_material(x,y);
    };
    const auto direct_gpu=[&](const Draw &draw) {
        const auto &look=draw.run.look;
        return g_native_color_state && !authored_samples && !draw.destination && !draw.self_source && !draw.source &&
           !draw.material && !look.zwrite && !look.ztest && !look.two_pass && !look.hardware_z &&
           !look.live_exact_depth && !look.fused_afail && !look.reads_fork_alpha && !look.solid_screen &&
           !look.ct24_sprite && !look.ct24_depth_sprite && !look.surface_rgb && !look.captured_band;
    };
    using Matrix=scene_source::Matrix;
    using MatrixBits=std::array<std::uint32_t,16>;
    std::vector<EffectCameraUniform> camera_projectors;
    std::uint64_t effect_camera_groups=0;
    const auto record_camera=[&](const EffectUpload::Entry &input) {
        camera.observe(input.camera->camera,projection);
        // The deterministic shader inputs are the receipt. No host
        // projection or readback is necessary for image-reuse proof.
        content.add(std::uint64_t(0x45464643414d4552ull));content.add(input.action);
        content.add(input.camera->projector);content.add(input.camera->phase);
        for(const auto *key:{&input.camera->first(*input.source->geometry),&input.camera->last(*input.source->geometry)}) {
            content.add(key->positions);content.add(unsigned(key->depth));content.add(key->count);
            for(unsigned v=0;v<key->count;++v) {
                const auto &p=key->endpoint[v];
                content.add(p.rgba);content.add(p.u);content.add(p.v);
                content.add(p.s);content.add(p.t);content.add(p.q);content.add(p.fog);
            }
        }
    };
    // Admit the whole neighboring group or discard its tentative entries.
    // Publish receipts only once every member can use the same projector.
    const auto append_camera_group=[&](std::size_t first,std::size_t end) {
        const auto &first_draw=std::get<Draw>(actions[effect_ordinals[first].action]);
        if(!g_gpu.effect_projection_module || first_draw.run.look.sloped_depth ||
           !first_draw.run.effect->geometry->camera)return false;
        const auto start=pending_effects.size();
        bool admitted=true;
        screen_source::EffectLocalBounds local_bounds;
        Matrix projector{};
        bool fixed4=false,moving=false;
        float phase{};
        for(auto j=first;admitted && j<end;++j) {
            const auto [i,raster]=effect_ordinals[j];
            const auto &draw=std::get<Draw>(actions[i]);
            const auto &effect=*draw.run.effect;
            if(!direct_gpu(draw) || !effect.camera_recipe()) {admitted=false;break;}
            auto input=screen_source::select_effect_camera(*effect.geometry,game_time_ns);
            if(!input) {admitted=false;break;}
            const auto &key=input->key(*effect.geometry);
            if(key.count!=effect.geometry->count) {admitted=false;break;}
            if(j==first) {projector=input->projector;local_bounds=input->bounds(*effect.geometry);}
            else {
                if(std::bit_cast<MatrixBits>(projector)!=std::bit_cast<MatrixBits>(input->projector)) {
                    admitted=false;break;
                }
                local_bounds.include(input->bounds(*effect.geometry));
            }
            // A stationary entry uploads identical keys, so its result
            // is independent of the shared phase. Only moving pairs
            // constrain the group parameter, in either source order.
            if(input->paired) {
                if(moving && std::bit_cast<std::uint32_t>(phase)!=std::bit_cast<std::uint32_t>(input->phase)) {
                    admitted=false;break;
                }
                phase=input->phase;moving=true;
            }
            fixed4|=key.depth==screen_source::EffectKey::Depth::fixed4_24;
            pending_effects.push_back(EffectUpload::Entry::select_camera(i,raster,draw,std::move(*input)));
        }
        const auto bounds=admitted ? local_bounds.project(projector,fixed4,moving) : std::nullopt;
        if(bounds) {
            auto look=first_draw.run.look;look.camera_effect=true;
            admitted=pipeline_for(look,false)!=nullptr;
        } else admitted=false;
        if(admitted) {
            const auto bits=std::bit_cast<MatrixBits>(projector);
            auto it=std::ranges::find_if(camera_projectors,[&](const auto &m){
                return std::bit_cast<MatrixBits>(m.projector)==bits &&
                    std::bit_cast<std::uint32_t>(m.sample[0])==std::bit_cast<std::uint32_t>(phase);
            });
            const auto index=std::uint32_t(it-camera_projectors.begin());
            if(it==camera_projectors.end())camera_projectors.push_back({projector,{phase,0,0,0}});
            for(auto &entry:std::span(pending_effects).subspan(start)) {
                entry.projector_index=index;
                entry.bounds=entry.source->camera_bounds(*bounds,entry.scissor);
                record_camera(entry);
            }
            ++effect_camera_groups;
        } else pending_effects.resize(start);
        return admitted;
    };
    const auto append_effect=[&](std::size_t ordinal) {
        const auto [i,raster]=effect_ordinals[ordinal];
        const auto *draw=&std::get<Draw>(actions[i]);
        const auto &effect=*draw->run.effect;
        const auto &observed=execution->effect(effect.geometry);
        if(observed.camera)camera.observe(*observed.camera,projection);
        const auto &sample=observed.geometry;
        content.add(i);content.add(sample.count);
        for(unsigned v=0;v<sample.count;++v) {
            const auto &p=sample.vertices[v];
            content.add(p.x);content.add(p.y);content.add(p.z);content.add(p.rgba);
            content.add(p.u);content.add(p.v);content.add(p.s);content.add(p.t);content.add(p.q);content.add(p.fog);
        }
        auto input=EffectUpload::Entry::select(i,raster,*draw,sample);
        const auto &look=draw->run.look;
        if(direct_gpu(*draw)) {
            if(const auto morphed=effect.morph(sample,observed.interval,input.scissor)) {
                auto program=look;program.morphed_effect=!morphed->perspective;program.perspective_effect=bool(morphed->perspective);
                if(pipeline_for(program,false)) {
                    input.morph=*morphed;
                    input.bounds=morphed->bounds;
                }
            }
            if(!input.morph)if(const auto shifted=effect.translation(sample,input.scissor)) {
                auto program=look;program.translated_effect=true;
                // Optional shader specialization: a failed pipeline retains
                // the ordinary CPU vertex path without changing the image.
                if(pipeline_for(program,false)) {
                    input.translation=shifted->packed;
                    input.bounds=shifted->bounds;
                }
            }
        }
        pending_effects.push_back(std::move(input));
    };
    // Keep source order while selecting each draw exactly once. A direct
    // group with different shifts must still be mergeable into one draw.
    for(std::size_t first=0;first<effect_actions;) {
        if(!g_native_color_state || authored_samples) {
            append_effect(first++);
            continue;
        }
        auto end=first+1;
        while(end<effect_actions && direct_neighbors(effect_ordinals[end-1].action,effect_ordinals[end].action))++end;
        if(!append_camera_group(first,end)) {
            const auto start=pending_effects.size();
            for(auto j=first;j<end;++j)append_effect(j);
            const auto group=std::span(pending_effects).subspan(start);
            const auto &leader=group.front();
            if(!std::ranges::all_of(group.subspan(1),[&](const auto &input) {
                return input.gpu_mode()==leader.gpu_mode() && input.parameter()==leader.parameter();
            }))for(auto &input:group)input.clear_gpu();
        }
        first=end;
    }
    // Use the existing encoder-owned mapped replay slabs for the one
    // tightly packed camera table. No per-output device allocation or
    // separate queue upload is needed in the normal working set.
    At1VkBuffer camera_buffer{};
    Buffer large_camera_buffer;
    if(!camera_projectors.empty()) {
        const auto bytes=std::as_bytes(std::span(camera_projectors));
        NativeUploadSlab cameras(device,encoder,At1VkBufferUsage_Storage,LV.effect_camera_pages,"effect camera table");
        if(cameras.fits_page(bytes.size())) {
            const auto slice=cameras.append(bytes.size(),bytes.size(),[&](auto out) {
                std::memcpy(out,bytes.data(),bytes.size());
            });
            camera_buffer=slice.buffer;
            if(slice.offset || !cameras.finish())throw std::runtime_error("Cannot seal effect camera table");
        } else {
            large_camera_buffer=upload_scene_range(device,bytes,At1VkBufferUsage_Storage);
            camera_buffer=large_camera_buffer.get();
            if(!camera_buffer)throw std::runtime_error("Cannot upload oversized effect camera table");
        }
    }
    std::vector<Box> sampled_storage;
    std::span<const Box> sampled=geometry->bounds;
    auto screen_writes=geometry->screen_writes;
    const auto previous_effects=effect_actions ? (effect_upload ? effect_upload : geometry->sampled_effects.lock()) : nullptr;
    auto selected_effects=pending_effects.empty() ? nullptr : std::make_shared<EffectUpload>();
    std::uint64_t effect_upload_bytes=0,effect_upload_pages=0,effect_reused_pages=0,effect_culled=0,effect_translated_shapes=0,effect_morphed_shapes=0,effect_perspective_shapes=0,effect_camera_shapes=0;
    for(std::size_t first=0;first<pending_effects.size();) {
        // Lines expand into up to thousands of cells; keep them separate so
        // a long changing line cannot invalidate the neighboring strip page.
        const auto line=[](const EffectUpload::Entry &input){return input.source->kind==ScenePrimitive::Kind::line;};
        auto end=first+1;
        // Plain and translated vertices have the same buffer layout.
        const auto layout=[](const EffectUpload::Entry &input){return std::max(1u,input.gpu_mode());};
        const auto mode=layout(pending_effects[first]);
        if(!line(pending_effects[first]))
            while(end<pending_effects.size() && end-first<EffectUpload::page_shapes &&
                  !line(pending_effects[end]) && layout(pending_effects[end])==mode)++end;
        const bool perspective_page=mode==3,camera_page=mode==4;
        const auto inputs=std::span(pending_effects).subspan(first,end-first);
        const auto page_index=selected_effects->pages.size();
        auto &page=selected_effects->pages.emplace_back(first,inputs.size());
        bool reused=false;
        if(previous_effects && page_index<previous_effects->pages.size()) {
            const auto &prior=previous_effects->pages[page_index];
            const auto previous=std::span(*previous_effects->inputs).subspan(prior.first,prior.count);
            // Compact GPU parameters can move an unchanged key into the
            // viewport. An empty page has no bytes for that consumer.
            reused=std::ranges::equal(previous,inputs,[](const auto &a,const auto &b) {
                return a.same_upload(b) && (a.vertices || !b.gpu_mode() || !b.bounds.area());
            });
            if(reused) {
                page.buffer=prior.buffer;
                ++effect_reused_pages;
                for(std::size_t j=0;j<inputs.size();++j) {
                    auto &input=inputs[j];
                    const auto &stored=previous[j];
                    input.first=stored.first;
                    input.vertices=stored.vertices;
                    input.field_triangle=stored.field_triangle;
                    if(!input.gpu_mode())input.bounds=stored.bounds;
                }
            }
        }
        const auto upload=[&](const auto &vertices) {
            if(vertices.empty())return;
            const auto bytes=std::as_bytes(std::span(vertices));
            page.buffer=upload_scene_range(device,bytes,At1VkBufferUsage_Vertex);
            if(!page.buffer)throw std::runtime_error("Cannot upload sampled effect vertices");
            effect_upload_bytes+=bytes.size_bytes();
            ++effect_upload_pages;
        };
        if(!reused && mode>1) {
            // Every specialized layout emits one triangle. Invisible camera
            // keys retain their receipt without allocating unused vertices.
            const auto triangles=[&](auto emit) {
                using Triangle=decltype(emit(inputs.front()));
                static_assert(sizeof(Triangle)==3*sizeof(typename Triangle::value_type));
                std::vector<Triangle> vertices;
                vertices.reserve(inputs.size());
                for(auto &input:inputs) {
                    if(camera_page && !input.bounds.area())continue;
                    input.first=static_cast<unsigned>(vertices.size()*3);
                    input.vertices=3;
                    vertices.push_back(emit(input));
                }
                upload(vertices);
            };
            if(camera_page)triangles([](const auto &v){return v.source->camera_vertices(*v.camera,v.setup);});
            else if(perspective_page)triangles([](const auto &v){return v.source->perspective_vertices(*v.morph,v.setup);});
            else triangles([](const auto &v){return v.source->morph_vertices(*v.morph->segment,v.setup);});
        } else if(!reused) {
            std::vector<Vtx> effect_vertices;
            effect_vertices.reserve(inputs.size()*6);
            for(auto &input:inputs) {
                const auto &effect=*input.source;
                input.first=static_cast<unsigned>(effect_vertices.size());
                if(input.endpoint || input.translation) {
                    effect_vertices.insert(effect_vertices.end(),effect.authored_vertices.begin(),effect.authored_vertices.end());
                    for(auto &vertex:std::span(effect_vertices).subspan(input.first))vertex.si=input.setup;
                } else effect.compile_into(input.sample,input.setup,effect_vertices);
                input.vertices=static_cast<unsigned>(effect_vertices.size())-input.first;
                const auto vertices=std::span(effect_vertices).subspan(input.first,input.vertices);
                if(!input.translation)input.bounds=internal::sampled_screen_bounds(vertices,input.scissor,width,height,logical_w,logical_h);
                input.field_triangle=!input.translation && effect.kind==ScenePrimitive::Kind::triangle && vertices.size()==3 &&
                    input.bounds.area() && std::ranges::all_of(vertices,[](const Vtx &v) {
                        return std::isfinite(v.x) && std::isfinite(v.y);
                    });
                if(!input.bounds.area()) {
                    // This sample has no raster consumer. It still owns a
                    // content/camera receipt and can become visible later.
                    effect_vertices.resize(input.first);
                    input.vertices=0;
                }
            }
            upload(effect_vertices);
        }
        for(const auto &input:inputs) {
            if(input.bounds.area())screen_writes=scene_snapshot_batch::unite(screen_writes,input.bounds);
            if(input.bounds!=geometry->bounds[input.raster]) {
                if(sampled_storage.empty())sampled_storage=geometry->bounds;
                sampled_storage[input.raster]=input.bounds;
            }
            auto &changed=effect_draws.emplace_back(std::get<Draw>(actions[input.action]).run,page.buffer.get(),
                input.parameter());
            changed.run.look.translated_effect=bool(input.translation);
            changed.run.look.morphed_effect=input.gpu_mode()==2;
            changed.run.look.perspective_effect=input.gpu_mode()==3;
            changed.run.look.camera_effect=bool(input.camera);
            effect_camera_shapes+=bool(input.camera);
            effect_translated_shapes+=bool(input.translation);
            effect_morphed_shapes+=input.gpu_mode()==2;
            effect_perspective_shapes+=input.gpu_mode()==3;
            changed.run.first_vertex=input.first;
            changed.run.vertices=input.vertices;
            const bool cells=input.source->kind==ScenePrimitive::Kind::line || input.source->kind==ScenePrimitive::Kind::point;
            changed.run.shapes=cells ? input.vertices/6 : unsigned(input.vertices!=0);
            changed.run.counts.clear(); // Every sampled effect has a fixed shape stride.
            effect_culled+=!input.vertices;
        }
        first=end;
    }
    if(!sampled_storage.empty())sampled=sampled_storage;
    if(stats) {
        stats->effect_upload_pages+=effect_upload_pages;
        stats->effect_reused_pages+=effect_reused_pages;
        stats->effect_upload_bytes+=effect_upload_bytes;
        stats->effect_culled+=effect_culled;
        stats->effect_translated_shapes+=effect_translated_shapes;
        stats->effect_morphed_shapes+=effect_morphed_shapes;
        stats->effect_perspective_shapes+=effect_perspective_shapes;
        stats->effect_camera_shapes+=effect_camera_shapes;
        stats->effect_camera_groups+=effect_camera_groups;
        stats->effect_camera_bytes+=camera_projectors.size()*sizeof(EffectCameraUniform);
    }
    if (!physical && !applied && !seed && !clear[0] && !clear[1] && !clear[2] &&
        geometry->bounded_writers && geometry->canvas_actions.empty() && world_actions<=64 &&
        screen_writes.area()<pixels-pixels/4)
        content_bounds=screen_writes;
    scene_snapshot_batch::DisjointRects damage_regions;
    if (can_reuse && prior_paint && prior_paint->submitted && prior_paint->reusable && !seed && !prior->seed &&
        retained_depth && prior_paint->screen_depth_current &&
        device==prior->device && chart()==prior->chart() && clear==prior->clear &&
        geometry->pixel_local_screen && prior->geometry && prior->geometry->pixel_local_screen) {
        damage_regions=screen_damage(*prior,*prior_paint,sampled,pending_effects,game_time_ns);
        if (damage_regions.area()>=pixels/2)damage_regions={};
    }
    if(stats)stats->damage_pixels+=damage_regions.area();
    const auto damage=damage_regions.bounds();
    const auto for_replay=[&](Box bounds,auto emit) {
        if (damage.area()) damage_regions.clip(bounds,emit);
        else if (bounds.area()) emit(bounds);
    };
    if (capture_paint) {
        paint=dynamic_cast<TargetPaint *>(output.recording.get());
        if (!paint) {
            auto fresh=std::make_unique<TargetPaint>();
            paint=fresh.get();
            output.recording=std::move(fresh);
        }
        // Publish the owner only after the complete recording succeeds.
        paint->lifetime.reset();
        paint->room={};paint->bounds.reset();paint->model_capture.reset();
        paint->submitted=false;paint->reusable=false;paint->screen_depth_current=false;paint->seed.reset();
        paint->canvases.clear();paint->worlds.clear();
        if(can_reuse)paint->worlds.entries.reserve(world_actions);
    }
    const auto effect_at=[&](const Draw &draw)->const EffectDrawSample * {
        return draw.run.effect && !source_raster ? &effect_draws[draw.effect_slot] : nullptr;
    };
    // Each segment's hierarchy is evaluated once per sampled camera and
    // logical target origin. Both material contexts can share a mask when
    // their aperture is identical; otherwise they get distinct masks.
    struct RoomSample {
        scene_source::Camera camera;
        scene_source::Basis billboard;
        std::array<std::uint32_t,2> origin;
        std::shared_ptr<const scene_source::RoomVisibility::Mask> visible;
    };
    std::unordered_map<const scene_source::RoomVisibility *,std::vector<RoomSample>> room_samples;
    const scene_source::RoomVisibility *last_room{};
    const RoomSample *last_sample{};
    enum class RoomMember { untested, visible, outside };
    const auto room_member=[&](const SceneWorldDraw &source,const SampledWorld &observation) {
        const auto &object=observation.pose;
        const auto &c=observation.camera;
        constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
        if(!source.room_visibility || source.width!=logical_w || source.height!=logical_h ||
           source.object.space!=scene_source::WorldSpace::billboard || object.model!=identity ||
           observation.program || observation.author.animation || object.floor_plane_count ||
           observation.author.panorama_edge!=scene_source::PanoramaEdge::none ||
           object.anchor!=source.object.anchor)return RoomMember::untested;
        const auto matches=[&](const RoomSample &entry) {
            return entry.camera==c && entry.billboard==object.billboard && entry.origin==source.xy_offset;
        };
        const auto membership=[&](const RoomSample &entry) {
            if (!entry.visible || source.room_member>=entry.visible->size()) return RoomMember::untested;
            return (*entry.visible)[source.room_member] ? RoomMember::visible : RoomMember::outside;
        };
        if(last_room==source.room_visibility.get() && last_sample && matches(*last_sample))
            return membership(*last_sample);
        auto &samples=room_samples[source.room_visibility.get()];
        auto sample=std::find_if(samples.begin(),samples.end(),matches);
        if(sample==samples.end()) {
            const auto aperture=scene_source::RoomAperture::make(c,object.billboard,
                {logical_w,logical_h,projection},source.xy_offset);
            samples.push_back({c,object.billboard,source.xy_offset,
                aperture ? source.room_visibility->sample(*aperture) : nullptr});
            sample=std::prev(samples.end());
        }
        last_room=source.room_visibility.get();last_sample=&*sample;
        return membership(*sample);
    };
    struct WorldRecording {
        VisualWorldUploads uploads;
        SceneRenderPass pass;
        WorldRecording(At1VkDevice device,At1VkEncoder encoder,std::int64_t time)
            : uploads(device,encoder,time) {}
    };
    std::optional<WorldRecording> worlds;
    if (!source_raster) worlds.emplace(device,encoder,game_time_ns);
    auto source_copies=std::span(geometry->sampled_source_copies);
    std::vector<Box> clipped;
    if (damage.area()) {
        clipped.reserve(sampled.size());
        for (const auto box:sampled) {
            Box bounds{};
            for_replay(box,[&](Box part) { bounds=scene_snapshot_batch::unite(bounds,part); });
            clipped.push_back(bounds);
        }
        sampled=clipped;
    }
    // The exact Field material is independent of the source of its vertices.
    // Once a sampled effect proves a single finite triangle, the existing
    // Interlock wave can include it beside frozen Screen geometry. The
    // gather/fold path remains untouched: it has a distinct sample contract.
    std::vector<HeldFieldWave> sampled_fields;
    bool use_sampled_fields=false;
    if(selected_effects && g_gpu.field_ordered && !damage.area() &&
       geometry->field_admission.size()==sampled.size() &&
       (at1VkTextureGetUsage(output.color())&At1VkTextureUsage_Storage)) {
        std::vector<std::uint8_t> admission;
        for(const auto &input:pending_effects) {
            if(!input.field_triangle)continue;
            const auto &draw=std::get<Draw>(actions[input.action]);
            const auto words=setup_for(draw);
            // Do not infer the original endpoint's snapshot_afail proof.
            // We proved the selected single triangle above. Reapply the
            // exact material-family proof to this draw, including FB_ONLY.
            if(!draw.destination || draw.self_source || draw.source || draw.material ||
               ((words[0]&2u) && !draw.texture) || words[raster_word::source_flags] || words[raster_word::attachment] || words[6]!=PSMZ16S ||
               !internal::field_capture_material(draw.run.look,words.data()))continue;
            if(admission.empty())admission=geometry->field_admission;
            admission[input.raster]=1;
            use_sampled_fields=true;
        }
        if(use_sampled_fields)
            sampled_fields=local::plan_held_fields(actions,sampled,admission,false,true,
                geometry->field_prefix ? geometry->field_prefix : std::numeric_limits<std::size_t>::max());
    }
    if(selected_effects) {
        selected_effects->inputs=std::make_shared<const EffectUpload::Inputs>(std::move(pending_effects));
        effect_upload=selected_effects;
        geometry->sampled_effects=selected_effects;
    }
    if(paint)paint->effects=selected_effects ? selected_effects->inputs : nullptr;
    const auto &waves=use_sampled_fields ? sampled_fields : geometry->fields;
    const Seed *initial=seed.get();
    // Both physical and display outputs own their exact-depth history.
    // Feedback snapshots remain transient and are allocated on first use.
    Gen *scratch=nullptr;
    At1VkTexture color_snapshot{},depth_snapshot{};
    if (!physical) {
        prepare_replay_resources(width,height);
        scratch=&ensure_visual_target_planes(output);
    }
    At1VkTexture frozen_source{}; // populated only by the ordered Copy below
    const auto feedback_planes=[&](bool color,bool depth) {
        auto &pool=replay_feedback(physical!=nullptr,width,height);
        if (color && !color_snapshot) color_snapshot=pool.image(encoder,pool.color,At1VkTextureFormat_RGBA8Unorm);
        if (depth && !depth_snapshot) depth_snapshot=pool.image(encoder,pool.depth,At1VkTextureFormat_R32Uint);
    };
    // Source banks share their ordered depth owner. Display recordings
    // publish a reusable prefix only after queue submission.
    const bool cache_prefix=!physical && !applied && !trace_visual && !damage.area() && geometry->field_prefix &&
        (at1VkTextureGetUsage(output.depth())&At1VkTextureUsage_TransferSrc) &&
        (at1VkTextureGetUsage(output.color())&At1VkTextureUsage_TransferSrc);
    auto &prefixes=LV.replay_scratch.prefixes;
    const auto *cached_prefix=cache_prefix ? prefixes.find(*this) : nullptr;
    const bool use_prefix=cached_prefix && cached_prefix->planes;
    if(use_prefix) {
        first=geometry->field_prefix;
        initial=cached_prefix->planes.get();
    }
    auto &target=physical ? *physical : *scratch;
    if(target.depth_owner->integer)
        target.depth_owner->materialize_integer(encoder,width,height,output.depth());
    if (!physical) {
        target.logical_w=logical_w;target.logical_h=logical_h;target.x_scale=projection;target.widescreen=projection<1.f;
    }
    auto &world_cache=physical ? physical_prefix : visual_model_prefix;
    const auto room_outside=[&](const SceneWorldDraw &source,const SampledWorld &sample) {
        return room_member(source,sample)==RoomMember::outside;
    };
    const auto world_prefix=!source_raster && !preserve_source_depth && !cache_prefix && !applied && !trace && !trace_visual && !damage.area() && waves.empty() &&
        (at1VkTextureGetUsage(output.color()) & At1VkTextureUsage_TransferSrc) &&
        (at1VkTextureGetUsage(output.depth()) & At1VkTextureUsage_TransferSrc) ?
        world_cache.select(*this,target,*execution,room_outside,!physical,physical ? visual_model_prefix : physical_prefix) : PhysicalPrefixCache::Selection{};
    const auto repair=world_prefix.repair;
    if (world_prefix.restore) {
        // Screen receipts are structural. World still samples its ordinary
        // visibility, camera and content below, skipping only the raster work.
        first=world_prefix.key->leading_screen;
        initial=world_prefix.restore.get();
        // Restored pixels extend beyond the bounds of remaining writers.
        content_bounds.reset();
    }
    // A source feedback seed is also an immutable background. It occupies the
    // whole chart, and its foreground begins at the first action.
    // Once this background has been painted into a completed visual slot,
    // only its suffix can have disturbed it. Reconstruct those samples
    // before the current suffix executes, including framebuffer consumers.
    const Box field_patch=use_prefix && !seed ? geometry->prefix_patch : Box{};
    const bool source_background=!physical && !cache_prefix && !world_prefix.key && !applied && seed &&
        waves.empty() && geometry->bounded_writers && screen_writes.area()<pixels/2;
    std::shared_ptr<const Seed> room_background=use_prefix ? cached_prefix->planes :
        source_background ? seed : world_prefix.restore;
    std::optional<Box> previous_suffix,suffix;
    const auto suffix_begin=cache_prefix ? geometry->field_prefix : world_prefix.key ? world_prefix.key->end() : 0;
    // A clipped Field prefix preserves the untouched R32 of this completed
    // output, independently of any intervening output or source recording.
    if (repair.area())room_background.reset();
    if (room_background && prior_room.background.lock()==room_background &&
        prior_room.seed_revision==room_background->revision &&
        (!field_patch.area() || (retained_depth &&
            initial->exact_float_view && initial->z24_range && !raw_depth_pending(initial->authority))))
        previous_suffix=prior_room.suffix;
    const bool seed_depth_current=(source_background || world_prefix.restore) && previous_suffix && retained_depth &&
        prior_room.color_only_seed;
    if (source_background) {
        // Screen bounds already include every raster draw. The World and
        // Canvas recorders add their sampled footprints as they execute.
        suffix=screen_writes;
    } else if (!physical && (cache_prefix || world_prefix.key)) {
        suffix=Box{};
        auto n=cache_prefix ? geometry->prefix_draws : world_prefix.key->screen_count;
        for (const auto &action:actions.subspan(suffix_begin)) {
            if (std::holds_alternative<Authored>(action)) { suffix.reset();break; }
            if (std::holds_alternative<Draw>(action)) {
                const auto &box=sampled[n++];
                if (box.area()) *suffix=scene_snapshot_batch::unite(*suffix,box);
            }
        }
    }
    unsigned binding_creates=0,field_groups=0,field_members=0,gather_passes=0,snapshot_groups=0,joined=0;
    unsigned authored_depth_deferred=0;
    const auto vb=source_raster ? source_raster->vertex_buffer : geometry->vertices ? geometry->vertices.get() : LV.dummy_buf;
    const auto sb=source_raster ? source_raster->setup_buffer : geometry->setups ? geometry->setups.get() : LV.dummy_buf;
    const auto view=source_raster ? source_raster->setup_buffer : geometry->view ? geometry->view.get() : LV.dummy_buf;
    const auto metadata=geometry->metadata ? geometry->metadata.get() : LV.dummy_buf;

    // Initialize the demanded planes from the exact ordered prefix or the
    // authored clear; never use a finished endpoint as the background.
    const auto actual=output.views();
    At1VkRenderPassColorAttachment colors[2]{At1VkRenderPassColorAttachment{},At1VkRenderPassColorAttachment{}};
    colors[0].view=actual.color;colors[1].view=target.depth_owner->integer;
    const std::array clear_rgb{clear[0],clear[1],clear[2]};
    std::size_t folded_draws=0;
    if (!first && !initial && !applied && waves.empty()) {
        if (geometry->opening_rgb)folded_draws=1;
        else if (clear_rgb==std::array<std::uint8_t,3>{})folded_draws=geometry->black_clear_prefix;
    }
    const auto rgb=folded_draws ? geometry->opening_rgb.value_or(clear_rgb) : clear_rgb;
    colors[0].clearValue={rgb[0]/255.,rgb[1]/255.,rgb[2]/255.,clear[3]/255.};
    for(auto &color:colors)color.storeOp=At1VkStoreOp_Store;
    auto z=At1VkRenderPassDepthStencilAttachment{};
    z.view=actual.depth;z.depthStoreOp=At1VkStoreOp_Store;z.depthClearValue=0;
    bool live_scope=false,paired_scope=false;
    const auto pass_descriptor=[&](bool clear_pass,bool snapshot_feedback=false,Box area={}) {
        if (source_raster && source_raster->render_area.area()) area=source_raster->render_area;
        colors[0].loadOp=clear_pass && (!source_raster || source_raster->clear_color) ? At1VkLoadOp_Clear : At1VkLoadOp_Load;
        colors[1].loadOp=z.depthLoadOp=clear_pass && (source_raster ? source_raster->clear_depth : !preserve_source_depth)
            ? At1VkLoadOp_Clear : At1VkLoadOp_Load;
        auto desc=At1VkRenderPassDescriptor{};
        colors[1].view=target.depth_owner->integer;
        desc.colorAttachmentCount=live_scope || !colors[1].view ? 1 : 2;
        desc.colorAttachments=colors;desc.depthStencilAttachment=&z;
        desc.snapshotFeedback=snapshot_feedback;
        desc.renderArea[0]=area.x;desc.renderArea[1]=area.y;
        desc.renderArea[2]=area.w;desc.renderArea[3]=area.h;
        return desc;
    };
    const auto pass=[&](bool clear_pass,bool snapshot_feedback=false,Box area={},bool local=false,bool ordered=false) {
        auto desc=pass_descriptor(clear_pass,snapshot_feedback,area);
        if (ordered) {
            assert(!clear_pass && !local);
            desc.label=sv("native ordered Screen sprites");
            desc.colorAttachmentCount=0;desc.colorAttachments=nullptr;
            desc.orderedColor=actual.color;
            desc.depthStencilAttachment=nullptr;
        }
        if (stats) ++stats->passes;
        if (source_raster && g_memlog) ++memlog::interval.sub_passes;
        if (paired_scope && local) return at1VkEncoderBeginColorInputsPass(encoder,&desc,2);
        return local ? at1VkEncoderBeginColorInputPass(encoder,&desc) : at1VkEncoderBeginRenderPass(encoder,&desc);
    };
    const auto end_pass=[](At1VkRenderPass &rp) {
        if (rp) { at1VkRenderPassEnd(rp); rp=nullptr; }
    };

    RecordingBindings transient;
    auto &bindings=source_paint ? source_paint->bindings : paint ? paint->bindings : transient;
    if (!source_raster) bindings.use(geometry);
    // Native gather operations depend on the original sampler even when
    // the shader bypasses textureGrad. Use the same choice for batching.
    const auto sampler_for=[&](const Draw &draw) {
        const bool material_af=draw.texture && !draw.run.effect && draw.run.vertices &&
            (raster_vertices()[draw.run.first_vertex].si&0x80000000u);
        return native_texture_decoder.sampler(draw.texture ? setup_for(draw).data() : nullptr,material_af);
    };
    const auto bind_for=[&](const Draw &draw,bool destination,bool exact_depth,At1VkTexture under=nullptr,
                            At1VkBuffer projectors=nullptr) -> At1VkDescriptorSet {
        if (draw.material) {
            if(draw.texture)draw.texture->use(encoder);
            return draw.material;
        }
        SceneBindingKey key{sb,projectors ? projectors : LV.dummy_buf,view,
            draw.texture ? native_texture_decoder.image(draw.texture,encoder) : LV.dummy_tex,
            sampler_for(draw),
            draw.source ? draw.source : draw.self_source ? frozen_source : LV.dummy_tex,
            under ? under : destination ? color_snapshot : LV.dummy_tex,
            draw.run.look.live_exact_depth ? target.depth_owner->integer : exact_depth ? depth_snapshot : LV.dummy_depth};
        if (source_raster) {
            key.setup_size=source_raster->setup_bytes;
            key.view_offset=source_raster->view_offset;
        }
        if(!key.source || !key.destination)return nullptr;
        bool hit=false;
        const auto create=[&]{++binding_creates;return create_scene_material_group(key);};
        const auto group=source_raster && !draw.source && !destination && (!draw.texture || draw.texture->bytes<=(1ull<<20))
            ? source_scene_bindings().get(key,draw.texture,create,hit,key.depth!=LV.dummy_depth)
            : (source_raster ? *source_raster->bindings : *bindings.materials).get(key,create,hit);
        if (stats) stats->binding_hits+=hit;
        return group;
    };
    At1VkDescriptorSet field_binding{};
    std::uint32_t field_offset{};
    unsigned field_index=~0u;
    std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,decltype(&at1VkDescriptorSetRelease)>
        source_field(nullptr,&at1VkDescriptorSetRelease);
    const auto bind_field=[&](const HeldFieldWave::Binding &range) {
        if (field_binding && field_index==range.index) return true;
        field_index=range.index;
        if (source_raster) {
            // A source turn borrows an immutable arena slice. Only a published
            // retained plan needs its own resident metadata buffer.
            FieldMetadata words{};
            const auto part=std::span(*geometry->metadata_words).subspan(range.offset/4,range.size/4);
            if (part.size()>words.size()) throw std::logic_error("Source Field exceeds its bounded metadata slice");
            std::ranges::copy(part,words.begin());
            const auto binding=source_field_metadata_groups().bind(words);
            source_field.reset(binding.group);
            field_binding=binding.group;field_offset=binding.offset;
            return field_binding!=nullptr;
        }
        if(range.index>=bindings.field_ranges.size())bindings.field_ranges.resize(std::size_t(range.index)+1);
        auto &group=bindings.field_ranges[range.index];
        if(!group) {
            At1VkDescriptorSetEntry entries[]{At1VkDescriptorSetEntry{},At1VkDescriptorSetEntry{}};
            entries[0].buffer=metadata;entries[0].offset=range.offset;entries[0].size=range.size;
            entries[1].binding=1;entries[1].buffer=g_gpu.field_samples;entries[1].size=field_sample_bytes;
            ++binding_creates;
            group={make_group(device,g_gpu.field_layout,entries),at1VkDescriptorSetRelease};
        }
        field_binding=group.get();
        return field_binding!=nullptr;
    };
    RasterRecorder raster;
    bool local_scope=false,ordered_scope=false;
    const auto finish_pass=[&] { raster.finish();local_scope=false;ordered_scope=false;live_scope=paired_scope=false; };
    const bool color_readable=g_gpu.local_color_pl && (at1VkTextureGetUsage(actual.color)&At1VkTextureUsage_InputAttachment);
    const bool color_ordered=!color_readable && g_gpu.sprite_ordered_pipeline &&
        (at1VkTextureGetUsage(actual.color)&At1VkTextureUsage_Storage);
    std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,decltype(&at1VkDescriptorSetRelease)>
        color_binding(nullptr,&at1VkDescriptorSetRelease);
    const auto bind_color=[&]{
        if (!color_binding) {
            auto entry=At1VkDescriptorSetEntry{};
            entry.binding=6;entry.textureView=actual.color;
            color_binding.reset(make_group(device,color_ordered ? g_gpu.sprite_ordered_layout : g_gpu.local_color_layout,{&entry,1}));
        }
        return color_binding.get();
    };
    auto &replay_depth=*target.depth_owner;
    std::span<const Geometry::SpriteSpan> sprite_spans=color_readable ? geometry->local_sprite_spans : geometry->ordered_sprite_spans;
    if (!color_readable && !color_ordered)sprite_spans={};
    const auto zero_sprite_end=!initial && !applied ? geometry->zero_depth_sprite_end : 0;
    const bool starts_local=color_readable && !sprite_spans.empty() && !sprite_spans.front().first;
    const Box patch=field_patch;
    bool clear_pending=false;
    const auto initialize_clear=[&](bool raw_depth,SceneRenderPass *world_pass=nullptr) {
        if(!clear_pending)return;
        // The immutable Screen plan knows whether an actual later writer
        // needs R32. Include it in this existing clear instead of clearing a
        // new image between native World and Screen. No World is sampled here.
        raw_depth|=!initial && !applied && !damage.area() &&
            geometry->raw_screen_end[color_ordered]>folded_draws;
        if(raw_depth && !replay_depth.integer && !replay_depth.allocate_integer(width,height,0,encoder))
            throw std::runtime_error("Cannot allocate the first raw attachment");
        // A clipped opening World can leave the clear pending until a
        // Canvas, copy or Screen action, after the World pass was closed.
        // Only a caller that owns that pass may fold a clear into it.
        const auto start=folded_draws;
        const auto *opening=world_pass && !damage.area() && start<actions.size() ?
            std::get_if<World>(&actions[start]) : nullptr;
        const auto *node=raw_depth && opening ? opening->select(game_time_ns,authored_samples).node : nullptr;
        const auto *object=node ? &node->source.object : nullptr;
        const bool qmap=raw_depth && object && g_gpu.covered_field_module &&
            (at1VkTextureGetUsage(replay_depth.integer)&At1VkTextureUsage_InputAttachment) &&
            object->space==scene_source::WorldSpace::billboard && !object->program &&
            object->source.version==scene_source::qmap_version &&
            (object->source.kind==scene_source::qmap_rectangle || object->source.kind==scene_source::qmap_quad);
        if (const auto input=qmap ? covered_depth_input(replay_depth.integer,replay_depth.local_input) : nullptr) {
            // The Vulkan recorder starts rendering lazily. A compatible
            // World consumes this clear in its own pass. Switching owners
            // or finishing an empty scene ends it and executes the clear.
            if (!world_pass->begin_covered_field(encoder,{actual.color,replay_depth.integer,actual.depth},
                    input,&colors[0].clearValue)) throw std::runtime_error("Cannot begin covered Field clear");
        } else if (damage_regions.parts().size()>1) {
            std::array<At1VkRect2D,scene_snapshot_batch::DisjointRects::capacity> rectangles;
            std::size_t count=0;
            for (auto part:damage_regions.parts())
                rectangles[count++]={part.x,part.y,part.w,part.h};
            const auto desc=pass_descriptor(false,false,damage);
            if (!at1VkEncoderClearRenderRectangles(encoder,&desc,count,rectangles.data()))
                throw std::runtime_error("Cannot clear retained Screen damage");
        } else {
            local_scope=starts_local;
            if (!raster.begin(pass(true,false,damage,starts_local),vb))
                throw std::runtime_error("Cannot begin retained Screen pass");
        }
        if (!preserve_source_depth) replay_depth.native_clear();
        clear_pending=false;
    };
    const WorldTargetInitialization initialize_world=[&](bool raw_depth) {
        initialize_clear(raw_depth,&worlds->pass);
        finish_pass();
    };
    if (source_raster && (source_raster->clear_color || source_raster->clear_depth)) {
        if (!raster.begin(pass(true),vb)) throw std::runtime_error("Cannot begin ordered Screen clear");
        if (source_raster->clear_depth) replay_depth.native_clear();
    } else if (!applied) {
        if (!initial) {
            // Publish only the logical clear to the planner. The first
            // surviving writer opens its actual attachment set; an empty
            // scene consumes this clear at the end of the ordered tape.
            clear_pending=true;
            if(!preserve_source_depth)replay_depth.native_clear();
            if(physical || source_raster)initialize_clear(true,worlds ? &worlds->pass : nullptr);
        }
        if (patch.area()) {
            // The clipped Field seed supplies every plane inside its rectangle.
            // Only the remainder of the disturbed background needs the authored clear.
            // Demand its exact attachment before clearing the complement, so
            // that clear and the copy together initialize the entire raw image.
            if(initial->exact && !replay_depth.integer && !replay_depth.allocate_integer(width,height,0,encoder))
                throw std::runtime_error("Cannot allocate clipped output depth");
            const Box dirty=previous_suffix.value_or(Box{0,0,width,height});
            std::array<At1VkRect2D,4> rectangles;
            std::size_t count=0;
            scene_snapshot_batch::outside(dirty,patch,[&](Box area) {
                rectangles[count++]={area.x,area.y,area.w,area.h};
            });
            if (count==1) {
                const auto &r=rectangles.front();
                auto clear_pass=pass(true,false,{r.x,r.y,r.width,r.height});
                if(!clear_pass)throw std::runtime_error("Cannot clear uncovered Field background");
                end_pass(clear_pass);
            } else if (count) {
                const auto desc=pass_descriptor(false,false,dirty);
                // Every pixel in this area is either cleared or supplied by
                // the following seed transfer. Preserve any unowned plane.
                colors[0].loadOp=At1VkLoadOp_DontCare;
                if (initial->exact) colors[1].loadOp=At1VkLoadOp_DontCare;
                if (initial->depth) z.depthLoadOp=At1VkLoadOp_DontCare;
                if(!at1VkEncoderClearRenderRectangles(encoder,&desc,count,rectangles.data()))
                    throw std::runtime_error("Cannot clear uncovered Field background");
            }
            if (dirty.area())replay_depth.native_clear();
        }
        if (physical && source_seed_current && initial==seed.get()) {
            // Capture did not modify these source attachments. Keep their
            // current raw-depth authority as well as their pixels. A cached
            // replacement prefix has a different seed and must still restore.
        } else if (preserve_source_depth && initial) {
            // This continuation starts with captured color. Its Screen and
            // Canvas suffix has no Z consumers. Keep the current shared Z,
            // which can already belong to a newer bank.
            copy_seed_attachments(encoder,{width,height,1},{{{initial->color,output.color()}}});
        } else if (initial) {
            if (!record_motion_seed(encoder,*initial,output,replay_depth,patch,previous_suffix,retained_depth,seed_depth_current)) throw std::runtime_error("Cannot restore retained motion seed");
            if (repair.area()) {
                // All attachments must start from the original clear in the
                // damaged region, including pixels vacated by a moved layer.
                auto clear_region=pass(true,false,repair);
                if(!clear_region)throw std::runtime_error("Cannot clear changed field layers");
                end_pass(clear_region);
                replay_depth.checkpoint_z={};
            }
        }
    }
    // The current output's certificates come from its seed/clear or its
    // completed prior paint, never from another slot's D32 or raw Z.
    const bool seed_z16=replay_depth.exact_float_view && replay_depth.z16_range;
    const auto complete_depth_write=[&](const Draw &draw,const Run &run,Box bounds) {
        return draw.full_depth_overwrite && !run.effect && !damage.area() &&
            !run.look.ztest && !run.look.two_pass && !run.look.live_exact_depth &&
            bounds==Box{0,0,width,height};
    };
    const auto after_draw_depth=[&](const Look &look,const Draw &draw,const Run &run,Box bounds) {
        const auto *setup=setup_for(draw).data();
        if (look.zwrite || look.two_pass) {
            const bool complete=complete_depth_write(draw,run,bounds);
            // Z32 uses the raw/sloped program even for a flat rectangle.
            // This complete-rectangle proof also owns its constant origin.
            const auto upper_bound=complete ? std::min(setup[raster_word::depth],setup[23]) : screen_depth_upper_bound(setup);
            replay_depth.native_write(look.sloped_depth || screen_writes_zero_depth(run,setup),
                upper_bound,complete);
        }
    };
    const bool field_storage=waves.empty() || (at1VkTextureGetUsage(actual.color)&At1VkTextureUsage_Storage);
    std::size_t n=use_prefix ? geometry->prefix_draws : first, copied_until=first, batch_index=0;
    std::size_t wave_index=use_prefix ? geometry->prefix_waves : 0;
    if(!field_storage) wave_index=waves.size();
    const auto field_batch=[&](std::size_t w,std::size_t b,std::size_t i) -> const HeldFieldWave::Batch* {
        if (w==waves.size()) return nullptr;
        const auto &batch=waves[w].batches[b];
        return batch.action==i ? &batch : nullptr;
    };
    const auto advance_field=[&](std::size_t &w,std::size_t &b) {
        if (++b==waves[w].batches.size()) { ++w; b=0; }
    };
    // Exact Z copies remain valid across color-only and disjoint writers.
    // Keep a small window of real copy rectangles, never a speculative union.
    namespace snapshot=scene_snapshot_batch;
    std::array<Box,8> cached_depth{};
    unsigned next_depth=0;
    const auto covered_depth=[&](Box box) {
        return std::ranges::any_of(cached_depth,[&](Box old) {
            return old.area() && box.x>=old.x && box.y>=old.y &&
                box.x+box.w<=old.x+old.w && box.y+box.h<=old.y+old.h;
        });
    };
    const auto raw_depth_write=[&](const Run &run,Box bounds) {
        if (!run.look.zwrite && !run.look.two_pass) return;
        for (auto &old:cached_depth)
            if (snapshot::snapshot_conflict(old,snapshot::depth,bounds,snapshot::depth)) old={};
    };
    Box frontier_area{},suffix_area=damage;
    if (applied) {
        // A continued physical Screen prefix loads the prior image. All
        // draws in this suffix have conservative bounds and no other owner.
        for (const auto &box:sampled.subspan(first))
            if (box.area()) suffix_area=snapshot::unite(suffix_area,box);
    }
    std::size_t bounded_pass_end=0;
    // A static, destination-local CT24 draw with unique coverage can read both
    // attachments in raster order. No source feedback, destination-alpha
    // test, alternate chart or conditional shader-side depth write.
    // FB_ONLY keeps its two draws: the RGB draw cannot modify either Z
    // plane; the depth draw tests the same incoming Z without reading RGB
    // for coverage. A failed alpha test leaves even off-grid D32 intact.
    const bool paired_supported=g_gpu.screen_pair_layout && color_readable &&
        target.supports_ordered_feedback(actual.color,actual.depth);
    // The frozen-read frontier and the draw must agree on every potential
    // pair. A runtime D32 proof may only narrow this set at emission time.
    const auto paired_screen=[&](const Draw &draw) {
        return paired_supported && paired_screen_draw(*this,draw,setup_for(draw),actual.color);
    };
    // A single Screen triangle or six-vertex cell touches each sample at most once.
    // Its destination is the current pixel in primitive order. No frozen plane
    // is needed for the integer blend, channel mask or destination alpha test.
    const auto local_screen=[&](const Draw &draw,const Run &run,const Look &look) {
        return g_native_color_state && color_readable && draw.destination && !draw.self_source && run.shapes==1 &&
            (run.vertices==3 || run.vertices==6) && look.native_compose && !look.ztest &&
            !look.zwrite && !look.sloped_depth && !look.hardware_z && !look.two_pass &&
            !look.reads_fork_alpha && !look.solid_screen &&
            !look.surface_rgb && !look.ct24_depth_sprite && !look.ct24_sprite;
    };
    const auto snapshot_frontier=[&](std::size_t i,const Draw &first) {
        // Merge adjacent reads when earlier draws cannot alter their plane
        // within the guarded sample rectangles. Keep every consumer ordered.
        // Feedback, imports, draw-mode changes and scratch reuse split this
        // frontier even when their eventual scene footprint looks disjoint.
        std::array<Box,128> boxes;
        std::array<std::uint8_t,128> planes,writes;
        unsigned count=0;
        auto d=n;
        bool paired_depth=replay_depth.exact_float_view;
        auto destination_bound=replay_depth.raw_upper_bound();
        for (auto j=i; j<actions.size() && count<boxes.size();) {
            const auto *draw=std::get_if<Draw>(&actions[j]);
            if (!draw) break;
            if (field_batch(wave_index,batch_index,j)) break;
            if (count && color_ordered && !sprite_spans.empty() && j>=sprite_spans.front().first) break;
            const auto *selected=effect_at(*draw);
            const auto &run=selected ? selected->run : draw->run;
            if (count && (first.self_source || draw->self_source || local_screen(*draw,run,run.look) ||
                    paired_screen(*draw))) break;
            const bool color=draw->destination;
            const bool depth=!run.look.live_exact_depth && scene_copy_exact_depth(run.look) &&
                !flat_attachment_compare(run,paired_depth,destination_bound);
            const auto box=sampled[d];
            const unsigned reads=unsigned(color)|unsigned(depth)<<1;
            if (!reads || !box.area()) break;
            bool ordered=true;
            for (unsigned k=0;k<count;++k) {
                // Older writes cannot change a later snapshot hoisted into
                // this frontier. Color/depth dependencies stay independent.
                if (!snapshot::snapshot_conflict(boxes[k],writes[k],box,reads)) continue;
                const auto &previous=std::get<Draw>(actions[i+k]);
                if (!adjacent_screen_strips(*this,previous,*draw) &&
                    !adjacent_screen_triangles(*this,previous,*draw)) {
                    ordered=false;break;
                }
            }
            if (!ordered) break;
            boxes[count]=box;
            writes[count]=snapshot::color |
                (run.look.zwrite || run.look.two_pass ? snapshot::depth : 0u);
            planes[count++]=unsigned(color)|unsigned(depth && !covered_depth(box))<<1;
            if (writes[count-1]&snapshot::depth) {
                paired_depth &= run.look.sloped_depth || screen_writes_zero_depth(run,setup_for(*draw).data());
                destination_bound=std::max(destination_bound,screen_depth_upper_bound(setup_for(*draw).data()));
            }
            ++d;++j;copied_until=j;
        }
        // Only narrow a pass when the next operation already closes it.
        // A subsequent color consumer always takes a real copy before drawing.
        // Ordinary followers retain the full pass and can still batch.
        const auto next=i+count;
        const auto *following=next<actions.size() ? std::get_if<Draw>(&actions[next]) : nullptr;
        const bool ends=next==actions.size() || (following && following->destination && sampled[d].area()) ||
            (!source_copies.empty() && source_copies.front()==next);
        frontier_area={};
        if (ends) for (auto box:std::span(boxes).first(count))
            frontier_area=snapshot::unite(frontier_area,box);
        if (stats && stats->snapshot) for (unsigned slot=0;slot<count;++slot) {
            const auto &draw=std::get<Draw>(actions[i+slot]);
            const auto compare=draw.run.look.live_exact_depth ? 3u :
                scene_copy_exact_depth(draw.run.look) && !(planes[slot]&snapshot::depth) ? 1u : 0u;
            stats->snapshot(i+slot,planes[slot],compare);
        }
        // Preserve the single transfer boundary for a paired read. Multiple
        // readers can merge regions independently for color and depth.
        const auto snapshot_regions=[&](std::span<Box> regions,bool color,bool depth) {
            feedback_planes(color,depth);
            finish_pass();
            snapshot::emit_copy_regions(regions,[&](Box bounds) {
                for_replay(bounds,[&](Box region) {
                    if (depth) replay_depth.ensure_integer(encoder,width,height,actual.depth,region);
                    copy_snapshot_box(encoder,region,color ? output.color() : replay_depth.integer,
                        color ? color_snapshot : depth_snapshot,color && depth ? replay_depth.integer : nullptr,
                        color && depth ? depth_snapshot : nullptr);
                    if (stats) for (unsigned plane=color ? 1 : 2;plane<=(depth ? 2 : 1);++plane) {
                        ++stats->copies[plane];stats->copy_bytes[plane]+=region.area()*4;
                    }
                    if (depth) cached_depth[next_depth++ % cached_depth.size()]=region;
                });
            });
        };
        if (count==1 && planes[0]==(snapshot::color|snapshot::depth))
            snapshot_regions(std::span(boxes).first(1),true,true);
        else for (unsigned plane=0;plane<2;++plane) {
            std::array<Box,128> regions;
            unsigned used=0;
            for (unsigned slot=0;slot<count;++slot)
                if (planes[slot]&(1u<<plane)) regions[used++]=boxes[slot];
            if (used) snapshot_regions(std::span(regions).first(used),!plane,plane);
        }
        snapshot_groups+=count>1;
        if (stats && count>1) stats->snapshot_shapes+=count;
        return count!=0;
    };
    std::unique_ptr<FieldPrefix> capture;
    const auto capture_world_prefix=[&]() {
        initialize_clear(false);
        finish_pass();
        if (!worlds->pass.close()) throw std::runtime_error("Cannot close World pass for prefix capture");
        const auto captured=world_cache.capture(world_prefix.key,device,encoder,output,replay_depth,physical!=nullptr);
        if (!physical && paint && captured) {
            paint->model_capture=captured->submitted;
            room_background=captured->planes;
        }
    };
    // The next world() call can replace the transient sample. Borrow only
    // within this recording and never from an already restored prefix.
    Execution::WorldValue sibling;
    const Execution::WorldValue *anchor=nullptr;
    first+=folded_draws;n+=folded_draws;
    for (std::size_t i=first;i<actions.size();++i) try {
        while (!sprite_spans.empty() && sprite_spans.front().end<=i) sprite_spans=sprite_spans.subspan(1);
        const auto *sprites=!sprite_spans.empty() && sprite_spans.front().first<=i ? &sprite_spans.front() : nullptr;
        if (raster && bounded_pass_end && i>=bounded_pass_end) { finish_pass();bounded_pass_end=0; }
        if (world_prefix.capture && i==world_prefix.key->end()) capture_world_prefix();
        if(cache_prefix && !use_prefix && i==geometry->field_prefix) {
            // No time-varying owner or source-copy operand precedes this
            // frontier. Copy the actual planes, including off-grid D32 and
            // authoritative high integer bits, before the first moving draw.
            initialize_clear(false);
            finish_pass();
            capture=std::make_unique<FieldPrefix>();
            capture->recorder=&output;
            capture->prefix=geometry->prefix_identity;
            capture->initial=seed;
            capture->seed_revision=seed ? seed->revision : 0;
            capture->clear=clear;
            capture->textures.reserve(geometry->prefix_draws);
            for(const auto &a:actions.first(i))
                if(const auto *draw=std::get_if<Draw>(&a))capture->textures.push_back(draw->texture);
            // Only an authored clear certifies the pixels outside a patch.
            const Box patch=!seed ? geometry->prefix_patch : Box{};
            const auto frame_pixels=std::uint64_t(width)*height;
            if(cached_prefix || prefixes.can_capture_first(patch.area(),frame_pixels)) {
                capture->planes=std::make_shared<Seed>();
                auto &planes=*capture->planes;
                const Box area=patch.area() ? patch : Box{0,0,width,height};
                const At1VkImageSize extent{area.w,area.h,1};
                const At1VkImageOffset origin{area.x,area.y};
                if(cached_prefix)prefixes.reserve(area.area(),frame_pixels);
                const bool derive=!replay_depth.integer && replay_depth.raster_supplies_integer();
                if(planes.prepare(device,extent,{{},derive})) {
                    if(!derive && !replay_depth.integer)
                        replay_depth.ensure_integer(encoder,width,height,actual.depth);
                    if (replay_depth.has_independent_writes())
                        replay_depth.ensure_integer(encoder,width,height,actual.depth);
                    capture->description=geometry->describe_prefix();
                    capture->speculative=!cached_prefix;
                    capture->pixels=area.area();
                    copy_seed_attachments(encoder,extent,{{{output.color(),planes.color},
                        {planes.exact ? replay_depth.integer : nullptr,planes.exact},{actual.depth,planes.depth}}},origin);
                    planes.exact_float_view=replay_depth.exact_float_view;
                    planes.z16_range=replay_depth.z16_range;planes.z24_range=replay_depth.z24_range;
                    planes.authority=derive ? DepthAuthority::raster : replay_depth.authority;
                    room_background=capture->planes;
                } else capture->planes.reset();
            }
        }
        const auto &action=actions[i];
        if(!std::holds_alternative<World>(action))anchor=nullptr;
        if (std::holds_alternative<Copy>(action) &&
            (source_copies.empty() || source_copies.front()!=i)) continue;
        if (!std::holds_alternative<World>(action) && !std::holds_alternative<Authored>(action) &&
            worlds && !worlds->pass.close()) throw std::runtime_error("Cannot close the current World pass");

        if (const auto *canvas=std::get_if<Canvas>(&action)) {
            const auto event=canvas->sample(game_time_ns,authored_samples);
            if (paint && can_reuse) paint->canvases.push_back(event);
            if(!event)continue;
            content.add(action.index());content.add(canvas->owner.producer);content.add(canvas->owner.object);content.add(canvas->owner.part);
            content.add(event.ink->content_key);content.add(event.bounds);
            if (suffix && event.bounds.area()) *suffix=scene_snapshot_batch::unite(*suffix,event.bounds);
            std::array<Box,scene_snapshot_batch::DisjointRects::capacity> regions;
            std::size_t count=0;
            for_replay(event.bounds,[&](Box region) { regions[count++]=region; });
            if (!count)continue;
            initialize_clear(false);
            finish_pass();
            binding_creates+=count;
            if (!replay_held_canvas(encoder,output.color(),*event.ink,event.bounds,std::span(regions).first(count)))
                throw std::runtime_error("Cannot bind or dispatch retained Canvas ink");
            continue;
        }
        if (const auto c=std::get_if<Copy>(&action)) {
            initialize_clear(false);
            finish_pass();
            source_copies=source_copies.subspan(1);
            auto &pool=replay_feedback(physical!=nullptr,width,height);
            frozen_source=pool.image(encoder,pool.frozen,At1VkTextureFormat_RGBA8Unorm,false);
            copy_snapshot_box(encoder,c->source,output.color(),frozen_source);
            continue;
        }
        if (const auto a=std::get_if<Authored>(&action)) {
            initialize_clear(false);
            finish_pass();
            auto &renderer=visual_effect_renderer();
            const auto &selected=**a;
            if(can_reuse && !selected.scene_local_at(game_time_ns))can_reuse=false;
            const bool writes=selected.writes_scene_depth();
            if (writes) cached_depth={};
            const SceneAuthoredDepth depth(replay_depth,actual.depth,width,height,writes);
            const auto exact_view=replay_depth.integer;
            const bool share=!writes && selected.shares_scene_pass() &&
                worlds->pass.has_pass(encoder,actual.color,exact_view,actual.depth);
            if (!share && !worlds->pass.close()) throw std::runtime_error("Cannot close the current World pass");
            depth.before(encoder);
            const auto shared=share ? worlds->pass.open_effects(encoder,actual.color,exact_view,actual.depth) : nullptr;
            if (share && !shared) throw std::runtime_error("Cannot open shared effect pass");
            const auto exact=share ? exact_view : nullptr;
            const char *invariant{};
            if (!renderer.record_at(encoder,selected,game_time_ns,actual,exact,shared,&invariant))
                throw std::runtime_error(invariant);
            if(const auto key=selected.content_key()) {content.add(action.index());content.add(key);}
            depth.after();
            authored_depth_deferred+=writes;
            continue;
        }
        if (std::holds_alternative<World>(action)) {
            const bool shared=anchor && sample_rigid_sibling(sibling,*anchor,std::get<World>(action),*execution,i);
            const auto &observed=shared ? sibling : execution->world(i,true,false);
            if(!shared)anchor=world_prefix.key && i<world_prefix.key->end() ? nullptr : &observed;
            if(!observed.node) {
                if(paint && can_reuse)paint->worlds.entries.emplace_back();
                continue;
            }
            const auto &node=*observed.node;
            const auto &sample=observed.sample();
            const auto &program=shared ? *observed.model : execution->model(observed);
            if(program.reads_uv_buffer())can_reuse=false;
            if(paint && can_reuse) {
                paint->worlds.append(node,sample,program,observed.source_program,shared);
            }
            if(content_known) {
                content.add(action.index());
                content.add(execution->world_visual_key(observed,program));
            }
            camera.observe(sample.camera,projection);
            const bool restoring=world_prefix.restore && i<world_prefix.key->end();
            if (restoring && !repair.area()) {
                scene_trace::world(sample.camera,sample.author,sample.pose,bool(sample.program),node.source.object.space,
                    game_time_ns,i,0,scene_trace::WorldRoute::prefix);
                continue;
            }
            // Do not open/close passes or prepare GPU draws for a room member
            // proven outside the actual sampled aperture. The camera receipt
            // and content observation above still include the authored world.
            const auto membership=room_member(node.source,sample);
            scene_trace::world(sample.camera,sample.author,sample.pose,bool(sample.program),node.source.object.space,
                game_time_ns,i,unsigned(membership),
                physical ? scene_trace::WorldRoute::physical : scene_trace::WorldRoute::output);
            if(membership==RoomMember::outside)continue;
            finish_pass(); cached_depth={};
            const auto *setup=node.material->setup.data();
            const bool attachment_compare=replay_depth.world_attachment_compare(setup[23]);
            const auto field_samples_in_use=batch_index ? waves[wave_index].pixels : 0;
            // Only this visual draw sees the intermediate ink. Immutable
            // source pictures, hit testing and the physical pass keep the cel.
            std::unique_ptr<WorldInstance> intermediate;
            if(sample.pose.cel_step && sample.author.cel_motion && !physical) {
                if(!LV.cel_cache)LV.cel_cache=std::make_shared<CelCache>();
                auto ink=LV.cel_cache->frame(*node.material->native_image,*sample.author.cel_motion,sample.pose.cel_step);
                if(ink) {
                    intermediate=std::make_unique<WorldInstance>();
                    intermediate->source=node.source;
                    intermediate->mesh=node.mesh;
                    intermediate->material=node.material;
                    intermediate->scissor=node.scissor;
                    intermediate->texture=std::move(ink);
#ifdef _WIN32
                    intermediate->player_qa_source=node.player_qa_source;
#endif
                }
            }
            if (!record_world_instance(encoder,worlds->pass,*bindings.materials,intermediate ? *intermediate : node,sample,target,
                    output.color(),actual.depth,attachment_compare,program,worlds->uploads,&content_bounds,
                    membership==RoomMember::visible,suffix && i>=suffix_begin ? &*suffix : nullptr,physical!=nullptr,
                    field_samples_in_use,clear_pending ? &initialize_world : nullptr,restoring ? repair : Box{})) throw std::runtime_error("Cannot record World instance");
            continue;
        }
        // Screen operands in the restored ordered prefix contribute no new
        // raster work. Advance their geometry ordinal for the live suffix.
        if(world_prefix.restore && i<world_prefix.key->end()) {++n;continue;}
        // When one opaque sprite supplies every destination sample of the next
        // layer, both colors can be read directly from their immutable images.
        // Limit fusion to complete matching patches without any intervening capture.
        At1VkTexture under{};
        if (geometry->raster_only && waves.empty() && !cache_prefix && !world_prefix.key &&
            i+1<actions.size() && n+1<sampled.size() && sampled[n].area()) {
            const auto *over=std::get_if<Draw>(&actions[i+1]);
            const auto &a=sampled[n],&b=sampled[n+1];
            if (over && over->blends_previous_sprite && a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h) {
                under=native_texture_decoder.image(std::get<Draw>(action).texture,encoder);
                ++i;++n;
            }
        }
        const auto &draw=std::get<Draw>(actions[i]);
        const auto *selected=effect_at(draw);
        const auto &run=selected ? selected->run : draw.run;
        if(!run.vertices) {++n;continue;}
        auto look=run.look;
        look.ct24_pair=bool(under);
        const bool omit_depth=i<zero_sprite_end && look.ct24_depth_sprite;
        if (omit_depth) {
            look.zwrite=look.ct24_depth_sprite=false;
            look.ct24_sprite=true;
        }
        const bool ordered=!under && color_ordered && sprites;
        look.hardware_z=!ordered && !look.live_exact_depth && flat_attachment_compare(run,replay_depth.exact_float_view,replay_depth.raw_upper_bound());
        if (look.hardware_z && run.snapshot_afail==2) {
            look.fused_afail=true;
            look.two_pass=false;
        }
        const bool paired=!under && !ordered && !look.hardware_z && paired_screen(draw);
        const bool exact_depth=!paired && scene_copy_exact_depth(look) && !look.hardware_z && !look.live_exact_depth;
        const bool local=!under && (paired || (color_readable && sprites) || local_screen(draw,run,look) || (color_readable && draw.destination && !draw.self_source && run.vertices==6 &&
            (look.ct24_sprite || look.ct24_depth_sprite) && !exact_depth && !setup_for(draw)[raster_word::attachment]));
        const bool snapshots=(draw.destination && !local && !ordered && !under) || exact_depth;
        const auto draw_bounds=sampled[n];
        if (!draw_bounds.area()) {
            // Outside the patch the three planes retain the previous result.
            // Include these writers in the range/equivalence proof used by
            // subsequent Z tests, just as in a full recording.
            if (damage.area()) after_draw_depth(look,draw,run,draw_bounds);
            ++n;
            continue;
        }
        const auto *batch=field_batch(wave_index,batch_index,i);
        initialize_clear(!ordered);
        // Ordinary Screen pipelines preserve a second attachment even when
        // their color-only shader does not read it. Storage-only sprites own
        // no depth attachment and never create raw storage for that purpose.
        if(!ordered && !replay_depth.integer) {
            finish_pass();
            if(complete_depth_write(draw,run,draw_bounds)) {
                if(!replay_depth.allocate_integer(width,height,0,encoder))
                    throw std::runtime_error("Cannot allocate replaced integer depth");
            } else replay_depth.materialize_integer(encoder,width,height,actual.depth);
        }
        if(batch && g_gpu.field_ordered && (!replay_depth.exact_float_view || !replay_depth.z16_range)) {
            // A depth import can retain a fractional D32 value independent of
            // raw R32. Keep its original per-primitive snapshot route instead
            // of reconstructing those untouched values after Interlock.
            advance_field(wave_index,batch_index);
            batch=nullptr;
        }
        if (batch) {
            finish_pass();
            const auto &wave=waves[wave_index];
            scene_snapshot_batch::DisjointRects publication;
            if(g_gpu.field_ordered) {
                for(const auto box:sampled.subspan(batch->raster,batch->count)) publication.include(box);
                // The live R32 input needs only the cells the ordered pass can
                // read. Preserve pending D32 authority in the untouched gaps.
                for(const auto region:publication.parts())
                    replay_depth.ensure_integer(encoder,width,height,actual.depth,region);
            }
            // Hoisted gathers cross intervening scene writers. Only an immediate
            // gather may test its fragments against this batch's incoming D32.
            const bool raster_depth=!g_gpu.field_ordered && replay_depth.field_reads_raster(
                encoder,width,height,actual.depth,batch->bounds,wave.batches.size()==1);
            const auto raster_input=g_gpu.field_ordered || raster_depth ? actual.depth : LV.dummy_tex;
            auto &inputs=bindings.field_inputs;
            if(!inputs || bindings.color!=actual.color || bindings.depth!=replay_depth.integer || bindings.field_raster!=raster_input) {
                inputs={create_field_inputs(actual.color,replay_depth.integer,raster_input),at1VkDescriptorSetRelease};
                bindings.color=actual.color;
                bindings.depth=replay_depth.integer;
                bindings.field_raster=raster_input;
                ++binding_creates;
            }
            if(!inputs) throw std::runtime_error("Cannot bind Field scene inputs");
            const auto draw_at=[&](std::size_t action) {
                const auto &item=std::get<Draw>(actions[action]);
                const auto material=bind_for(item,false,false);
                if(!material)throw std::runtime_error("Cannot bind retained field source");
                if(item.run.effect) {
                    const auto *effect=effect_at(item);
                    if(!effect || !effect->buffer)throw std::runtime_error("Missing sampled Field triangle");
                    return OrderedFieldDraw{effect->run.scissor,effect->run.vertices,effect->run.first_vertex,material,effect->buffer};
                }
                return OrderedFieldDraw{item.run.scissor,item.run.vertices,item.run.first_vertex,material};
            };
            const auto rd=pass_descriptor(false,true,batch->bounds);
            if (g_gpu.field_ordered) {
                if(!bindings.field_depth_import)bindings.field_depth_import=std::make_shared<NativeDepthSync::CachedGroup>();
                record_field_ordered(encoder,rd,inputs.get(),actual.color,replay_depth.integer,vb,batch->count,
                    [&](unsigned index) {return draw_at(batch->action+index);},publication.parts(),*bindings.field_depth_import);
                if(stats && use_sampled_fields)
                    for(unsigned slot=0;slot<batch->count;++slot)
                        stats->effect_ordered_shapes+=bool(std::get<Draw>(actions[batch->action+slot]).run.effect);
            } else {
                if (!batch_index) {
                    if (!bind_field(wave.binding))throw std::runtime_error("Cannot bind Field gather metadata");
                    at1VkEncoderClearBuffer(encoder,g_gpu.field_samples,0,wave.pixels*sizeof(std::uint32_t));
                    std::size_t next_batch=0;
                    record_field_gather(encoder,width,height,field_binding,field_offset,inputs.get(),raster_depth,vb,wave.size(),
                        [&](unsigned index) {
                            while(index>=wave.batches[next_batch].first+wave.batches[next_batch].count)++next_batch;
                            const auto &b=wave.batches[next_batch];
                            return draw_at(b.action+index-b.first);
                        });
                    ++gather_passes;
                }
                if (!bind_field(batch->binding))throw std::runtime_error("Cannot bind Field resolve metadata");
                record_field_resolve(encoder,rd,field_binding,field_offset,inputs.get(),raster_depth,
                                     actual.color,replay_depth.integer,batch->bounds);
            }
            cached_depth={};
            ++field_groups;field_members+=batch->count;
            if (stats) {
                stats->passes+=1+unsigned(g_gpu.field_ordered || !batch_index);
                stats->draws+=g_gpu.field_ordered ? batch->count+publication.parts().size() : 1+(!batch_index ? wave.size() : 0);
                if(!g_gpu.field_ordered)
                    for (const auto box:sampled.subspan(batch->raster,batch->count))
                        stats->field_bytes+=box.area()*8;
                if (stats->snapshot) for (unsigned slot=0;slot<batch->count;++slot)
                    stats->snapshot(i+slot,0,0);
            }
            i+=batch->count-1;n+=batch->count;
            advance_field(wave_index,batch_index);
            continue;
        }
        // A raw writer may preserve cells and use a raster depth that is
        // intentionally off the integer grid. Export before that writer,
        // not afterward when conversion would lose its authoritative bits.
        if (replay_depth.integer_pending() &&
            (run.look.zwrite || run.look.two_pass) && !complete_depth_write(draw,run,draw_bounds)) {
            finish_pass();
            replay_depth.ensure_integer(encoder,width,height,actual.depth);
        }
        if (snapshots && i>=copied_until) {
            if (!snapshot_frontier(i,draw)) throw std::logic_error("No snapshot covers the current Screen reader");
        }
        if (!snapshots && stats && stats->snapshot)
            stats->snapshot(i,0,look.live_exact_depth ? 3u : look.hardware_z ? 1u : 0u);
        if (raster && (paired_scope!=paired || local_scope!=local || ordered_scope!=ordered || live_scope!=look.live_exact_depth)) finish_pass();
        if (look.live_exact_depth && (!replay_depth.integer || replay_depth.integer_pending())) {
            finish_pass();
            replay_depth.ensure_integer(encoder,width,height,actual.depth,
                replay_depth.authority==DepthAuthority::raster ? draw_bounds : Box{});
        }
        const auto projectors=look.camera_effect ? camera_buffer : nullptr;
        const auto bind=bind_for(draw,draw.destination && !local && !ordered,exact_depth,under,projectors);
        if (!bind) throw std::runtime_error("Cannot create Screen material descriptor");
        if (!raster) {
            const auto area=snapshots && frontier_area.area() ? frontier_area :
                suffix_area.area() ? suffix_area : sprites ? sprites->area : Box{};
            paired_scope=paired;
            local_scope=local;
            ordered_scope=ordered;
            live_scope=look.live_exact_depth;
            if (!raster.begin(pass(false,snapshots,area,local,ordered),vb))
                throw std::runtime_error("Cannot begin retained Screen pass");
            bounded_pass_end=snapshots && frontier_area.area() ? copied_until : sprites ? sprites->end : 0;
        }
        const auto color_group=paired ? target.bind_ordered_feedback(actual.color,actual.depth) :
            local || ordered ? bind_color() : nullptr;
        if ((local || ordered) && !color_group) throw std::runtime_error("Cannot create ordered Screen color descriptor");
        const auto at=run.first_vertex;
        ++n;
        after_draw_depth(look,draw,run,draw_bounds);
        auto count=run.vertices;
        Look shader=look;
        // A split FB_ONLY cell writes RGB before its own conditional depth.
        // For a group of sample-disjoint cells, all colors can be issued
        // before all depth writes, without changing either plane's values.
        // Keep the material, pipeline and ordered pass unchanged.
        bool disjoint_split=false;
        if(paired && look.two_pass && !under && !damage.area() && !snapshots &&
            !cache_prefix && !world_prefix.key && !selected && !sprites) {
            struct Member {Box bounds;const Draw *draw;};
            std::array<Member,32> group;
            group[0]={draw_bounds,&draw};
            unsigned members=1;
            auto union_bounds=draw_bounds;
            const auto sampler=sampler_for(draw);
            while(members<group.size() && i+1<actions.size() && n<sampled.size()) {
                if((bounded_pass_end && i+1>=bounded_pass_end) ||
                   (!sprite_spans.empty() && i+1>=sprite_spans.front().first) ||
                   field_batch(wave_index,batch_index,i+1))break;
                const auto *next=std::get_if<Draw>(&actions[i+1]);
                if(!next || !paired_screen(*next) || !same_material(draw,*next))break;
                const auto &range=next->run;
                const auto box=sampled[n];
                if(!box.area() || !(range.look==run.look) || range.first_vertex!=at+count ||
                    flat_attachment_compare(range,replay_depth.exact_float_view,replay_depth.raw_upper_bound()))break;
                constexpr unsigned both=snapshot::color|snapshot::depth;
                if(snapshot::snapshot_conflict(union_bounds,both,box,both) &&
                    std::ranges::any_of(std::span(group).first(members),[&](const Member &prior) {
                        return snapshot::snapshot_conflict(prior.bounds,both,box,both) &&
                            !adjacent_screen_quads(*this,*prior.draw,*next);
                    }))break;
                // Same source, texture, pass operands and sampler imply the
                // same descriptor. Do not look up a second group that could
                // retire the first before its draw is recorded.
                if(sampler_for(*next)!=sampler)break;
                if(stats && stats->snapshot)stats->snapshot(i+1,0,0);
                after_draw_depth(look,*next,range,box);
                raw_depth_write(range,box);
                group[members++]={box,next};union_bounds=snapshot::unite(union_bounds,box);
                count+=range.vertices;++i;++n;++joined;
            }
            disjoint_split=members>1;
        }
        // A single local depth sprite cannot join the next range. Fades
        // have no texture, so their dormant filter bit is immaterial.
        if (local && look.ct24_depth_sprite && !run.effect && run.shapes==1 && count==6) {
            const auto flags=setup_for(draw)[0];
            if ((flags&(2u|16384u))!=(2u|16384u))
                shader.surface_sampling=SurfaceSampling::fixed_point;
        }
        if (!look.two_pass) {
            // Both static Screen geometry and sampled effects join only
            // consecutive ranges of the same buffer, pass and material.
            const bool joinable=selected ?
                !local && !ordered && !draw.destination && !look.live_exact_depth &&
                !look.reads_fork_alpha && !look.fused_afail && !omit_depth :
                !run.effect && (!local || look.ct24_sprite);
            if(joinable && !under && !damage.area() && !snapshots && !draw.self_source && !look.hardware_z) {
                for(;i+1<actions.size();++i,++n,++joined) {
                    if(selected && bounded_pass_end && i+1>=bounded_pass_end)break;
                    const auto *next=std::get_if<Draw>(&actions[i+1]);
                    if(!next || bool(next->run.effect)!=bool(selected) || !sampled[n].area() ||
                       !same_material(draw,*next))break;
                    const auto *sample=effect_at(*next);
                    const auto &range=sample ? sample->run : next->run;
                    if(range.first_vertex!=at+count || !(range.look==(omit_depth ? run.look : look)) ||
                       range.look.live_exact_depth!=look.live_exact_depth)break;
                    if(selected) {
                        if(sample->buffer!=selected->buffer ||
                           sample->first_instance!=selected->first_instance || !range.vertices || range.look.fused_afail ||
                           range.look.reads_fork_alpha || range.look.hardware_z ||
                           flat_attachment_compare(range,replay_depth.exact_float_view,replay_depth.raw_upper_bound()) ||
                           (replay_depth.integer_pending() && range.look.zwrite) ||
                           bind_for(*next,false,false,nullptr,projectors)!=bind)break;
                    } else if((omit_depth && i+1>=zero_sprite_end) ||
                              (sprites ? i+1>=sprites->end : local && (range.vertices!=6 || setup_for(*next)[raster_word::attachment])))break;
                    if(stats && stats->snapshot)stats->snapshot(i+1,0,look.live_exact_depth ? 3u : 0u);
                    after_draw_depth(look,*next,range,sampled[n]);
                    raw_depth_write(range,sampled[n]);
                    count+=range.vertices;
                }
            }
            // Screen vertices already carry the interpolated source color. An
            // untextured CT24 source-over draw therefore has the same shader
            // inputs and signed arithmetic as the CT24 HUD program. Choose
            // the program here, after the shape and snapshot decisions.
            if (local && !look.ct24_sprite && !look.ct24_depth_sprite && !look.direct_color &&
                !look.zwrite && !look.ztest && !look.hardware_z && !look.sloped_depth && look.native_compose &&
                look.mask==7 && (!look.blend || (look.src==kOne && look.dst==kZero && look.op==0))) {
                const auto &w=setup_for(draw);
                // IIP chooses vertex colors upstream. FST, TEX1 filtering and
                // TEXA have no effect with the texture unit disabled.
                constexpr unsigned irrelevant=1u|16u|32u|8192u|16384u|32768u;
                shader.ct24_sprite=w[3]==PSMCT24 && !w[4] && !w[raster_word::attachment] &&
                    (w[0]&~irrelevant)==(8u|512u|2048u) && (w[7]&0xf0ffffffu)==0x44100u;
            }
        }
        std::array<Box,scene_snapshot_batch::DisjointRects::capacity> regions;
        std::size_t region_count=0;
        const bool clipped=damage.area() || snapshots;
        if (clipped) for_replay(draw_bounds,[&](Box part) {regions[region_count++]=part;});
        const RasterPipelines prepared=paired ? RasterPipelines{pipeline_for(look,false,WorldPath::none,true),
                look.two_pass ? pipeline_for(look,true,WorldPath::none,true) : nullptr} :
            RasterPipelines{g_gpu.sprite_ordered_pipeline};
        raster.vertices(selected ? selected->buffer : vb);
        const auto recorded=raster.record({run,shader,bind,count,(ordered || paired) ? &prepared : nullptr,color_group,
                                          std::span(regions).first(region_count),clipped,selected ? selected->first_instance : 0u,disjoint_split});
        if (stats) stats->draws+=recorded;
        raw_depth_write(run,draw_bounds);
        if (i+1==bounded_pass_end) finish_pass();
    } catch (const std::exception &error) {
        constexpr std::array names{"Screen", "copy", "effect", "Canvas", "World"};
        static_assert(names.size()==std::variant_size_v<Action>);
        throw std::runtime_error(std::string(names[actions[i].index()])+" action "+std::to_string(i)+": "+error.what());
    }
    if (world_prefix.capture && actions.size()==world_prefix.key->end()) capture_world_prefix();
    initialize_clear(false);
    finish_pass();
    if (worlds && !worlds->pass.finish()) throw std::runtime_error("Cannot finish World pass or publish indirect inputs");
    if (worlds && !worlds->uploads.finish()) throw std::runtime_error("Cannot seal World pose upload");
    if (stats) {
        stats->joined+=joined;stats->snapshot_groups+=snapshot_groups;
        stats->field_groups+=field_groups;stats->field_shapes+=field_members;
        stats->binding_creates+=binding_creates;
    }
    if (draw_frame) draw_frame->sealed=true;
    const auto content_key=content_known ? content.key() : 0;
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::raster,
            {scene_trace::ns(game_time_ns),output.generation(),content_key,bool(world_prefix.restore),
             use_prefix,damage_regions.area(),bool(physical),can_reuse});
    if (physical) {
        if (source_paint) {
            source_paint->content=content_key;
            source_paint->raster_current=can_reuse && geometry->raster_only;
        }
    } else {
        if (suffix && suffix->area()<pixels/2 && room_background) {
            paint->room.background=room_background;
            paint->room.suffix=*suffix;
            paint->room.seed_revision=room_background->revision;
            // A submitted full World prefix supplies the same immutable
            // depth as a direct feedback seed. Its leading World writers
            // are already inside the background: prove only the suffix.
            // Clipped Screen prefixes still use ordinary repair.
            const bool full_world=world_prefix.key &&
                at1VkTextureGetWidth(room_background->color)==width &&
                at1VkTextureGetHeight(room_background->color)==height;
            paint->room.color_only_seed=(full_world || (source_background && !authored_depth_actions)) &&
                std::ranges::all_of(actions.subspan(suffix_begin),[](const auto &action) {
                    if(std::holds_alternative<Canvas>(action) || std::holds_alternative<Copy>(action))return true;
                    const auto *draw=std::get_if<Draw>(&action);
                    if(!draw)return false;
                    const auto &look=draw->run.look;
                    return !look.ztest && !look.zwrite && !look.two_pass && !look.sloped_depth &&
                        !look.live_exact_depth && !look.ct24_depth_sprite;
                });
        }
        paint->damage=damage;
        if (previous_suffix && suffix) {
            const auto changed=suffix->area() ? scene_snapshot_batch::unite(*previous_suffix,*suffix) : *previous_suffix;
            if (changed.area()<pixels/2) paint->damage=changed;
        }
        paint->screen_depth_current=!seed && geometry->pixel_local_screen;
        if(content_bounds) {
            const auto &box=*content_bounds;
            paint->bounds=std::array{box.x,box.y,box.w,box.h};
        }
        prefixes.pending=std::move(capture);
        if(use_prefix && cached_prefix->speculative)prefixes.restored_by=&output;
    }
    if (paint) {
        paint->sample={content_key,camera.result()};paint->time=game_time_ns;
        paint->reusable=can_reuse;
        // FIFO paints enter queue order before their sealed color can be published.
        paint->submitted=physical!=nullptr;
        if (can_reuse) paint->seed=seed;
        else { paint->canvases.clear();paint->worlds.clear();paint->effects.reset(); }
        if (!paint_owner.lifetime)paint_owner.lifetime=std::make_shared<const unsigned char>(0);
        paint->lifetime=paint_owner.lifetime;
    }
    if (trace && !source_raster) {
        const auto ms=std::chrono::duration<double,std::milli>(tail_trace::Clock::now()-begin).count();
        std::fprintf(stderr,"[visual-render] source=%llu game_ns=%llu actions=%zu bindings=%u field_groups=%u field_shapes=%u gathers=%u disjoint_groups=%u joined=%u world_passes=%u world_runs=%u record_ms=%.3f world_native_direct_draws=%u world_effect_draws=%u world_color_copies=%u world_depth_copies=%u world_depth_snapshot_reuses=%u world_copy_bytes=%llu seed_z16=%u\n",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(game_time_ns),actions.size(),
            binding_creates,field_groups,field_members,gather_passes,snapshot_groups,joined,worlds->pass.pass_count,worlds->pass.draw_count,ms,
            worlds->pass.native_draws,worlds->pass.effect_draws,worlds->pass.color_copies,worlds->pass.depth_copies,
            worlds->pass.depth_snapshot_reuses,static_cast<unsigned long long>(worlds->pass.copied_bytes),unsigned(seed_z16));
        std::fprintf(stderr,"[visual-effect-uploads] pages=%llu reused=%llu bytes=%llu culled=%llu translated=%llu morphed=%llu perspective=%llu camera=%llu camera_groups=%llu camera_bytes=%llu\n",
            static_cast<unsigned long long>(effect_upload_pages),static_cast<unsigned long long>(effect_reused_pages),
            static_cast<unsigned long long>(effect_upload_bytes),static_cast<unsigned long long>(effect_culled),
            static_cast<unsigned long long>(effect_translated_shapes),static_cast<unsigned long long>(effect_morphed_shapes),static_cast<unsigned long long>(effect_perspective_shapes),
             static_cast<unsigned long long>(effect_camera_shapes),static_cast<unsigned long long>(effect_camera_groups),
             static_cast<unsigned long long>(camera_projectors.size()*sizeof(EffectCameraUniform)));
        if(const auto *sampler=visual_state::active_scene_sampler;sampler && effect_actions)
            std::fprintf(stderr,"[visual-effect-projection] full=%llu shared=%llu prepared=%llu coefficients=%llu\n",
                static_cast<unsigned long long>(sampler->effect_points.computed()),
                static_cast<unsigned long long>(sampler->effect_points.reused()),
                static_cast<unsigned long long>(sampler->effect_prepared_points),
                static_cast<unsigned long long>(sampler->effect_coefficient_points));
        std::fprintf(stderr,"[visual-uploads] source=%llu game_ns=%llu pose_slices=%u pose_payload=%llu pose_copy=%llu prepared_worlds=%u\n",
            static_cast<unsigned long long>(picture),static_cast<unsigned long long>(game_time_ns),
            worlds->uploads.poses.slices(),static_cast<unsigned long long>(worlds->uploads.poses.payload_bytes()),
            static_cast<unsigned long long>(worlds->uploads.poses.copy_bytes()),worlds->uploads.prepared_worlds);
        if (authored_depth_deferred || worlds->pass.mixed_passes)
            std::fprintf(stderr,"[visual-authored-depth] source=%llu game_ns=%llu deferred=%u shared_passes=%u\n",
                static_cast<unsigned long long>(picture),static_cast<unsigned long long>(game_time_ns),
                authored_depth_deferred,worlds->pass.mixed_passes);
        std::fprintf(stderr,"[world-indirect] route=visual frame=%llu candidates=%u buckets=%u dispatches=%u count=%u\n",
            static_cast<unsigned long long>(picture),worlds->pass.indirect_candidates,worlds->pass.indirect_buckets,
            worlds->pass.indirect_dispatches,unsigned(g_gpu.world_indirect_count));
        worlds->pass.binding_audit.trace("visual",picture);
    }
    if (!source_raster) {
        canvas_replay_params.flush();
        field_params.flush();
        flush_world_parameters();
    }
    geometry_reads.finish();
    return true;
} catch (const std::exception &error) {
    char detail[768];
    std::snprintf(detail,sizeof detail,
        "Visual scene recording failed: %s (source=%llu epoch=%llu layout=%llu target=%llu "
        "scene=%ux%u x%g output=%ux%u x%g sample_ns=%lld actions=%zu physical=%u)",
        error.what(),static_cast<unsigned long long>(picture),static_cast<unsigned long long>(continuity),
        static_cast<unsigned long long>(output.layout().generation),static_cast<unsigned long long>(output.generation()),
        width,height,double(projection),output.layout().width,output.layout().height,double(output.views().x_scale),
        static_cast<long long>(game_time_ns),actions.size(),unsigned(physical!=nullptr));
    throw std::runtime_error(detail);
}

// Copy the raw/float representation of one completed output. A depth-only
// reader deliberately supplies no color pair; the exact raw history and
// lazy D32-only cases use the same authority rules as a paired import.
static void copy_recorded_source_depth(At1VkEncoder encoder,const OwnedScene::TargetPaint &paint,
        const ::at1::vulkan_scene::VisualTarget &submitted,SceneDepth &target,
        At1VkTexture destination,At1VkTexture color_from=nullptr,At1VkTexture color_to=nullptr) {
    auto &depth=*paint.planes->depth_owner;
    const auto width=submitted.layout().width,height=submitted.layout().height;
    // A canceled first reader may have allocated this image without
    // submitting its contents. Retry that initial representation before
    // copying it; ordinary resident dirty exports stay deferred below.
    if(depth.integer)depth.materialize_integer(encoder,width,height,submitted.depth());
    if(target.integer)
        target.materialize_integer(encoder,width,height,destination);
    // A canonical result is complete in D32 even if nobody requested
    // its raw representation. Independent raw history still transfers
    // its own bytes, including values not representable by that D32.
    const bool derive=!depth.integer && depth.raster_supplies_integer();
    const auto uniform=!derive && !depth.integer ? depth.deferred_integer_clear : std::nullopt;
    if(!derive && !uniform && !depth.integer)depth.ensure_integer(encoder,width,height,submitted.depth());
    const bool copy_raw=!derive && !uniform;
    if((uniform || copy_raw) && !target.allocate_integer(width,height,0,encoder))
        throw std::runtime_error("Cannot allocate imported exact depth");
    copy_seed_attachments(encoder,{width,height,1},{{{color_from,color_to},
        {copy_raw ? depth.integer : nullptr,copy_raw ? target.integer : nullptr},
        {submitted.depth(),destination}}});
    if(uniform) {
        // This scalar is independent of fractional D32. Initialize the
        // destination directly; the submitted source remains virtual and
        // reusable even if this reader's command buffer is abandoned.
        if (!clear_depth_planes(encoder,target.integer,nullptr,*uniform))
            throw std::runtime_error("Cannot import independent uniform depth");
    }
    target.adopt_copied_depth(depth);
    if(derive) {
        target.authority=DepthAuthority::raster;
        target.reset_dirty_integer();
    }
}

// A still-pending color and shared Z may be read together or separately.
// Probe one submitted paint for precisely the attachments requested. A miss
// leaves its numerical observation available to the actual recorder.
static bool restore_source(At1VkEncoder encoder,const OwnedScene &scene,SceneDepth *depth,
        const ::at1::vulkan_scene::VisualTarget *output,OwnedScene::SourcePaint *color,
        const OwnedScene::Execution *execution) {
    const auto *previous=&scene;
    auto submitted=scene.paint_owner.submitted_output.lock();
    if (!submitted && scene.fixed_publication) {
        previous=scene.fixed_publication.get();
        submitted=previous->paint_owner.submitted_output.lock();
    }
    const auto layout=output ? output->layout() :
        ::at1::vulkan_scene::VisualLayout{scene.layout_generation,scene.width,scene.height};
    const auto projection=output ? output->views().x_scale : scene.projection;
    const auto transferable=[](At1VkTexture from,At1VkTexture to) {
        return to && from!=to && (at1VkTextureGetUsage(from)&At1VkTextureUsage_TransferSrc);
    };
    const auto floating=output ? output->depth() : depth->texture;
    if (!submitted || tail_trace::includes(scene.picture) || layout!=submitted->layout() ||
        projection!=submitted->views().x_scale ||
        (output && !transferable(submitted->color(),output->color())) ||
        (depth && !transferable(submitted->depth(),floating)))return false;
    const auto *paint=previous->paint_for(*submitted);
    if (!paint || (depth && !paint->planes))return false;
    const auto sample=scene.match_paint(*previous,*submitted,scene.source_time_ns,true,execution);
    if (!sample)return false;
    if (depth) {
        copy_recorded_source_depth(encoder,*paint,*submitted,*depth,floating,
            output ? submitted->color() : nullptr,output ? output->color() : nullptr);
        if (!output)return true;
    } else copy_seed_attachments(encoder,{scene.width,scene.height,1},{{{submitted->color(),output->color()}}});
    // The slot can now be overwritten. Keep just the evidence that describes
    // the copied pixels, independent of its bindings and damage history.
    auto copy=std::make_unique<OwnedScene::TargetPaint>();
    copy->sample=*sample;copy->time=paint->time;copy->seed=paint->seed;
    copy->canvases=paint->canvases;copy->worlds=paint->worlds;copy->effects=paint->effects;
    if (!scene.paint_owner.lifetime) scene.paint_owner.lifetime=std::make_shared<const unsigned char>(0);
    copy->lifetime=scene.paint_owner.lifetime;copy->submitted=copy->reusable=true;
    output->recording=std::move(copy);
    color->content=sample->content;
    color->raster_current=scene.geometry->raster_only;
    return true;
}

static auto source_output(const OwnedScene &scene,const Gen &surface) {
    return ::at1::vulkan_scene::VisualTarget::retain(
        {scene.layout_generation,std::uint32_t(surface.w),std::uint32_t(surface.h)},
        surface.id,surface.color,surface.depth,0xffffffu,surface.x_scale);
}

static void paint_source_bank(At1VkEncoder encoder,Gen &surface,bool observed,bool depth_requested) {
    const auto scene=surface.pending_visual;
    if (!scene)throw std::runtime_error("Missing visual surface owner");
    surface.checkpoint_color={};
    LV.encoded_work=true;
    scene->prepare_source();
    auto output=source_output(*scene,surface);
    // A stream consisting entirely of static Screen draws has one bounds
    // entry per action. A World, source snapshot or timed event must replay
    // from its authored seed, as must a gather wave spanning the boundary.
    const bool raster=scene->geometry->bounds.size()==scene->actions.size() && scene->geometry->fields.empty();
    const auto prior=std::exchange(LV.applied_raster,{});
    std::optional<std::size_t> applied;
    const bool owns_depth=surface.depth_owner->pending_recipe==scene;
    const bool owns_tuple=owns_depth || !scene->uses_shared_source_depth();
    const bool seed_current=owns_tuple && prior.matches(encoder,surface) && prior.contains_seed(*scene);
    if (owns_tuple && raster && !prior.captured_seed && prior.matches(encoder,surface)) {
        if (prior.scene==scene.get()) applied=prior.draws;
        else if (!prior.scene && !scene->seed && scene->clear==std::array<std::uint8_t,4>{}) applied=0;
    }
    // Restore and replay are alternatives for the same source demand.
    // Keep every numerical operand already inspected by a failed probe.
    std::optional<OwnedScene::Execution> observation;
    if(!scene->geometry->raster_only)observation.emplace(*scene,scene->source_time_ns,true);
    const auto *execution=observation ? &*observation : nullptr;
    bool published_depth=depth_requested && owns_depth;
    if (!restore_source(encoder,*scene,published_depth ? surface.depth_owner.get() : nullptr,
                        output.get(),&surface.source_paint,execution)) {
        // The superseded color owns a complete clear/seed. Its original Z is
        // an intermediate for that color, not the current shared depth value.
        auto &target=owns_tuple ? surface : private_source_planes(encoder,surface);
        if (!owns_tuple)output=source_output(*scene,target);
        if (!scene->record(scene->source_time_ns,encoder,*output,&target,applied,nullptr,
                &surface.source_paint,nullptr,seed_current,execution))
            throw std::runtime_error("Native visual surface materialization failed");
        // A necessary color replay already computes the producer's depth.
        // Coalesce those real writes; a color-only image copy does not do so.
        published_depth=owns_depth;
    }
    surface.source_paint.scene=scene;
    if (scene->reusable_recording(*output)) surface.source_paint.recording=output;
    // A source reader can also follow the display seal in the same command
    // buffer. Its color lease keeps these exact pixels through presentation.
    if (auto &sealed=LV.sealed_motion; sealed && sealed->scene==scene &&
        sealed->target->color()==surface.color && sealed->target->generation()==surface.id) {
        sealed->source_pixels_current=surface.source_paint.raster_current;
        sealed->source_content=surface.source_paint.content;
        sealed->source_recording=surface.source_paint.recording;
    }
    surface.backdrop_pixels={};
    if (published_depth) {
        surface.depth_owner->backdrop_depth_clear=has_clear_only(surface);
        surface.depth_owner->clear_pending();
    }
    if (observed && raster && (published_depth || !scene->uses_shared_source_depth()))
        LV.applied_raster={encoder,surface,scene.get(),scene->actions.size()};
    surface.discard_deferred();
}

void materialize_visual_surface(At1VkEncoder encoder,Gen &surface,bool observed) {
    if (surface.visual_dirty)paint_source_bank(encoder,surface,observed,false);
}

void materialize_shared_depth(At1VkEncoder encoder,SceneDepth &depth) {
    const auto scene=depth.pending_recipe;
    if (!scene)return;
    if (!scene->seed && scene->actions.empty()) {
        // An empty recipe defines Z=0 without inspecting any color lane.
        // Keep its color lazy and avoid a private RGBA allocation after RGB24.
        if (!clear_depth_planes(encoder,depth.integer,depth.texture,0,{},sv("pending source depth clear")))
            throw std::runtime_error("Cannot clear pending source depth");
        LV.encoded_work=true;LV.applied_raster={};
        depth.native_clear();depth.backdrop_depth_clear=true;depth.clear_pending();
        return;
    }
    if (auto *color=depth.pending_color; color && color->visual_dirty && color->pending_visual==scene) {
        paint_source_bank(encoder,*color,false,true);
        return;
    }
    // The color may already have been copied, overwritten or retired. A
    // completed visual output can still own the exact requested Z. Reuse it
    // without allocating, copying or rasterizing an unused RGBA plane.
    scene->prepare_source();
    std::optional<OwnedScene::Execution> observation;
    if(!scene->geometry->raster_only)observation.emplace(*scene,scene->source_time_ns,true);
    const auto *execution=observation ? &*observation : nullptr;
    LV.applied_raster={};
    if (restore_source(encoder,*scene,&depth,nullptr,nullptr,execution)) {
        depth.clear_pending();
        return;
    }
    // Only a missing or mismatched output requires a private RGBA replay.
    auto &storage=private_source_color(encoder,*scene);
    Gen target;
    target.w=scene->width;target.h=scene->height;
    target.logical_w=scene->logical_w;target.logical_h=scene->logical_h;target.scale=scene->scale;
    target.x_scale=scene->projection;target.widescreen=scene->projection<1.f;
    target.id=storage.id;target.color=storage.color;target.depth=depth.texture;
    // The caller owns depth throughout this synchronous recording. Neither
    // the temporary Gen nor a recorded image lease retains this alias.
    target.depth_owner=std::shared_ptr<SceneDepth>(std::shared_ptr<SceneDepth>{},&depth);
    const auto output=source_output(*scene,target);
    LV.encoded_work=true;
    // The transient color has no reader or publication. Record directly
    // without building paint receipts for the discarded RGBA attachment.
    if (!scene->record(scene->source_time_ns,encoder,*output,&target,{},nullptr,nullptr,nullptr,false,execution))
        throw std::runtime_error("Native depth materialization failed");
    depth.backdrop_depth_clear=false;
    depth.clear_pending();
}
} // namespace live
} // namespace ps2::renderer::gpu::hw
