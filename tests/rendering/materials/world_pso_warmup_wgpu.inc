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
    for(const bool storage:{false,true})for(const bool exact:{false,true})
    for(const bool write:{false,true})for(const bool slope:{false,true})
    for(const bool hardware:{false,true})for(const unsigned mask:{0u,7u,8u,15u})
    for(const bool depth:{false,true})for(const bool alpha:{false,true}) {
        if(depth && alpha)continue;
        Look look;look.ok=true;look.native_compose=true;
        look.storage_depth=storage;look.live_exact_depth=exact;look.zwrite=write;
        look.sloped_depth=slope;look.hardware_z=hardware;look.mask=mask;
        look.fix=true;look.pabe_pass=2;look.scene_rgba8=true;
        need(pipeline_for(look,depth,alpha,PipelineUse::Draw,path),"authored raster state requires a prepared program");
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
