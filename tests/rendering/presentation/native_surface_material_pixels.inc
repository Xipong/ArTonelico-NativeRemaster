// Production GS material writes select render surfaces before the generic
// primitive recorder. Deliberately identical TEX0 words cannot select a bank.
void native_surface_material_pixels() {
    namespace display=at1::display_resources;
    constexpr unsigned width=640,height=448;
    constexpr std::array<unsigned,3> colors{0x80315273u,0x806b2517u,0x8029a4d3u};
    constexpr std::uint64_t tex0=0x70ull|(1ull<<14)|(1ull<<20)|(10ull<<26)|(9ull<<30)|(1ull<<34);
    restore_display(nullptr);
    write_state(state_words(sentinel),1,palette(0x9fbc7031u));
    native_scene_extent(width*g_scale,height*g_scale,width,height,false,{});
    display::Owner owner;
    const auto resources=owner.initialize(0xade9c0,1,
        {width,height,display::ColorFormat::rgb8,display::DepthFormat::unsigned16},
        {width,height,true,false});
    const native_image_pixels::Work work;
    publish_display(owner.turn(0,{true,colors[0],0x1234},true));
    publish_display(owner.turn(1,{true,colors[1],0x5678},true));

    State material{};
    material.prmodecont=material.colclamp=1;material.texa=0x8000000080ull;
    for(auto &context:material.ctx) {
        context.frame=(10ull<<16)|(std::uint64_t(PSMCT24)<<24);
        context.zbuf=280u|(std::uint64_t(PSMZ16S&15u)<<24)|(1ull<<32);
        context.scissor=(std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48);
        context.tex0=tex0;
    }
    const auto issue=[&](unsigned context,unsigned bank,unsigned x,unsigned y) {
        const at1::hud_packets::TextureSource source{tex0,{},{},resources->colors[bank].value};
        ps2::gs::write_source_texture(6+context,source);
        material.prim=0x116u|(context<<9);
        std::array<Vertex,2> vertices{};
        for(auto &v:vertices) {v.r=v.g=v.b=v.a=128;v.q=1.f;}
        vertices[0].x=x*16;vertices[0].y=y*16;
        vertices[1].x=(x+16)*16;vertices[1].y=(y+16)*16;
        vertices[0].u=vertices[0].v=8;
        vertices[1].u=vertices[1].v=16*16+8;
        draw(material,vertices.data(),vertices.size());
    };
    // Both contexts select three queued materials with the same sampler bits.
    // The middle draw reads the destination's original blue surface content.
    for(unsigned context=0;context<2;++context) {
        issue(context,0,32,context*32);
        issue(context,1,64,context*32);
        issue(context,0,96,context*32);
    }
    // Replacing the source after the queued readers must preserve their old
    // values. A later source selection sees the new render-surface version.
    publish_display(owner.turn(0,{true,colors[2],0x9abc},false));
    issue(0,0,128,0);issue(1,0,128,32);
    work.native_draw_finished();
    for(unsigned context=0;context<2;++context)for(unsigned column=1;column<=4;++column) {
        std::array<std::uint8_t,768> actual{};
        need(capture_tile({resources,resources->colors[1],column*32,context*32},actual),
             "read surface material result through native capture");
        const auto color=colors[column==2 ? 1 : column==4 ? 2 : 0];
        for(unsigned pixel=0;pixel<256;++pixel)for(unsigned channel=0;channel<3;++channel)
            equal(actual[pixel*3+channel],std::uint8_t(color>>(channel*8)),
                  "GS source material sampled a TEX0 address or a later surface version");
    }
    std::puts("native surface materials: two GS contexts, identical TEX0, ordered source replacement and self-feedback preserve pixels");
}
