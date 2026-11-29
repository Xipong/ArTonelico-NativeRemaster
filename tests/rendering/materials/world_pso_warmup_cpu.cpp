// Exercise production scene PSO startup and draw lookup with an inert WebGPU device.
#include "gs/gpu/hwdraw.hpp"
#include <webgpu/wgpu.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string_view>
#include <thread>

namespace ps2::hitch {
bool on() { return false; }
}

namespace ps2::tail_trace {
using Clock = std::chrono::steady_clock;
constexpr std::uint64_t source_frame = 0;
bool includes(std::uint64_t) { return false; }
void event(const char *, std::uint64_t, std::uint64_t, std::uint64_t, Clock::time_point, Clock::time_point) {}
}

namespace ps2::gs::gpu::hw {
namespace memlog {
WGPURenderPipeline new_rpipe(WGPUDevice device, const WGPURenderPipelineDescriptor *desc) {
    return wgpuDeviceCreateRenderPipeline(device, desc);
}
void del_rpipe(WGPURenderPipeline pipeline) { wgpuRenderPipelineRelease(pipeline); }
}
namespace {
constexpr float g_round = 0.496f;
#include "world_pso_warmup_production.inc"
}
} // namespace ps2::gs::gpu::hw

namespace {
using namespace ps2::gs::gpu::hw;

template<class Handle, unsigned Id = 0>
Handle token() {
    static int storage;
    return reinterpret_cast<Handle>(&storage);
}

const auto device = token<WGPUDevice>();
const auto render_layout = token<WGPUPipelineLayout, 0>();
const auto world_layout = token<WGPUPipelineLayout, 1>();
const auto module = token<WGPUShaderModule>();
const auto owner = std::this_thread::get_id();
std::mutex create_mutex;
std::array<WGPUErrorFilter, 2> scopes{};
unsigned scope_count{};
bool reject_batch{}, reject_world{};
unsigned batch_creates{}, create_count{}, releases{};

struct Pipeline {
    WorldPath path;
    bool released;
};
std::array<Pipeline, 128> pipelines{};
constexpr std::array<WorldPath, 5> paths{
    WorldPath::none, WorldPath::field, WorldPath::model, WorldPath::particle, WorldPath::particle_model,
};

std::string_view text(WGPUStringView value) {
    return value.length == WGPU_STRLEN ? std::string_view(value.data) : std::string_view(value.data, value.length);
}

const Pipeline &record(WGPURenderPipeline handle) {
    assert(handle);
    return *reinterpret_cast<const Pipeline *>(handle);
}

Look boundary_material() {
    Look look{};
    look.ok = true;
    look.blend = true;
    look.src = kOne;
    look.dst = kZero;
    look.ztest = 1;
    look.zwrite = true;
    look.mask = 7;
    look.two_pass = true;
    look.sloped_depth = true;
    look.native_compose = true;
    return look;
}

// These two keys are the measured color/depth misses on the first Viola field source.
constexpr std::uint32_t color_key = 0x30017a03u;
constexpr std::uint32_t depth_key = 0x30037a03u;
constexpr WorldPath measured_path = WorldPath::field;

void check_boundary_draw(bool retry) {
    const auto look = boundary_material();
    assert(pipe_key(look, false, false) == color_key);
    assert(pipe_key(look, true, false) == depth_key);
    const unsigned before = create_count;
    const auto color = pipeline_for(look, false, false, nullptr, PipelineUse::Draw, measured_path);
    const auto depth = pipeline_for(look, true, false, nullptr, PipelineUse::Draw, measured_path);
    assert(color != depth);
    assert(record(color).path == measured_path && !record(color).released);
    assert(record(depth).path == measured_path && !record(depth).released);
    assert(create_count == before + (retry ? 2 : 0));
    assert(pipeline_for(look, false, false, nullptr, PipelineUse::Draw, measured_path) == color);
    assert(pipeline_for(look, true, false, nullptr, PipelineUse::Draw, measured_path) == depth);
    assert(create_count == before + (retry ? 2 : 0));
}

void check_shared_key() {
    Look look{};
    look.ok = true;
    look.src = kOne;
    look.mask = 7;
    assert(pipe_key(look, false, false) == 0x00007002u);
    const auto before = create_count;
    std::array<WGPURenderPipeline, paths.size()> handles{};
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const auto h = pipeline_for(look, false, false, nullptr, PipelineUse::Draw, paths[i]);
        assert(record(h).path == paths[i] && !record(h).released);
        assert(std::find(handles.begin(), handles.begin() + i, h) == handles.begin() + i);
        handles[i] = h;
    }
    assert(create_count == before);
}
} // namespace

