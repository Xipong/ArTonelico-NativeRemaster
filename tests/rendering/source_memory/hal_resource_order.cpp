// Observable queue/resource contracts for the game's direct HAL C interface.
#include <at1/hal.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>
#ifdef AT1_TEST_XLIB
#include <X11/Xlib.h>
#endif

static void require(bool value, const char *message) {
    if (!value) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}
static At1HalStringView text(const char *s) { return {s, std::strlen(s)}; }
struct Context {
    At1HalContext instance{};
    At1HalAdapter adapter{};
    At1HalDevice device{};
    At1HalQueue queue{};
    bool timestamps{}, encoder_timestamps{};
    bool expect_validation{};
    unsigned validations{};
    explicit Context(const char *backend) {
        const bool software = std::strcmp(backend, "vulkan-cpu") == 0 || std::strcmp(backend, "--software") == 0;

        auto id = AT1_HAL_CONTEXT_DESCRIPTOR_INIT;
        id.backends = At1HalInstanceBackend_Vulkan;
        instance = at1HalCreateContext(&id);
        require(instance, "HAL instance");
        auto options = AT1_HAL_ADAPTER_OPTIONS_INIT;
        options.backendType = At1HalBackendType_Vulkan; options.forceFallbackAdapter = software;
        adapter = at1HalSelectAdapter(instance, &options);
        require(adapter, "HAL adapter");
        auto info = AT1_HAL_ADAPTER_INFO_INIT;
        require(at1HalAdapterGetInfo(adapter, &info)==At1HalStatus_Success && info.backendType==options.backendType,
                "requested HAL backend is active");
        std::printf("HAL backend %s: %.*s (vendor %04x, device %04x)\n", backend,
                    int(info.device.length), info.device.data, info.vendorID, info.deviceID);
        at1HalAdapterInfoFreeMembers(info);
        timestamps = at1HalAdapterHasFeature(adapter, At1HalFeatureName_TimestampQuery);
        const At1HalFeatureName features[] = {
            At1HalFeatureName_TimestampQuery, At1HalFeatureName_TimestampQueryInsideEncoders,
        };
        encoder_timestamps = timestamps && at1HalAdapterHasFeature(adapter, features[1]);
        auto dd = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
        dd.requiredFeatures = features;
        dd.requiredFeatureCount = encoder_timestamps ? 2 : timestamps ? 1 : 0;
        dd.uncapturedErrorCallbackInfo.userdata1 = this;
        dd.uncapturedErrorCallbackInfo.callback = [](At1HalDevice const *, At1HalErrorType type, At1HalStringView message, void *userdata) {
            auto &context = *static_cast<Context *>(userdata);
            if (context.expect_validation && type == At1HalErrorType_Validation) {
                ++context.validations;
                return;
            }
            std::fprintf(stderr, "HAL error: %.*s\n", int(message.length), message.data); std::abort();
        };
        device = at1HalOpenDevice(adapter, &dd);
        require(device, "HAL device"); queue = at1HalDeviceGetQueue(device);
    }
    ~Context() {
        at1HalDevicePoll(device, true, nullptr);
        at1HalQueueRelease(queue); at1HalDeviceRelease(device);
        at1HalAdapterRelease(adapter); at1HalContextRelease(instance);
    }
    At1HalBuffer buffer(std::uint64_t size, At1HalBufferUsage usage, bool mapped = false) {
        auto d = AT1_HAL_BUFFER_DESCRIPTOR_INIT; d.size = size; d.usage = usage; d.mappedAtCreation = mapped;
        auto b = at1HalDeviceCreateBuffer(device, &d); require(b, "create buffer"); return b;
    }
    At1HalEncoder encoder() { return at1HalBeginEncoding(device, nullptr); }
    At1HalCommandBuffer finish(At1HalEncoder encoder) {
        auto command = at1HalEncoderFinish(encoder, nullptr);
        require(command, "finish command encoder"); at1HalEncoderRelease(encoder); return command;
    }
    At1HalSubmissionIndex submit(At1HalCommandBuffer command) {
        const auto index = at1HalSubmit(queue, 1, &command);
        at1HalCommandBufferRelease(command);
        return index;
    }
    std::vector<std::uint8_t> read(At1HalBuffer buffer, std::size_t bytes) {
        At1HalMapAsyncStatus status = At1HalMapAsyncStatus_Force32;
        auto cb = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.userdata1 = &status;
        cb.callback = [](At1HalMapAsyncStatus s, At1HalStringView, void *p) { *static_cast<At1HalMapAsyncStatus *>(p) = s; };
        at1HalBufferMapAsync(buffer, At1HalMapMode_Read, 0, bytes, cb);
        at1HalDevicePoll(device, true, nullptr);
        require(status == At1HalMapAsyncStatus_Success, "map callback success");
        auto *p = static_cast<const std::uint8_t *>(at1HalBufferGetConstMappedRange(buffer, 0, bytes));
        require(p, "mapped bytes");
        require(!at1HalBufferGetMappedRange(buffer, 0, bytes), "read mapping has no writable pointer");
        std::vector<std::uint8_t> result(p, p + bytes);
        at1HalBufferUnmap(buffer); return result;
    }
};

