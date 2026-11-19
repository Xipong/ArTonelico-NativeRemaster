// Native console-only offscreen consumer of the COMPLETE production gs.wgsl.
// No SDL, surface, window, game, audio or input. Verbatim gs.cpp swizzle/VRAM
// leaf avoids pulling unrelated emulator symbols into the offscreen executable.
#include "native_ui_memory.inc"
#include "native_ui_samples.hpp"
#include <webgpu/wgpu.h>
#include <atomic>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>

namespace {
std::atomic<unsigned> errors{0};
WGPUStringView text(const char *s) { return {s, std::strlen(s)}; }
void message(WGPUStringView m) { if (m.data) std::cerr.write(m.data, m.length); std::cerr << '\n'; }
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
struct AdapterReply { WGPUAdapter adapter = nullptr; std::atomic<bool> done{false}; };
struct DeviceReply { WGPUDevice device = nullptr; std::atomic<bool> done{false}; };
struct MapReply { WGPUMapAsyncStatus status{}; std::atomic<bool> done{false}; };
WGPUBuffer buffer(WGPUDevice d, std::uint64_t bytes, WGPUBufferUsage usage) {
    WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
    desc.size = bytes; desc.usage = usage;
    auto b = wgpuDeviceCreateBuffer(d, &desc); require(b != nullptr, "create buffer failed"); return b;
}
}

