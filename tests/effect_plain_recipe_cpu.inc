// The reference below executes the pinned retail dispatcher and the complete
// 0x1799b0 surface author. Its read-only feed observes original calls/writers;
// the candidate starts with the effect and actor snapshots before that work.
static void equal_plain_group(const model::Group &candidate,const model::Group &reference) {
    assert(candidate.surfaces.size()==reference.surfaces.size());
    for (std::size_t i=0;i<candidate.surfaces.size();++i) {
        assert(candidate.surfaces[i].clip==reference.surfaces[i].clip);
        assert(candidate.surfaces[i].encoding==reference.surfaces[i].encoding);
    }
    assert(candidate.images.size()==reference.images.size());
    for (std::size_t i=0;i<candidate.images.size();++i) {
        assert(candidate.images[i].ordinal==reference.images[i].ordinal);
        const auto &a=std::get<model::Image::Indexed>(candidate.images[i].pixels);
        const auto &b=std::get<model::Image::Indexed>(reference.images[i].pixels);
        assert(a && b && a->palette==b->palette && a->indices==b->indices);
        if (candidate.images[i].sampling!=reference.images[i].sampling ||
            candidate.images[i].linear!=reference.images[i].linear ||
            candidate.images[i].address!=reference.images[i].address ||
            candidate.images[i].precision!=reference.images[i].precision) {
            const auto &a=candidate.images[i],&b=reference.images[i];
            std::fprintf(stderr,"image policy mode=%u flags=%llx candidate=%u/%u/%u/%u reference=%u/%u/%u/%u\n",
                ps2::ld32(0x18000+20),static_cast<unsigned long long>(ps2::ld64(0x18000+256)),
                unsigned(a.sampling),unsigned(a.linear),unsigned(a.address),unsigned(a.precision),
                unsigned(b.sampling),unsigned(b.linear),unsigned(b.address),unsigned(b.precision));
            std::abort();
        }
    }
    assert(candidate.passes.size()==reference.passes.size());
    const auto vertex=[](const model::SpriteVertex &a,const model::SpriteVertex &b,bool culled) {
        assert(a.u16==b.u16 && a.v16==b.v16);
        if (!culled) assert(a.x16==b.x16 && a.y16==b.y16 && a.z==b.z);
    };
    for (std::size_t i=0;i<candidate.passes.size();++i) {
        const auto &a=candidate.passes[i], &b=reference.passes[i];
        assert(a.index()==b.index());
        if (const auto *clear=std::get_if<model::Clear>(&a)) {
            const auto &other=std::get<model::Clear>(b);
            assert(clear->target==other.target && clear->rgba==other.rgba);
        } else if (const auto *paint=std::get_if<model::HseDraw>(&a)) {
            const auto &other=std::get<model::HseDraw>(b);
            assert(paint->target==other.target && paint->material==other.material);
            assert(paint->depth==other.depth && paint->color_mask==other.color_mask);
            assert(paint->pose.duration==other.pose.duration && paint->pose.parts.size()==other.pose.parts.size());
            assert(paint->pose.cel_count==other.pose.cel_count && paint->pose.group==other.pose.group &&
                   paint->pose.x==other.pose.x && paint->pose.y==other.pose.y);
            for (std::size_t j=0;j<paint->pose.parts.size();++j) {
                const auto &x=paint->pose.parts[j], &y=other.pose.parts[j];
                assert(x.offset==y.offset && x.flags==y.flags && x.size_flags==y.size_flags && x.image==y.image);
                assert(x.u==y.u && x.v==y.v && x.width==y.width && x.height==y.height && x.rotation==y.rotation);
                assert(x.x==y.x && x.y==y.y && x.x_scale==y.x_scale && x.y_scale==y.y_scale);
            }
            assert(paint->transform.origin.x16==other.transform.origin.x16);
            assert(paint->transform.origin.y16==other.transform.origin.y16);
            assert(paint->transform.x_scale==other.transform.x_scale && paint->transform.y_scale==other.transform.y_scale);
            assert(paint->transform.rotation==other.transform.rotation && paint->transform.flip_x==other.transform.flip_x &&
                   paint->transform.flip_y==other.transform.flip_y);
        } else {
            const auto &draw=std::get<model::SurfaceDraw>(a), &other=std::get<model::SurfaceDraw>(b);
            assert(draw.source==other.source && draw.target==other.target);
            assert(draw.material==other.material && draw.scissor==other.scissor);
            assert(draw.linear==other.linear && draw.address==other.address);
            assert(!draw.wave && !other.wave);
            assert(draw.sprites.size()==other.sprites.size() && draw.quads.size()==other.quads.size());
            for (std::size_t j=0;j<draw.sprites.size();++j) {
                const auto &x=draw.sprites[j], &y=other.sprites[j];
                assert(x.culled==y.culled);
                for (unsigned k=0;k<2;++k) vertex(x.vertices[k],y.vertices[k],x.culled);
            }
            for (std::size_t j=0;j<draw.quads.size();++j) {
                const auto &x=draw.quads[j], &y=other.quads[j];
                assert(x.culled==y.culled);
                for (unsigned k=0;k<4;++k) vertex(x.vertices[k],y.vertices[k],x.culled);
            }
        }
    }
}

