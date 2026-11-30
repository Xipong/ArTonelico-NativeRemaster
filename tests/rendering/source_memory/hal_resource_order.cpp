// Observable queue/resource contracts for the game's direct HAL C interface.
#include <webgpu/wgpu.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#if AT1_TEST_XLIB
#include <X11/Xlib.h>
#endif

static void require(bool value, const char *message) {
    if (!value) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}
static WGPUStringView text(const char *s) { return {s, std::strlen(s)}; }
struct Context {
    WGPUInstance instance{};
    WGPUAdapter adapter{};
    WGPUDevice device{};
    WGPUQueue queue{};
    bool timestamps{}, encoder_timestamps{};
    explicit Context(const char *backend) {
        const bool software = std::strcmp(backend, "vulkan-cpu") == 0 || std::strcmp(backend, "--software") == 0;
        const bool dx12 = std::strcmp(backend, "dx12") == 0;
        auto extras = WGPUInstanceExtras{};
        extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
        extras.backends = dx12 ? WGPUInstanceBackend_DX12 : WGPUInstanceBackend_Vulkan;
        auto id = WGPU_INSTANCE_DESCRIPTOR_INIT; id.nextInChain = &extras.chain;
        instance = wgpuCreateInstance(&id);
        require(instance, "HAL instance");
        auto options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
        options.backendType = dx12 ? WGPUBackendType_D3D12 : WGPUBackendType_Vulkan; options.forceFallbackAdapter = software;
        auto acb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        acb.mode = WGPUCallbackMode_AllowSpontaneous; acb.userdata1 = &adapter;
        acb.callback = [](WGPURequestAdapterStatus s, WGPUAdapter a, WGPUStringView, void *p, void *) {
            if (s == WGPURequestAdapterStatus_Success) *static_cast<WGPUAdapter *>(p) = a;
        };
        wgpuInstanceRequestAdapter(instance, &options, acb);
        require(adapter, "HAL adapter");
        timestamps = wgpuAdapterHasFeature(adapter, WGPUFeatureName_TimestampQuery);
        const WGPUFeatureName features[] = {WGPUFeatureName_TimestampQuery,
            static_cast<WGPUFeatureName>(WGPUNativeFeature_TimestampQueryInsideEncoders)};
        encoder_timestamps = timestamps && wgpuAdapterHasFeature(adapter, features[1]);
        auto dd = WGPU_DEVICE_DESCRIPTOR_INIT;
        dd.requiredFeatures = features;
        dd.requiredFeatureCount = encoder_timestamps ? 2 : timestamps ? 1 : 0;
        dd.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const *, WGPUErrorType, WGPUStringView message, void *, void *) {
            std::fprintf(stderr, "HAL error: %.*s\n", int(message.length), message.data); std::abort();
        };
        auto dcb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
        dcb.mode = WGPUCallbackMode_AllowSpontaneous; dcb.userdata1 = &device;
        dcb.callback = [](WGPURequestDeviceStatus s, WGPUDevice d, WGPUStringView, void *p, void *) {
            if (s == WGPURequestDeviceStatus_Success) *static_cast<WGPUDevice *>(p) = d;
        };
        wgpuAdapterRequestDevice(adapter, &dd, dcb);
        require(device, "HAL device"); queue = wgpuDeviceGetQueue(device);
    }
    ~Context() {
        wgpuDevicePoll(device, true, nullptr);
        wgpuQueueRelease(queue); wgpuDeviceRelease(device);
        wgpuAdapterRelease(adapter); wgpuInstanceRelease(instance);
    }
    WGPUBuffer buffer(std::uint64_t size, WGPUBufferUsage usage, bool mapped = false) {
        auto d = WGPU_BUFFER_DESCRIPTOR_INIT; d.size = size; d.usage = usage; d.mappedAtCreation = mapped;
        auto b = wgpuDeviceCreateBuffer(device, &d); require(b, "create buffer"); return b;
    }
    WGPUCommandEncoder encoder() { return wgpuDeviceCreateCommandEncoder(device, nullptr); }
    WGPUCommandBuffer finish(WGPUCommandEncoder encoder) {
        auto command = wgpuCommandEncoderFinish(encoder, nullptr);
        require(command, "finish command encoder"); wgpuCommandEncoderRelease(encoder); return command;
    }
    void submit(WGPUCommandBuffer command) { wgpuQueueSubmit(queue, 1, &command); wgpuCommandBufferRelease(command); }
    std::vector<std::uint8_t> read(WGPUBuffer buffer, std::size_t bytes) {
        WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Force32;
        auto cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowSpontaneous; cb.userdata1 = &status;
        cb.callback = [](WGPUMapAsyncStatus s, WGPUStringView, void *p, void *) { *static_cast<WGPUMapAsyncStatus *>(p) = s; };
        wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, bytes, cb);
        wgpuDevicePoll(device, true, nullptr);
        require(status == WGPUMapAsyncStatus_Success, "map callback success");
        auto *p = static_cast<const std::uint8_t *>(wgpuBufferGetConstMappedRange(buffer, 0, bytes));
        require(p, "mapped bytes");
        // Both C getter symbols expose a completed READ mapping. wgpu-py's
        // read_mapped uses the non-const-named API even though it only reads.
        auto *through_mutable_getter = wgpuBufferGetMappedRange(buffer, 0, bytes);
        require(through_mutable_getter, "GetMappedRange accepts a completed READ mapping");
        require(std::memcmp(p, through_mutable_getter, bytes) == 0,
                "both C mapping getters return the exact readback bytes");
        std::vector<std::uint8_t> result(p, p + bytes);
        wgpuBufferUnmap(buffer); return result;
    }
};

