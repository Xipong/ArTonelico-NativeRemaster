// Native console-only offscreen consumer of the COMPLETE production gs.wgsl.
// No SDL, surface, window, game, audio or input. Verbatim gs.cpp swizzle/VRAM
// leaf avoids pulling unrelated emulator symbols into the offscreen executable.
#include "native_ui_memory.inc"
#include "isolated_replay.hpp"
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
    unsigned scale = 1; (void)argv[2];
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
        entries[i].buffer.hasDynamicOffset = i == 2;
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
    using isolated_replay::Resources;
    build_tables();std::vector<unsigned> tables;swizzle_tables(tables);
    std::array<WGPUBuffer,8> source{};
    const std::uint64_t sizes[]{32768,tables.size()*4,0,0,4,4,4,4};
    for(unsigned i=0;i<8;++i)if(i!=2&&i!=3)source[i]=buffer(device,sizes[i],WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
    const auto read=[&](WGPUBuffer from,std::uint64_t size){
        auto dst=buffer(device,size,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
        auto enc=wgpuDeviceCreateCommandEncoder(device,nullptr);wgpuCommandEncoderCopyBufferToBuffer(enc,from,0,dst,0,size);
        auto cb=wgpuCommandEncoderFinish(enc,nullptr);wgpuQueueSubmit(queue,1,&cb);wgpuCommandBufferRelease(cb);wgpuCommandEncoderRelease(enc);
        MapReply reply;WGPUBufferMapCallbackInfo info=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;info.mode=WGPUCallbackMode_AllowProcessEvents;info.userdata1=&reply;
        info.callback=[](WGPUMapAsyncStatus status,WGPUStringView,void*p,void*){auto&r=*static_cast<MapReply*>(p);r.status=status;r.done=true;};
        wgpuBufferMapAsync(dst,WGPUMapMode_Read,0,size,info);
        while(!reply.done){wgpuInstanceProcessEvents(instance);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        require(reply.status==WGPUMapAsyncStatus_Success,"map failed");
        std::vector<unsigned> words(size/4);auto*m=wgpuBufferGetConstMappedRange(dst,0,size);require(m,"null map");std::memcpy(words.data(),m,size);
        wgpuBufferUnmap(dst);wgpuBufferRelease(dst);return words;
    };
    const auto fill=[&](unsigned i,unsigned v){std::vector<unsigned>w(sizes[i]/4,v);wgpuQueueWriteBuffer(queue,source[i],0,w.data(),sizes[i]);};
    for(unsigned i=0;i<8;++i)if(i!=2&&i!=3)fill(i,0);
    fill(1,3);fill(4,7);fill(5,13);fill(7,19);
    const char *probe=R"(
struct P { a:vec4<u32>, b:array<vec4<u32>,15> }
@group(0) @binding(0) var<storage,read_write> v:array<u32>;
@group(0) @binding(1) var<storage,read> t:array<u32>;
@group(0) @binding(2) var<uniform> p:P;
@group(0) @binding(3) var<storage,read> d:array<u32>;
@group(0) @binding(4) var<storage,read_write> c:array<u32>;
@group(0) @binding(5) var<storage,read_write> s:array<u32>;
@group(0) @binding(6) var<storage,read> u:array<u32>;
@group(0) @binding(7) var<storage,read_write> x:array<u32>;
@compute @workgroup_size(1) fn check(){v[p.a.x]=u[0]+d[0]+t[0]+c[0]+s[0]+x[0];c[0]+=1u;s[0]+=2u;x[0]+=3u;}
)";
    WGPUShaderSourceWGSL probe_source=WGPU_SHADER_SOURCE_WGSL_INIT;probe_source.code=text(probe);
    WGPUShaderModuleDescriptor probe_desc=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;probe_desc.nextInChain=&probe_source.chain;
    auto probe_module=wgpuDeviceCreateShaderModule(device,&probe_desc);
    WGPUComputePipelineDescriptor probe_cp=WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;probe_cp.layout=pipeline_layout;probe_cp.compute.module=probe_module;probe_cp.compute.entryPoint=text("check");
    auto probe_pipeline=wgpuDeviceCreateComputePipeline(device,&probe_cp);require(probe_pipeline&&errors==0,"probe pipeline");
    struct Command{unsigned pipeline,x,y,param;};
    struct Submission{std::vector<Command>commands;std::vector<unsigned>params,arena;std::vector<isolated_replay::CacheWrite>cache_writes;};
    std::vector<Submission> subs(2);
    for(unsigned i=0;i<2;++i){subs[i].commands={{0,1,1,0}};subs[i].params.resize(64);subs[i].params[0]=i;subs[i].arena={17};subs[i].cache_writes={{0,{i?29u:11u}}};}
    auto lookup=[&](const Command&c){return c.pipeline?pipeline:probe_pipeline;};
    Resources isolated;
    require(!isolated.begin(device,queue,layout,source,1),"must reject resource budget");
    require(isolated.begin(device,queue,layout,source),"capture initial state");
    for(unsigned i=0;i<8;++i)if(i!=2&&i!=3){require(isolated.working(i)!=source[i],"aliased live resource");fill(i,999);}
    require(isolated.run(subs,lookup),"first replay");
    auto first=read(isolated.working(0),sizes[0]);require(first[0]==70&&first[1]==94,"cache writes reordered or initial state lost");
    for(unsigned i=0;i<8;++i)if(i!=2&&i!=3){auto words=read(source[i],sizes[i]);for(auto v:words)require(v==999,"LIVE resource mutated");}
    require(isolated.run(subs,lookup),"second replay");require(read(isolated.working(0),sizes[0])==first,"replay did not reset its mutable state");
    subs[0].commands[0].param=1;require(!isolated.run(subs,lookup),"bad dynamic offset admitted");subs[0].commands[0].param=0;
    subs[0].cache_writes[0].offset=8;require(!isolated.run(subs,lookup),"out of bounds cache write admitted");
    require(read(isolated.working(0),sizes[0])==first,"refusal changed working state");
    // Now exercise the COMPLETE production GS native_ui entrypoint, unchanged.
    for(unsigned i=0;i<8;++i)if(i!=2&&i!=3)fill(i,0);
    wgpuQueueWriteBuffer(queue,source[1],0,tables.data(),tables.size()*4);
    require(isolated.begin(device,queue,layout,source),"production capture");
    Submission ui;ui.commands={{1,1,1,0}};ui.params.resize(64);ui.arena={0x80010203u};
    unsigned words[]{0,1,0,0,1,1,0,0,63,0,31,0,1,0,1};std::copy(std::begin(words),std::end(words),ui.params.begin());
    std::vector<Submission> production{ui};require(isolated.run(production,lookup),"production GS replay");
    auto pixel=read(isolated.working(0),sizes[0]);require(pixel[0]==0x80010203u,"production GS wrong pixel");
    auto live=read(source[0],sizes[0]);for(auto v:live)require(v==0,"production replay changed live VRAM");
    require(isolated.run(production,lookup),"production repeat");require(read(isolated.working(0),sizes[0])==pixel,"production replay mismatch");
    require(errors==0,"WebGPU validation errors");
    std::cout<<"PASS owned six-buffer reset, immutable source, ordered cache versions, reject-before-submit; production GS reraster, NOT animation interpolation\n";
    isolated.reset();for(auto b:source)if(b)wgpuBufferRelease(b);
    wgpuComputePipelineRelease(probe_pipeline);wgpuShaderModuleRelease(probe_module);
    wgpuComputePipelineRelease(pipeline);wgpuPipelineLayoutRelease(pipeline_layout);wgpuBindGroupLayoutRelease(layout);wgpuShaderModuleRelease(module);
    wgpuQueueRelease(queue);wgpuDeviceRelease(device);wgpuAdapterRelease(ar.adapter);wgpuInstanceRelease(instance);return 0;
  }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
}