static void buffers(Context &c) {
    constexpr std::size_t bytes = 64;
    auto target = c.buffer(bytes, At1HalBufferUsage_CopySrc | At1HalBufferUsage_CopyDst);
    auto readback = c.buffer(bytes * 5, At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead);
    auto initial = c.buffer(bytes, At1HalBufferUsage_CopySrc, true);
    auto *mapped = static_cast<std::uint32_t *>(at1HalBufferGetMappedRange(initial, 0, bytes));
    require(mapped, "mapped-at-creation without MapWrite/CopyDst flags");
    for (unsigned i = 0; i < bytes / 4; ++i) mapped[i] = 100 + i;
    at1HalBufferUnmap(initial);

    // Recording B first must not claim that B runs before A. Also release all
    // source handles before queue submission: encoded work owns their lives.
    auto b = c.encoder(); at1HalEncoderCopyBufferToBuffer(b, target, 0, readback, 0, bytes);
    auto second = c.finish(b);
    auto a = c.encoder(); at1HalEncoderCopyBufferToBuffer(a, initial, 0, target, 0, bytes);
    auto first = c.finish(a); at1HalBufferRelease(initial);
    const At1HalCommandBuffer commands[]{first, second};
    const auto fence = at1HalSubmit(c.queue, 2, commands);
    require(fence != 0, "submission fence");
    at1HalCommandBufferRelease(first); at1HalCommandBufferRelease(second);

    const std::uint32_t v = 47;
    at1HalQueueWriteBuffer(c.queue, target, 0, &v, sizeof(v));
    auto after_write = c.encoder(); at1HalEncoderCopyBufferToBuffer(after_write, target, 0, readback, bytes, bytes);
    c.submit(c.finish(after_write));

    auto zero = c.buffer(bytes, At1HalBufferUsage_Storage | At1HalBufferUsage_CopySrc);
    auto z = c.encoder(); at1HalEncoderCopyBufferToBuffer(z, zero, 0, readback, bytes * 2, bytes);
    c.submit(c.finish(z)); at1HalBufferRelease(zero);

    auto partial = c.buffer(bytes, At1HalBufferUsage_CopyDst | At1HalBufferUsage_CopySrc);
    at1HalQueueWriteBuffer(c.queue, partial, 8, &v, sizeof(v));
    auto p = c.encoder(); at1HalEncoderCopyBufferToBuffer(p, partial, 0, readback, bytes * 3, bytes);
    auto pc = c.finish(p); at1HalBufferRelease(partial); c.submit(pc);

    // Submitting later work must not make an indexed wait mean "queue idle".
    (void)at1HalDevicePoll(c.device, true, &fence);
    auto final = c.encoder(); at1HalEncoderCopyBufferToBuffer(final, target, 0, readback, bytes * 4, bytes);
    c.submit(c.finish(final)); at1HalBufferRelease(target);
    const auto data = c.read(readback, bytes * 5);
    for (unsigned row = 0; row < 5; ++row) for (unsigned i = 0; i < bytes / 4; ++i) {
        std::uint32_t value{}; std::memcpy(&value, data.data() + row * bytes + i * 4, 4);
        const auto want = row == 0 ? 100 + i : row == 2 ? 0u : row == 3 ? (i == 2 ? v : 0u) : (i == 0 ? v : 100 + i);
        require(value == want, "buffer values preserve queue order, zero initialization and lifetime");
    }
    at1HalBufferRelease(readback);
    std::puts("PASS buffers: reversed recording, queued writes, mapped creation, zero fill, released handles");
}

static void partial_maps(Context &c) {
    constexpr std::size_t bytes = 64;
    auto map = [&](At1HalBuffer buffer, At1HalMapMode mode, std::size_t offset, std::size_t size) {
        At1HalMapAsyncStatus status = At1HalMapAsyncStatus_Force32;
        auto cb = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.userdata1 = &status;
        cb.callback = [](At1HalMapAsyncStatus s, At1HalStringView, void *p) { *static_cast<At1HalMapAsyncStatus *>(p) = s; };
        at1HalBufferMapAsync(buffer, mode, offset, size, cb);
        at1HalDevicePoll(c.device, true, nullptr);
        require(status == At1HalMapAsyncStatus_Success, "partial map callback success");
    };
    auto source = c.buffer(bytes, At1HalBufferUsage_MapWrite | At1HalBufferUsage_CopySrc);
    auto readback = c.buffer(bytes, At1HalBufferUsage_MapRead | At1HalBufferUsage_CopyDst);
    // The first mapping covers only the middle. Initialization is a property
    // of the whole allocation, so copying other bytes must still produce zero.
    const std::array<std::uint32_t, 4> first{101, 102, 103, 104}, last{201, 202, 203, 204};
    for (unsigned round = 0; round < 2; ++round) {
        const std::size_t offset = round == 0 ? 16 : 48;
        map(source, At1HalMapMode_Write, offset, 16);
        auto *mapped = at1HalBufferGetMappedRange(source, offset, 16);
        require(mapped, "partial writable range");
        std::memcpy(mapped, round == 0 ? first.data() : last.data(), 16);
        at1HalBufferUnmap(source);
        auto encoder = c.encoder(); at1HalEncoderCopyBufferToBuffer(encoder, source, 0, readback, 0, bytes);
        c.submit(c.finish(encoder));
        const auto data = c.read(readback, bytes);
        for (unsigned i = 0; i < bytes / 4; ++i) {
            std::uint32_t value{}; std::memcpy(&value, data.data() + i * 4, 4);
            const auto want = i >= 4 && i < 8 ? first[i - 4] : round == 1 && i >= 12 ? last[i - 12] : 0u;
            require(value == want, "partial map preserves previous data and initializes all untouched bytes");
        }
    }
    at1HalBufferRelease(source); at1HalBufferRelease(readback);

    auto initially_read = c.buffer(bytes, At1HalBufferUsage_MapRead | At1HalBufferUsage_CopyDst);
    map(initially_read, At1HalMapMode_Read, 16, 16);
    const auto *zero = static_cast<const std::uint32_t *>(at1HalBufferGetConstMappedRange(initially_read, 16, 16));
    require(zero && zero[0] == 0 && zero[1] == 0 && zero[2] == 0 && zero[3] == 0, "initial partial read map returns zeros");
    at1HalBufferUnmap(initially_read);
    at1HalQueueWriteBuffer(c.queue, initially_read, 48, last.data(), 16);
    const auto data = c.read(initially_read, bytes);
    for (unsigned i = 0; i < bytes / 4; ++i) {
        std::uint32_t value{}; std::memcpy(&value, data.data() + i * 4, 4);
        require(value == (i >= 12 ? last[i - 12] : 0u), "partial read map initializes later unmapped ranges");
    }
    std::array<At1HalMapAsyncStatus, 2> status{At1HalMapAsyncStatus_Force32, At1HalMapAsyncStatus_Force32};
    auto callback = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.callback = [](At1HalMapAsyncStatus result, At1HalStringView, void *out) {
        *static_cast<At1HalMapAsyncStatus *>(out) = result;
    };
    callback.userdata1 = &status[0];
    at1HalBufferMapAsync(initially_read, At1HalMapMode_Read, 0, 16, callback);
    at1HalBufferUnmap(initially_read);
    callback.userdata1 = &status[1];
    at1HalBufferMapAsync(initially_read, At1HalMapMode_Read, 48, 16, callback);
    at1HalDevicePoll(c.device, true, nullptr);
    const auto *remapped = at1HalBufferGetConstMappedRange(initially_read, 48, 16);
    require(status[0] == At1HalMapAsyncStatus_Error && status[1] == At1HalMapAsyncStatus_Success &&
            remapped && std::memcmp(remapped, last.data(), 16) == 0,
            "cancelled map cannot complete a newer request or replace its range");
    at1HalBufferUnmap(initially_read);
    at1HalBufferRelease(initially_read);
    std::puts("PASS partial maps: full initial zero fill, repeated CPU/GPU transitions and disjoint ranges");
}

