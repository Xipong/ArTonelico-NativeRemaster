// Exercise the real scene PSO cache/validation against inert WebGPU entrypoints.
#include "../../../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp"
#include <cassert>
#include <string_view>

extern const char kHwShader[] = "inert module source for the CPU fixture";

namespace {
unsigned creates = 0, pushes = 0, pops = 0, polls = 0, releases = 0;
unsigned material_creates[11]{};
unsigned localized_title_creates = 0;
bool deferred_failure = false;
std::string_view startup_case;
const auto owner = std::this_thread::get_id();
std::mutex fake_create;
unsigned batch_level = 0, batch_creates = 0;
bool worker_seen = false;
WGPUPopErrorScopeCallbackInfo pending = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
int fake_device, fake_pipeline;
auto device = reinterpret_cast<WGPUDevice>(&fake_device);
auto handle = reinterpret_cast<WGPURenderPipeline>(&fake_pipeline);
constexpr auto delay = std::chrono::milliseconds(12);

template<class Handle, unsigned Id = 0> Handle token() {
    static int storage;
    return reinterpret_cast<Handle>(&storage);
}

std::string_view text(WGPUStringView value) {
    return value.length == WGPU_STRLEN ? std::string_view(value.data) : std::string_view(value.data, value.length);
}
}

extern "C" WGPUBool wgpuDeviceHasFeature(WGPUDevice d, WGPUFeatureName feature) {
    assert(d == device && feature == WGPUFeatureName_DualSourceBlending);
    return startup_case == "startup-dual";
}
extern "C" WGPUBindGroupLayout wgpuDeviceCreateBindGroupLayout(WGPUDevice d, const WGPUBindGroupLayoutDescriptor *desc) {
    assert(d == device && (desc->entryCount == 7 || desc->entryCount == 2));
    return desc->entryCount == 7 ? token<WGPUBindGroupLayout>() : token<WGPUBindGroupLayout, 1>();
}
extern "C" WGPUPipelineLayout wgpuDeviceCreatePipelineLayout(WGPUDevice d, const WGPUPipelineLayoutDescriptor *desc) {
    assert(d == device && (desc->bindGroupLayoutCount == 1 || desc->bindGroupLayoutCount == 2));
    return desc->bindGroupLayoutCount == 1 ? token<WGPUPipelineLayout>() : token<WGPUPipelineLayout, 1>();
}
extern "C" WGPUShaderModule wgpuDeviceCreateShaderModule(WGPUDevice d, const WGPUShaderModuleDescriptor *) {
    assert(d == device);
    static unsigned modules;
    assert(modules < 2);
    return modules++ == 0 ? token<WGPUShaderModule>() : token<WGPUShaderModule, 1>();
}
extern "C" WGPUComputePipeline wgpuDeviceCreateComputePipeline(WGPUDevice d, const WGPUComputePipelineDescriptor *desc) {
    const auto name=text(desc->compute.entryPoint);
    assert(d == device && (name == "pc_scene_canvas" || name == "pc_owned_sprite_import" || name == "pc_owned_sprite_export"));
    return token<WGPUComputePipeline>();
}
extern "C" void wgpuShaderModuleRelease(WGPUShaderModule module) {
    assert((module == token<WGPUShaderModule, 1>()));
}
extern "C" void wgpuPipelineLayoutRelease(WGPUPipelineLayout layout) {
    assert((layout == token<WGPUPipelineLayout, 1>()));
}
extern "C" WGPUBuffer wgpuDeviceCreateBuffer(WGPUDevice d, const WGPUBufferDescriptor *desc) {
    assert(d == device && desc->size == 256 && desc->usage == WGPUBufferUsage_Storage);
    return token<WGPUBuffer>();
}
extern "C" WGPUTexture wgpuDeviceCreateTexture(WGPUDevice d, const WGPUTextureDescriptor *desc) {
    assert(d == device && desc->size.width == 1 && desc->size.height == 1);
    return token<WGPUTexture>();
}
extern "C" WGPUTextureView wgpuTextureCreateView(WGPUTexture texture, const WGPUTextureViewDescriptor *) {
    assert(texture == token<WGPUTexture>());
    return startup_case == "startup-disabled" ? nullptr : token<WGPUTextureView>();
}

