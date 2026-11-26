// Synthetic no-window proof: production triangle record -> raster -> DISPLAY -> blit.
#include "render_gs_memory.inc"
#include "gs/gpu/setup.hpp"
#include "ps2/native_video.hpp"
#include <webgpu/wgpu.h>
#include <array>
#include <atomic>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using U = std::uint32_t;
constexpr U width = 640, height = 448, tile = 16;

std::atomic<unsigned> errors{0};
WGPUStringView text(const char *p) { return {p, std::strlen(p)}; }
void require(bool condition, const char *why) { if (!condition) throw std::runtime_error(why); }
void message(WGPUStringView s) { if (s.data) std::cerr.write(s.data, s.length); std::cerr << '\n'; }
template<typename T> struct Reply { T result{}; std::atomic<bool> done{false}; };
struct GPU {
    WGPUInstance inst;
    WGPUAdapter adapter;
    WGPUDevice device;
    WGPUQueue queue;
    GPU() {
        WGPUInstanceExtras extras{};
        extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
        extras.backends = WGPUInstanceBackend_Vulkan;
        extras.flags = WGPUInstanceFlag_Validation;
        auto id = WGPU_INSTANCE_DESCRIPTOR_INIT;
        id.nextInChain = &extras.chain;
        inst = wgpuCreateInstance(&id);
        auto options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
        options.backendType = WGPUBackendType_Vulkan;
        options.powerPreference = WGPUPowerPreference_HighPerformance;
        Reply<WGPUAdapter> a;
        auto acb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        acb.mode = WGPUCallbackMode_AllowProcessEvents;
        acb.userdata1 = &a;
        acb.callback = [](WGPURequestAdapterStatus s, WGPUAdapter h, WGPUStringView m, void *p, void *) {
            auto &r = *static_cast<Reply<WGPUAdapter> *>(p);
            if (s == WGPURequestAdapterStatus_Success) r.result = h; else message(m);
            r.done = true;
        };
        wgpuInstanceRequestAdapter(inst, &options, acb);
        while (!a.done) wgpuInstanceProcessEvents(inst);
        adapter = a.result;
        require(adapter, "no Vulkan adapter");
        auto info = WGPU_ADAPTER_INFO_INIT;
        require(wgpuAdapterGetInfo(adapter, &info) == WGPUStatus_Success, "adapter info");
        std::cout << "Adapter: " << std::string_view(info.device.data, info.device.length) << ", backend=" << info.backendType << '\n';
        wgpuAdapterInfoFreeMembers(info);
        auto desc = WGPU_DEVICE_DESCRIPTOR_INIT;
        desc.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const *, WGPUErrorType, WGPUStringView s, void *, void *) { ++errors; message(s); };
        Reply<WGPUDevice> d;
        auto dcb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
        dcb.mode = WGPUCallbackMode_AllowProcessEvents;
        dcb.userdata1 = &d;
        dcb.callback = [](WGPURequestDeviceStatus s, WGPUDevice h, WGPUStringView m, void *p, void *) {
            auto &r = *static_cast<Reply<WGPUDevice> *>(p);
            if (s == WGPURequestDeviceStatus_Success) r.result = h; else message(m);
            r.done = true;
        };
        wgpuAdapterRequestDevice(adapter, &desc, dcb);
        while (!d.done) wgpuInstanceProcessEvents(inst);
        device = d.result;
        require(device, "no device");
        queue = wgpuDeviceGetQueue(device);
    }
    WGPUBuffer buffer(std::uint64_t size, WGPUBufferUsage usage) {
        auto d = WGPU_BUFFER_DESCRIPTOR_INIT; d.size = size; d.usage = usage;
        return wgpuDeviceCreateBuffer(device, &d);
    }
    WGPUShaderModule shader(const char *path) {
        std::ifstream f(path, std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>(f), {}};
        require(!bytes.empty(), "shader missing");
        auto code = WGPU_SHADER_SOURCE_WGSL_INIT; code.code = {bytes.data(), bytes.size()};
        auto d = WGPU_SHADER_MODULE_DESCRIPTOR_INIT; d.nextInChain = &code.chain;
        return wgpuDeviceCreateShaderModule(device, &d);
    }
    void dump(WGPUBuffer from, std::size_t size, const std::string &name) {
        Reply<WGPUMapAsyncStatus> m;
        auto cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents; cb.userdata1 = &m;
        cb.callback = [](WGPUMapAsyncStatus s, WGPUStringView, void *p, void *) {
            auto &r = *static_cast<Reply<WGPUMapAsyncStatus> *>(p); r.result = s; r.done = true;
        };
        wgpuBufferMapAsync(from, WGPUMapMode_Read, 0, size, cb);
        wgpuDevicePoll(device, true, nullptr);
        wgpuInstanceProcessEvents(inst);
        require(!errors && m.done && m.result == WGPUMapAsyncStatus_Success, "GPU validation/readback failed");
        auto data = static_cast<const char *>(wgpuBufferGetConstMappedRange(from, 0, size));
        require(data, "empty map");
        { std::ofstream f(name, std::ios::binary); f.write(data, size); require(bool(f), "dump failed"); }
        wgpuBufferUnmap(from);
    }
};
}

