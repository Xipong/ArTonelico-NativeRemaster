// Full replacements consume an old deferred bank without consuming its recipe.
// Published visual scenes still own their old color and both depth semantics.
void native_surface_liveness_pixels() {
    using namespace live;
    constexpr unsigned width=64,height=16,plane=width*height;
    constexpr unsigned background=0x9a32170du,detail=0xb74685c2u,replacement=0x3e456789u;
    constexpr unsigned detail_z=123,replacement_z=234;
    constexpr Quad detail_rect{7,3,13,9};
    enum class Replacement { full, color_only, clipped };
    const auto finish=[](At1VkEncoder encoder) {
        const auto submission=submit_replay(encoder,"submit deferred replacement fixture");
        scene_submitted();
        return submission;
    };
    const auto emit=[](const State &state,const Quad &quad,unsigned rgba,unsigned z,unsigned at) {
        auto sprite=make_sprite(quad,rgba);
        for(auto &vertex:sprite) {vertex.a=rgba>>24;vertex.z=z;}
        scene_position(at);queue_state(state,sprite,at);
    };
    for (const auto mode:{Replacement::full,Replacement::color_only,Replacement::clipped}) {
        scene_reset(true);
        scene_surface_bindings({});
        scene_extent(width,height,width,height);
        auto state=gpu::state(0,PSMCT32,width,height);
        state.ctx[0].zbuf=0x80u;state.ctx[0].test=0x30000u;
        emit(state,{0,0,width,height},background,0,0);
        emit(state,detail_rect,detail,detail_z,1);
        constexpr unsigned picture=31;
        const auto layout=authored_scene::layout.load();
        scene_prepare({});
        auto encoder=at1VkBeginEncoding(g_device);
        scene_encode(encoder,~0u);
        // The earlier visual recipe is a consumer, but the old physical
        // source pixels are not. An actual source-color read would enqueue a
        // resolve before the overwrite and remain an independent dependency.
        LOp seal{};seal.g=SC.target().gen.get();seal.picture=picture;seal.picture_layout=layout;
        seal.motion_epoch=LV.motion_epoch;seal.source_live_bank=true;
        publish_visual_scene(seal);
        auto old=take_visual_scene(picture,layout,1000);
        need(old && old->scene,"retain the independent old visual scene");
        finish(encoder);
        scene_extent(width,height,width,height);

        if(mode==Replacement::color_only)state.ctx[0].zbuf|=1ull<<32;
        emit(state,{0,0,double(mode==Replacement::clipped ? width-1u : width),height},replacement,replacement_z,2);
        const auto current=scene_read_surface(fixture_color);
        need(bool(current),"read the overwritten source surface");
        scene_prepare({});
        encoder=at1VkBeginEncoding(g_device);
        const auto draws=world_raster_draws;
        measure_world=true;
        scene_encode(encoder,~0u);
        scene_export_depth(encoder,fixture_color);
        measure_world=false;
        const auto source_draws=world_raster_draws-draws;
        const vulkan_test::Readback output(g_device,6*plane*4);
        const auto copy=[&](unsigned slot,At1VkTexture texture,bool depth=false) {
            copy_to_buffer(encoder,texture,output.get(),{width,height,1},{slot*plane*4ull,width*4,height},
                depth ? At1VkTextureAspect_DepthOnly : At1VkTextureAspect_Undefined);
        };
        copy(0,current.color.color);copy(1,scene_read_surface(fixture_color).integer);copy(2,current.depth,true);
        auto independent=make_gen(width,height,width,height);
        const auto visual=::at1::vulkan_scene::VisualTarget::retain({layout,width,height},independent->id,
            independent->color,independent->depth,0xffffffu);
        need(old->scene->record_at(1000,encoder,*visual),"replay the older published scene after overwriting its bank");
        auto &depth=*visual_target_planes(*visual)->depth_owner;
        depth.ensure_integer(encoder,width,height,visual->depth());
        copy(3,visual->color());copy(4,depth.integer);copy(5,visual->depth(),true);
        const auto submission=finish(encoder);
        std::array<unsigned,6*plane> pixels{};
        need(output.read(sizeof pixels,pixels.data(),submission),"read source and retained visual RGBA/R32/D32");
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            const auto i=y*width+x;
            const bool inside=x>=detail_rect.x && x<detail_rect.x+detail_rect.w &&
                y>=detail_rect.y && y<detail_rect.y+detail_rect.h;
            const auto prior_color=inside ? detail : background,prior_z=inside ? detail_z : 0u;
            const bool covered=mode!=Replacement::clipped || x+1<width;
            const auto color=covered ? replacement : prior_color;
            const auto z=covered && mode!=Replacement::color_only ? replacement_z : prior_z;
            need(pixels[i]==color && pixels[plane+i]==z && pixels[2*plane+i]==std::bit_cast<unsigned>(float(z)/16777216.f),
                 "replacement lost preserved color, alpha or depth outside its ownership");
            need(pixels[3*plane+i]==prior_color && pixels[4*plane+i]==prior_z &&
                 pixels[5*plane+i]==std::bit_cast<unsigned>(float(prior_z)/16777216.f),
                 "source replacement invalidated a previously published visual scene");
        }
        std::cout<<"SURFACE_REPLACEMENT mode="<<unsigned(mode)<<" source_draws="<<source_draws<<" pixels=exact\n";
        if(mode==Replacement::full)
            need(source_draws==1,"a full RGBA and depth replacement rasterized the dead source recipe");
    }
}
