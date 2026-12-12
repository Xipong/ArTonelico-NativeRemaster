// A physical nonzero-Z RGB24 overwrite erases masked Canvas pixels even
// though it cannot become the logical zero-depth clear used by later frames.
static void canvas_overwrite_planning() {
    using namespace live;
    const auto first_vertex=LV.vertices.size(),first_run=LV.runs.size(),first_setup=LV.setups.size();
    LV.setups.resize(first_setup+2*kHwSetup);
    LV.setups[first_setup+48]=37;
    for(unsigned n=0;n<2;++n) {
        LV.vertices.push_back({.r=35,.g=69,.b=103,.si=std::uint32_t(first_setup/kHwSetup+n)});
        auto &run=LV.runs.emplace_back();run.first_vertex=first_vertex+n;run.look.mask=7;
    }
    std::array<ScenePartyParam,1> params{};params[0][11]=1;
    for(bool physical:{false,true})for(bool later_canvas:{false,true})for(bool split:{false,true}) {
        Gen original,fork;
        auto saved=std::make_shared<SceneSurfaceValue>();saved->color={0x5d17395bu};
        std::array<LOp,6> ops{};
        ops[0].kind=LOp::SurfaceRestore;ops[0].g=&original;ops[0].surface=saved;ops[0].surface_layout.color=true;
        ops[1].kind=LOp::SceneCanvas;ops[1].g=&original;
        auto &overwrite=ops[2];overwrite.kind=LOp::Draw;overwrite.g=&original;
        overwrite.motion_seed=physical;overwrite.full_rgb_overwrite=true;overwrite.motion_epoch=LV.motion_epoch;
        overwrite.picture_layout=1;overwrite.run=first_run;
        ops[3].kind=LOp::SceneFork;ops[3].g=&fork;ops[3].src=&original;
        ops[4].kind=later_canvas ? LOp::SceneCanvas : LOp::Absorbed;ops[4].g=&fork;
        auto &clear=ops[5];clear=overwrite;clear.g=&fork;clear.motion_seed=true;clear.run=first_run+1;
        if(split) {
            resolve_uniform_clears(std::span(ops).first(3),~0u,params);
            resolve_uniform_clears(std::span(ops).subspan(3,2),~0u,params);
            resolve_uniform_clears(std::span(ops).last(1),~0u,params);
        } else resolve_uniform_clears(ops,~0u,params);
        need(!overwrite.motion_clear && clear.motion_clear.has_value(),"nonzero Z keeps its physical writer");
        need(clear.overwrite_canvas_bank==(!physical || later_canvas),
             "ordered overwrite planning consumes only physically replaced ink and keeps a later Canvas");
        need(original.masked_canvas_ink==!physical && !fork.masked_canvas_ink,
             "the fork inherits the planned ink frontier independently of later parent state");
    }
    // A drawless attachment clear survives a subsequent Z-only clear.
    // The following raster must still consult its own channel mask.
    Gen owner;
    std::array<LOp,3> writes{};
    for (auto &op:writes) op.g=&owner;
    writes[0].clear_color=true;
    writes[0].clear_rgba=0x9b3172a4u;
    writes[1].clear_depth=true;
    writes[2].after=1;
    writes[2].run=first_run;
    LV.runs[first_run].look.mask=15;
    resolve_uniform_clears(writes,0,params);
    need(owner.uniform_alpha==0x9b,"depth-only clear preserved the prior attachment alpha");
    resolve_uniform_clears(std::span(writes).last(1),1,params);
    need(!owner.uniform_alpha,"first alpha-writing raster consumed the uniform clear proof");
    LV.runs.resize(first_run);LV.vertices.resize(first_vertex);LV.setups.resize(first_setup);
}