int main(int argc, char **argv) {
    try {
        require(argc == 7, "usage: render-percent-wgpu gs.wgsl blit.wgsl output-prefix diagnostic-gs-grid output-width output-height");
        using namespace ps2::gs;
        namespace v = ps2::native_video;
        const U scale = std::stoul(argv[4]); // Explicit legacy shader control, not a PLAYER render preset.
        require(scale > 0 && scale <= v::kMaxScale, "invalid diagnostic grid");
        const U out_w = std::stoul(argv[5]), out_h = std::stoul(argv[6]);
        require(out_w > 0 && out_h > 0 && out_w <= 4096 && out_h <= 4096 && out_w % 64 == 0, "invalid readback extent");
        const U sx = width * scale, sy = height * scale;
        const U at = 16; // nonzero retained field offset
        const std::uint64_t raw_size = std::uint64_t(sx) * sy * 4;
        GPU gpu;
        auto gs = gpu.shader(argv[1]);
        auto blit = gpu.shader(argv[2]);
        std::vector<U> tables;
        build_tables(); swizzle_tables(tables);
        constexpr U prim = 0, setup = 32, list = 80;
        const U tiles_x = (sx + tile - 1) / tile, tiles_y = (sy + tile - 1) / tile, count = tiles_x * tiles_y;
        std::vector<U> arena(list + 2 * (count + 1) + 1);
        constexpr U scx = (width - 1) << 16, scy = (height - 1) << 16;
        const Vertex tri[3] = {{1401, 619, 0, 240, 196, 73, 1}, {8927, 2351, 0, 240, 196, 73, 1}, {3115, 6377, 0, 240, 196, 73, 1}};
        int box[4];
        auto *record = arena.data() + prim;
        require(gpu::prim_setup::triangle(record, box, tri, 0, 0, float(scale), scx, scy, false, false), "triangle setup failed");
        record[2] = U(box[0]) | U(box[1]) << 16;
        record[3] = U(box[2]) | U(box[3]) << 16;
        auto *state = arena.data() + setup;
        state[0] = 32 | 2048; state[2] = 10; state[7] = 1 << 20;
        state[10] = scx; state[11] = scy; state[24] = 0xffffffff;
        for (U at : {25u, 30u, 35u}) {
            state[at + 1] = 10; state[at + 3] = 86; state[at + 4] = 0xffffffff;
        }
        for (U n = 0; n < count; ++n) {
            arena[list + n * 2] = (n % tiles_x) | ((n / tiles_x) << 16);
            // Each tile gets a one-item list containing the same shape index.
            arena[list + n * 2 + 1] = n;
        }
        arena[list + count * 2 + 1] = count;
        const U prim_lists = list + (count + 1) * 2;
        arena.resize(prim_lists + (count + 1) / 2); // all list entries select triangle zero
        U raster[64] = {list, prim, setup, count, prim_lists}; raster[9] = raster[10] = 0xffffffff;
        U display[64] = {0,10,0,0,0,width,height,0,at};
        const std::uint64_t vram_bytes = std::uint64_t(8192) * 10 * (height / 32) * scale * scale;
        std::uint64_t sizes[] = {vram_bytes, tables.size() * 4, 512, arena.size() * 4, 2048, at * 4 + raw_size, 4, 4};
        WGPUBuffer buffers[8]; WGPUBindGroupLayoutEntry entries[8]; WGPUBindGroupEntry bindings[8];
        for (U i = 0; i < 8; ++i) {
            buffers[i] = gpu.buffer(sizes[i], (i == 2 ? WGPUBufferUsage_Uniform : WGPUBufferUsage_Storage) | WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc);
            entries[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
            entries[i].binding = i; entries[i].visibility = WGPUShaderStage_Compute;
            entries[i].buffer.type = i == 2 ? WGPUBufferBindingType_Uniform : (i == 1 || i == 3 || i == 6) ? WGPUBufferBindingType_ReadOnlyStorage : WGPUBufferBindingType_Storage;
            entries[i].buffer.hasDynamicOffset = i == 2;
            entries[i].buffer.minBindingSize = i == 2 ? 256 : 0;
            bindings[i] = WGPU_BIND_GROUP_ENTRY_INIT; bindings[i].binding = i; bindings[i].buffer = buffers[i]; bindings[i].size = i == 2 ? 256 : sizes[i];
        }
        auto ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT; ld.entryCount = 8; ld.entries = entries;
        auto layout = wgpuDeviceCreateBindGroupLayout(gpu.device, &ld);
        auto bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT; bd.layout = layout; bd.entryCount = 8; bd.entries = bindings;
        auto group = wgpuDeviceCreateBindGroup(gpu.device, &bd);
        auto pd = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT; pd.bindGroupLayoutCount = 1; pd.bindGroupLayouts = &layout;
        auto pl = wgpuDeviceCreatePipelineLayout(gpu.device, &pd);
        WGPUConstantEntry constants[2] = {WGPU_CONSTANT_ENTRY_INIT, WGPU_CONSTANT_ENTRY_INIT};
        constants[0].key = text("SCALE"); constants[0].value = scale;
        constants[1].key = text("TILE"); constants[1].value = tile;
        auto cp = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT; cp.layout = pl; cp.compute.module = gs;
        cp.compute.constants = constants; cp.compute.constantCount = 2; cp.compute.entryPoint = text("raster");
        auto raster_pipe = wgpuDeviceCreateComputePipeline(gpu.device, &cp);
        cp.compute.constantCount = 1; cp.compute.entryPoint = text("display");
        auto display_pipe = wgpuDeviceCreateComputePipeline(gpu.device, &cp);
        wgpuQueueWriteBuffer(gpu.queue, buffers[1], 0, tables.data(), sizes[1]);
        wgpuQueueWriteBuffer(gpu.queue, buffers[2], 0, raster, sizeof raster);
        wgpuQueueWriteBuffer(gpu.queue, buffers[2], 256, display, sizeof display);
        wgpuQueueWriteBuffer(gpu.queue, buffers[3], 0, arena.data(), sizes[3]);
        auto enc = wgpuDeviceCreateCommandEncoder(gpu.device, nullptr);
        auto compute = wgpuCommandEncoderBeginComputePass(enc, nullptr);
        U offset = 0;
        wgpuComputePassEncoderSetPipeline(compute, raster_pipe);
        wgpuComputePassEncoderSetBindGroup(compute, 0, group, 1, &offset);
        wgpuComputePassEncoderDispatchWorkgroups(compute, std::min(count, 1024u), (count + 1023) / 1024, 1);
        offset = 256;
        wgpuComputePassEncoderSetPipeline(compute, display_pipe);
        wgpuComputePassEncoderSetBindGroup(compute, 0, group, 1, &offset);
        wgpuComputePassEncoderDispatchWorkgroups(compute, (sx + 7) / 8, (sy + 7) / 8, 1);
        wgpuComputePassEncoderEnd(compute);
        auto raw = gpu.buffer(raw_size, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        wgpuCommandEncoderCopyBufferToBuffer(enc, buffers[5], at * 4, raw, 0, raw_size);
        auto color = WGPU_COLOR_TARGET_STATE_INIT; color.format = WGPUTextureFormat_RGBA8Unorm;
        auto frag = WGPU_FRAGMENT_STATE_INIT; frag.module = blit; frag.entryPoint = text("fs"); frag.targetCount = 1; frag.targets = &color;
        auto rp = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT; rp.vertex.module = blit; rp.vertex.entryPoint = text("vs"); rp.fragment = &frag;
        auto pipe = wgpuDeviceCreateRenderPipeline(gpu.device, &rp);
        auto uniform = gpu.buffer(32, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        U words[] = {sx, sy, at, 0, 0, out_w, out_h, v::presentation_options(0, scale != 1)};
        wgpuQueueWriteBuffer(gpu.queue, uniform, 0, words, sizeof words);
        auto bl = wgpuRenderPipelineGetBindGroupLayout(pipe, 0);
        bindings[0].buffer = buffers[5]; bindings[0].size = sizes[5];
        bindings[1].buffer = uniform; bindings[1].size = 32;
        auto dummy_desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
        dummy_desc.dimension = WGPUTextureDimension_2D; dummy_desc.size = {1,1,1};
        dummy_desc.format = WGPUTextureFormat_RGBA8Unorm; dummy_desc.usage = WGPUTextureUsage_TextureBinding;
        auto dummy = wgpuDeviceCreateTexture(gpu.device,&dummy_desc);
        bindings[2] = WGPU_BIND_GROUP_ENTRY_INIT;
        bindings[2].binding = 2; bindings[2].textureView = wgpuTextureCreateView(dummy,nullptr);
        bd.layout = bl; bd.entryCount = 3;
        auto bg = wgpuDeviceCreateBindGroup(gpu.device, &bd);
        auto td = WGPU_TEXTURE_DESCRIPTOR_INIT;
        td.size = {out_w, out_h, 1}; td.dimension = WGPUTextureDimension_2D; td.format = color.format;
        td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
        auto surface = wgpuDeviceCreateTexture(gpu.device, &td);
        auto ca = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        ca.view = wgpuTextureCreateView(surface, nullptr); ca.loadOp = WGPULoadOp_Clear; ca.storeOp = WGPUStoreOp_Store;
        auto rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT; rd.colorAttachmentCount = 1; rd.colorAttachments = &ca;
        auto render = wgpuCommandEncoderBeginRenderPass(enc, &rd);
        wgpuRenderPassEncoderSetPipeline(render, pipe);
        wgpuRenderPassEncoderSetBindGroup(render, 0, bg, 0, nullptr);
        wgpuRenderPassEncoderDraw(render, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(render);
        auto screen = gpu.buffer(out_w * out_h * 4, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        auto texsrc = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; texsrc.texture = surface;
        auto texdst = WGPU_TEXEL_COPY_BUFFER_INFO_INIT; texdst.buffer = screen; texdst.layout.bytesPerRow = out_w * 4; texdst.layout.rowsPerImage = out_h;
        wgpuCommandEncoderCopyTextureToBuffer(enc, &texsrc, &texdst, &td.size);
        auto cmd = wgpuCommandEncoderFinish(enc, nullptr); wgpuQueueSubmit(gpu.queue, 1, &cmd);
        gpu.dump(raw, raw_size, std::string(argv[3]) + "-raster.rgba");
        gpu.dump(screen, out_w * out_h * 4, std::string(argv[3]) + "-screen.rgba");
        std::cout << "PASS complete raster/display/blit diagnostic scale=" << scale
                  << " GS=" << sx << 'x' << sy << " output=" << out_w << 'x' << out_h << " api_errors=" << errors << '\n';
        return 0;
    } catch (const std::exception &e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}