int main(int argc, char **argv) {
  try {
    require(argc == 3 || argc == 4, "usage: native-ui-wgpu <complete gs.wgsl> <scale 1..6> [vulkan|opengl]");
    unsigned scale = std::stoul(argv[2]); require(scale >= 1 && scale <= 6, "scale must be 1..6");
    const std::string backend = argc == 4 ? argv[3] : "vulkan";
    require(backend == "vulkan" || backend == "opengl", "unknown backend");
    const bool gl = backend == "opengl";
    std::ifstream input(argv[1], std::ios::binary);
    require(bool(input), "cannot read production shader");
    const std::string shader{std::istreambuf_iterator<char>(input), {}};
    require(!shader.empty(), "empty shader");
    WGPUInstanceExtras extras{}; extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
    extras.backends = gl ? WGPUInstanceBackend_GL : WGPUInstanceBackend_Vulkan;
    extras.flags = WGPUInstanceFlag_Validation;
    WGPUInstanceDescriptor id = WGPU_INSTANCE_DESCRIPTOR_INIT; id.nextInChain = &extras.chain;
    auto instance = wgpuCreateInstance(&id); require(instance != nullptr, "instance failed");
    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.backendType = gl ? WGPUBackendType_OpenGL : WGPUBackendType_Vulkan;
    options.powerPreference = WGPUPowerPreference_HighPerformance;
    AdapterReply ar;
    WGPURequestAdapterCallbackInfo acb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode = WGPUCallbackMode_AllowProcessEvents; acb.userdata1 = &ar;
    acb.callback = [](WGPURequestAdapterStatus s, WGPUAdapter a, WGPUStringView m, void *p, void *) {
        auto &r = *static_cast<AdapterReply *>(p); r.adapter = s == WGPURequestAdapterStatus_Success ? a : nullptr;
        if (!r.adapter) message(m); r.done = true;
    };
    wgpuInstanceRequestAdapter(instance, &options, acb);
    while (!ar.done) { wgpuInstanceProcessEvents(instance); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    require(ar.adapter != nullptr, "no requested offscreen adapter");
    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT; wgpuAdapterGetInfo(ar.adapter, &info);
    std::cout << "ADAPTER "; std::cout.write(info.device.data, info.device.length);
    std::cout << " backend=" << info.backendType << " description=";
    std::cout.write(info.description.data, info.description.length); std::cout << '\n';
    wgpuAdapterInfoFreeMembers(info);
    WGPUDeviceDescriptor dd = WGPU_DEVICE_DESCRIPTOR_INIT;
    dd.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    dd.deviceLostCallbackInfo.callback = [](WGPUDevice const *, WGPUDeviceLostReason r, WGPUStringView m, void *, void *) {
        if (r != WGPUDeviceLostReason_Destroyed) { ++errors; message(m); }
    };
    dd.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const *, WGPUErrorType, WGPUStringView m, void *, void *) {
        ++errors; message(m);
    };
    DeviceReply dr;
    WGPURequestDeviceCallbackInfo dcb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode = WGPUCallbackMode_AllowProcessEvents; dcb.userdata1 = &dr;
    dcb.callback = [](WGPURequestDeviceStatus s, WGPUDevice d, WGPUStringView m, void *p, void *) {
        auto &r = *static_cast<DeviceReply *>(p); r.device = s == WGPURequestDeviceStatus_Success ? d : nullptr;
        if (!r.device) message(m); r.done = true;
    };
    wgpuAdapterRequestDevice(ar.adapter, &dd, dcb);
    while (!dr.done) { wgpuInstanceProcessEvents(instance); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    auto device = dr.device; require(device != nullptr, "device failed");
    auto queue = wgpuDeviceGetQueue(device);
    WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
    wgsl.code = {shader.data(), shader.size()};
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT; md.nextInChain = &wgsl.chain;
    auto module = wgpuDeviceCreateShaderModule(device, &md);
    require(module && errors == 0, "complete WGSL module rejected");
    // Explicitly match production storage/uniform ABI without changing it.
    WGPUBindGroupLayoutEntry entries[8];
    for (unsigned i = 0; i < 8; ++i) {
        entries[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entries[i].binding = i; entries[i].visibility = WGPUShaderStage_Compute;
        entries[i].buffer.type = i == 2 ? WGPUBufferBindingType_Uniform :
            (i == 1 || i == 3 || i == 6) ? WGPUBufferBindingType_ReadOnlyStorage : WGPUBufferBindingType_Storage;
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 8; ld.entries = entries;
    auto layout = wgpuDeviceCreateBindGroupLayout(device, &ld);
    WGPUPipelineLayoutDescriptor pd = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pd.bindGroupLayoutCount = 1; pd.bindGroupLayouts = &layout;
    auto pipeline_layout = wgpuDeviceCreatePipelineLayout(device, &pd);
    WGPUConstantEntry constants[4];
    const char *names[] = {"SCALE", "TILE", "HAS_MIP", "HAS_HD"};
    for (unsigned i = 0; i < 4; ++i) { constants[i] = WGPU_CONSTANT_ENTRY_INIT; constants[i].key = text(names[i]); }
    constants[0].value = scale; constants[1].value = 16; constants[2].value = 0; constants[3].value = 0;
    WGPUComputePipelineDescriptor cp = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    cp.layout = pipeline_layout; cp.compute.module = module; cp.compute.entryPoint = text("native_ui");
    cp.compute.constantCount = 4; cp.compute.constants = constants;
    auto pipeline = wgpuDeviceCreateComputePipeline(device, &cp);
    require(pipeline && errors == 0, "production native_ui pipeline rejected");
    using namespace ps2::gs;
    build_tables(); std::vector<unsigned> tables; swizzle_tables(tables);
    const unsigned samples = scale * scale, words = 32768 / 4;
    const std::uint64_t bytes = std::uint64_t(words) * samples * 4;
    // The full shader ABI is kept, even for storage unused by this entrypoint.
    std::uint64_t sizes[] = {bytes, tables.size() * 4, 256, 65536 * 4, 512 * 4, 4, 4, 4};
    WGPUBuffer buffers[8]; WGPUBindGroupEntry bindings[8];
    for (unsigned i = 0; i < 8; ++i) {
        buffers[i] = buffer(device, sizes[i], (i == 2 ? WGPUBufferUsage_Uniform : WGPUBufferUsage_Storage) |
                            WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc);
        bindings[i] = WGPU_BIND_GROUP_ENTRY_INIT; bindings[i].binding = i;
        bindings[i].buffer = buffers[i]; bindings[i].size = sizes[i];
    }
    auto readback = buffer(device, bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bd.layout = layout; bd.entryCount = 8; bd.entries = bindings;
    auto group = wgpuDeviceCreateBindGroup(device, &bd);
    wgpuQueueWriteBuffer(queue, buffers[1], 0, tables.data(), tables.size() * 4);
    std::vector<at1::native_ui::Canvas> prompt_canvases;
    const char *prompt_path=std::getenv("AT1_PROMPT_CANVASES");
    const char *caption_path=std::getenv("AT1_CAPTION_CANVASES");
    require(!(prompt_path && caption_path),"conflicting canvas fixture sources");
    if(const char *path=caption_path ? caption_path : prompt_path) {
        std::ifstream file(path,std::ios::binary);
        auto word=[&] { unsigned v=0;file.read(reinterpret_cast<char*>(&v),4);require(bool(file),"canvas fixture truncated");return v; };
        const auto count=word(); require(count==(caption_path?52u:30u),"canvas fixture count");
        for(unsigned i=0;i<count;++i){
            at1::native_ui::Canvas c; c.x=int(word());c.y=int(word());c.width=word();c.height=word();
            if(caption_path){
                c.raster_scale=word();require(c.raster_scale==4,"caption fixture density");
                // Only this offscreen pixel oracle relocates the captured UI:
                // production guest coordinates are verified by the owner oracle.
                // Preserve all 26 source rows across both scratchpad banks.
                c.x=10;c.y=20;
            }
            require(c.width<=128&&c.height<=64,"canvas fixture bounds");
            c.rgba.resize(c.width*c.height*c.raster_scale*c.raster_scale);for(auto &p:c.rgba)p=word();
            require(at1::native_ui::valid(c),"canvas fixture invalid");prompt_canvases.push_back(std::move(c));
        }
        require(file.peek()==EOF,"canvas fixture trailing bytes");
    }
    const bool direct = std::getenv("AT1_DIRECT_UI") != nullptr;
    const bool high = direct || std::getenv("AT1_HIGH_UI") != nullptr;
    // Keep the existing opt-in switch to exercise ignored legacy metadata.
    const bool legacy_flag = std::getenv("AT1_AFFINE_UI") != nullptr;
    unsigned bad = 0, n = 0;
    std::vector<unsigned> initial(words * samples), expected(words * samples);
    for (unsigned i = 0; i < initial.size(); ++i) initial[i] = 0xa537c819u ^ (i * 0x07132103u);
    for (unsigned density : {1u, 2u, 4u}) for (unsigned psm : {PSMCT32, PSMCT24})
    for (unsigned pattern = 0; pattern < (prompt_canvases.empty()?5u:unsigned(prompt_canvases.size())); ++pattern) for (unsigned clipped : {0u, 1u})
    for (unsigned stream : {0u, 1u, 2u}) {
        if(!prompt_canvases.empty() && (density!=prompt_canvases[pattern].raster_scale || stream==2))continue;
        if ((legacy_flag || high) && stream != 2) continue;
        auto c = !prompt_canvases.empty() ? prompt_canvases[pattern] : stream == 2 ? native_ui_samples::glyph_grid(density, pattern) : native_ui_samples::grid(density, pattern);
        if(high) {
            for(unsigned i=0;i<c.glyphs.size();++i) {
                auto tile=std::make_shared<at1::native_ui::HighGlyph>();
                for(unsigned j=0;j<tile->size();++j) (*tile)[j]=pattern==4?0xff:std::uint8_t((j*37+i*19)^0xa5);
                c.glyphs[i].glyph.high=tile;
            }
            c.glyphs.back().glyph.high=c.glyphs.front().glyph.high;
            if(direct) for(unsigned i=0;i<c.glyphs.size();++i){
                c.glyphs[i].x=int(i%2)*14;c.glyphs[i].y=int(i/2)*14;
                // Shared fractional phase keeps adjacent ink non-overlapping.
                c.glyphs[i].fraction24=pattern==4?0:(pattern*5)%24;
            }
        }
        if (legacy_flag) { c.x=2+pattern%4; c.wide_pc=true; }
        const auto target_x=at1::native_ui::target_x(c);
        const auto target_width=at1::native_ui::target_width(c);
        require(target_x==c.x && target_width==c.width,"canonical source rectangle changed");
        std::vector<unsigned> direct_pixels;
        if(direct){require(at1::native_ui::direct_high_coverage(c),"direct non-overlap admission");direct_pixels=native_ui_samples::direct_samples(c,scale);}
        std::vector<unsigned> glyph_words;
        if (stream == 2) {
            require(at1::native_ui::make_glyph_stream(c, glyph_words), "glyph stream refused");
            auto quads = c.glyphs;
            const auto opacity = c.glyph_opacity;
            c.glyphs.clear(); c.glyph_mode=false;
            c.rgba.resize(c.width*c.height*density*density);
            require(at1::native_ui::paint(quads,opacity,c), "dense glyph oracle refused");
        }
        unsigned prm[64]{};
        prm[0] = 0; prm[1] = 2; prm[2] = target_x; prm[3] = c.y; prm[4] = target_width; prm[5] = c.height;
        prm[6] = 7; // nonzero arena offset exercises dense indexing
        prm[7] = target_x + clipped; prm[8] = target_x + target_width - 1;
        prm[9] = c.y; prm[10] = c.y + c.height - 1 - clipped; prm[11] = psm; prm[12] = density;
        std::vector<unsigned> data(prm[6], 0xdeadbeef);
        prm[13] = direct ? 6 : high ? 4 : stream; prm[14] = 0; prm[15]=c.width; prm[16]=c.x;
        if (stream == 2) { data.insert(data.end(), glyph_words.begin(), glyph_words.end()); }
        else if (stream == 1) {
            // Construct transport independently of the production encoder so
            // even cases where dense is smaller exercise shader stream math.
            for (unsigned pixel = 0; pixel < c.width * c.height; ++pixel) {
                std::vector<unsigned> block;
                bool visible = false;
                for (unsigned y = 0; y < density; ++y) for (unsigned x = 0; x < density; ++x) {
                    const auto value = c.rgba[((pixel / c.width) * density + y) * c.width * density +
                                              (pixel % c.width) * density + x];
                    block.push_back(value); visible |= (value >> 24) != 0;
                }
                if (!visible) continue;
                data.push_back(pixel); data.insert(data.end(), block.begin(), block.end()); ++prm[14];
            }
        } else data.insert(data.end(), c.rgba.begin(), c.rgba.end());
        data.push_back(0xdeadbeef);
        expected = initial;
        for (unsigned y = 0; y < c.height; ++y) for (unsigned x = 0; x < target_width; ++x) {
            const unsigned dx = target_x + x, dy = c.y + y;
            if (dx < prm[7] || dx > prm[8] || dy < prm[9] || dy > prm[10]) continue;
            const auto word = address32(0, 2, dx, dy) / 4;
            require(word < words, "oracle framebuffer exceeds readback");
            for (unsigned k = 0; k < samples; ++k) {
                const auto src = direct ? direct_pixels[(y*target_width+x)*samples+k] : native_ui_samples::sample(c, y * c.width + x, k, scale);
                auto &dst = expected[word * samples + k];
                const auto result = at1::native_ui::blend(src, dst);
                dst = psm == PSMCT24 ? (dst & 0xff000000u) | (result & 0xffffffu) : result;
            }
        }
        wgpuQueueWriteBuffer(queue, buffers[0], 0, initial.data(), bytes);
        wgpuQueueWriteBuffer(queue, buffers[2], 0, prm, sizeof(prm));
        wgpuQueueWriteBuffer(queue, buffers[3], 0, data.data(), data.size() * 4);
        auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
        auto pass = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(pass, pipeline); wgpuComputePassEncoderSetBindGroup(pass, 0, group, 0, nullptr);
        const auto count = stream == 1 ? prm[14] : target_width * c.height;
        // Exercise padded invocations even for a completely empty stream.
        wgpuComputePassEncoderDispatchWorkgroups(pass, std::max(1u, (count * samples + 63) / 64), 1, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuCommandEncoderCopyBufferToBuffer(encoder, buffers[0], 0, readback, 0, bytes);
        auto command = wgpuCommandEncoderFinish(encoder, nullptr); wgpuQueueSubmit(queue, 1, &command);
        MapReply mr; WGPUBufferMapCallbackInfo mcb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        mcb.mode = WGPUCallbackMode_AllowProcessEvents; mcb.userdata1 = &mr;
        mcb.callback = [](WGPUMapAsyncStatus s, WGPUStringView m, void *p, void *) {
            auto &r = *static_cast<MapReply *>(p); r.status = s;
            if (s != WGPUMapAsyncStatus_Success) message(m); r.done = true;
        };
        wgpuBufferMapAsync(readback, WGPUMapMode_Read, 0, bytes, mcb);
        wgpuDevicePoll(device, true, nullptr); wgpuInstanceProcessEvents(instance);
        require(mr.done && mr.status == WGPUMapAsyncStatus_Success && errors == 0, "GPU dispatch/readback failed");
        auto mapped = wgpuBufferGetConstMappedRange(readback, 0, bytes); require(mapped, "null map");
        if (std::memcmp(mapped, expected.data(), bytes)) {
            ++bad;
            if (bad <= 12) std::cout << "mismatch density=" << density << " psm=" << psm << " pattern=" << pattern << " clipped=" << clipped << " stream=" << stream << '\n';
        }
        wgpuBufferUnmap(readback); wgpuCommandBufferRelease(command);
        wgpuComputePassEncoderRelease(pass); wgpuCommandEncoderRelease(encoder); ++n;
    }
    std::cout << "PRODUCTION_WGSL_NATIVE_UI scale=" << scale << " cases=" << n << " mismatches=" << bad
              << " api_errors=" << errors << " full_32KiB_all_samples_compared=1 no_window=1\n";
    wgpuBufferRelease(readback); for (auto b : buffers) wgpuBufferRelease(b);
    wgpuBindGroupRelease(group); wgpuComputePipelineRelease(pipeline); wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(pipeline_layout); wgpuBindGroupLayoutRelease(layout); wgpuQueueRelease(queue);
    wgpuDeviceDestroy(device); wgpuDeviceRelease(device); wgpuAdapterRelease(ar.adapter); wgpuInstanceRelease(instance);
    return bad || errors ? 1 : 0;
  } catch (const std::exception &e) { std::cerr << "FAIL: " << e.what() << '\n'; return 2; }
}
