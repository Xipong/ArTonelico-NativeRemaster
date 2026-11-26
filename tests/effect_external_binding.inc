void special_binding(Resources &resources,const Matrix &matrix) {
    namespace binding=ps2::at1_effect_recipe_binding;
    namespace assets=ps2::at1_native_effect_assets;
    auto in=input();install(in,resources.pose);
    st8(gp-26616,1);st32(0xc26520+56,0);
    constexpr unsigned registry=0xc265e0,arena=0x500000,allocations=0x500400;
    std::memset(g_ram+registry,0,32*20);
    st16(registry,0);st32(registry+4,descriptor);st32(registry+8,arena);st32(registry+12,allocations);st16(registry+16,1);
    std::memcpy(g_ram+asset,"HSE",3);st8(asset+3,1);st8(asset+4,1);st16(asset+8,1);
    st16(asset+14,resources.pose.duration);
    st8(descriptor,1);st8(descriptor+8,1);st32(descriptor+12,arena+516);st32(descriptor+16,arena+4);
    st32(allocations,asset);st8(arena+516,resources.pose.parts.size());st32(arena+4,asset+28);
    assets::Session session;
    std::vector<std::uint8_t> tim(66080);
    constexpr std::array<std::uint8_t,20> palette{16,0,0,0,9,0,0,0,12,2,0,0,0,0,0,0,0,1,1,0};
    constexpr std::array<std::uint8_t,12> image_header{12,0,1,0,0,0,0,0,128,0,0,1};
    std::copy(palette.begin(),palette.end(),tim.begin());std::copy(image_header.begin(),image_header.end(),tim.begin()+532);
    assert(session.acquire({17},tim) && session.acquire({817},tim));
    Cpu c{};set32(c.r[4],effect);set32(c.r[16],effect);set32(c.r[28],gp);set32(c.r[29],sp-16);set32(c.r[31],0x17f26c);
    st64(sp-8,0x1db8e8);std::memcpy(c.vu0.vf+20,&matrix,sizeof matrix);
    const binding::SceneClip chart{{1728*16,1824*16,640,448},model::Scissor{0,0,639,447}};
    const auto bind=[&] {return binding::bind_external(c,chart,session);};
    const auto bound=bind();
    if (!bound.value) std::fprintf(stderr,"external live binding refusal=%u\n",unsigned(bound.refusal));
    assert(bound.value && bound.value->effect_address==effect && bound.value->group.passes.size()==5);
    const auto &fan=std::get<model::SurfaceMesh>(bound.value->group.passes[3]);
    assert(fan.count==600 && fan.material.destination_alpha==model::Material::DestinationAlpha::always);
    for (const unsigned format:{0u,1u,2u,10u}) {
        st16(queue+60,format);const auto result=bind();assert(result.value);
        const auto expected=format==0 ? model::Surface::Encoding::rgba8_alpha128 :
            format==1 ? model::Surface::Encoding::rgb8 : model::Surface::Encoding::rgb5a1;
        assert(result.value->group.surfaces[0].encoding==expected);
    }
    st16(queue+60,2);
    st32(0xc26520+40,1);auto filtered=bind();assert(filtered.value);
    assert(std::get<model::SurfaceMesh>(filtered.value->group.passes[3]).linear);
    st32(0xc26520+40,0);
    st32(gp-32084,1);st32(gp-32080,1);auto dated=bind();assert(dated.value);
    assert(std::get<model::SurfaceMesh>(dated.value->group.passes[3]).material.destination_alpha==model::Material::DestinationAlpha::one);
    st32(gp-32084,0);st32(gp-32080,0);
    st16(gp-26608,1);st16(gp-26606,20);st16(gp-26604,10);st16(gp-26602,600);st16(gp-26600,400);
    st32(gp-32076,100);st32(gp-32072,50);st32(gp-32068,500);st32(gp-32064,350);
    const auto clipped=bind();assert(clipped.value);
    const auto &final=std::get<model::SurfaceDraw>(clipped.value->group.passes.back());
    assert(final.scissor && final.scissor->left==100 && final.scissor->top==50 && final.scissor->right==500 && final.scissor->bottom==350);
    assert(std::get<model::SurfaceMesh>(clipped.value->group.passes[3]).scissor->left==0);
    st32(gp-32076,65536);assert(bind().refusal==binding::Refusal::scene);
    st16(gp-26608,0);st32(gp-32076,0);st32(gp-32072,0);st32(gp-32068,639);st32(gp-32064,447);
    using Refusal=binding::Refusal;
    st32(0xc26520+40,2);assert(bind().refusal==Refusal::material_state);st32(0xc26520+40,0);
    st32(0xc26520+60,1);assert(bind().refusal==Refusal::material_state);st32(0xc26520+60,0);
    st32(0xc26520+44,3);assert(bind().refusal==Refusal::material_state);st32(0xc26520+44,1);
    st32(object+40,queue+320);assert(bind().refusal==Refusal::external);st32(object+40,queue);
    st32(object+56,kRamSize-8);assert(bind().refusal==Refusal::external);st32(object+56,points);
    st32(preset,201);assert(bind().refusal==Refusal::external);st32(preset,200);
    st32(registry+4,descriptor+16);assert(bind().refusal==Refusal::hse_owner);st32(registry+4,descriptor);
    set32(c.r[31],0x17f25c);assert(bind().refusal==Refusal::call);set32(c.r[31],0x17f26c);
    st64(sp-8,0x1db770);assert(bind().refusal==Refusal::call);st64(sp-8,0x1db8e8);
    st32(actor+148,0);assert(bind().value);
    const auto depth=ld32(0xa782dc);st32(0xa782dc,0);assert(bind().refusal==Refusal::projection);st32(0xa782dc,depth);st32(actor+148,32);
    session.release({17});assert(bind().refusal==Refusal::image);
    assert(std::get<model::Image::Indexed>(bound.value->group.images.front().pixels));
    assert(session.acquire({17},tim));

    // The second new source owner uses the same authenticated resource and
    // context binding, with its own image/offset ABI and completion boundary.
    st32(effect+20,37);st32(effect+88,817);st32(effect+92,255);st32(effect+96,511);set32(c.r[31],0x17f25c);
    const auto offset=[&] {return binding::bind_offset(c,chart,session);};
    const auto overlay=offset();assert(overlay.value && overlay.value->group.passes.size()==4);
    assert(std::get<model::ImageQuad>(overlay.value->group.passes[2]).material.destination_alpha==model::Material::DestinationAlpha::one);
    st32(effect+88,0x1055);assert(!offset().value);st32(effect+88,817);
    session.release({817});assert(offset().refusal==Refusal::image);
    st8(actor+119,0);assert(offset().value && offset().value->group.passes.empty());
    st8(actor+119,128);assert(session.acquire({817},tim));

    st32(effect+20,36);set32(c.r[31],0x17f26c);st32(object+12,0);
    session.release({17});const auto expired=bind();assert(expired.value && expired.value->group.passes.size()==2);
    assert(ld32(object+56)==points && ld32(object+12)==0); // planning never performs source writes
    std::printf("external/offset live binding: source ABI, resource leases, sampler, formats, DATE, scissor, expiry and refusal witnesses\n");
}
