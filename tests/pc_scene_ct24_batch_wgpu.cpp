// Complete production upload shader + native scene batching/encoder on Vulkan.
// The fixture seeds an admitted scene; it does not claim gameplay admission.
#include "hwdraw.cpp"
#include "ct24_batch_inputs.inc"
#include <iostream>
#include <stdexcept>

namespace ps2::gs::gpu::hw {
namespace {
void check(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }

struct Device {
    WGPUInstance instance{};
    WGPUAdapter adapter{};
    WGPUDevice device{};
    WGPUQueue queue{};
    std::atomic<unsigned> errors{0};
    Device() {
        instance = wgpuCreateInstance(nullptr);
        auto options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
        options.backendType = WGPUBackendType_Vulkan;
        options.forceFallbackAdapter = WGPU_TRUE;
        auto ac = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        ac.mode = WGPUCallbackMode_AllowProcessEvents; ac.userdata1 = this;
        ac.callback = [](WGPURequestAdapterStatus s, WGPUAdapter a, WGPUStringView, void *p, void *) {
            static_cast<Device *>(p)->adapter = s == WGPURequestAdapterStatus_Success ? a : nullptr;
        };
        wgpuInstanceRequestAdapter(instance, &options, ac);
        wgpuInstanceProcessEvents(instance);
        check(adapter, "offscreen Vulkan adapter");
        auto info = WGPU_ADAPTER_INFO_INIT;
        wgpuAdapterGetInfo(adapter, &info);
        check(info.backendType == WGPUBackendType_Vulkan && info.adapterType == WGPUAdapterType_CPU,
              "expected software Vulkan");
        std::cout << "adapter=" << std::string(info.device.data, info.device.length) << '\n';
        wgpuAdapterInfoFreeMembers(info);
        auto desc = WGPU_DEVICE_DESCRIPTOR_INIT;
        desc.uncapturedErrorCallbackInfo.userdata1 = this;
        desc.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const *, WGPUErrorType, WGPUStringView m, void *p, void *) {
            ++static_cast<Device *>(p)->errors;
            std::cerr << std::string(m.data, m.length) << '\n';
        };
        auto dc = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
        dc.mode = WGPUCallbackMode_AllowProcessEvents; dc.userdata1 = this;
        dc.callback = [](WGPURequestDeviceStatus s, WGPUDevice d, WGPUStringView, void *p, void *) {
            static_cast<Device *>(p)->device = s == WGPURequestDeviceStatus_Success ? d : nullptr;
        };
        wgpuAdapterRequestDevice(adapter, &desc, dc);
        wgpuInstanceProcessEvents(instance);
        check(device, "offscreen device");
        queue = wgpuDeviceGetQueue(device);
    }
    WGPUBuffer buffer(std::size_t bytes, WGPUBufferUsage usage, const void *data = nullptr) const {
        auto desc = WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size = bytes; desc.usage = usage;
        const auto result = wgpuDeviceCreateBuffer(device, &desc);
        check(result, "buffer allocation");
        if (data) wgpuQueueWriteBuffer(queue, result, 0, data, bytes);
        return result;
    }
    std::vector<unsigned> read(WGPUBuffer buffer, std::size_t bytes) const {
        WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Aborted;
        auto cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents; cb.userdata1 = &status;
        cb.callback = [](WGPUMapAsyncStatus s, WGPUStringView, void *p, void *) {
            *static_cast<WGPUMapAsyncStatus *>(p) = s;
        };
        wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, bytes, cb);
        wgpuDevicePoll(device, true, nullptr); wgpuInstanceProcessEvents(instance);
        check(status == WGPUMapAsyncStatus_Success, "native image readback");
        const auto *words = static_cast<const unsigned *>(wgpuBufferGetConstMappedRange(buffer, 0, bytes));
        check(words, "native image map");
        std::vector<unsigned> result(words, words + bytes / 4);
        wgpuBufferUnmap(buffer);
        return result;
    }
};

std::vector<std::array<unsigned, 64>> parameters;
unsigned emit_params(const std::initializer_list<unsigned> &words) {
    check(words.size() <= 64, "parameter ABI overflow");
    parameters.emplace_back();
    std::copy(words.begin(), words.end(), parameters.back().begin());
    return unsigned(parameters.size() - 1) * 256;
}
struct Tile { unsigned x, y, w, h; };
unsigned color_at(unsigned x, unsigned y, unsigned bp) {
    const auto seed = bp ? 91u : 7u;
    return ((17*x + 3*y + seed) & 255u) | (((5*x + 29*y + seed) & 255u) << 8)
        | (((37*x + 11*y + seed) & 255u) << 16);
}

