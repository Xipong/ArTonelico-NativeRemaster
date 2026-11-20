// Exercise the real scene PSO cache/validation against inert WebGPU entrypoints.
#include "../upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp"
#include <cassert>
#include <string_view>

extern const char kHwShader[] = "inert module source for the CPU fixture";

namespace {
unsigned creates = 0, pushes = 0, pops = 0, polls = 0, releases = 0;
unsigned material_creates[4]{};
bool deferred_failure = false;
std::string_view startup_case;
const auto owner = std::this_thread::get_id();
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
    assert(d == device && text(desc->compute.entryPoint) == "pc_scene_canvas");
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
    assert(d == device && filter == WGPUErrorFilter_Validation);
    assert(pushes == pops);
    ++pushes;
}
extern "C" WGPURenderPipeline wgpuDeviceCreateRenderPipeline(WGPUDevice d, const WGPURenderPipelineDescriptor *desc) {
    assert(d == device && pushes == creates + 1 && std::this_thread::get_id() == owner);
    assert(desc->fragment && desc->fragment->constantCount == 8);
    if (!startup_case.empty()) {
        assert(desc->layout == token<WGPUPipelineLayout>() && desc->vertex.module == token<WGPUShaderModule>());
        assert(desc->fragment->module == desc->vertex.module && text(desc->fragment->entryPoint) == "fs");
        assert(text(desc->vertex.entryPoint) == "vs" && desc->primitive.topology == WGPUPrimitiveTopology_TriangleList);
        assert(desc->depthStencil->format == WGPUTextureFormat_Depth32Float &&
               desc->depthStencil->depthCompare == WGPUCompareFunction_Always &&
               desc->depthStencil->depthWriteEnabled == WGPUOptionalBool_False);
        const auto &target = *desc->fragment->targets;
        assert(desc->fragment->targetCount == 1 && target.format == WGPUTextureFormat_RGBA8Unorm && target.writeMask == 7);
        const std::string_view keys[] = {"DEPTH_ONLY", "ALPHA_ONLY", "BMODE", "BFAC", "BINV", "RND", "PC_SCENE_RGBA8", "PABE_PASS"};
        const double rgba8 = desc->fragment->constants[6].value;
        assert(rgba8 == 0 || rgba8 == 1);
        const bool snapshot = desc->fragment->constants[2].value == 4;
        const bool additive = desc->fragment->constants[2].value == 2;
        if (snapshot) assert(rgba8 == 1 && !target.blend);
        else if (additive) assert(rgba8 == 0 && target.blend && target.blend->color.operation == WGPUBlendOperation_Add &&
                                  target.blend->color.srcFactor == WGPUBlendFactor_One && target.blend->color.dstFactor == WGPUBlendFactor_One);
        else assert(target.blend && target.blend->color.operation == WGPUBlendOperation_Add &&
                    target.blend->color.srcFactor == WGPUBlendFactor_SrcAlpha &&
                    target.blend->color.dstFactor == WGPUBlendFactor_OneMinusSrcAlpha);
        ++material_creates[snapshot ? 2 : additive ? 3 : unsigned(rgba8)];
        const double values[] = {0, 0, snapshot ? 4.0 : additive ? 2.0 : 1.0, 0, 0, 0.496f, rgba8, 0};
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
    assert(d == device && creates == pops + 1 && cb.mode == WGPUCallbackMode_AllowProcessEvents);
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
        const bool rejected = startup_case == "startup-retry";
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
        const PipelineSite observed[] = {{1310, 7, 0, 0, 4480}, {30226, 6, 180, 93, 4480}, {1309, 2, 0, 0, 4480}, {1342, 7, 10, 10, 4480}};
        const unsigned keys[] = {0x00007035u, 0x00807035u, 0x04807034u, 0x00107013u};
        const auto variant = [&](unsigned i) {
            if (i == 3) return Look{.src = kOne, .dst = kOne, .blend = true, .premul = 1, .mask = 7};
            auto state=overlay;
            state.scene_rgba8 = i != 0;
            if (i == 2) use_gs_source_over(state);
            return state;
        };
        for (unsigned i = 0; i < std::size(keys); ++i) {
            assert(pipe_key(variant(i), false, false) == keys[i]);
            if (!rejected) assert(g_gpu.pipelines.at(keys[i]) == handle);
            assert(live::pipelines_ok(variant(i), observed[i]) != rejected);
        }
        // A failed optional warmup leaves admission to try normally. A
        // subsequent real rejection still triggers (and caches) the fallback.
        deferred_failure = false;
        for (unsigned i = 0; i < std::size(keys); ++i) {
            assert(live::pipelines_ok(variant(i), observed[i]) != rejected);
            assert(material_creates[i] == 1 + unsigned(rejected));
        }
        assert(creates == nvariants * (1 + unsigned(rejected)));
        assert(pushes == creates && pops == creates && polls == 2 * nvariants * unsigned(rejected) && releases == polls);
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
