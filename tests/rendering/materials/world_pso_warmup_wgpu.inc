// The production startup must close the finite Vulkan program set before
// publishing a source. New authored material values cannot call the driver.
namespace ps2::renderer::gpu::hw::world_pso_test {
struct DriverProbe {std::atomic_uint attempts{},refusals{};bool refuse{};};
DriverProbe *active_probe{};
bool immutable_color{};
bool refuse_creation(const At1HalRenderPipelineDescriptor *desc) {
    if(!active_probe || !desc || !desc->nativeRaster)return false;
    ++active_probe->attempts;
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
    const auto encoder=at1HalBeginEncoding(g_device,nullptr);
    scene_encode(encoder,0,nullptr);scene_submitted();copy_scene_color(encoder,output,pitch);
    const auto command=at1HalEncoderFinish(encoder,nullptr);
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
    const auto startup=driver.state.attempts.load();
    need(startup>0,"startup must compile native programs");
    driver.state.refuse=true;
    unsigned materials=0;
    const auto start=std::chrono::steady_clock::now();
    for(const auto path:{WorldPath::none,WorldPath::field,WorldPath::model,WorldPath::particle,WorldPath::particle_model})
    for(const bool exact:{false,true})
    for(const bool write:{false,true})for(const bool slope:{false,true})
    for(const bool hardware:{false,true})for(const unsigned mask:{0u,7u,8u,15u})
    for(const bool depth:{false,true})for(const bool alpha:{false,true}) {
        if(path!=WorldPath::none && (!slope || exact))continue;
        if(exact && hardware)continue;
        if((depth && alpha) || (!g_native_color_state && (alpha || mask==8u)))continue;
        Look look;look.ok=true;look.native_compose=true;
        look.live_exact_depth=exact;look.zwrite=write;
        look.sloped_depth=slope;look.hardware_z=hardware;look.mask=mask;
        look.fix=true;look.pabe_pass=2;look.scene_rgba8=true;
        need(pipeline_for(look,depth,alpha,path),"authored raster state requires a prepared program");
        ++materials;
    }
    if(g_native_color_state) {
        using namespace pc_material;
        for(const auto path:{WorldPath::field,WorldPath::model,WorldPath::particle,WorldPath::particle_model})
        for(const auto operation:{Operation::add,Operation::subtract,Operation::reverse_subtract})
        for(const auto source:{pc_material::Factor::zero,pc_material::Factor::one,pc_material::Factor::source_alpha,pc_material::Factor::inverse_source_alpha,pc_material::Factor::constant,pc_material::Factor::inverse_constant})
        for(const auto destination:{pc_material::Factor::zero,pc_material::Factor::one,pc_material::Factor::source_alpha,pc_material::Factor::inverse_source_alpha,pc_material::Factor::constant,pc_material::Factor::inverse_constant})
        for(const auto gate:{Gate::all,Gate::passed,Gate::failed,Gate::color_or_depth,Gate::all_filtered})
        for(const auto depth:{DepthCompare::always,DepthCompare::greater_equal,DepthCompare::greater}) {
            Material material;material.operation=operation;material.source=source;
            material.destination=destination;material.depth=depth;
            material.premultiply=Premultiply::weight;material.exact_texel_filter=true;
            CoveragePass pass{gate,7,true,false,false};
            need(pc_pipeline_for(material,pass,path,true,PipelineUse::Draw),"material value must select its startup program");
            ++materials;
        }
    }
    need(driver.state.attempts==startup && !driver.state.refusals,"material values reached Vulkan pipeline compilation after startup");
    const auto material_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    // This renders changing source blend, masks, alpha-fail and independent D32
    // depth through the same shipping Screen recorder, then reads the pixels.
    need(cold_states()==0,"native programs must preserve source material pixels");
    verify_frame_masks();
    need(driver.state.attempts==startup && !driver.state.refusals,"drawing attempted late Vulkan pipeline compilation");
    std::printf("[native-program-closure] programs=%u materials=%u runtime_compiles=0 immutable_color=%u material_ms=%.3f\n",
        startup,materials,unsigned(fixed_color),
        material_ms);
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