// Captured admission states, not the startup profile. Observe the real Vulkan
// cache/driver boundary independently of the CPU fixture's descriptor checks.
void check_opening_pipelines() {
    std::uint32_t s[40]{};
    s[0] = 8u | 32u | 512u | 2048u;
    s[3] = 1; s[6] = 0x31; s[7] = (0x42u << 12) | (2u << 8);
    const auto probe = [&](const PipelineSite &site, std::uint32_t key, bool prepared) {
        const auto l = classify(s, true);
        check(l.ok && !l.skip && pipe_key(l, false, false) == key, "captured CT24 pipeline state");
        const auto count = g_gpu.pipelines.size();
        check(g_gpu.pipelines.contains(key) == prepared, "wrong startup pipeline set");
        const auto start = std::chrono::steady_clock::now();
        check(live::pipelines_ok(l, site), "native admission failed");
        const auto end = std::chrono::steady_clock::now();
        check(live::pipelines_ok(l, site), "repeat admission failed");
        check(g_gpu.pipelines.at(key) && g_gpu.pipelines.size() == count + !prepared, "wrong admission cache delta");
        std::cout << "PSO key=0x" << std::hex << key << std::dec << " prepared=" << prepared
                  << " admit_new=" << g_gpu.pipelines.size()-count << " first_admit_ms="
                  << std::chrono::duration<double, std::milli>(end-start).count() << '\n';
    };
    probe({24502, 2, 13, 13, 0}, 0x00207313u, true);
    // Another capture key is intentionally NOT prepared: source additive,
    // ALWAYS with Z writes. It must still compile and cache on normal admission.
    s[0] &= ~32u; s[7] = (0x48u << 12) | (1u << 8);
    probe({30582, 6, 61, 33, 4480}, 0x00107813u, false);
}

struct Fixture {
    Device gpu;
    unsigned scale, width, height, pitch;
    bool wide;
    WGPUBuffer vram{}, tables{}, clut{};
    WGPUBindGroupLayout layout{};
    WGPUComputePipeline upload{};

    Fixture(unsigned s, unsigned w, unsigned h, bool is_wide)
        : scale(s), width(w), height(h), pitch((w + 63) & ~63u), wide(is_wide) {
        ps2::gs::build_tables();
        std::vector<unsigned> swizzle; ps2::gs::swizzle_tables(swizzle);
        constexpr auto usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst;
        std::vector<unsigned> initial((ps2::gs::kMemorySize / 4) * scale * scale, 0xd76ca62au);
        vram = gpu.buffer(initial.size() * 4, usage, initial.data());
        tables = gpu.buffer(swizzle.size() * 4, usage, swizzle.data());
        clut = gpu.buffer(2048, usage);
        std::array<WGPUBindGroupLayoutEntry, 8> entries;
        for (unsigned i = 0; i < entries.size(); ++i) {
            auto &e = entries[i]; e = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
            e.binding = i; e.visibility = WGPUShaderStage_Compute;
            e.buffer.type = i == 2 ? WGPUBufferBindingType_Uniform :
                (i == 1 || i == 3 || i == 6) ? WGPUBufferBindingType_ReadOnlyStorage : WGPUBufferBindingType_Storage;
            e.buffer.hasDynamicOffset = i == 2;
            if (i == 2) e.buffer.minBindingSize = 256;
        }
        auto desc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        desc.entries = entries.data(); desc.entryCount = entries.size();
        layout = wgpuDeviceCreateBindGroupLayout(gpu.device, &desc);
        Context ctx{gpu.device, gpu.queue, vram, tables, clut, layout, scale, kFixtureGsShader};
        check(scene_init(ctx), "production scene init");
        check_opening_pipelines();
        scene_extent(width, height, 640, 448, wide);

        auto source = WGPU_SHADER_SOURCE_WGSL_INIT; source.code = sv(kFixtureGsShader);
        auto md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT; md.nextInChain = &source.chain;
        const auto module = wgpuDeviceCreateShaderModule(gpu.device, &md);
        auto pd = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT; pd.bindGroupLayoutCount = 1; pd.bindGroupLayouts = &layout;
        const auto pl = wgpuDeviceCreatePipelineLayout(gpu.device, &pd);
        auto constant = WGPU_CONSTANT_ENTRY_INIT; constant.key = sv("SCALE"); constant.value = scale;
        auto cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.layout = pl; cd.compute.module = module; cd.compute.entryPoint = sv("upload");
        cd.compute.constantCount = 1; cd.compute.constants = &constant;
        upload = wgpuDeviceCreateComputePipeline(gpu.device, &cd);
        wgpuPipelineLayoutRelease(pl); wgpuShaderModuleRelease(module);
        check(upload && !gpu.errors, "production upload pipeline");
    }

