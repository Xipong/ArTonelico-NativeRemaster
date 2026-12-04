// The production startup must close the finite Vulkan program set before
// publishing a source. New authored material values cannot call the driver.
namespace ps2::renderer::gpu::hw::world_pso_test {
struct DriverProbe {std::atomic_uint refusals{};bool refuse{};};
DriverProbe *active_probe{};
bool immutable_color{};
bool refuse_creation(const At1HalRenderPipelineDescriptor *desc) {
    if(!active_probe || !desc || !desc->nativeRaster)return false;
    if(!active_probe->refuse)return false;
    ++active_probe->refusals;return true;
}
struct ProbeScope {
    DriverProbe state;
    explicit ProbeScope(bool refuse=false) {state.refuse=refuse;active_probe=&state;}
    ~ProbeScope(){active_probe=nullptr;}
};
void verify_frame_masks() {
    // Exercise authored masks through the shipping Screen admission, including
    // whole-byte subsets that use dynamic attachment masks and bit masks that
    // merge the old destination in the integer material.
    scene_reset();scene_extent(pw,ph,width,height);
    constexpr std::uint32_t background=0x4a372815u,foreground=0x9357b4c6u;
    auto setup=state(0,PSMCT32);
    const auto paint=[&](const State &source,double x,double y,double w,double h,std::uint32_t color) {
        auto vertices=make_sprite({x,y,w,h},color);
        for(auto &vertex:vertices)vertex.a=color>>24;
        queue_state(source,vertices,0);
    };
    paint(setup,0,0,width,height,background);
    for(unsigned subset=0;subset!=16;++subset) {
        std::uint32_t mask=0;
        for(unsigned lane=0;lane!=4;++lane)if(subset&(1u<<lane))mask|=255u<<(8*lane);
        auto source=setup;source.ctx[0].frame|=std::uint64_t(mask)<<32;
        paint(source,subset*4,0,4,height/2,foreground);
    }
    constexpr std::array bit_masks{0x0f0f0f0fu,0x80808080u,0x01234567u,0xa55a00ffu};
    for(unsigned i=0;i<bit_masks.size();++i) {
        auto source=setup;source.ctx[0].frame|=std::uint64_t(bit_masks[i])<<32;
        paint(source,i*16,height/2,16,height/2,foreground);
    }
    constexpr SceneDisplay display{fixture_color,width,height,0};
    need(scene_picture(display,true,true).width==pw,"masked native source selection");
    auto readback=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    readback.size=pitch*ph;readback.usage=At1HalBufferUsage_CopyDst;readback.memory=At1HalMemory_Readback;
    const auto output=at1HalDeviceCreateBuffer(g_device,&readback);
    need(output,"allocate masked native source readback");
    need(bool(scene_seal_texture()),"seal masked native source");scene_prepare();
    const auto encoder=at1HalBeginEncoding(g_device);
    scene_encode(encoder,0,nullptr);
    copy_scene_color(encoder,output,pitch);
    scene_submitted();
    const auto command=at1HalEncoderFinish(encoder);
    const auto producing=at1HalSubmit(g_device,1,&command);
    at1HalCommandBufferRelease(command);at1HalEncoderRelease(encoder);
    need(producing,"submit masked native source");at1HalDevicePoll(g_device,true,&producing);
    need(at1HalBufferInvalidate(output,0,readback.size),"invalidate masked native source readback");
    const auto *pixels=static_cast<const std::uint32_t *>(at1HalBufferHostPointer(output));
    need(pixels,"map masked native source readback");
    for(unsigned y=0;y<ph;++y)for(unsigned x=0;x<pw;++x) {
        const auto sx=(2*x+1)*width/(2*pw),sy=(2*y+1)*height/(2*ph);
        std::uint32_t mask=0;
        if(sy<height/2) {
            for(unsigned lane=0;lane!=4;++lane)if((sx/4)&(1u<<lane))mask|=255u<<(8*lane);
        } else mask=bit_masks[sx/16];
        need(pixels[y*pitch/4+x]==((background&mask)|(foreground&~mask)),
            "native frame mask lost an authored RGBA lane or bit");
    }
    at1HalBufferRelease(output);
}
int exercise(bool fixed_color) {
    immutable_color=fixed_color;
    ProbeScope driver;
    need(gpu::init(Mode::primary) && g_pc_scene,"native programs must initialize before the first source");
    driver.state.refuse=true;
    need(cold_states()==0,"native programs must preserve source material pixels");
    verify_frame_masks();
    need(!driver.state.refusals,"drawing attempted late Vulkan pipeline compilation");
    std::printf("PASS authored blend, alpha-fail, depth and frame masks with post-startup pipeline creation disabled (immutable color=%u)\n",
        unsigned(fixed_color));
    return 0;
}
int required_failure() {
    ProbeScope driver(true);
    bool initialized=false;
    try {initialized=gpu::init(Mode::primary);}catch(const std::exception &){}
    need(!initialized,"a missing required native program must fail initialization");
    need(driver.state.refusals>0,"startup must reach the injected Vulkan program refusal");
    std::puts("PASS required native program failure stops publication before rendering on Vulkan");
    return 0;
}
} // namespace ps2::renderer::gpu::hw::world_pso_test
