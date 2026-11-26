#ifdef AT1_EXTERNAL_VULKAN
void external_pixel_sources(const Matrix &base,const char *artifacts,bool render) {
    Resources resources;
    resources.pose={1,0,1,0,-128,{{28,0,0,17,0,0,256,256,0,0,0,4096,4096}}};
    resources.image->palette[7]=0x801f;resources.image->palette[8]=0x7c00;
    for (unsigned y=0;y<256;++y) for (unsigned x=0;x<256;++x)
        resources.image->indices[y*256+x]=((x/8+y/8)%5) ? 7+((x/16+y/16)&1) : 0;
    auto matrix=base;matrix[3][2]=4000;
    unsigned cases=0;
    const auto check=[&](unsigned format,bool linear,unsigned date,bool overlap) {
        auto in=input();in.actor.material.rgba={128,128,128,128};
        in.state.alpha=((format+unsigned(linear)+date)&1) ? 130 : 74;
        if (overlap) { in.state.alpha=74;in.state.points[80].radius=-4000; }
        install(in,resources.pose,linear,format);
        st8(gp-26616,1);st32(gp-32084,date!=0);st32(gp-32080,date==2);
        // An actual indexed source descriptor, used by the retained HSE
        // writer. Its synthetic palette/checker is independently recreated
        // by the GS pixel oracle; the native image owns these same bytes.
        st64(0xadeae0+320*17+32,0xa00ull|(4ull<<14)|(19ull<<20)|(8ull<<26)|(8ull<<30)|(1ull<<34)|(2ull<<51));
        recipe::Source source{{1728*16,1824*16,640,448},true,{},matrix,&resources,
            Resources::get_pose,Resources::get_image};
        source.linear=linear;
        source.scene_encoding=format==0 ? model::Surface::Encoding::rgba8_alpha128 :
            format==1 ? model::Surface::Encoding::rgb8 : model::Surface::Encoding::rgb5a1;
        source.destination_alpha=date==0 ? model::Material::DestinationAlpha::always :
            date==1 ? model::Material::DestinationAlpha::zero : model::Material::DestinationAlpha::one;
        auto group=recipe::compile_external(in,source);assert(group);
        const auto path=std::string(artifacts)+"/external-pixel-"+std::to_string(cases)+".gif.bin";
        if (render) {
            const unsigned seed_alpha=date==1 ? 0 : format<2 ? 128 : 255;
            external_vulkan_check(*group,path,seed_alpha,overlap);
        } else {
            Cpu c{};c.budget=10000000;
            std::memcpy(c.vu0.vf+20,&matrix,sizeof matrix);c.vu0.vf[0].w[3]=0x3f800000;
            set32(c.r[4],effect);set32(c.r[16],effect);set32(c.r[28],gp);set32(c.r[29],sp);set32(c.r[31],0x1db8e8);
            gen::unit_001F(c,183,0);
            assert(c.pc==0x1db8e8 && gen::fans.size()==1 && gen::hse_packets.size()==1 && gen::consumers.size()==1);
            const auto end=ld32(queue);assert(end>sink && end<sink+0x80000);
            std::ofstream out(path,std::ios::binary);
            assert(out.write(reinterpret_cast<const char*>(g_ram+sink),end-sink));
        }
        ++cases;
    };
    for (const unsigned format:{0u,1u,2u,10u}) for (bool linear:{false,true})
        for (unsigned date:{0u,1u,2u}) check(format,linear,date,false);
    // DATE observes the preceding triangle's replaced one-bit alpha. Unlike
    // positive additive RGB alone, this makes overlapping fan order visible.
    for (bool linear:{false,true}) check(2,linear,2,true);
    assert(cases==26);
    if (render) external_vulkan_finish();
    else std::printf("external pixel source: %u retail HSE/fan/final chains\n",cases);
}
#endif