void native_canvas_overwrite_pixels() {
    using namespace live;
    constexpr unsigned width=64,height=16,plane=width*height;
    constexpr unsigned background=0x5d17395bu,replaced=0x00315779u,cleared=0x00234567u;
    enum class Case { full, clipped, new_ink };
    for(const auto mode:{Case::full,Case::clipped,Case::new_ink}) {
        scene_reset(true);scene_surface_bindings({});scene_extent(width,height,width,height);
        auto state=gpu::state(0,PSMCT24,width,height);
        state.ctx[0].zbuf=0x80u|(std::uint64_t(PSMZ16S&15u)<<24);
        state.ctx[0].test=0x30000u;
        initialize_fixture_target(state);
        SceneSurfaceValue seed;
        seed.color_resource=fixture_color;seed.depth_resource=fixture_depth;
        seed.width=seed.logical_w=width;seed.height=seed.logical_h=height;seed.scale=seed.exact_float=1;
        seed.color.assign(plane,background);seed.integer.assign(plane,0);seed.depth.assign(plane,0);
        scene_restore_surface_values({std::move(seed)});
        initialize_fixture_target(state);
        gpu::wait_idle();
        const auto ink=[&] {
            at1::native_ui::Canvas label;
            label.x=3;label.y=4;label.width=label.height=8;
            label.visual_owner={at1::native_ui::VisualProducer::dialogue,7,0};
            label.rgba.assign(64,0x8068b429u);
            need(draw_native_ui(gpu::canvas_target(state.ctx[0]),label),"admit real masked Canvas ink");
            gpu::wait_idle();
            need(SC.target().gen->masked_canvas_ink,"masked Canvas publishes its color-bank obligation");
        };
        ink();
        {
            auto encoder=at1VkBeginEncoding(g_device);
            materialize_visual_surface(encoder,*SC.target().gen,true);
            const auto prior=pc_material_test::read_exact_planes(encoder,*SC.target().gen,width,height);
            need(prior.color[5*width+4]!=background && (prior.color[5*width+4]>>24)==(background>>24),
                 "the real Canvas changed RGB while preserving physical alpha");
        }
        const auto emit=[&](unsigned z,unsigned color,bool clipped) {
            auto draw=state;
            if(clipped)draw.ctx[0].scissor=(std::uint64_t(width-2)<<16)|(std::uint64_t(height-1)<<48);
            auto sprite=make_sprite({0,0,width,height},color);
            for(auto &vertex:sprite)vertex.z=z;
            queue_state(draw,sprite,0);
        };
        emit(37,replaced,mode==Case::clipped);
        need(LV.ops.back().kind==LOp::Draw &&
             (mode==Case::clipped || (LV.ops.back().motion_seed && LV.ops.back().full_rgb_overwrite)),
             "production admission certifies only the complete physical RGB24 writer");
        gpu::wait_idle();
        const bool remaining_ink=SC.target().gen->masked_canvas_ink;
        if(mode==Case::new_ink)ink();
        emit(0,cleared,false);
        need(scene_plan_until(~0u,{},std::chrono::steady_clock::time_point::max()),
             "plan the following zero-depth RGB24 clear");
        need(LV.ops.back().motion_clear.has_value(),"uniform-alpha RGB24 clear remains a logical scene owner");
        const bool physical_clear=LV.ops.back().overwrite_canvas_bank;
        measured_sprite_target=SC.target().gen->color;sprite_passes=0;
        gpu::wait_idle();
        measured_sprite_target=nullptr;
        const auto passes=sprite_passes;
        auto encoder=at1VkBeginEncoding(g_device);
        auto &surface=*SC.target().gen;
        materialize_visual_surface(encoder,surface,true);
        const auto result=pc_material_test::read_exact_planes(encoder,surface,width,height);
        for(unsigned i=0;i<plane;++i)
            need(result.color[i]==((background&0xff000000u)|cleared) && result.exact[i]==0 && result.depth[i]==0.f,
                 "nonzero overwrite followed by clear preserves every RGBA/R32/D32 sample");
        const bool required=mode!=Case::full;
        std::printf("CANVAS_PHYSICAL_OVERWRITE mode=%u remaining_ink=%u next_physical_clear=%u passes=%u pixels=exact\n",
            unsigned(mode),unsigned(remaining_ink),unsigned(physical_clear),passes);
        need((physical_clear==required && passes==unsigned(required)),
             "only surviving or newly painted Canvas ink requires the following physical clear");
    }
    canvas_overwrite_planning();
}