static void buffers(Context &c) {
    constexpr std::size_t bytes = 64;
    auto target = c.buffer(bytes, WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    auto readback = c.buffer(bytes * 5, WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead);
    auto initial = c.buffer(bytes, WGPUBufferUsage_CopySrc, true);
    auto *mapped = static_cast<std::uint32_t *>(wgpuBufferGetMappedRange(initial, 0, bytes));
    require(mapped, "mapped-at-creation without MapWrite/CopyDst flags");
    for (unsigned i = 0; i < bytes / 4; ++i) mapped[i] = 100 + i;
    wgpuBufferUnmap(initial);

    // Recording B first must not claim that B runs before A. Also release all
    // source handles before queue submission: encoded work owns their lives.
    auto b = c.encoder(); wgpuCommandEncoderCopyBufferToBuffer(b, target, 0, readback, 0, bytes);
    auto second = c.finish(b);
    auto a = c.encoder(); wgpuCommandEncoderCopyBufferToBuffer(a, initial, 0, target, 0, bytes);
    auto first = c.finish(a); wgpuBufferRelease(initial);
    const WGPUCommandBuffer commands[]{first, second};
    const auto fence = wgpuQueueSubmitForIndex(c.queue, 2, commands);
    require(fence != 0, "submission fence");
    wgpuCommandBufferRelease(first); wgpuCommandBufferRelease(second);

    const std::uint32_t v = 47;
    wgpuQueueWriteBuffer(c.queue, target, 0, &v, sizeof(v));
    auto after_write = c.encoder(); wgpuCommandEncoderCopyBufferToBuffer(after_write, target, 0, readback, bytes, bytes);
    c.submit(c.finish(after_write));

    auto zero = c.buffer(bytes, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
    auto z = c.encoder(); wgpuCommandEncoderCopyBufferToBuffer(z, zero, 0, readback, bytes * 2, bytes);
    c.submit(c.finish(z)); wgpuBufferRelease(zero);

    auto partial = c.buffer(bytes, WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc);
    wgpuQueueWriteBuffer(c.queue, partial, 8, &v, sizeof(v));
    auto p = c.encoder(); wgpuCommandEncoderCopyBufferToBuffer(p, partial, 0, readback, bytes * 3, bytes);
    auto pc = c.finish(p); wgpuBufferRelease(partial); c.submit(pc);

    // Submitting later work must not make an indexed wait mean "queue idle".
    (void)wgpuDevicePoll(c.device, true, &fence);
    auto final = c.encoder(); wgpuCommandEncoderCopyBufferToBuffer(final, target, 0, readback, bytes * 4, bytes);
    c.submit(c.finish(final)); wgpuBufferRelease(target);
    const auto data = c.read(readback, bytes * 5);
    for (unsigned row = 0; row < 5; ++row) for (unsigned i = 0; i < bytes / 4; ++i) {
        std::uint32_t value{}; std::memcpy(&value, data.data() + row * bytes + i * 4, 4);
        const auto want = row == 0 ? 100 + i : row == 2 ? 0u : row == 3 ? (i == 2 ? v : 0u) : (i == 0 ? v : 100 + i);
        require(value == want, "buffer values preserve queue order, zero initialization and lifetime");
    }
    wgpuBufferRelease(readback);
    std::puts("PASS buffers: reversed recording, queued writes, mapped creation, zero fill, released handles");
}

static void partial_maps(Context &c) {
    constexpr std::size_t bytes = 64;
    auto map = [&](WGPUBuffer buffer, WGPUMapMode mode, std::size_t offset, std::size_t size) {
        WGPUMapAsyncStatus status = WGPUMapAsyncStatus_Force32;
        auto cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowSpontaneous; cb.userdata1 = &status;
        cb.callback = [](WGPUMapAsyncStatus s, WGPUStringView, void *p, void *) { *static_cast<WGPUMapAsyncStatus *>(p) = s; };
        wgpuBufferMapAsync(buffer, mode, offset, size, cb);
        wgpuDevicePoll(c.device, true, nullptr);
        require(status == WGPUMapAsyncStatus_Success, "partial map callback success");
    };
    auto source = c.buffer(bytes, WGPUBufferUsage_MapWrite | WGPUBufferUsage_CopySrc);
    auto readback = c.buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    // The first mapping covers only the middle. Initialization is a property
    // of the whole allocation, so copying other bytes must still produce zero.
    const std::array<std::uint32_t, 4> first{101, 102, 103, 104}, last{201, 202, 203, 204};
    for (unsigned round = 0; round < 2; ++round) {
        const std::size_t offset = round == 0 ? 16 : 48;
        map(source, WGPUMapMode_Write, offset, 16);
        auto *mapped = wgpuBufferGetMappedRange(source, offset, 16);
        require(mapped, "partial writable range");
        std::memcpy(mapped, round == 0 ? first.data() : last.data(), 16);
        wgpuBufferUnmap(source);
        auto encoder = c.encoder(); wgpuCommandEncoderCopyBufferToBuffer(encoder, source, 0, readback, 0, bytes);
        c.submit(c.finish(encoder));
        const auto data = c.read(readback, bytes);
        for (unsigned i = 0; i < bytes / 4; ++i) {
            std::uint32_t value{}; std::memcpy(&value, data.data() + i * 4, 4);
            const auto want = i >= 4 && i < 8 ? first[i - 4] : round == 1 && i >= 12 ? last[i - 12] : 0u;
            require(value == want, "partial map preserves previous data and initializes all untouched bytes");
        }
    }
    wgpuBufferRelease(source); wgpuBufferRelease(readback);

    auto initially_read = c.buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    map(initially_read, WGPUMapMode_Read, 16, 16);
    const auto *zero = static_cast<const std::uint32_t *>(wgpuBufferGetConstMappedRange(initially_read, 16, 16));
    require(zero && zero[0] == 0 && zero[1] == 0 && zero[2] == 0 && zero[3] == 0, "initial partial read map returns zeros");
    wgpuBufferUnmap(initially_read);
    wgpuQueueWriteBuffer(c.queue, initially_read, 48, last.data(), 16);
    const auto data = c.read(initially_read, bytes);
    for (unsigned i = 0; i < bytes / 4; ++i) {
        std::uint32_t value{}; std::memcpy(&value, data.data() + i * 4, 4);
        require(value == (i >= 12 ? last[i - 12] : 0u), "partial read map initializes later unmapped ranges");
    }
    wgpuBufferRelease(initially_read);
    std::puts("PASS partial maps: full initial zero fill, repeated CPU/GPU transitions and disjoint ranges");
}

static WGPUTexture texture(Context &c, WGPUTextureFormat format, WGPUTextureUsage usage, unsigned layers = 1, unsigned mips = 1) {
    auto d = WGPU_TEXTURE_DESCRIPTOR_INIT; d.size = {4, 4, layers}; d.format = format; d.usage = usage; d.mipLevelCount = mips;
    auto t = wgpuDeviceCreateTexture(c.device, &d); require(t, "texture creation"); return t;
}
static WGPUTexelCopyTextureInfo image(WGPUTexture texture, unsigned mip = 0, unsigned layer = 0) {
    auto info = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT; info.texture = texture; info.mipLevel = mip; info.origin.z = layer; return info;
}
static void copy_read(Context &c, WGPUCommandEncoder e, WGPUTexture t, WGPUBuffer b, unsigned offset, unsigned mip = 0, unsigned layer = 0) {
    auto src = image(t, mip, layer); auto dst = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = b; dst.layout = {offset, 256, 4u >> mip};
    const WGPUExtent3D extent{4u >> mip, 4u >> mip, 1}; wgpuCommandEncoderCopyTextureToBuffer(e, &src, &dst, &extent);
}
static void textures(Context &c) {
    auto t = texture(c, WGPUTextureFormat_RGBA8Unorm, WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst, 2, 2);
    const std::array<std::uint32_t, 16> red{0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff};
    auto dest = image(t); const WGPUTexelCopyBufferLayout layout{0, 16, 4}; const WGPUExtent3D full{4,4,1};
    wgpuQueueWriteTexture(c.queue, &dest, red.data(), sizeof(red), &layout, &full);
    const std::array<std::uint32_t, 4> green{0xff00ff00,0xff00ff00,0xff00ff00,0xff00ff00};
    dest = image(t, 1); const WGPUTexelCopyBufferLayout small_layout{0, 8, 2}; const WGPUExtent3D small{2,2,1};
    wgpuQueueWriteTexture(c.queue, &dest, green.data(), sizeof(green), &small_layout, &small);
    auto b = c.buffer(4096, WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead);
    auto e = c.encoder();
    copy_read(c,e,t,b,0,0,0); copy_read(c,e,t,b,1024,1,0); copy_read(c,e,t,b,2048,1,1);
    auto src = image(t,1,0); dest = image(t,1,1);
    wgpuCommandEncoderCopyTextureToTexture(e,&src,&dest,&small);
    copy_read(c,e,t,b,3072,1,1);
    auto command = c.finish(e); wgpuTextureRelease(t); c.submit(command);
    const auto data = c.read(b,4096);
    for (unsigned block=0;block<4;++block) {
        const unsigned side=block==0?4:2; const std::uint32_t want=block==0?0xff0000ff:block==2?0:0xff00ff00;
        for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){std::uint32_t value{};std::memcpy(&value,data.data()+block*1024+y*256+x*4,4);require(value==want,"independent mip/layer values and texture copy");}
    }
    wgpuBufferRelease(b);
    std::puts("PASS textures: packed queue uploads, independent mip/layer barriers, zero fill, texture copies");
}

// A mixed prefix exercises shared staging offsets and writes to the same
// destination. One-row array layers require independent DX12 placement.
static void mixed_uploads(Context &c) {
    auto target = c.buffer(16, WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc);
    auto out = c.buffer(1024 + 16, WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead);
    auto t = texture(c, WGPUTextureFormat_RGBA8Unorm, WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst, 2);
    const std::array<std::uint32_t, 2> before{11, 22}, after{33, 44};
    const std::array<std::uint32_t, 10> pixels{0, 0x11223344, 0x22334455, 0, 0,
                                               0, 0, 0x55667788, 0x66778899, 0};
    wgpuQueueWriteBuffer(c.queue, target, 0, before.data(), sizeof(before));
    auto dest = image(t);
    const WGPUTexelCopyBufferLayout src{4, 12, 2};
    const WGPUExtent3D size{2,1,2};
    wgpuQueueWriteTexture(c.queue, &dest, pixels.data(), sizeof(pixels), &src, &size);
    wgpuQueueWriteBuffer(c.queue, target, 4, after.data(), sizeof(after));
    auto e = c.encoder();
    for (unsigned layer=0; layer<2; ++layer) {
        auto info = image(t, 0, layer);
        auto dst = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        dst.buffer = out; dst.layout = {layer*512u, 256, 1};
        const WGPUExtent3D row{2,1,1};
        wgpuCommandEncoderCopyTextureToBuffer(e, &info, &dst, &row);
    }
    wgpuCommandEncoderCopyBufferToBuffer(e, target, 0, out, 1024, 16);
    c.submit(c.finish(e));
    auto bytes = c.read(out, 1040);
    const auto expect = [&](std::size_t offset, const auto &values) {
        require(std::memcmp(bytes.data()+offset, values.data(), sizeof(values))==0,
                "mixed prefix keeps exact offsets, layer contents and overlapping write order");
    };
    expect(0, std::array<std::uint32_t,2>{pixels[1], pixels[2]});
    expect(512, std::array<std::uint32_t,2>{pixels[7], pixels[8]});
    expect(1024, std::array<std::uint32_t,4>{11,33,44,0});
    wgpuTextureRelease(t); wgpuBufferRelease(target); wgpuBufferRelease(out);
    std::puts("PASS mixed buffer and layered texture uploads");
}

static void attachments(Context &c) {
    auto color=texture(c,WGPUTextureFormat_RGBA8Unorm,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    auto depth=texture(c,WGPUTextureFormat_Depth32Float,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    auto cv=wgpuTextureCreateView(color,nullptr),dv=wgpuTextureCreateView(depth,nullptr);
    auto b=c.buffer(3072,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
    auto e=c.encoder();copy_read(c,e,depth,b,0);
    auto ca=WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;ca.view=cv;ca.loadOp=WGPULoadOp_Clear;ca.storeOp=WGPUStoreOp_Store;ca.clearValue={0.25,0.5,1.0,1.0};
    auto da=WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;da.view=dv;da.depthLoadOp=WGPULoadOp_Clear;da.depthStoreOp=WGPUStoreOp_Store;da.depthClearValue=0.75f;
    auto pd=WGPU_RENDER_PASS_DESCRIPTOR_INIT;pd.colorAttachmentCount=1;pd.colorAttachments=&ca;pd.depthStencilAttachment=&da;
    auto pass=wgpuCommandEncoderBeginRenderPass(e,&pd);wgpuRenderPassEncoderEnd(pass);wgpuRenderPassEncoderRelease(pass);
    copy_read(c,e,color,b,1024);copy_read(c,e,depth,b,2048);
    auto command=c.finish(e);wgpuTextureViewRelease(cv);wgpuTextureViewRelease(dv);wgpuTextureRelease(color);wgpuTextureRelease(depth);c.submit(command);
    const auto data=c.read(b,3072);
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){
        float before{},after{};std::memcpy(&before,data.data()+y*256+x*4,4);std::memcpy(&after,data.data()+2048+y*256+x*4,4);
        require(before==0.0f&&after==0.75f,"depth zero initialization and clear value");
        const auto*p=data.data()+1024+y*256+x*4;require(p[0]==64&&p[1]==128&&p[2]==255&&p[3]==255,"color attachment clear value");
    }
    wgpuBufferRelease(b);std::puts("PASS attachments: render clear, depth initial contents, released attachment views");
}

static void completion(Context &c) {
    auto source=c.buffer(16,WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst);
    auto readback=c.buffer(16,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
    std::array<unsigned,2> receipts{};
    for(unsigned i=0;i<2;++i){
        const std::uint32_t value=19+i;wgpuQueueWriteBuffer(c.queue,source,0,&value,sizeof(value));
        auto e=c.encoder();wgpuCommandEncoderCopyBufferToBuffer(e,source,0,readback,i*4,4);c.submit(c.finish(e));
        auto callback=WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;callback.mode=WGPUCallbackMode_AllowProcessEvents;callback.userdata1=&receipts[i];
        callback.callback=[](WGPUQueueWorkDoneStatus status,WGPUStringView,void*p,void*){require(status==WGPUQueueWorkDoneStatus_Success,"queue callback status");++*static_cast<unsigned*>(p);};
        wgpuQueueOnSubmittedWorkDone(c.queue,callback);
    }
    const auto bytes=c.read(readback,16);std::uint32_t values[2]{};std::memcpy(values,bytes.data(),sizeof(values));
    require(values[0]==19&&values[1]==20,"queue upload prefix values");
    require(receipts[0]==1&&receipts[1]==1,"completion callbacks occur once for their queue prefixes");
    wgpuDevicePoll(c.device,false,nullptr);require(receipts[0]==1&&receipts[1]==1,"completion callbacks do not repeat");
    wgpuBufferRelease(source);wgpuBufferRelease(readback);
    if(c.timestamps){
        auto qd=WGPU_QUERY_SET_DESCRIPTOR_INIT;qd.type=WGPUQueryType_Timestamp;
        qd.count=c.encoder_timestamps?4:2;
        const auto bytes=qd.count*sizeof(std::uint64_t);
        auto query=wgpuDeviceCreateQuerySet(c.device,&qd);require(query,"timestamp query");
        auto resolve=c.buffer(bytes,WGPUBufferUsage_QueryResolve|WGPUBufferUsage_CopySrc);
        auto mapped=c.buffer(bytes,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
        auto writes=WGPU_PASS_TIMESTAMP_WRITES_INIT;writes.querySet=query;writes.beginningOfPassWriteIndex=0;writes.endOfPassWriteIndex=1;
        auto pd=WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;pd.timestampWrites=&writes;
        auto e=c.encoder();auto pass=wgpuCommandEncoderBeginComputePass(e,&pd);wgpuComputePassEncoderEnd(pass);wgpuComputePassEncoderRelease(pass);
        if (c.encoder_timestamps) {
            wgpuCommandEncoderWriteTimestamp(e,query,2);
            wgpuCommandEncoderWriteTimestamp(e,query,3);
        }
        wgpuCommandEncoderResolveQuerySet(e,query,0,qd.count,resolve,0);
        wgpuCommandEncoderCopyBufferToBuffer(e,resolve,0,mapped,0,bytes);
        auto command=c.finish(e);wgpuQuerySetRelease(query);wgpuBufferRelease(resolve);c.submit(command);
        const auto data=c.read(mapped,bytes);std::uint64_t ticks[4]{};std::memcpy(ticks,data.data(),bytes);
        require(ticks[0]>0&&ticks[1]>=ticks[0]&&wgpuQueueGetTimestampPeriod(c.queue)>0,"timestamp query values and conversion period");
        if (c.encoder_timestamps) require(ticks[2]>0&&ticks[3]>=ticks[2],"direct encoder timestamp values");
        wgpuBufferRelease(mapped);
    }
    std::puts("PASS completion: queue prefix callbacks and timestamp readback");
}

#if AT1_TEST_XLIB
static void surface_acquisition(Context &c) {
    auto *display = XOpenDisplay(nullptr);
    require(display, "X11 display");
    const auto window = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 0, 64, 64, 0, 0, 0);
    XMapWindow(display, window);
    XSync(display, False);
    auto native = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
    native.display = display; native.window = window;
    auto desc = WGPU_SURFACE_DESCRIPTOR_INIT; desc.nextInChain = &native.chain;
    auto surface = wgpuInstanceCreateSurface(c.instance, &desc);
    require(surface, "X11 surface");
    auto caps = WGPU_SURFACE_CAPABILITIES_INIT;
    require(wgpuSurfaceGetCapabilities(surface,c.adapter,&caps)==WGPUStatus_Success
            && caps.formatCount && caps.alphaModeCount, "surface capabilities");
    auto config = WGPU_SURFACE_CONFIGURATION_INIT;
    config.device=c.device; config.width=64; config.height=64;
    config.format=caps.formats[0]; config.alphaMode=caps.alphaModes[0];
    config.presentMode=WGPUPresentMode_Fifo; config.usage=WGPUTextureUsage_RenderAttachment;
    wgpuSurfaceCapabilitiesFreeMembers(caps);
    wgpuSurfaceConfigure(surface,&config);
    const auto next = [&] {
        auto result = WGPU_SURFACE_TEXTURE_INIT;
        wgpuSurfaceGetCurrentTexture(surface,&result);
        return result;
    };
    const auto acquire = [&] {
        auto result = next();
        require(result.texture && (result.status==WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal
                || result.status==WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal), "surface acquisition");
        return result.texture;
    };
    // Last external release abandons even though Surface still owns an Arc.
    wgpuTextureRelease(acquire());
    auto abandoned = next();
    require(!abandoned.texture && abandoned.status==WGPUSurfaceGetCurrentTextureStatus_Outdated,
            "discard requests Vulkan swapchain recovery without a second native acquire");
    wgpuSurfaceConfigure(surface,&config);
    auto shown = acquire();
    wgpuTextureAddRef(shown);
    wgpuTextureRelease(shown); // A second public reference still owns this frame.
    auto view = wgpuTextureCreateView(shown,nullptr);
    require(view, "texture view alive after first release");
    auto color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view=view; color.loadOp=WGPULoadOp_Clear; color.storeOp=WGPUStoreOp_Store;
    auto pass_desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    pass_desc.colorAttachmentCount=1; pass_desc.colorAttachments=&color;
    auto e=c.encoder(); auto pass=wgpuCommandEncoderBeginRenderPass(e,&pass_desc);
    wgpuRenderPassEncoderEnd(pass); wgpuRenderPassEncoderRelease(pass);
    c.submit(c.finish(e));
    require(wgpuSurfacePresent(surface)==WGPUStatus_Success,"present after discarded frame");
    wgpuTextureViewRelease(view);
    auto current=acquire();
    wgpuTextureRelease(shown); // A late release must not consume the newer frame.
    view=wgpuTextureCreateView(current,nullptr);
    require(view,"new frame survives release of old frame");
    wgpuTextureViewRelease(view); wgpuTextureRelease(current);
    wgpuSurfaceRelease(surface);
    XDestroyWindow(display,window); XCloseDisplay(display);
    std::puts("PASS surface acquisition, abandonment, recovery and present");
}
#endif

int main(int argc,char**argv){
    require(at1HalAbiVersion()==1,"direct HAL ABI");
    Context c(argc>=2?argv[1]:"vulkan");
    buffers(c);partial_maps(c);textures(c);mixed_uploads(c);attachments(c);completion(c);
#if AT1_TEST_XLIB
    if (argc==3 && std::strcmp(argv[2],"surface-x11")==0) surface_acquisition(c);
#endif
    std::puts("PASS direct HAL resource semantics");
}