static void mapping_excludes_gpu(Context &c) {
    constexpr std::uint32_t original = 0x44332211, replacement = 0x11223344;
    auto mapped = c.buffer(4, At1HalBufferUsage_MapRead | At1HalBufferUsage_CopyDst);
    auto source = c.buffer(4, At1HalBufferUsage_CopySrc | At1HalBufferUsage_CopyDst);
    at1HalQueueWriteBuffer(c.queue, mapped, 0, &original, 4);
    at1HalQueueWriteBuffer(c.queue, source, 0, &replacement, 4);
    auto encoder = c.encoder();
    at1HalEncoderCopyBufferToBuffer(encoder, source, 0, mapped, 0, 4);
    auto command = c.finish(encoder);

    auto status = At1HalMapAsyncStatus_Force32;
    auto callback = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.userdata1 = &status;
    callback.callback = [](At1HalMapAsyncStatus result, At1HalStringView, void *out) {
        *static_cast<At1HalMapAsyncStatus *>(out) = result;
    };
    at1HalBufferMapAsync(mapped, At1HalMapMode_Read, 0, 4, callback);
    c.expect_validation = true;
    require(at1HalSubmit(c.queue, 1, &command) == 0, "pending map rejects a later GPU copy");
    at1HalQueueWriteBuffer(c.queue, mapped, 0, &replacement, 4);
    require(c.validations == 2, "GPU copy and upload both refused during map");
    at1HalDevicePoll(c.device, true, nullptr);
    require(status == At1HalMapAsyncStatus_Success, "pending map completed after older upload");
    require(at1HalSubmit(c.queue, 1, &command) == 0 && c.validations == 3,
            "ready CPU read still excludes a later GPU copy");
    c.expect_validation = false;
    const auto *current = static_cast<const std::uint32_t *>(at1HalBufferGetConstMappedRange(mapped, 0, 4));
    require(current && *current == original, "CPU reads the value before the refused submissions");
    at1HalBufferUnmap(mapped);

    require(at1HalSubmit(c.queue, 1, &command) != 0, "refused copy is retryable after unmap");
    at1HalCommandBufferRelease(command);
    auto bytes = c.read(mapped, 4);
    require(std::memcmp(bytes.data(), &replacement, 4) == 0, "retried copy writes the replacement value");
    at1HalBufferRelease(source);
    at1HalBufferRelease(mapped);
    std::puts("PASS pending and ready CPU maps own bytes until unmap");
}

