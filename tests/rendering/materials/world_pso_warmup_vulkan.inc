// The production startup must close the finite Vulkan program set before
// publishing a source. New authored material values cannot call the driver.
namespace ps2::renderer::gpu::hw::world_pso_test {
enum class Refusal { none, raster, surface };
struct DriverProbe {
    std::atomic_uint refusals{};
    std::atomic_bool published_early{};
    Refusal refuse{};
};
DriverProbe *active_probe{};
bool immutable_color{};
bool refuse_creation(const At1VkRenderPipelineDescriptor *desc) {
    if(!active_probe || !desc || active_probe->refuse==Refusal::none)return false;
    if(active_probe->refuse==Refusal::surface) {
        if(desc->nativeRaster || !desc->fragment)return false;
        const auto entry=desc->fragment->entryPoint;
        if(!entry.data || std::string_view(entry.data,entry.length==AT1_VK_STRLEN ?
            std::strlen(entry.data) : entry.length)!="color_only")return false;
    } else if(!desc->nativeRaster)return false;
    if(live::SC.on)active_probe->published_early=true;
    ++active_probe->refusals;return true;
}
struct ProbeScope {
    DriverProbe state;
    explicit ProbeScope(Refusal refuse=Refusal::none) {state.refuse=refuse;active_probe=&state;}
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
    auto readback=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    readback.size=pitch*ph;readback.usage=At1VkBufferUsage_CopyDst;readback.memory=At1VkMemory_Readback;
    const auto output=at1VkDeviceCreateBuffer(g_device,&readback);
    need(output,"allocate masked native source readback");
    need(bool(scene_seal_texture()),"seal masked native source");scene_prepare();
    const auto encoder=at1VkBeginEncoding(g_device);
    scene_encode(encoder,0);
    copy_scene_color(encoder,output,pitch);
    scene_submitted();
    const auto command=at1VkEncoderFinish(encoder);
    const auto producing=at1VkSubmit(g_device,1,&command);
    at1VkCommandBufferRelease(command);at1VkEncoderRelease(encoder);
    need(producing,"submit masked native source");at1VkDevicePoll(g_device,true,&producing);
    need(at1VkBufferInvalidate(output,0,readback.size),"invalidate masked native source readback");
    const auto *pixels=static_cast<const std::uint32_t *>(at1VkBufferHostPointer(output));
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
    at1VkBufferRelease(output);
}
int exercise(bool fixed_color) {
    need(raster_compiler_lanes(0)==1 && raster_compiler_lanes(4)==4 &&
         raster_compiler_lanes(5)==4 && raster_compiler_lanes(8)==7 &&
         raster_compiler_lanes(9)==8 && raster_compiler_lanes(12)==8 &&
         raster_compiler_lanes(16)==8 && raster_compiler_lanes(128)==8 &&
         raster_compiler_lanes(8,"1")==1 && raster_compiler_lanes(8,"16")==16,
         "bounded default and diagnostic compiler lane count");
    for(const char *bad:{"0","17","-1","4x"}) {
        bool refused=false;
        try {(void)raster_compiler_lanes(16,bad);}
        catch(const std::invalid_argument &) {refused=true;}
        need(refused,"invalid diagnostic compiler lane count");
    }
    {
        auto descriptor=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
        auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
        descriptor.fragment=&fragment;
        std::array<RasterProgram,6> programs{};
        constexpr std::array<std::string_view,6> shader{"a","a","b","a","c","b"};
        for(std::size_t i=0;i<programs.size();++i) {
            programs[i].key.fragment_entry=shader[i];
            programs[i].source=std::make_unique<RasterProgramSource>(descriptor);
        }
        const auto order=raster_compile_order(programs);
        const std::vector<RasterProgram *> expected{&programs[0],&programs[2],&programs[4],
            &programs[1],&programs[5],&programs[3]};
        need(order==expected,"interleave shader families without omitting or duplicating a required program");
    }
    immutable_color=fixed_color;
    ProbeScope driver;
    need(gpu::init(nullptr),"native programs must initialize before the first source");
    driver.state.refuse=Refusal::raster;
    need(cold_states()==0,"native programs must preserve source material pixels");
    for (const auto path:{WorldPath::field,WorldPath::particle}) {
        Look fallback;
        fallback.native_compose=fallback.sloped_depth=fallback.stock_level_zero=true;
        fallback.mask=7;
        for (const auto write:{false,true}) {
            fallback.zwrite=write;
            fallback.stock_world_projection=false;
            const auto generic=pipeline_for(fallback,false,path);
            fallback.stock_world_projection=true;
            const auto compact=pipeline_for(fallback,false,path);
            need(generic && compact && generic!=compact,
                 "stock World snapshot programs already exist and do not alias the generic cache entry");
        }
    }
    verify_frame_masks();
    need(!driver.state.refusals,"drawing attempted late Vulkan pipeline compilation");
    std::printf("PASS authored blend, alpha-fail, depth and frame masks with post-startup pipeline creation disabled (immutable color=%u)\n",
        unsigned(fixed_color));
    return 0;
}
int required_failure() {
    // Fail on the owner while its raster workers may still hold borrowed
    // shader/layout handles. A subsequent initialization must start clean.
    for(const auto refusal:{Refusal::surface,Refusal::raster}) {
        ProbeScope driver(refusal);
        bool initialized=false;
        try {initialized=gpu::init(nullptr);}catch(const std::exception &){}
        need(!initialized,"a missing required native program must fail initialization");
        need(driver.state.refusals>0,"startup must reach the injected Vulkan program refusal");
        need(!driver.state.published_early,"scene reported ready during required program creation");
        need(!live::SC.on && !g_gpu.ctx && raster_programs.empty(),"failed startup left a partial scene");
    }
    need(gpu::init(nullptr) && live::SC.on,"complete initialization after a refused program");
    std::puts("PASS required native program failure stops publication before rendering on Vulkan");
    return 0;
}
} // namespace ps2::renderer::gpu::hw::world_pso_test
