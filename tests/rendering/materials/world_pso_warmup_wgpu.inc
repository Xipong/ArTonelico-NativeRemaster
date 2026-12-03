// Real Vulkan PSOs. Fail only optional Screen/World material creations and
// leave the rest of the renderer initialization on the real HAL.
namespace ps2::renderer::gpu::hw::world_pso_test {
struct DriverProbe {
    std::atomic_uint attempts{}, world_attempts{};
    std::atomic_uint refusals{};
    bool refuse{}; // Changed only between production startup batches.
};

DriverProbe *active_probe{};

bool refuse_creation(const At1HalRenderPipelineDescriptor *desc) {
    if (!active_probe || !desc || !desc->layout ||
        (desc->layout!=g_gpu.render_pl && desc->layout!=g_gpu.world_pl)) return false;
    ++active_probe->attempts;
    if (desc->layout==g_gpu.world_pl) ++active_probe->world_attempts;
    if (!active_probe->refuse) return false;
    ++active_probe->refusals;
    return true;
}

class ProbeScope {
public:
    DriverProbe state;
    explicit ProbeScope(bool refuse) { state.refuse=refuse; active_probe=&state; }
    ~ProbeScope() { active_probe=nullptr; }
};

Look source_material() {
    // CT24/Z24 source-over with alpha-fail depth writes exercises the
    // optional integer effects cache shared by the authored World paths.
    std::array<std::uint32_t,40> setup{};
    constexpr unsigned depth_test=512, colclamp=2048, blend=8, alpha_test=64;
    constexpr unsigned source_over=0x44, greater_equal=2, depth_only_fail=2, alpha_gequal=5;
    setup[0]=depth_test|colclamp|blend|alpha_test;
    setup[3]=1;
    setup[6]=0x31;
    setup[7]=(source_over<<12)|(greater_equal<<8)|(depth_only_fail<<4)|alpha_gequal;
    setup[9]=64;
    auto look=classify(setup.data(),true);
    need(look.ok && !look.skip,"valid source material for World PSO requests");
    look.sloped_depth=true;
    look.native_compose=true;
    return look;
}

int startup(bool parallel,bool retry) {
    need(os::set_env("AT1_SERIAL_MATERIAL_STARTUP",parallel ? "0" : "1"),"select material startup mode");
    ProbeScope driver(retry);
    need(gpu::init(Mode::primary) && g_pc_scene,"optional material failures must permit headless startup");
    if (retry) need(driver.state.refusals>0,"headless startup must reach the injected material failure");
    const auto look=source_material();
    const std::array paths{WorldPath::field,WorldPath::model,WorldPath::particle,WorldPath::particle_model};
    constexpr std::array depth_only{false,true};
    std::string keys;
    for (const auto path:paths) for (const auto depth:depth_only) {
        if (!keys.empty()) keys+=',';
        keys+=pipeline_path_names[static_cast<unsigned>(path)];
        keys+=':';
        keys+=std::to_string(pipe_key(look,depth,false));
        need(!pipeline_for(look,depth,false,nullptr,PipelineUse::Cached,path),"fixture World PSO must begin cold");
    }
    need(os::set_env("AT1_RENDER_WARM_KEYS",keys),"set requested World pipeline variants");
    const auto before=driver.state.world_attempts.load();
    const auto refused=driver.state.refusals.load();
    prepare_scene_pipelines(parallel);
    need(driver.state.world_attempts>before,"optional World warmup attempted no pipeline creation");
    if (retry) need(driver.state.refusals>refused,"optional World warmup did not reach the injected HAL refusal");
    driver.state.refuse=false;

    for (const auto path:paths) for (const auto depth:depth_only) {
        const auto warmed=pipeline_for(look,depth,false,nullptr,PipelineUse::Cached,path);
        need(bool(warmed)==!retry,"warmup must publish only realized World pipelines");
        const auto attempts=driver.state.attempts.load();
        const auto drawable=pipeline_for(look,depth,false,nullptr,PipelineUse::Draw,path);
        need(drawable,"normal draw must recover after an optional startup refusal");
        need(retry ? driver.state.attempts>attempts : drawable==warmed && driver.state.attempts==attempts,
             "normal draw must retry a refused pipeline and reuse a warm one");
        const auto after=driver.state.attempts.load();
        need(pipeline_for(look,depth,false,nullptr,PipelineUse::Draw,path)==drawable && driver.state.attempts==after,
             "repeating the unchanged draw must reuse its realized pipeline");
    }
    // Demand a native material that is independent of the captured field and
    // particle routes. The resolved key must prime the exact runtime pipeline.
    const pc_material::Material native;
    const pc_material::CoveragePass coverage{pc_material::Gate::passed,7,false,false,false};
    const auto model=WorldPath::model;
    const auto key=pc_pipeline_key(native,coverage,model,false);
    if (retry) need(!pc_pipeline_for(native,coverage,model,false,PipelineUse::Cached),"refused startup must leave the native material cold");
    driver.state.refuse=retry;
    need(warm_pc_pipeline(key)==!retry,"startup must publish only realized native material pipelines");
    const auto warmed=pc_pipeline_for(native,coverage,model,false,PipelineUse::Cached);
    need(bool(warmed)==!retry,"native material startup must prime the runtime key");
    driver.state.refuse=false;
    const auto attempts=driver.state.attempts.load();
    const auto drawable=pc_pipeline_for(native,coverage,model,false,PipelineUse::Draw);
    need(drawable && (retry ? driver.state.attempts>attempts : drawable==warmed && driver.state.attempts==attempts),
         "native material draw must retry a refused PSO and reuse an accepted startup PSO");

    // Exercise the real Screen submission and alpha-fail depth oracle with
    // the same renderer after the optional startup refusals.
    need(cold_states()==0,"startup results must produce the expected Screen image");
    const auto ready=driver.state.world_attempts.load();
    prepare_scene_pipelines(parallel);
    need(driver.state.world_attempts==ready,"repeating warmup must leave realized World pipelines in place");
    std::puts("PASS optional World PSO startup, recovery and reuse through the real HAL");
    return 0;
}

int diagnostics() {
    need(gpu::init(Mode::primary) && g_pc_scene,"headless renderer initialization");
    ProbeScope driver(true);
    const auto look=source_material();
    const auto path=WorldPath::field;
    const PipelineSite site{913,7,5,3,21};
    need(!pipeline_for(look,false,false,&site,PipelineUse::Startup,path),"diagnostic request must hit the refusal");
    driver.state.refuse=false;
    const auto drawable=pipeline_for(look,false,false,&site,PipelineUse::Draw,path);
    need(drawable,"diagnostic request must compile on retry");
    const auto after_recovery=driver.state.attempts.load();
    need(pipeline_for(look,false,false,&site,PipelineUse::Draw,path)==drawable && driver.state.attempts==after_recovery,
         "unchanged diagnostic request must be a cache hit");

    driver.state.refuse=true;
    // Failed optional work remains retryable. Flood attempts using a second
    // valid variant to exercise the log cap without compiling thousands of PSOs.
    constexpr unsigned workload=4096;
    for (unsigned i=0;i<workload;++i)
        need(!pipeline_for(look,true,false,&site,PipelineUse::Startup,path),"diagnostic stress request must be refused");
    need(driver.state.attempts==after_recovery+workload,"stress requests must reach the driver boundary");
    std::printf("[world-pso-diagnostic-input] frame=%llu command=%u primitive=%u setup=%u color=%llu attempts=%u\n",
        static_cast<unsigned long long>(site.frame),site.command,site.primitive,site.setup,
        static_cast<unsigned long long>(site.color_resource),driver.state.attempts.load());
    return 0;
}
} // namespace ps2::renderer::gpu::hw::world_pso_test