    std::vector<unsigned> run(unsigned bp, const char *label, const std::vector<Tile> &tiles,
                              bool batched, unsigned expected_mirrors) {
        using namespace live;
        scene_reset(); parameters.clear();
        SC.gen = make_gen(width, height, 640, 448);
        check(bool(SC.gen), "native color attachment");
        SC.valid = true; SC.fbp = bp; SC.fbw = 10; SC.fpsm = 1;
        Rect view; view.add(0, 0, 639, 447);
        SC.color_pages = scene_pages(bp, 10, 1, view); SC.depth_pages.reset();
        std::vector<unsigned> initial(width * height);
        for (unsigned i = 0; i < initial.size(); ++i)
            initial[i] = ((37*i + 19) & 255u) << 24 | ((53*i + 31) & 255u) << 16
                | ((17*i + 43) & 255u) << 8 | ((23*i + 73) & 255u);
        auto target = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; target.texture = SC.gen->color;
        auto rows = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT; rows.bytesPerRow = width * 4; rows.rowsPerImage = height;
        const WGPUExtent3D size{width, height, 1};
        wgpuQueueWriteTexture(gpu.queue, &target, initial.data(), initial.size() * 4, &rows, &size);

        std::vector<unsigned> arena(tiles.size() * 12), coverage(640 * 448);
        unsigned total = 0;
        for (unsigned i = 0; i < tiles.size(); ++i) {
            const auto &t = tiles[i];
            const auto payload = unsigned(arena.size());
            arena.resize(arena.size() + (t.w * t.h * 3 + 3) / 4);
            auto *bytes = reinterpret_cast<unsigned char *>(arena.data() + payload);
            for (unsigned y = 0; y < t.h; ++y) for (unsigned x = 0; x < t.w; ++x) {
                check(!coverage[(t.y + y) * 640 + t.x + x], "fixture uploads overlap");
                coverage[(t.y + y) * 640 + t.x + x] = 1;
                const auto rgb = color_at(t.x + x, t.y + y, bp);
                for (unsigned ch = 0; ch < 3; ++ch) bytes[(y * t.w + x) * 3 + ch] = rgb >> (ch * 8);
            }
            // Both banks deliberately use BP=0; Y=448 must rebase to BP=0x1180.
            const unsigned rec[]{0, 10, 1, t.x, t.y + (bp ? 448 : 0), t.w, 0, t.w * t.h,
                                 payload, 0, 24, total};
            std::copy(std::begin(rec), std::end(rec), arena.begin() + i * 12);
            total += t.w * t.h;
        }
        const unsigned canonical_param = emit_params({0, unsigned(tiles.size()), total});
        scene_position(1); // native mirrors run AFTER the canonical upload dispatch.
        if (batched) scene_begin_uploads();
        for (unsigned i = 0; i < tiles.size(); ++i)
            scene_writer(0, ps2::gs::kMemorySize, 1, arena.data() + i * 12, emit_params);
        if (batched) scene_end_uploads();
        check(SC.valid, "certified CT24 group invalidated native scene");
        check(LV.ops.size() == expected_mirrors, "wrong final dirty-rectangle count");
        for (const auto &op : LV.ops) {
            check(op.kind == LOp::SceneCanvas && op.after == 1, "mirror lost canonical upload boundary");
            check(parameters.at(op.param / 256)[24] == (batched ? 2u : 1u), "wrong canvas source mode");
        }

        const auto param_buf = gpu.buffer(parameters.size() * 256, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst,
                                          parameters.data());
        const auto data_buf = gpu.buffer(arena.size() * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst, arena.data());
        const WGPUBuffer dummy[]{gpu.buffer(256, WGPUBufferUsage_Storage), gpu.buffer(256, WGPUBufferUsage_Storage),
                                 gpu.buffer(256, WGPUBufferUsage_Storage)};
        const WGPUBuffer buffers[]{vram, tables, param_buf, data_buf, clut, dummy[0], dummy[1], dummy[2]};
        WGPUBindGroupEntry entries[8];
        for (unsigned i = 0; i < 8; ++i) {
            entries[i] = WGPU_BIND_GROUP_ENTRY_INIT; entries[i].binding = i; entries[i].buffer = buffers[i];
            entries[i].size = i == 2 ? 256 : WGPU_WHOLE_SIZE;
        }
        auto bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT; bd.layout = layout; bd.entryCount = 8; bd.entries = entries;
        const auto group = wgpuDeviceCreateBindGroup(gpu.device, &bd);
        const auto readback = gpu.buffer(std::size_t(pitch) * height * 4, WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead);
        const auto encoder = wgpuDeviceCreateCommandEncoder(gpu.device, nullptr);
        check(!scene_encode(encoder, 0, nullptr, group) && LV.cursor == 0, "mirror ran before upload");
        const auto pass = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(pass, upload);
        wgpuComputePassEncoderSetBindGroup(pass, 0, group, 1, &canonical_param);
        const auto groups = (total + 63) / 64;
        wgpuComputePassEncoderDispatchWorkgroups(pass, std::min(groups, 1024u), (groups + 1023) / 1024, 1);
        wgpuComputePassEncoderEnd(pass); wgpuComputePassEncoderRelease(pass);
        check(!scene_encode(encoder, 1, nullptr, group), "mirror left compute pass open");
        auto destination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT; destination.buffer = readback;
        destination.layout.bytesPerRow = pitch * 4; destination.layout.rowsPerImage = height;
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &target, &destination, &size);
        // Exercise real encoder ownership of transient canvas bind groups
        // and textures after the recording owner drops its references.
        if (batched) scene_submitted();
        const auto commands = wgpuCommandEncoderFinish(encoder, nullptr);
        wgpuQueueSubmit(gpu.queue, 1, &commands);
        const auto padded = gpu.read(readback, std::size_t(pitch) * height * 4);
        std::vector<unsigned> actual(initial.size());
        unsigned changed = 0, untouched = 0;
        for (unsigned y = 0; y < height; ++y) for (unsigned x = 0; x < width; ++x) {
            // Independent integer sample-center oracle; outside the 4:3 source
            // in a wide view remains the exact original native attachment.
            const int sx = wide ? int(std::floor(double((4LL * (2*x + 1) - width) * 640) / (6 * width)))
                                : int(std::uint64_t(2*x + 1) * 640 / (2 * width));
            const unsigned sy = std::uint64_t(2*y + 1) * 448 / (2 * height);
            const unsigned at = y * width + x;
            const bool dirty = sx >= 0 && sx < 640 && coverage[sy * 640 + unsigned(sx)];
            const unsigned expected = dirty ? (initial[at] & 0xff000000u) | color_at(unsigned(sx), sy, bp) : initial[at];
            actual[at] = padded[y * pitch + x];
            if (actual[at] != expected) {
                std::cerr << "pixel mismatch " << label << " bank=" << bp << " scale=" << scale << " at=" << x << ',' << y
                          << " expected=" << std::hex << expected << " actual=" << actual[at] << std::dec << '\n';
                throw std::runtime_error("CT24 RGB/alpha/hole preservation failed");
            }
            dirty ? ++changed : ++untouched;
        }
        check(changed && !gpu.errors, "no changed pixels or GPU validation error");
        std::cout << "PASS CT24 batch " << label << " bank=" << bp << " scale=" << scale
                  << " uploads=" << tiles.size() << " mirrors=" << expected_mirrors
                  << " checked=" << actual.size() << " changed=" << changed << " untouched=" << untouched << '\n';
        if (!batched) scene_submitted();
        wgpuCommandBufferRelease(commands); wgpuCommandEncoderRelease(encoder); wgpuBufferRelease(readback);
        wgpuBindGroupRelease(group); wgpuBufferRelease(param_buf); wgpuBufferRelease(data_buf);
        for (const auto buffer : dummy) wgpuBufferRelease(buffer);
        return actual;
    }
};

