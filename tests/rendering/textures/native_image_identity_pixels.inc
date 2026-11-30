// Explicit source identity is authoritative even when another upload occupies
// the same legacy address. Refused native views must initialize the remaining
// address reader before the production World renderer consumes it.
void native_image_identity_pixels() {
    namespace scene=ps2::scene_source;
    using namespace native_image_pixels;
    constexpr U own_color=0x80315273u,foreign_color=0x807b29d1u;
    constexpr scene::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    auto geometry=std::make_shared<scene::WorldGeometry>();
    geometry->revision=1;geometry->count=3;geometry->topology=scene::WorldTopology::triangles;
    for(unsigned i=0;i<3;++i) {
        geometry->vertices[i].local={i==1?20.f:2.f,i==2?20.f:2.f,32.f,1.f};
        geometry->vertices[i].rgba=0x80808080u;
    }
    scene::WorldDraw object_draw;
    object_draw.instance=object_draw.resource=77;object_draw.lifetime=55;object_draw.frame=1;
    object_draw.geometry=geometry;object_draw.prim=3u|16u;object_draw.space=scene::WorldSpace::world;
    object_draw.source.version=scene::qmap_version;object_draw.source.kind=scene::actor_strip;
    auto &camera=object_draw.source.camera;
    camera.identity=camera.generation=camera.sample=1;camera.view=camera.projection=identity;
    object_draw.image_source={object,0,0};
    State state{};state.prim=object_draw.prim;state.prmodecont=state.colclamp=1;
    auto &context=state.ctx[0];
    context.frame=target/page|(1ull<<16);context.zbuf=1ull<<32;
    context.scissor=(63ull<<16)|(31ull<<48);
    context.tex0=image_base|(1ull<<14)|(6ull<<26)|(4ull<<30)|(1ull<<34)|(1ull<<35);
    context.clamp=1u|(1u<<2);
    const auto publish=[&](std::uint64_t owner,U format,U w,U h,U color) {
        const auto bytes=payload(std::vector<U>(w*h,color),format);
        publish_image({{owner,0,0},w,h,format,image_base,64,bytes});
    };
    // Both cases leave older, differently shaped contents in packed memory.
    // The full foreign placement exists only as a native upload until draw.
    for(bool wrong_format:{false,true}) {
        reset();
        publish(object,wrong_format?PSMCT24:PSMCT32,wrong_format?64u:48u,16,own_color);
        publish(object+320,PSMCT32,64,16,foreign_color);
        std::array<U,kSetupWords> setup{};
        make_setup(state,state.prim,setup.data(),&context);
        need(!bind_native_image(setup.data(),nullptr,object_draw.image_source,{}),
             "explicit source acquired a foreign placement after its view was refused");
        draw_world_geometry(state,object_draw);
        wait_idle();
        const auto result=pixels();
        equal(result[6*64+6],foreign_color,
              "refused source view left old packed contents for the World address reader");
        equal(result[30*64+60],sentinel,"source identity regression changed untouched output");
    }
    // HiP's source-only namespace has no packed alias to read after a miss.
    // Even a matching foreign placement cannot make that source available.
    constexpr std::uint64_t native_object=0xc800000000010000ull;
    object_draw.image_source.object=native_object;
    bool refused=false;
    try {draw_world_geometry(state,object_draw);} catch(const std::logic_error &) {refused=true;}
    need(refused,"missing source-only image silently consumed a legacy placement");
    for(bool wrong_format:{false,true}) {
        const auto format=wrong_format?PSMCT24:PSMCT32;
        const auto w=wrong_format?64u:48u;
        const auto bytes=payload(std::vector<U>(w*16,own_color),format);
        publish_image({{native_object,0,0},w,16,format,0,0,bytes,false});
        refused=false;
        try {draw_world_geometry(state,object_draw);} catch(const std::logic_error &) {refused=true;}
        need(refused,"incomplete source-only view silently consumed a legacy placement");
    }
    reset();
    const auto bytes=payload(std::vector<U>(64*16,own_color),PSMCT32);
    publish_image({{native_object,0,0},64,16,PSMCT32,0,0,bytes,false});
    // The setup still names the old emulated address, now containing only
    // the reset sentinel. The source-only upload must supply the draw.
    draw_world_geometry(state,object_draw);
    wait_idle();
    equal(pixels()[6*64+6],own_color,"complete source-only view lost its native image");
}