extern "C" void wgpuDevicePushErrorScope(WGPUDevice d, WGPUErrorFilter filter) {
    assert(d == device && std::this_thread::get_id() == owner);
    if (startup_case.starts_with("batch-") && !creates) {
        assert(batch_level < 2 && filter == (batch_level == 0 ? WGPUErrorFilter_OutOfMemory : WGPUErrorFilter_Validation));
        ++batch_level;
    } else {
        assert(filter == WGPUErrorFilter_Validation && pushes == pops);
    }
    ++pushes;
}
extern "C" WGPURenderPipeline wgpuDeviceCreateRenderPipeline(WGPUDevice d, const WGPURenderPipelineDescriptor *desc) {
    assert(d == device);
    if (batch_level) std::this_thread::sleep_for(delay);
    std::lock_guard lock(fake_create);
    if (batch_level) {
        assert(batch_level == 2 && pushes == 2 && pops == 0);
        ++batch_creates;
        worker_seen |= std::this_thread::get_id() != owner;
    } else {
        assert((batch_creates ? pushes == pops + 1 : pushes == creates + 1) && std::this_thread::get_id() == owner);
    }
    assert(desc->fragment && desc->fragment->constantCount == 9);
    if (!startup_case.empty()) {
        assert(desc->layout == token<WGPUPipelineLayout>() && desc->vertex.module == token<WGPUShaderModule>());
        assert(desc->fragment->module == desc->vertex.module && text(desc->fragment->entryPoint) == "fs");
        assert(text(desc->vertex.entryPoint) == "vs" && desc->primitive.topology == WGPUPrimitiveTopology_TriangleList);
        const auto &constants=desc->fragment->constants;
        const bool depth_only=constants[0].value==1, fix=constants[3].value==1, storage=constants[8].value==1;
        const unsigned bmode=static_cast<unsigned>(constants[2].value);
        const bool subtract=bmode==3, additive=bmode==2, snapshot=bmode==4, opaque=bmode==0 && !depth_only;
        const bool gequal=desc->depthStencil && desc->depthStencil->depthCompare==WGPUCompareFunction_GreaterEqual;
        assert(desc->multisample.count == 1 && desc->multisample.mask == 0xffffffffu);
        assert(storage == !desc->depthStencil);
        if (!storage) {
            assert(desc->depthStencil->format == WGPUTextureFormat_Depth32Float &&
                   desc->depthStencil->depthCompare == (gequal ? WGPUCompareFunction_GreaterEqual : WGPUCompareFunction_Always) &&
                   desc->depthStencil->depthWriteEnabled == ((depth_only || opaque) ? WGPUOptionalBool_True : WGPUOptionalBool_False));
        }
        assert((!fix && !subtract && !depth_only) || gequal);
        const auto &target = *desc->fragment->targets;
        assert(desc->fragment->targetCount == 1 && target.format == WGPUTextureFormat_RGBA8Unorm && target.writeMask == (depth_only ? 0u : 7u));
        const std::string_view keys[] = {"DEPTH_ONLY", "ALPHA_ONLY", "BMODE", "BFAC", "BINV", "RND", "PC_SCENE_RGBA8", "PABE_PASS", "STORAGE_DEPTH"};
        const double rgba8 = constants[6].value;
        assert(rgba8 == 0 || rgba8 == 1);
        if (depth_only || opaque) assert(rgba8 == 0 && !target.blend);
        else if (snapshot) assert(rgba8 == 1 && !target.blend);
        else if (additive || subtract) assert((rgba8 == 0 || (additive && !fix && !storage && !gequal)) && target.blend &&
                                  target.blend->color.operation == (subtract ? WGPUBlendOperation_ReverseSubtract : WGPUBlendOperation_Add) &&
                                  target.blend->color.srcFactor == WGPUBlendFactor_One && target.blend->color.dstFactor == WGPUBlendFactor_One);
        else assert(target.blend && target.blend->color.operation == WGPUBlendOperation_Add &&
                    target.blend->color.srcFactor == WGPUBlendFactor_SrcAlpha &&
                    target.blend->color.dstFactor == WGPUBlendFactor_OneMinusSrcAlpha);
        assert(!fix || additive || subtract);
        if (target.blend) assert(target.blend->alpha.operation == WGPUBlendOperation_Add &&
                                 target.blend->alpha.srcFactor == WGPUBlendFactor_One && target.blend->alpha.dstFactor == WGPUBlendFactor_Zero);
        if (additive && rgba8) ++localized_title_creates;
        else ++material_creates[storage ? 4 : subtract ? (fix ? 10 : 6) : fix ? 5 : snapshot ? 2 : additive ? 3 :
                                depth_only ? 9 : opaque ? 7 : gequal ? 8 : unsigned(rgba8)];
        const double values[] = {double(depth_only), 0, double(bmode), double(fix), 0, 0.496f, rgba8, 0, double(storage)};
        for (unsigned i = 0; i < std::size(keys); ++i) {
            assert(text(desc->fragment->constants[i].key) == keys[i]);
            assert(desc->fragment->constants[i].value == values[i]);
        }
    }
    if (creates == 0) std::this_thread::sleep_for(delay);
    ++creates;
    return handle;
}
extern "C" WGPUFuture wgpuDevicePopErrorScope(WGPUDevice d, WGPUPopErrorScopeCallbackInfo cb) {
    assert(d == device && cb.mode == WGPUCallbackMode_AllowProcessEvents && std::this_thread::get_id() == owner);
    if (batch_level) {
        assert(batch_creates == 11 && creates == 11 && worker_seen);
        const bool reject = batch_level == 2 && startup_case == "batch-retry";
        --batch_level;
        ++pops;
        cb.callback(WGPUPopErrorScopeStatus_Success, reject ? WGPUErrorType_Validation : WGPUErrorType_NoError,
            {}, cb.userdata1, cb.userdata2);
        return {};
    }
    assert(batch_creates ? pushes == pops + 1 : creates == pops + 1);
    ++pops;
    if (deferred_failure) pending = cb;
    else cb.callback(WGPUPopErrorScopeStatus_Success, WGPUErrorType_NoError, {}, cb.userdata1, cb.userdata2);
    return {};
}
extern "C" WGPUBool wgpuDevicePoll(WGPUDevice d, WGPUBool wait, const WGPUSubmissionIndex *index) {
    assert(d == device && wait && !index && deferred_failure && pending.callback);
    ++polls;
    std::this_thread::sleep_for(delay);
    pending.callback(WGPUPopErrorScopeStatus_Success, WGPUErrorType_Validation,
                     {"test rejection", 14}, pending.userdata1, pending.userdata2);
    pending = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
    return true;
}
extern "C" void wgpuRenderPipelineRelease(WGPURenderPipeline pipeline) {
    assert(pipeline == handle);
    ++releases;
}
// The linked translation unit retains global scene destructors; no scene
// GPU resource state exists only as tokens; startup doesn't release these.
extern "C" void wgpuBindGroupRelease(WGPUBindGroup) { std::abort(); }
extern "C" void wgpuTextureViewRelease(WGPUTextureView) { std::abort(); }
extern "C" void wgpuTextureRelease(WGPUTexture) { std::abort(); }
extern "C" void wgpuBufferRelease(WGPUBuffer) { std::abort(); }