static void plain_retail_test(Resources &res,recipe::Source src,
                             ps2::at1_native_effect_assets::Session &session) {
    using namespace ps2;
    constexpr unsigned owner=0x18000, actor=0x13000, gp=0x40000, sp=0x1000000, buffer=0x200000;
    // The real source opacity shadow is a required binding input. The
    // declared TIM policy (clear=0, all nonzero texels=opaque) matches it.
    st32(0xc26520,128); st32(0xc26524,128); st32(0xc26528,1);
    st32(0xc26520+40,0); st16(gen::queue+60,0);
    src.scene_encoding=model::Surface::Encoding::rgba8_alpha128;
    unsigned cases=0, visible=0, empty=0, culled=0;
    for (const std::uint32_t mode:{0u,6u,7u})
    for (const unsigned flags:{0x100u,0x500u,0x700u,0x1700u,0x4500u})
    for (const std::uint8_t alpha:{0,1,63,83,127})
    for (const bool scene_output:{false,true})
    for (const std::uint32_t actor_flags:{1u,0x21u})
    for (const std::int32_t phase:{0,17}) {
        Snapshot input;
        put(input.effect,20,mode);
        put(input.effect,36,phase);
        put(input.effect,256,std::uint64_t{0x1000000000000017}|flags);
        put(input.actor,119,alpha);
        put(input.actor,148,actor_flags);
        src.scene_output=scene_output;
        (*src.projection)[3][0]=flags==0x1700 ? 1000.f : 2048.f;
        std::memcpy(g_ram+owner,input.effect.data(),input.effect.size());
        std::memcpy(g_ram+actor,input.actor.data(),input.actor.size());
        const auto state=recipe::read_plain(input.effect,input.actor);
        assert(state);
        const auto plan=recipe::plan_plain(*state,src.scene_output);
        const auto compiled=recipe::compile_plain(*state,src);
        if (!scene_output) {
            assert(plan && !compiled);
            assert(std::memcmp(g_ram+owner,input.effect.data(),input.effect.size())==0);
            assert(std::memcmp(g_ram+actor,input.actor.data(),input.actor.size())==0);
            continue;
        }
        if ((flags&0x400) && alpha && !(actor_flags&0x20)) {
            assert(plan && !compiled); // the screen-space author is not the admitted projected owner
            continue;
        }
        if (!plan || !compiled) {
            std::fprintf(stderr,"plain unexpectedly refused mode=%u flags=%x alpha=%u scene=%u actorflags=%x phase=%d\n",
                         mode,flags,unsigned(alpha),unsigned(scene_output),actor_flags,phase);
            std::abort();
        }
        assert(std::memcmp(g_ram+owner,input.effect.data(),input.effect.size())==0);
        assert(std::memcmp(g_ram+actor,input.actor.data(),input.actor.size())==0);
        st32(gen::queue,buffer); st32(gen::queue+48,0); st32(0xd01850,gen::queue);
        st8(gp-26616,scene_output); st8(gp-26615,flags&0x200 ? 1 : 0);
        st16(gp-26614,256); st16(gp-26612,256); st8(gp-26610,8); st8(gp-26609,8);
        st16(gp-26608,1); st16(gp-26606,31); st16(gp-26604,19); st16(gp-26602,610); st16(gp-26600,411);
        Cpu c{}; c.budget=1000000;
        std::memcpy(c.vu0.vf+20,&*src.projection,sizeof(*src.projection));
        c.vu0.vf[0].w[3]=std::bit_cast<std::uint32_t>(1.f);
        set32(c.r[4],owner); set32(c.r[16],owner); set32(c.r[29],sp); set32(c.r[28],gp); set32(c.r[31],0x130448);
        if (flags&0x400) {
            auto source_call=c;
            set32(source_call.r[4],actor); set32(source_call.r[5],1);
            set32(source_call.r[7],std::bit_cast<std::uint32_t>(phase)); set32(source_call.r[29],sp-16);
            st64(sp-8,0x130448);
            const auto bound=at1_effect_recipe_binding::bind_plain(source_call,{src.scene,src.scissor},session);
            assert(bound.value);
            equal_plain_group(bound.value->group,*compiled);
            auto wrong=source_call; set32(wrong.r[4],owner);
            assert(at1_effect_recipe_binding::bind_plain(wrong,{src.scene,src.scissor},session).refusal==
                   at1_effect_recipe_binding::Refusal::call);
            if (alpha && mode==0 && flags==0x500 && phase==17) {
                at1_native_effect_assets::Session missing;
                assert(!at1_effect_recipe_binding::bind_plain(source_call,{src.scene,src.scissor},missing).value);
            }
            if (alpha==83 && mode==0 && flags==0x500 && phase==17) {
                for (const auto [offset,expected]:{std::pair{0u,128u},std::pair{4u,128u},std::pair{8u,1u}}) {
                    st32(0xc26520+offset,0);
                    assert(!at1_effect_recipe_binding::bind_plain(source_call,{src.scene,src.scissor},session).value);
                    st32(0xc26520+offset,expected);
                }
            }
            assert(std::memcmp(g_ram+owner,input.effect.data(),input.effect.size())==0);
            assert(std::memcmp(g_ram+actor,input.actor.data(),input.actor.size())==0);
        }
        struct Output { Resources *resources; std::optional<model::Group> group; } observed{&res,{}};
        {
            at1_effect_author::ScopedCapture witness({&observed,
                [](void *p,std::uint16_t ordinal) noexcept -> std::shared_ptr<const hse::IndexedImage> {
                    assert(ordinal==11); return static_cast<Output*>(p)->resources->atlas;
                },
                [](void *p,model::Group &&group) noexcept { static_cast<Output*>(p)->group=std::move(group); }});
            gen::unit_001F(c,183,0);
        }
        assert(c.pc==0x130448 && c.r[29].w[0]==sp);
        auto expected=input.effect;
        if (plan->publish_middle_alpha) put(expected,256,*plan->publish_middle_alpha);
        assert(std::memcmp(g_ram+owner,expected.data(),expected.size())==0);
        assert(std::memcmp(g_ram+actor,input.actor.data(),input.actor.size())==0);
        ++cases;
        if (compiled->passes.empty()) { assert(!observed.group); ++empty; continue; }
        if (!observed.group) {
            std::fprintf(stderr,"missing plain reference mode=%u flags=%x alpha=%u scene=%u actorflags=%x phase=%d\n",
                         mode,flags,unsigned(alpha),unsigned(scene_output),actor_flags,phase);
            std::abort();
        }
        equal_plain_group(*compiled,*observed.group);
#ifdef AT1_PLAIN_FAMILY_WGPU
        at1_wave_family_wgpu_compare(*observed.group,*compiled,mode,0);
#endif
        for (const auto &pass:compiled->passes) if (const auto *draw=std::get_if<model::SurfaceDraw>(&pass))
            for (const auto &sprite:draw->sprites) { if (sprite.culled) ++culled; else ++visible; }
    }
    // The source's alpha-128 direct-HSE branch also needs the context matrix.
    // Without that input it must refuse before committing a partial group.
    for (const std::uint32_t mode:{0u,6u,7u}) {
        Snapshot input; put(input.effect,20,mode); put(input.actor,119,std::uint8_t{128});
        auto state=recipe::read_plain(input.effect,input.actor); assert(state);
        assert(!recipe::compile_plain(*state,src));
        if (mode!=0) {
            put(input.actor,119,std::uint8_t{83}); put(input.effect,256,std::uint64_t{0x2500});
            state=recipe::read_plain(input.effect,input.actor); assert(state);
            const auto plan=recipe::plan_plain(*state,true); assert(plan && plan->force_live_alpha==128);
            assert(!recipe::compile_plain(*state,src));
        }
    }
    assert(cases && visible && empty && culled);
    std::printf("plain retail dispatcher differential: %u cases, %u visible sprites, %u culled, %u empty\n",
                cases,visible,culled,empty);

    unsigned layered_cases=0;
    for (const std::uint32_t mode:{1u,2u,8u,9u,10u,11u,13u,14u,15u,16u,33u,34u,35u})
    for (const std::uint32_t subtype:{2u,15u})
    for (const unsigned flags:{0x100u,0x500u,0x700u,0x1700u,0x4500u})
    for (const std::uint32_t blend:{1u,3u}) {
        Snapshot input;
        put(input.effect,20,mode); put(input.effect,24,subtype); put(input.effect,40,blend);
        put(input.effect,256,std::uint64_t{0x1000000000000017}|flags);
        put(input.effect,88,std::int32_t{-17});
        input.effect[184]=91; input.effect[185]=23; input.effect[186]=137;
#ifdef AT1_PLAIN_FAMILY_WGPU
        // Keep all retained source layers visibly active, including the two
        // survivors after the subtype-15 negative-phase filter. This makes
        // original order and material semantics observable in pixel readback.
        // Matching outer scales also makes the independently authored
        // generations overlap the tinted middle instead of commuting.
        input.effect[45]=80; input.effect[46]=59; input.effect[47]=113;
        for (unsigned i=0;i<3;++i) {
            put(input.effect,120+4*i,1.f);
            put(input.effect,152+4*i,1.f);
        }
#endif
        src.scene_output=true; (*src.projection)[3][0]=2048.f;
        std::memcpy(g_ram+owner,input.effect.data(),input.effect.size());
        std::memcpy(g_ram+actor,input.actor.data(),input.actor.size());
        const auto state=recipe::read_layered(input.effect,input.actor); assert(state);
        const auto plan=recipe::plan_layered(*state,true); assert(plan);
        const auto compiled=recipe::compile_layered(*state,src);
        if (!compiled) {
            std::fprintf(stderr,"layered refusal mode=%u subtype=%u flags=%x blend=%u\n",mode,subtype,flags,blend);
            std::abort();
        }
        st32(gen::queue,buffer); st32(gen::queue+48,0); st32(0xd01850,gen::queue);
        st8(gp-26616,1); st8(gp-26615,flags&0x200 ? 1 : 0);
        st16(gp-26614,256); st16(gp-26612,256); st8(gp-26610,8); st8(gp-26609,8);
        st16(gp-26608,1); st16(gp-26606,31); st16(gp-26604,19); st16(gp-26602,610); st16(gp-26600,411);
        Cpu c{}; c.budget=1000000;
        std::memcpy(c.vu0.vf+20,&*src.projection,sizeof(*src.projection));
        c.vu0.vf[0].w[3]=std::bit_cast<std::uint32_t>(1.f);
        set32(c.r[4],owner); set32(c.r[16],owner); set32(c.r[29],sp); set32(c.r[28],gp); set32(c.r[31],0x130448);
        auto source_call=c;
        set32(source_call.r[29],sp-16); st64(sp-8,0x130448);
        const auto bound=at1_effect_recipe_binding::bind_layered(source_call,{src.scene,src.scissor},session);
        assert(bound.value);
        equal_plain_group(bound.value->group,*compiled);
        if (mode==1 && subtype==2 && flags==0x500 && blend==1) {
            for (const auto [offset,expected]:{std::pair{0u,128u},std::pair{4u,128u},std::pair{8u,1u}}) {
                st32(0xc26520+offset,0);
                assert(!at1_effect_recipe_binding::bind_layered(source_call,{src.scene,src.scissor},session).value);
                st32(0xc26520+offset,expected);
            }
        }
        assert(std::memcmp(g_ram+owner,input.effect.data(),input.effect.size())==0);
        assert(std::memcmp(g_ram+actor,input.actor.data(),input.actor.size())==0);
        struct Output { Resources *resources; std::optional<model::Group> group; } observed{&res,{}};
        {
            at1_effect_author::ScopedCapture witness({&observed,
                [](void *p,std::uint16_t ordinal) noexcept -> std::shared_ptr<const hse::IndexedImage> {
                    assert(ordinal==11); return static_cast<Output*>(p)->resources->atlas;
                },
                [](void *p,model::Group &&group) noexcept { static_cast<Output*>(p)->group=std::move(group); }});
            gen::unit_001F(c,183,0);
        }
        assert(c.pc==0x130448 && c.r[29].w[0]==sp);
        auto expected=input.effect;
        if (plan->publish_middle_alpha) put(expected,256,*plan->publish_middle_alpha);
        assert(std::memcmp(g_ram+owner,expected.data(),expected.size())==0);
        assert(std::memcmp(g_ram+actor,input.actor.data(),input.actor.size())==0);
        if (compiled->passes.empty()) { assert(!observed.group); continue; }
        if (!observed.group) {
            std::fprintf(stderr,"missing layered reference mode=%u subtype=%u flags=%x blend=%u\n",mode,subtype,flags,blend);
            std::abort();
        }
        equal_plain_group(*compiled,*observed.group);
#ifdef AT1_PLAIN_FAMILY_WGPU
        if (((mode==1 && subtype==2) || (mode==13 && subtype==15)) && (flags==0x500 || flags==0x700))
            at1_wave_family_wgpu_compare(*observed.group,*compiled,mode,subtype);
#endif
        ++layered_cases;
    }
    assert(layered_cases);
    std::printf("layered retail dispatcher differential: %u source graphs\n",layered_cases);

    // Admission must distinguish the wrapper's whole-word texture function
    // from the low actor blend byte, and preserve unsupported palette rows
    // while faded scratch parts use the explicit five-bit surface contract.
    Snapshot guarded;
    put(guarded.effect,20,1u); put(guarded.effect,40,1u);
    src.scene_output=true;
    const auto guarded_input=recipe::read_layered(guarded.effect,guarded.actor);
    assert(guarded_input && recipe::compile_layered(*guarded_input,src));
    for (const auto blend:{2u,0x103u}) {
        auto bad=*guarded_input;
        bad.blend_word=blend; bad.blend=static_cast<std::uint8_t>(blend);
        assert(!recipe::compile_layered(bad,src));
    }
    auto bad=*guarded_input; bad.actor.material.alpha_test=1;
    assert(!recipe::compile_layered(bad,src));
    const auto original_resource=res.bytes;
    put(res.bytes,48+28+20,8u); // the selected cel's first part has a source fade
    const auto faded=recipe::compile_layered(*guarded_input,src);
    assert(faded && faded->surfaces[1].encoding==model::Surface::Encoding::rgb5a1);
    assert(faded->images[0].precision==model::Image::Precision::rgb5 &&
           faded->images[0].sampling==model::Image::Sampling::straight_coverage);
    res.bytes=original_resource;
    // The produced mask owns overlapping parts; a conservative geometric
    // overlap refusal would reject an ordinary valid HSE composition.
    res.bytes[44]=2; res.bytes[45]=0;
    auto overlap=*guarded_input; overlap.actor.cel=0;
    const auto accepted=recipe::compile_layered(overlap,src);
    assert(accepted);
    const auto &paint=std::get<model::HseDraw>(accepted->passes[1]);
    assert(paint.pose.parts.size()==2 && paint.material.blend==model::Material::Blend::source_over_replace_alpha);
    res.bytes=original_resource;
}