static At1HalTexture texture(Context &c, At1HalTextureFormat format, At1HalTextureUsage usage, unsigned layers = 1, unsigned mips = 1) {
    auto d = AT1_HAL_TEXTURE_DESCRIPTOR_INIT; d.size = {4, 4, layers}; d.format = format; d.usage = usage; d.mipLevelCount = mips;
    auto t = at1HalDeviceCreateTexture(c.device, &d); require(t, "texture creation"); return t;
}
static At1HalTexelCopyTextureInfo image(At1HalTexture texture, unsigned mip = 0, unsigned layer = 0) {
    auto info = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT; info.texture = texture; info.mipLevel = mip; info.origin.z = layer; return info;
}
static void upload_pages(Context &c) {
    constexpr unsigned rounds = 4, layers = 3, width = 3, height = 3;
    constexpr std::size_t bytes = 4 * 1024 * 1024 + 64;
    constexpr unsigned pitch = 256, layer_bytes = 1024, receipt_bytes = 4096;
    constexpr unsigned source_pitch = 5, source_rows = 4;
    constexpr unsigned source_start = 2;
    auto source = c.buffer(bytes, At1HalBufferUsage_CopySrc | At1HalBufferUsage_CopyDst);
    auto readback = c.buffer(rounds * receipt_bytes, At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead);
    auto desc = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    desc.size = {width, height, layers};
    desc.format = At1HalTextureFormat_RGBA8Unorm;
    desc.usage = At1HalTextureUsage_CopyDst | At1HalTextureUsage_CopySrc;
    auto target = at1HalDeviceCreateTexture(c.device, &desc);
    require(target, "array texture for upload");
    std::vector<std::uint32_t> staging(bytes / 4);
    const auto pixel = [](unsigned round, unsigned layer, unsigned y, unsigned x) {
        return 0xff000000u | ((round + 1) << 16) | ((layer + 1) << 8) | (y * width + x);
    };
    std::uint64_t first_fence = 0;
    for (unsigned round = 0; round < rounds; ++round) {
        staging.front() = 0x12340000u + round;
        staging.back() = 0x87650000u + round;
        at1HalQueueWriteBuffer(c.queue, source, 0, staging.data(), bytes);
        staging.front() = staging.back() = 0; // caller memory may be reused immediately
        std::array<std::uint32_t, source_start + layers * source_rows * source_pitch> pixels{};
        for (unsigned layer = 0; layer < layers; ++layer)
            for (unsigned y = 0; y < height; ++y)
                for (unsigned x = 0; x < width; ++x)
                    pixels[source_start + (layer * source_rows + y) * source_pitch + x] = pixel(round, layer, y, x);
        const auto dest = image(target);
        const At1HalTexelCopyBufferLayout layout{4 * source_start, 4 * source_pitch, source_rows};
        const At1HalExtent3D image_extent{width, height, layers};
        at1HalQueueWriteTexture(c.queue, &dest, pixels.data(), sizeof(pixels), &layout, &image_extent);
        pixels.fill(0);
        const std::uint32_t tail = 0x98760000u + round;
        at1HalQueueWriteBuffer(c.queue, source, bytes - 4, &tail, sizeof tail);
        const auto e = c.encoder();
        const auto base = round * receipt_bytes;
        at1HalEncoderCopyBufferToBuffer(e, source, 0, readback, base, 4);
        at1HalEncoderCopyBufferToBuffer(e, source, bytes - 4, readback, base + 4, 4);
        const At1HalExtent3D area{width, height, 1};
        for (unsigned layer = 0; layer < layers; ++layer) {
            auto from = image(target, 0, layer);
            auto to = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
            to.buffer = readback;
            to.layout = {base + (layer + 1) * layer_bytes, pitch, height};
            at1HalEncoderCopyTextureToBuffer(e, &from, &to, &area);
        }
        const auto command = c.finish(e);
        const auto fence = at1HalSubmit(c.queue, 1, &command);
        require(fence, "upload submission");
        at1HalCommandBufferRelease(command);
        if (round == 0) first_fence = fence;
        if (round == 1) at1HalDevicePoll(c.device, true, &first_fence);
    }
    at1HalTextureRelease(target);
    at1HalBufferRelease(source);
    const auto result = c.read(readback, rounds * receipt_bytes);
    const auto word = [&](unsigned offset) {
        std::uint32_t value{};
        std::memcpy(&value, result.data() + offset, 4);
        return value;
    };
    for (unsigned round = 0; round < rounds; ++round) {
        const auto base = round * receipt_bytes;
        require(word(base) == 0x12340000u + round && word(base + 4) == 0x98760000u + round,
                "large upload preserves the first word and applies the later overlapping write");
        for (unsigned layer = 0; layer < layers; ++layer)
            for (unsigned y = 0; y < height; ++y)
                for (unsigned x = 0; x < width; ++x)
                    require(word(base + (layer + 1) * layer_bytes + y * pitch + x * 4) == pixel(round, layer, y, x),
                            "strided, odd-height array upload preserves every pixel");
    }
    at1HalBufferRelease(readback);
    std::puts("PASS staged uploads: oversized buffers, strided array layers, caller reuse and indexed retirement");
}
static void copy_read(Context &c, At1HalEncoder e, At1HalTexture t, At1HalBuffer b, unsigned offset, unsigned mip = 0, unsigned layer = 0) {
    auto src = image(t, mip, layer); auto dst = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = b; dst.layout = {offset, 256, 4u >> mip};
    const At1HalExtent3D extent{4u >> mip, 4u >> mip, 1}; at1HalEncoderCopyTextureToBuffer(e, &src, &dst, &extent);
}
static void textures(Context &c) {
    auto t = texture(c, At1HalTextureFormat_RGBA8Unorm, At1HalTextureUsage_CopySrc | At1HalTextureUsage_CopyDst, 2, 2);
    const std::array<std::uint32_t, 16> red{0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff};
    auto dest = image(t); const At1HalTexelCopyBufferLayout layout{0, 16, 4}; const At1HalExtent3D full{4,4,1};
    at1HalQueueWriteTexture(c.queue, &dest, red.data(), sizeof(red), &layout, &full);
    const std::array<std::uint32_t, 4> green{0xff00ff00,0xff00ff00,0xff00ff00,0xff00ff00};
    dest = image(t, 1); const At1HalTexelCopyBufferLayout small_layout{0, 8, 2}; const At1HalExtent3D small{2,2,1};
    at1HalQueueWriteTexture(c.queue, &dest, green.data(), sizeof(green), &small_layout, &small);
    auto b = c.buffer(4096, At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead);
    auto e = c.encoder();
    copy_read(c,e,t,b,0,0,0); copy_read(c,e,t,b,1024,1,0); copy_read(c,e,t,b,2048,1,1);
    auto src = image(t,1,0); dest = image(t,1,1);
    at1HalEncoderCopyTextureToTexture(e,&src,&dest,&small);
    copy_read(c,e,t,b,3072,1,1);
    auto command = c.finish(e); at1HalTextureRelease(t); c.submit(command);
    const auto data = c.read(b,4096);
    for (unsigned block=0;block<4;++block) {
        const unsigned side=block==0?4:2; const std::uint32_t want=block==0?0xff0000ff:block==2?0:0xff00ff00;
        for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){std::uint32_t value{};std::memcpy(&value,data.data()+block*1024+y*256+x*4,4);require(value==want,"independent mip/layer values and texture copy");}
    }
    at1HalBufferRelease(b);
    std::puts("PASS textures: packed queue uploads, independent mip/layer barriers, zero fill, texture copies");
}

