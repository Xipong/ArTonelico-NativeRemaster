// Canonical D32 ordering is deliberately finer than an exported integer
// value. A fractional authored prefix must keep that ordering in both the
// source frame and a cached intermediate frame.
namespace pc_material_test {
void flat_screen_depth_before_world() {
    initialize(PSMCT32);
    Layer prefix;prefix.x=prefix.y=0;prefix.w=width;prefix.h=height;
    prefix.z=42000;prefix.color=0x8071394au;
    auto screen=gpu::state(0,PSMCT32,width,height);
    auto &raster=screen.ctx[0];
    raster.zbuf=1u<<24; // Screen writes Z24; its authored depth fits Z16.
    raster.test=(1u<<16)|(1u<<17); // always pass depth
    auto vertices=gpu::make_sprite({prefix.x,prefix.y,prefix.w,prefix.h},prefix.color);
    for(auto &vertex:vertices)vertex.z=unsigned(prefix.z);
    gpu::queue_state(screen,vertices,0);

    Layer below;below.w=16;below.compare=3;below.z=prefix.z-1;below.color=0x802080e0u;
    Layer equal=below;equal.x+=below.w;equal.z=prefix.z;
    Layer passing=equal;passing.x+=equal.w;passing.z=prefix.z+1;passing.color=0x80528d26u;
    const std::array expected{prefix,below,equal,passing};
    std::vector<Recipe> recipes;
    for(const auto &layer:std::span(expected).subspan(1))
        recipes.push_back(recipe(layer,PSMCT32,0xc0d0+recipes.size(),0x32u));
    oracle(render(recipes),expected,PSMCT32,"flat Z24 Screen prefix and Z16 World compare");
    std::puts("PASS PC depth domain: flat Z24 Screen depth preserves strictly compared Z16 World visibility.");
}

void depth_domain() {
    initialize(PSMCT32);
    auto &target=*SC.gen;
    constexpr float z=70000.f;
    const float prefix=(z+.4f)/16777216.f;
    auto encoder=at1HalBeginEncoding(g_device,nullptr);
    clear(encoder,target);
    SceneAuthoredDepth authored(*target.depth_owner,target.depth_view,width,height,true);
    authored.before(encoder);
    auto depth=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    depth.view=target.depth_view;depth.depthLoadOp=At1HalLoadOp_Clear;
    depth.depthStoreOp=At1HalStoreOp_Store;depth.depthClearValue=prefix;
    auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;desc.depthStencilAttachment=&depth;
    auto pass=at1HalEncoderBeginRenderPass(encoder,&desc);
    need(pass,"write fractional authored D32 prefix");
    at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    authored.after(encoder);
    LOp opening{};opening.picture_layout=0x504344;
    motion_begin_native(target,opening);
    need(motion_snapshot_seed(encoder,target),"retain fractional canonical depth seed");
    auto frame=*target.motion->native;frame.picture=1;
    submit(encoder);

    Layer below;below.x=8;below.w=16;below.z=z;below.color=0x80e050a0u;
    Layer above=below;above.x=32;above.z=z+1;above.color=0x80684828u;
    Layer tied=above;tied.compare=3;tied.color=0x802080e0u;
    std::vector<Recipe> recipes;
    for (const auto layer:{below,above,tied})recipes.push_back(recipe(layer,PSMCT32,0x5200+recipes.size()));
    for (auto &item:recipes) {
        const auto node=queue(item);
        const OrderedSceneFrame::WorldKey key{item.source.lifetime,item.source.instance};
        frame.world_nodes.emplace(key,node);frame.actions.emplace_back(node);
    }
    const auto verify=[&](const Pixels &actual,const char *label) {
        for (unsigned y=0;y<height;++y)for (unsigned x=0;x<width;++x) {
            const bool visible=x+.5f>=above.x && x+.5f<above.x+above.w &&
                y+.5f>=above.y && y+.5f<above.y+above.h;
            const unsigned color=visible?above.color:background;
            const float expected=visible?(z+1)/16777216.f:prefix;
            const auto at=y*width+x;
            if (actual.color[at]!=color || actual.depth[at]!=expected) {
                std::cerr<<label<<" pixel "<<x<<','<<y<<" got="<<std::hex<<actual.color[at]
                    <<" expected="<<color<<std::dec<<" depth="<<actual.depth[at]<<" expected="<<expected<<'\n';
                throw std::runtime_error("fractional D32 prefix changed native visibility or strict depth ties");
            }
        }
    };
    encoder=encode(false);
    verify(read(encoder,target.color,target.depth),"source canonical depth");

    auto next=frame;next.picture=2;next.identity=std::make_shared<const unsigned>(0);
    // Move the occluded object through the real source receiver. This is a
    // genuine interior pose even though its visible result stays behind the
    // fractional prefix; merely changing picture IDs would be stationary.
    recipes[0].source.frame=2;recipes[0].source.model[3][0]=4;
    const auto moved=queue(recipes[0]);
    const OrderedSceneFrame::WorldKey moved_key{recipes[0].source.lifetime,recipes[0].source.instance};
    next.world_nodes.at(moved_key)=moved;next.actions[0]=moved;
    submit(encode(false));
    auto output_storage=make_gen(width,height,width,height);
    const auto output=::at1::wgpu_scene::HeldSceneTarget::retain({0x504344,width,height},0x504344,
        output_storage->color,output_storage->depth,0xffffffu);
    need(bool(output),"retain canonical-depth replay target");
    encoder=at1HalBeginEncoding(g_device,nullptr);
    need(frame.prepare_pair(next,encoder),"prepare canonical-depth World pair");
    submit(encoder);
    encoder=at1HalBeginEncoding(g_device,nullptr);
    const std::array encoders{encoder};
    need(frame.record_ordered(next,{1,2},encoders,*output),"record cached canonical-depth midpoint");
    verify(read(encoder,output->color(),output->depth()),"sampled canonical depth");
    std::puts("PASS PC depth domain: fractional authored prefix, native GTE/GT and retained midpoint preserve canonical D32 ordering.");
}
} // namespace pc_material_test