int main(int argc, char **argv) {
    using namespace ps2::gs::gpu::hw;
    Context ctx{};
    ctx.device = device;
    const PipelineSite site{1310, 4, 2, 1, 118};
    if (argc > 1) {
        startup_case = argv[1];
        ctx.gs_shader = kHwShader;
        if (startup_case.starts_with("title-")) {
            ctx.localized_title_rgba8 = startup_case == "title-localized";
            assert(scene_init(ctx));
            assert(localized_title_creates == unsigned(ctx.localized_title_rgba8));

            // The retail CT24 additive foreground uses the same RGB mask,
            // As/128, and destination blend with or without the matched DDS.
            unsigned state[40]{};
            state[0] = 2u | 8u | 2048u; // TME, ABE, COLCLAMP; no depth write
            state[3] = 1;
            state[7] = 0x48u << 12; // Cs * As + Cd
            auto look = classify(state, true);
            const PipelineSite title{3660, 9, 0, 0, 0};
            const auto startup_creates = creates;
            assert(look.ok && pipe_key(look, false, false) == 0x00107013u);
            assert(live::pipelines_ok(look, title) && creates == startup_creates);
            if (ctx.localized_title_rgba8) {
                look.scene_rgba8 = true; // the verified replacement table resolved
                assert(pipe_key(look, false, false) == 0x00907013u);
                assert(live::pipelines_ok(look, title) && creates == startup_creates);
            }
            return 0;
        }
        if (startup_case.starts_with("batch-")) {
            assert(init_scene(ctx));
            prepare_scene_pipelines(true);
            const bool retry = startup_case == "batch-retry";
            assert(creates == (retry ? 22u : 11u) && pushes == (retry ? 13u : 2u) && pops == pushes);
            assert(batch_level == 0 && polls == 0 && releases == (retry ? 11u : 0u));
            assert(g_gpu.pipelines.size() == 11);
            for (unsigned n : material_creates) assert(n == 1 + unsigned(retry));
            return 0;
        }
        const bool recovered = startup_case == "startup-recovered";
        const bool rejected = startup_case == "startup-retry" || recovered;
        const bool disabled = startup_case == "startup-disabled";
        deferred_failure = rejected;
        assert(scene_init(ctx) != disabled);
        if (disabled) {
            assert(creates == 0 && g_gpu.pipelines.empty());
            return 0;
        }
        constexpr unsigned nvariants=std::size(material_creates);
        assert(creates == nvariants && pushes == nvariants && pops == nvariants && polls == nvariants * unsigned(rejected) && releases == polls);
        for (auto count : material_creates) assert(count == 1);
        assert(g_gpu.pipelines.size() == (rejected ? 0 : nvariants));

        // Classify the measured CT24 source-alpha state via the normal GS path.
        unsigned setup[40]{};
        setup[0] = 8u | 2048u; // ABE and COLCLAMP
        setup[3] = 1;         // CT24
        setup[7] = 0x44u << 12; // (Cs - Cd) * As + Cd
        auto overlay = classify(setup, true);
        assert(overlay.ok);
        const PipelineSite observed[] = {{1310, 7, 0, 0, 4480}, {30226, 6, 180, 93, 4480}, {1309, 2, 0, 0, 4480},
            {1342, 7, 10, 10, 4480}, {1342, 7, 10, 10, 4480}, {30529, 24, 203, 101, 4480}, {24502, 2, 13, 13, 0},
            {7, 0, 0, 0, 4480}, {8182, 2, 2, 2, 0}, {8182, 2, 2, 2, 0}, {33985, 16, 0, 0, 0}};
        const unsigned keys[] = {0x00007035u, 0x00807035u, 0x04807034u, 0x00107013u, 0x08107013u,
            0x00507213u, 0x00207313u, 0x00007802u, 0x00017a35u, 0x00037a35u, 0x00607313u};
        static_assert(std::size(observed) == nvariants && std::size(keys) == nvariants);
        const auto variant = [&](unsigned i) {
            if (i == 3 || i == 4) {
                unsigned state[40]{};
                state[0] = 8u | 2048u; state[3] = 1;
                state[7] = 0x48u << 12; // Cs * As + Cd, no depth test or write
                auto look=classify(state, true);
                look.storage_depth=i==4;
                return look;
            }
            if (i == 5 || i == 6 || i == 10) {
                unsigned state[40]{};
                state[0] = 8u | 32u | 512u | 2048u; // ABE, masked Z write, ZTE, COLCLAMP
                state[3] = 1;                         // CT24
                state[6] = 0x31;                      // Z24
                state[7] = (0x68u << 12) | (2u << 8); // (Cs - 0) * FIX + Cd; GEQUAL
                if (i == 6) state[7] = (0x42u << 12) | (2u << 8); // Cd - Cs * As; GEQUAL
                if (i == 10) state[7] = (0x62u << 12) | (2u << 8); // Cd - Cs * FIX; GEQUAL
                state[9] = 64;
                const auto half = classify(state, true);
                state[9] = 128; // the FIX value is per draw, not a pipeline variant
                const auto full = classify(state, true);
                assert(half.ok && full.ok && pipe_key(half,false,false) == pipe_key(full,false,false));
                return half;
            }
            if (i >= 7) {
                unsigned state[40]{};
                state[0]=512u|2048u; state[3]=1; state[6]=0x31; state[7]=1u<<8;
                if (i!=7) {
                    state[0]|=8u|64u; // ABE, ATE, unmasked Z write
                    state[7]=(0x44u<<12)|(2u<<8)|(2u<<4)|5u;
                }
                return classify(state,true);
            }
            auto state=overlay;
            state.scene_rgba8 = i != 0;
            if (i == 2) use_gs_source_over(state);
            return state;
        };
        if (recovered) deferred_failure = false;
        for (unsigned i = 0; i < std::size(keys); ++i) {
            assert(pipe_key(variant(i), i==9, false) == keys[i]);
            if (!rejected) assert(g_gpu.pipelines.at(keys[i]) == handle);
            assert(bool(pipeline_for(variant(i),i==9,false,&observed[i])) == (!rejected || recovered));
        }
        // After an optional failure, admission can still succeed. Its result
        // (including an actual rejection) is cached on the next draw.
        deferred_failure = false;
        for (unsigned i = 0; i < std::size(keys); ++i) {
            assert(bool(pipeline_for(variant(i),i==9,false,&observed[i])) == (!rejected || recovered));
            assert(material_creates[i] == 1 + unsigned(rejected));
        }
        assert(creates == nvariants * (1 + unsigned(rejected)));
        assert(pushes == creates && pops == creates && polls == nvariants * unsigned(rejected) * (recovered ? 1u : 2u) && releases == polls);
        return 0;
    }
    g_gpu.ctx = &ctx;
    Look draw;
    draw.blend = draw.two_pass = draw.alpha_two = true;
    draw.src = kSrcA;
    draw.dst = kInvSrcA;
    draw.pabe_pass = 1;
    assert(live::pipelines_ok(draw, site));
    assert(live::pipelines_ok(draw, site));
    assert(creates == 4 && polls == 0 && releases == 0);

    deferred_failure = true;
    assert(!pipeline_for(Look{}, false, false));
    deferred_failure = false;
    assert(!pipeline_for(Look{}, false, false)); // failed PSOs remain negative-cached
    assert(creates == 5 && polls == 1 && releases == 1);

    // With and without logging, exceeding the diagnostic cap cannot stop work.
    Look extra;
    extra.scene_rgba8 = true;
    for (unsigned i = 0; i < 80; ++i) {
        extra.mask = i % 16;
        extra.ztest = i / 16 % 3;
        extra.zwrite = i >= 48;
        assert(pipeline_for(extra, false, false) == handle);
    }
    assert(creates == 85 && creates == pushes && creates == pops && polls == 1 && releases == 1);
}