extern "C" void wgpuDevicePushErrorScope(WGPUDevice d, WGPUErrorFilter filter) {
    assert(d == device && std::this_thread::get_id() == owner);
    assert(scope_count < scopes.size());
    assert(scope_count == 0 || (scopes[0] == WGPUErrorFilter_OutOfMemory && filter == WGPUErrorFilter_Validation));
    scopes[scope_count++] = filter;
}

extern "C" WGPURenderPipeline wgpuDeviceCreateRenderPipeline(WGPUDevice d, const WGPURenderPipelineDescriptor *desc) {
    assert(d == device && desc && desc->fragment);
    assert(scope_count == 2 || (scope_count == 1 && std::this_thread::get_id() == owner));
    const auto entry = text(desc->vertex.entryPoint);
    assert(desc->vertex.module == module && desc->fragment->module == module);
    const auto &layout = *desc->vertex.buffers;
    assert(desc->vertex.bufferCount == 1 && desc->fragment->targetCount == 2);
    WorldPath path = WorldPath::none;
    if (entry == "vs_world") {
        assert(desc->layout == world_layout && desc->vertex.constantCount == 1);
        const auto &constant = desc->vertex.constants[0];
        assert(text(constant.key) == "WORLD_PATH" && constant.value >= 0 && constant.value <= 3);
        path = static_cast<WorldPath>(static_cast<unsigned>(constant.value));
        assert(layout.arrayStride == sizeof(std::uint32_t) && layout.attributeCount == 1);
    } else {
        assert((entry == "vs" || entry == "vs_depth") && desc->layout == render_layout);
        assert(desc->vertex.constantCount == 0 && layout.attributeCount == 6);
    }
    std::lock_guard lock(create_mutex);
    if (scope_count == 2) ++batch_creates;
    assert(create_count < pipelines.size());
    auto &pipeline = pipelines[create_count++];
    pipeline = {path, false};
    return reinterpret_cast<WGPURenderPipeline>(&pipeline);
}

extern "C" WGPUFuture wgpuDevicePopErrorScope(WGPUDevice d, WGPUPopErrorScopeCallbackInfo callback) {
    assert(d == device && scope_count && std::this_thread::get_id() == owner);
    const bool batch_validation = scope_count == 2;
    const bool serial_validation = scope_count == 1 && scopes[0] == WGPUErrorFilter_Validation;
    const bool reject = (batch_validation && reject_batch) ||
                        (serial_validation && reject_world && pipelines[create_count - 1].path != WorldPath::none);
    --scope_count;
    callback.callback(WGPUPopErrorScopeStatus_Success, reject ? WGPUErrorType_Validation : WGPUErrorType_NoError,
                      {}, callback.userdata1, callback.userdata2);
    return {};
}

extern "C" WGPUBool wgpuDevicePoll(WGPUDevice, WGPUBool, const WGPUSubmissionIndex *) { std::abort(); }

extern "C" void wgpuRenderPipelineRelease(WGPURenderPipeline handle) {
    auto &p = *reinterpret_cast<Pipeline *>(handle);
    assert(!p.released);
    p.released = true;
    ++releases;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const std::string_view mode = argv[1];
    const bool parallel = mode.starts_with("batch");
    reject_batch = mode == "batch-retry";
    reject_world = mode == "serial-retry";
    Context context{};
    context.device = device;
    g_gpu.ctx = &context;
    g_gpu.render_module = module;
    g_gpu.render_pl = render_layout;
    g_gpu.world_pl = world_layout;

    prepare_scene_pipelines(parallel);
    assert(scope_count == 0);
    assert(bool(batch_creates) == parallel);
    if (reject_batch) {
        assert(releases == batch_creates && create_count == 2 * batch_creates);
        for (unsigned i = 0; i < batch_creates; ++i) assert(pipelines[i].released);
    } else if (reject_world) {
        assert(releases >= 2);
    } else {
        assert(!releases);
    }

    const bool retry = reject_world;
    reject_world = false;
    check_boundary_draw(retry);
    if (retry) prepare_scene_pipelines(parallel);
    if (mode == "batch-qa") {
        const auto before = create_count;
        // The same material is explicit in GS and all four World caches.
        // The duplicate in decimal must not result in another build.
        assert(setenv("AT1_RENDER_WARM_KEYS",
            "0x00007002,field:0x00007002,model:0x00007002,particle:0x00007002,"
            "particle_model:0x00007002,model:28674", 1) == 0);
        prepare_scene_pipelines(parallel);
        assert(create_count == before + paths.size());
        check_shared_key();
    }
    const auto before = create_count;
    prepare_scene_pipelines(parallel);
    assert(create_count == before); // A repeated startup request must deduplicate every path.
}