#include "native_dialogue_canvas_wgpu.inc"

int run(int argc, char **argv) {
    check(argc == 5 || argc == 6, "usage: ct24-batch SCALE WIDTH HEIGHT WIDE [DIALOGUE_CANVASES]");
    Fixture fixture(std::stoul(argv[1]), std::stoul(argv[2]), std::stoul(argv[3]), std::stoul(argv[4]));
    if(argc==6) {dialogue_canvases(fixture,argv[5]);return 0;}
    std::vector<Tile> row, column;
    for (unsigned y = 0; y < 448; y += 16) for (unsigned x = 0; x < 640; x += 16) row.push_back({x,y,16,16});
    for (unsigned x = 0; x < 640; x += 16) for (unsigned y = 0; y < 448; y += 16) column.push_back({x,y,16,16});
    const std::vector<Tile> holes{{0,0,16,16},{16,0,16,16},{0,16,16,16}};
    const std::vector<Tile> patches{{61,31,5,4},{599,405,7,9}};
    for (unsigned bp : {0u, 0x1180u}) {
        const auto first = fixture.run(bp, "row-grid", row, true, 1);
        check(first == fixture.run(bp, "column-grid", column, true, 1), "tile order changed pixels");
        fixture.run(bp, "hole", holes, true, 2);
        const auto old = fixture.run(bp, "packed-patches", patches, false, 2);
        check(old == fixture.run(bp, "vram-patches", patches, true, 2), "packed and VRAM canvas paths differ");
    }
    return 0;
}
} // namespace
} // namespace ps2::gs::gpu::hw

int main(int argc, char **argv) try {
    return ps2::gs::gpu::hw::run(argc, argv);
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 2;
}