static void attachments(Context &c) {
    auto color=texture(c,At1HalTextureFormat_RGBA8Unorm,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    auto depth=texture(c,At1HalTextureFormat_Depth32Float,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    auto cv=at1HalTextureCreateView(color,nullptr),dv=at1HalTextureCreateView(depth,nullptr);
    auto b=c.buffer(3072,At1HalBufferUsage_CopyDst|At1HalBufferUsage_MapRead);
    auto e=c.encoder();copy_read(c,e,depth,b,0);
    auto ca=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;ca.view=cv;ca.loadOp=At1HalLoadOp_Clear;ca.storeOp=At1HalStoreOp_Store;ca.clearValue={0.25,0.5,1.0,1.0};
    auto da=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;da.view=dv;da.depthLoadOp=At1HalLoadOp_Clear;da.depthStoreOp=At1HalStoreOp_Store;da.depthClearValue=0.75f;
    auto pd=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;pd.colorAttachmentCount=1;pd.colorAttachments=&ca;pd.depthStencilAttachment=&da;
    auto pass=at1HalEncoderBeginRenderPass(e,&pd);at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    copy_read(c,e,color,b,1024);copy_read(c,e,depth,b,2048);
    auto command=c.finish(e);at1HalTextureViewRelease(cv);at1HalTextureViewRelease(dv);at1HalTextureRelease(color);at1HalTextureRelease(depth);c.submit(command);
    const auto data=c.read(b,3072);
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){
        float before{},after{};std::memcpy(&before,data.data()+y*256+x*4,4);std::memcpy(&after,data.data()+2048+y*256+x*4,4);
        require(before==0.0f&&after==0.75f,"depth zero initialization and clear value");
        const auto*p=data.data()+1024+y*256+x*4;require(p[0]==64&&p[1]==128&&p[2]==255&&p[3]==255,"color attachment clear value");
    }
    at1HalBufferRelease(b);std::puts("PASS attachments: render clear, depth initial contents, released attachment views");
}

static void released_device_recordings(Context &c) {
    for (bool finish : {false, true}) {
        auto dd = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
        dd.uncapturedErrorCallbackInfo.callback = [](At1HalDevice const *, At1HalErrorType, At1HalStringView, void *) {
            require(false, "recording cleanup after public device release must remain valid");
        };
        const auto device = at1HalOpenDevice(c.adapter, &dd);
        require(device, "early release device");
        const auto queue = at1HalDeviceGetQueue(device);
        auto bd = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        bd.size = 64;
        bd.usage = At1HalBufferUsage_CopyDst;
        const auto buffer = at1HalDeviceCreateBuffer(device, &bd);
        require(buffer, "early release buffer");
        const auto encoder = at1HalBeginEncoding(device, nullptr);
        at1HalEncoderClearBuffer(encoder, buffer, 0, bd.size);
        At1HalCommandBuffer command{};
        if (finish) {
            command = at1HalEncoderFinish(encoder, nullptr);
            require(command, "early release command buffer");
            at1HalEncoderRelease(encoder);
        }
        at1HalBufferRelease(buffer);
        at1HalQueueRelease(queue);
        at1HalDeviceRelease(device);
        // The final recording owns everything needed for cleanup. No queue
        // submission or public device handle is required to abandon its work.
        if (finish) at1HalCommandBufferRelease(command);
        else at1HalEncoderRelease(encoder);
    }
    std::puts("PASS abandoned encoders and unsubmitted commands outlive public device/resource handles");
}

static void error_callback_reentry(Context &c) {
    struct Receipt { unsigned errors{}, losses{}; } receipt;
    auto descriptor = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
    descriptor.uncapturedErrorCallbackInfo.userdata1 = &receipt;
    descriptor.uncapturedErrorCallbackInfo.callback = [](const At1HalDevice *device, At1HalErrorType type,
                                                        At1HalStringView, void *owner) {
        require(type == At1HalErrorType_Validation, "lost-device upload reports validation failure");
        (void)at1HalDeviceGetCompletedSubmissionIndex(*device);
        ++static_cast<Receipt *>(owner)->errors;
    };
    descriptor.deviceLostCallbackInfo.userdata1 = &receipt;
    descriptor.deviceLostCallbackInfo.callback = [](const At1HalDevice *device, At1HalDeviceLostReason,
                                                   At1HalStringView, void *owner) {
        (void)at1HalDeviceGetCompletedSubmissionIndex(*device);
        ++static_cast<Receipt *>(owner)->losses;
    };
    const auto device = at1HalOpenDevice(c.adapter, &descriptor);
    require(device, "callback reentry device");
    const auto queue = at1HalDeviceGetQueue(device);
    auto texture_desc = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    texture_desc.size = {1, 1, 1};
    texture_desc.format = At1HalTextureFormat_RGBA8Unorm;
    texture_desc.usage = At1HalTextureUsage_CopyDst;
    const auto texture = at1HalDeviceCreateTexture(device, &texture_desc);
    require(texture, "callback reentry texture");
    at1HalDeviceDestroy(device);
    const std::uint32_t pixel = 0xffabcdef;
    const At1HalRgba8MipData mip{&pixel, 1};
    require(!at1HalQueueWriteRgba8MipChain(queue, texture, 1, &mip), "lost device rejects mip upload");
    require(receipt.errors == 1 && receipt.losses == 1, "error and lost callbacks reenter completion exactly once");
    at1HalTextureRelease(texture);
    at1HalQueueRelease(queue);
    at1HalDeviceRelease(device);
    std::puts("PASS error and device-loss callbacks can observe submission completion");
}

static void concurrent_submissions(Context &c) {
    constexpr unsigned lanes = 4, words = 8;
    const auto readback = c.buffer(lanes * words * 4, At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead);
    for (unsigned round = 0; round < 3; ++round) {
        std::array<At1HalBuffer, lanes> sources{};
        for (unsigned lane = 0; lane < lanes; ++lane) {
            sources[lane] = c.buffer(words * 4, At1HalBufferUsage_CopySrc, true);
            auto *data = static_cast<std::uint32_t *>(at1HalBufferGetMappedRange(sources[lane], 0, words * 4));
            require(data, "parallel upload mapping");
            for (unsigned i = 0; i < words; ++i) data[i] = round * 1000 + lane * 100 + i + 1;
            at1HalBufferUnmap(sources[lane]);
        }
        std::array<std::thread, lanes> workers;
        for (unsigned lane = 0; lane < lanes; ++lane) {
            workers[lane] = std::thread([&, lane] {
                const auto e = c.encoder();
                at1HalEncoderCopyBufferToBuffer(e, sources[lane], 0, readback, lane * words * 4, words * 4);
                c.submit(c.finish(e));
                at1HalBufferRelease(sources[lane]);
            });
        }
        for (auto &worker : workers) worker.join();
        const auto data = c.read(readback, lanes * words * 4);
        for (unsigned lane = 0; lane < lanes; ++lane) for (unsigned i = 0; i < words; ++i) {
            std::uint32_t value{};
            std::memcpy(&value, data.data() + (lane * words + i) * 4, 4);
            require(value == round * 1000 + lane * 100 + i + 1,
                    "parallel submissions preserve all ranges across retirement and resource replacement");
        }
    }
    at1HalBufferRelease(readback);
    std::puts("PASS parallel recording/submission, resource release and repeated buffer reuse");
}

static void concurrent_completion(Context &c) {
    constexpr unsigned lanes = 4, rounds = 8, words = 8;
    constexpr std::size_t row = words * sizeof(std::uint32_t);
    const auto readback = c.buffer(rounds * lanes * row,
                                  At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead);
    std::array<At1HalBuffer, lanes> sources{};
    for (auto &source : sources)
        source = c.buffer(row, At1HalBufferUsage_CopySrc | At1HalBufferUsage_CopyDst);
    auto completed = at1HalDeviceGetCompletedSubmissionIndex(c.device);
    for (unsigned round = 0; round < rounds; ++round) {
        struct Receipt {
            Context *context{};
            At1HalSubmissionIndex index{};
            std::atomic<unsigned> calls{};
        };
        std::array<Receipt, lanes> receipts{};
        std::atomic<unsigned> ready{}, finished{};
        std::atomic<bool> start{};
        auto begin = [&] {
            ++ready;
            while (!start.load(std::memory_order_acquire)) std::this_thread::yield();
        };
        std::thread poller([&] {
            begin();
            auto previous = completed;
            while (finished.load(std::memory_order_acquire) != lanes) {
                at1HalDevicePoll(c.device, false, nullptr);
                const auto current = at1HalDeviceGetCompletedSubmissionIndex(c.device);
                require(current >= previous, "concurrent polling never regresses observed completion");
                previous = current;
                std::this_thread::yield();
            }
            at1HalDevicePoll(c.device, true, nullptr);
        });
        std::array<std::thread, lanes> workers;
        for (unsigned lane = 0; lane < lanes; ++lane) {
            workers[lane] = std::thread([&, lane] {
                const auto encoder = c.encoder();
                auto *data = static_cast<std::uint32_t *>(
                    at1HalEncoderReserveBufferPrefix(encoder, sources[lane], row));
                require(data, "concurrent retirement returns prefix staging for reuse");
                for (unsigned i = 0; i < words; ++i)
                    data[i] = round * 1000 + lane * 100 + i + 1;
                require(at1HalEncoderSealBufferPrefix(encoder, sources[lane], row), "seal concurrent prefix");
                at1HalEncoderCopyBufferToBuffer(encoder, sources[lane], 0, readback,
                                               (round * lanes + lane) * row, row);
                const auto command = c.finish(encoder);
                begin();
                auto &receipt = receipts[lane];
                receipt.context = &c;
                receipt.index = c.submit(command);
                require(receipt.index > completed, "concurrent submit follows the previously completed prefix");
                auto callback = AT1_HAL_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
                callback.userdata1 = &receipt;
                callback.callback = [](At1HalQueueWorkDoneStatus status, At1HalStringView, void *out) {
                    auto &receipt = *static_cast<Receipt *>(out);
                    require(status == At1HalQueueWorkDoneStatus_Success, "concurrent completion callback status");
                    require(at1HalDeviceGetCompletedSubmissionIndex(receipt.context->device) >= receipt.index,
                            "completion callback cannot precede its submission fence");
                    ++receipt.calls;
                };
                at1HalQueueOnSubmittedWorkDone(c.queue, callback);
                at1HalDevicePoll(c.device, true, &receipt.index);
                require(at1HalDeviceGetCompletedSubmissionIndex(c.device) >= receipt.index,
                        "indexed wait observes its exact submission while other threads submit and poll");
                ++finished;
            });
        }
        while (ready.load(std::memory_order_acquire) != lanes + 1) std::this_thread::yield();
        start.store(true, std::memory_order_release);
        for (auto &worker : workers) worker.join();
        poller.join();
        for (unsigned lane = 0; lane < lanes; ++lane) {
            require(receipts[lane].calls == 1, "concurrent pollers dispatch every completion callback exactly once");
            for (unsigned other = 0; other < lane; ++other)
                require(receipts[lane].index != receipts[other].index, "concurrent submissions have distinct fence values");
        }
        completed = at1HalDeviceGetCompletedSubmissionIndex(c.device);
        // A poll publishes completion before dropping retired resources outside
        // the queue lock. Join every poller before requiring staging reuse.
    }
    const auto data = c.read(readback, rounds * lanes * row);
    for (unsigned round = 0; round < rounds; ++round)
        for (unsigned lane = 0; lane < lanes; ++lane)
            for (unsigned i = 0; i < words; ++i) {
                std::uint32_t value{};
                std::memcpy(&value, data.data() + (round * lanes + lane) * row + i * 4, 4);
                require(value == round * 1000 + lane * 100 + i + 1,
                        "concurrent waits preserve every prefix upload across staging retirement and reuse");
            }
    for (auto source : sources) at1HalBufferRelease(source);
    at1HalBufferRelease(readback);
    std::puts("PASS concurrent indexed waits, polling, submission, callbacks and staging reuse");
}

static void completion(Context &c) {
    auto source=c.buffer(16,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
    auto readback=c.buffer(16,At1HalBufferUsage_CopyDst|At1HalBufferUsage_MapRead);
    std::array<unsigned,2> receipts{};
    const auto completed_before = at1HalDeviceGetCompletedSubmissionIndex(c.device);
    At1HalSubmissionIndex submitted = 0;
    for(unsigned i=0;i<2;++i){
        const std::uint32_t value=19+i;at1HalQueueWriteBuffer(c.queue,source,0,&value,sizeof(value));
        const auto observed_before_submit = at1HalDeviceGetCompletedSubmissionIndex(c.device);
        auto e=c.encoder();at1HalEncoderCopyBufferToBuffer(e,source,0,readback,i*4,4);submitted=c.submit(c.finish(e));
        require(at1HalDeviceGetCompletedSubmissionIndex(c.device) == observed_before_submit,
                "completion getter only returns the observed fence without polling or waiting");
        auto callback=AT1_HAL_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;callback.userdata1=&receipts[i];
        callback.callback=[](At1HalQueueWorkDoneStatus status,At1HalStringView,void*p){require(status==At1HalQueueWorkDoneStatus_Success,"queue callback status");++*static_cast<unsigned*>(p);};
        at1HalQueueOnSubmittedWorkDone(c.queue,callback);
    }
    require(submitted > completed_before, "new submission follows the observed completed prefix");
    // Registering a completion callback may poll and publish newly finished
    // work. Test the passive getter above, before that intentional poll.
    require(at1HalDeviceGetCompletedSubmissionIndex(c.device) >= completed_before,
            "callback registration never moves observed completion backwards");
    const auto bytes=c.read(readback,16);std::uint32_t values[2]{};std::memcpy(values,bytes.data(),sizeof(values));
    require(values[0]==19&&values[1]==20,"queue upload prefix values");
    require(receipts[0]==1&&receipts[1]==1,"completion callbacks occur once for their queue prefixes");
    const auto completed_after = at1HalDeviceGetCompletedSubmissionIndex(c.device);
    require(completed_after >= submitted, "blocking readback poll publishes its completed prefix");
    at1HalDevicePoll(c.device,false,nullptr);require(receipts[0]==1&&receipts[1]==1,"completion callbacks do not repeat");
    require(at1HalDeviceGetCompletedSubmissionIndex(c.device) >= completed_after,
            "observed completion never moves backwards");
    at1HalBufferRelease(source);at1HalBufferRelease(readback);
    if(c.timestamps){
        auto qd=AT1_HAL_QUERY_SET_DESCRIPTOR_INIT;qd.type=At1HalQueryType_Timestamp;
        qd.count=c.encoder_timestamps ? 4 : 2;
        const auto bytes=qd.count*sizeof(std::uint64_t);
        auto query=at1HalDeviceCreateQuerySet(c.device,&qd);require(query,"timestamp query");
        auto mapped=c.buffer(bytes,At1HalBufferUsage_MapRead|At1HalBufferUsage_CopyDst);
        auto writes=AT1_HAL_PASS_TIMESTAMP_WRITES_INIT;writes.querySet=query;writes.beginningOfPassWriteIndex=0;writes.endOfPassWriteIndex=1;
        auto pd=AT1_HAL_COMPUTE_PASS_DESCRIPTOR_INIT;pd.timestampWrites=&writes;
        auto e=c.encoder();auto pass=at1HalEncoderBeginComputePass(e,&pd);at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);
        if (c.encoder_timestamps) {
            at1HalEncoderWriteTimestamp(e,query,2);
            at1HalEncoderWriteTimestamp(e,query,3);
        }
        at1HalEncoderResolveQuerySet(e,query,0,qd.count,mapped,0);
        auto command=c.finish(e);at1HalQuerySetRelease(query);c.submit(command);
        const auto data=c.read(mapped,bytes);
        std::uint64_t ticks[4]{};
        std::memcpy(ticks,data.data(),bytes);
        const auto period=at1HalQueueGetTimestampPeriod(c.queue);
        if (!(ticks[0]>0 && ticks[1]>=ticks[0] && period>0)) {
            std::fprintf(stderr, "timestamp values: pass=%llu,%llu encoder=%llu,%llu period_ns=%g\n",
                         static_cast<unsigned long long>(ticks[0]), static_cast<unsigned long long>(ticks[1]),
                         static_cast<unsigned long long>(ticks[2]), static_cast<unsigned long long>(ticks[3]), period);
            require(false,"timestamp query values and conversion period");
        }
        if (c.encoder_timestamps) require(ticks[2]>0 && ticks[3]>=ticks[2],"direct encoder timestamp values");
        at1HalBufferRelease(mapped);
    }
    std::puts("PASS completion: queue prefix callbacks and timestamp readback");
}

#ifdef AT1_TEST_XLIB
struct X11Window {
    Display *display{};
    Window window{};
    explicit X11Window(bool enabled) {
        if (!enabled) return;
        // Vulkan presentation may use Xlib from its own threads. This must be
        // initialized before either the fixture or the driver uses Xlib.
        require(XInitThreads() != 0, "X11 thread support");
        display = XOpenDisplay(nullptr);
        require(display, "X11 display");
        window = XCreateSimpleWindow(display, DefaultRootWindow(display), 0, 0, 64, 64, 0, 0, 0);
        require(window != 0, "X11 window");
        XMapWindow(display, window);
        XSync(display, False);
    }
    X11Window(const X11Window &) = delete;
    X11Window &operator=(const X11Window &) = delete;
    ~X11Window() {
        if (!display) return;
        XDestroyWindow(display, window);
        XCloseDisplay(display);
    }
};

static void surface_acquisition(Context &c, const X11Window &x11) {
    const At1HalSurfaceDescriptor desc{At1HalNativeSurfaceKind_Xlib, x11.display, nullptr, x11.window};
    const auto surface = at1HalCreateSurface(c.instance, &desc);
    require(surface, "X11 surface");
    auto caps = AT1_HAL_SURFACE_CAPABILITIES_INIT;
    require(at1HalSurfaceGetCapabilities(surface,c.adapter,&caps)==At1HalStatus_Success &&
            caps.formatCount && caps.alphaModeCount, "surface capabilities");
    auto config = AT1_HAL_SURFACE_CONFIGURATION_INIT;
    config.device=c.device; config.width=64; config.height=64;
    config.format=caps.formats[0]; config.alphaMode=caps.alphaModes[0];
    config.presentMode=At1HalPresentMode_Fifo;
    at1HalSurfaceCapabilitiesFreeMembers(caps);
    at1HalSurfaceConfigure(surface,&config);
    const auto next = [&] {
        auto result = AT1_HAL_SURFACE_TEXTURE_INIT;
        at1HalSurfaceGetCurrentTexture(surface,true,&result);
        return result;
    };
    const auto acquire = [&](const char *reason = "surface acquisition") {
        auto result = next();
        require(result.texture && (result.status==At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal ||
                result.status==At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal), reason);
        return result.texture;
    };
    at1HalTextureRelease(acquire());
    const auto shown = acquire("native discard returns its image without swapchain reconfiguration");
    at1HalTextureAddRef(shown);
    at1HalTextureRelease(shown);
    auto view = at1HalTextureCreateView(shown,nullptr);
    require(view, "remaining public reference keeps current frame usable");
    auto color = AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view=view; color.loadOp=At1HalLoadOp_Clear; color.storeOp=At1HalStoreOp_Store;
    color.clearValue={0.25,0.5,1.0,1.0};
    auto pass_desc = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    pass_desc.colorAttachmentCount=1; pass_desc.colorAttachments=&color;
    const auto e=c.encoder();
    const auto pass=at1HalEncoderBeginRenderPass(e,&pass_desc);
    require(pass, "record swapchain clear");
    at1HalRenderPassEnd(pass);
    at1HalRenderPassRelease(pass);
    c.submit(c.finish(e));
    require(at1HalSurfacePresent(surface)==At1HalStatus_Success,"present after discard and reacquire");
    at1HalTextureViewRelease(view);
    const auto current=acquire();
    at1HalTextureRelease(shown);
    view=at1HalTextureCreateView(current,nullptr);
    require(view,"new frame survives release of the previously presented frame");
    at1HalTextureViewRelease(view);
    at1HalTextureRelease(current);
    at1HalSurfaceConfigure(surface,&config);
    at1HalTextureRelease(acquire("acquire after explicit swapchain reconfiguration"));
    at1HalSurfaceRelease(surface);
    std::puts("PASS X11 swapchain discard, direct reacquisition, reconfiguration and present");
}
#endif

static void encoder_prefix(Context &c) {
    constexpr std::size_t row = 16;
    auto target = c.buffer(row, At1HalBufferUsage_CopyDst | At1HalBufferUsage_CopySrc);
    auto output = c.buffer(row * 4, At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead);
    auto reserve = [&](At1HalEncoder encoder) {
        return static_cast<std::uint32_t *>(at1HalEncoderReserveBufferPrefix(encoder, target, row));
    };
    auto copy = [&](At1HalEncoder encoder, unsigned slot) {
        at1HalEncoderCopyBufferToBuffer(encoder, target, 0, output, row * slot, row);
    };

    auto upload = c.encoder();
    auto *mapped = reserve(upload);
    require(mapped, "reserve encoder-owned staging");
    mapped[0] = 100;
    mapped[1] = 200;
    require(at1HalEncoderSealBufferPrefix(upload, target, 8), "seal initialized first prefix");
    copy(upload, 1);
    auto body = c.finish(upload);
    auto prior = c.encoder();
    require(!reserve(prior), "finished unsubmitted command owns its staging");
    copy(prior, 0);
    auto earlier = c.finish(prior);
    const At1HalCommandBuffer commands[]{earlier, body};
    const auto fence = at1HalSubmit(c.queue, 2, commands);
    require(fence, "ordered upload and earlier destination read");
    at1HalCommandBufferRelease(earlier); at1HalCommandBufferRelease(body);

    auto next = c.encoder();
    require(!reserve(next), "staging remains busy until fence completion is observed");
    (void)at1HalDevicePoll(c.device, true, &fence);
    mapped = reserve(next);
    require(mapped, "fence retirement returns staging");
    mapped[0] = 300;
    mapped[1] = 400;
    require(at1HalEncoderSealBufferPrefix(next, target, 4), "seal shortened prefix");
    copy(next, 2);
    const auto next_fence = c.submit(c.finish(next));
    require(next_fence, "submit shortened prefix");
    (void)at1HalDevicePoll(c.device, true, &next_fence);

    auto cancelled = c.encoder();
    mapped = reserve(cancelled);
    require(mapped, "reserve cancelled command staging");
    mapped[0] = 500;
    require(at1HalEncoderSealBufferPrefix(cancelled, target, 4), "seal cancelled prefix");
    at1HalCommandBufferRelease(c.finish(cancelled));
    auto verify = c.encoder();
    require(reserve(verify), "discarded command releases staging");
    require(at1HalEncoderSealBufferPrefix(verify, target, 0), "empty prefix records no write");
    copy(verify, 3);
    require(c.submit(c.finish(verify)), "read after cancellation");

    const std::uint32_t expected[][4]{{0,0,0,0},{100,200,0,0},{300,200,0,0},{300,200,0,0}};
    const auto bytes = c.read(output, sizeof(expected));
    require(std::memcmp(bytes.data(), expected, sizeof(expected)) == 0,
            "prefix uploads are local, ordered, trimmed and cancellable");
    at1HalBufferRelease(output); at1HalBufferRelease(target);
    std::puts("PASS encoder prefix: queue order, cancellation, exact extent and fence retirement");
}

int main(int argc,char**argv){
    // Keep the last completed boundary visible when a driver or native library
    // aborts while the harness redirects stdout to its diagnostic log.
    std::setvbuf(stdout, nullptr, _IOLBF, BUFSIZ);
    require(at1HalAbiVersion()==3,"direct HAL ABI");
    {
#ifdef AT1_TEST_XLIB
        // In-flight commands retain native swapchains after SurfaceRelease.
        // Keep their Xlib connection alive through device and instance teardown.
        X11Window x11(argc==3 && std::strcmp(argv[2],"surface-x11")==0);
#endif
        Context c(argc>=2?argv[1]:"vulkan");
        buffers(c);
        encoder_prefix(c);
        partial_maps(c);mapping_excludes_gpu(c);textures(c);upload_pages(c);attachments(c);released_device_recordings(c);error_callback_reentry(c);concurrent_submissions(c);concurrent_completion(c);completion(c);
#ifdef AT1_TEST_XLIB
        if (x11.display) surface_acquisition(c, x11);
#endif
    }
    std::puts("PASS direct HAL resource semantics");
}
