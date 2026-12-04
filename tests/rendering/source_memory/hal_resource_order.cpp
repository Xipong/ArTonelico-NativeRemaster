// Observable queue/resource contracts for the game's direct HAL C interface.
#include <at1/vulkan.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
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
    At1HalInstance instance{};

    At1HalDevice device{};
    bool timestamps{}, encoder_timestamps{};
    bool expect_validation{};
    unsigned validations{};
    explicit Context(const char *backend) {
        const bool software = std::strcmp(backend, "vulkan-cpu") == 0 || std::strcmp(backend, "--software") == 0;

        auto id = AT1_HAL_INSTANCE_DESCRIPTOR_INIT;

        instance = at1HalCreateInstance(&id);
        require(instance, "HAL instance");

        auto dd = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
        dd.preference = software ? At1HalDevicePreference_Software : At1HalDevicePreference_HighPerformance;
        dd.uncapturedErrorCallbackInfo.userdata1 = this;
        dd.uncapturedErrorCallbackInfo.callback = [](At1HalDevice , At1HalErrorType type, At1HalStringView message, void *userdata) {
            auto &context = *static_cast<Context *>(userdata);
            if (context.expect_validation && type == At1HalErrorType_Validation) {
                ++context.validations;
                return;
            }
            std::fprintf(stderr, "HAL error: %.*s\n", int(message.length), message.data); std::abort();
        };
        device = at1HalCreateDevice(instance, &dd);
        require(device, "HAL device");
        auto info = AT1_HAL_DEVICE_INFO_INIT;
        require(at1HalDeviceGetInfo(device, &info)==At1HalStatus_Success,
                "requested HAL backend is active");
        std::printf("HAL backend %s: %.*s (vendor %04x, device %04x)\n", backend,
                    int(info.device.length), info.device.data, info.vendorID, info.deviceID);

        timestamps = at1HalDeviceHasFeature(device, At1HalFeatureName_TimestampQuery);
        const At1HalFeatureName features[] = {
            At1HalFeatureName_TimestampQuery,
        };
        encoder_timestamps = timestamps && at1HalDeviceHasFeature(device, features[1]);
    }
    ~Context() {
        at1HalDevicePoll(device, true, nullptr);
         at1HalDeviceRelease(device);
         at1HalInstanceRelease(instance);
    }
    At1HalBuffer buffer(std::uint64_t size, At1HalBufferUsage usage, At1HalMemory memory = At1HalMemory_Device) {
        auto d = AT1_HAL_BUFFER_DESCRIPTOR_INIT; d.size = size; d.usage = usage; d.memory = memory;
        auto b = at1HalDeviceCreateBuffer(device, &d); require(b, "create buffer"); return b;
    }
    At1HalEncoder encoder() { return at1HalBeginEncoding(device); }
    At1HalCommandBuffer finish(At1HalEncoder encoder) {
        auto command = at1HalEncoderFinish(encoder);
        require(command, "finish command encoder"); at1HalEncoderRelease(encoder); return command;
    }
    At1HalSubmissionIndex submit(At1HalCommandBuffer command) {
        const auto index = at1HalSubmit(device, 1, &command);
        at1HalCommandBufferRelease(command);
        return index;
    }
    std::vector<std::uint8_t> read(At1HalBuffer buffer, std::size_t bytes, At1HalSubmissionIndex producing) {
        require(producing, "readback has a producing submission");
        at1HalDevicePoll(device, true, &producing);
        require(at1HalBufferInvalidate(buffer, 0, bytes), "invalidate completed readback");
        const auto *p = static_cast<const std::uint8_t *>(at1HalBufferHostPointer(buffer));
        require(p, "persistent readback address");
        return {p, p + bytes};
    }
};

static void buffers(Context &c) {
    constexpr std::size_t bytes = 64;
    auto target = c.buffer(bytes, At1HalBufferUsage_CopySrc | At1HalBufferUsage_CopyDst);
    auto readback = c.buffer(bytes * 5, At1HalBufferUsage_CopyDst, At1HalMemory_Readback);
    auto initial = c.buffer(bytes, At1HalBufferUsage_CopySrc, At1HalMemory_Upload);
    auto *mapped = static_cast<std::uint32_t *>(at1HalBufferHostPointer(initial));
    require(mapped, "native upload allocation has a persistent CPU address");
    for (unsigned i = 0; i < bytes / 4; ++i) mapped[i] = 100 + i;
    require(at1HalBufferFlush(initial, 0, bytes), "publish initial buffer contents");

    // The engine owns producer/consumer order. Encoded work retains sources
    // after their public handles have been released.
    auto a = c.encoder(); at1HalEncoderCopyBufferToBuffer(a, initial, 0, target, 0, bytes);
    auto first = c.finish(a); at1HalBufferRelease(initial);
    auto b = c.encoder(); at1HalEncoderCopyBufferToBuffer(b, target, 0, readback, 0, bytes);
    auto second = c.finish(b);
    const At1HalCommandBuffer commands[]{first, second};
    const auto fence = at1HalSubmit(c.device, 2, commands);
    require(fence != 0, "submission fence");
    at1HalCommandBufferRelease(first); at1HalCommandBufferRelease(second);

    const std::uint32_t v = 47;
    at1HalUploadBuffer(c.device, target, 0, &v, sizeof(v));
    auto after_write = c.encoder(); at1HalEncoderCopyBufferToBuffer(after_write, target, 0, readback, bytes, bytes);
    c.submit(c.finish(after_write));

    auto zero = c.buffer(bytes, At1HalBufferUsage_CopyDst | At1HalBufferUsage_CopySrc);
    auto z = c.encoder();
    at1HalEncoderClearBuffer(z, zero, 0, bytes);
    at1HalEncoderCopyBufferToBuffer(z, zero, 0, readback, bytes * 2, bytes);
    c.submit(c.finish(z)); at1HalBufferRelease(zero);

    auto partial = c.buffer(bytes, At1HalBufferUsage_CopyDst | At1HalBufferUsage_CopySrc);
    std::array<std::uint32_t, bytes / 4> initialized{};
    at1HalUploadBuffer(c.device, partial, 0, initialized.data(), bytes);
    at1HalUploadBuffer(c.device, partial, 8, &v, sizeof(v));
    auto p = c.encoder(); at1HalEncoderCopyBufferToBuffer(p, partial, 0, readback, bytes * 3, bytes);
    auto pc = c.finish(p); at1HalBufferRelease(partial); c.submit(pc);

    (void)at1HalDevicePoll(c.device, true, &fence);
    auto final = c.encoder(); at1HalEncoderCopyBufferToBuffer(final, target, 0, readback, bytes * 4, bytes);
    const auto producing = c.submit(c.finish(final)); at1HalBufferRelease(target);
    const auto data = c.read(readback, bytes * 5, producing);
    for (unsigned row = 0; row < 5; ++row) for (unsigned i = 0; i < bytes / 4; ++i) {
        std::uint32_t value{}; std::memcpy(&value, data.data() + row * bytes + i * 4, 4);
        const auto want = row == 0 ? 100 + i : row == 2 ? 0u : row == 3 ? (i == 2 ? v : 0u) : (i == 0 ? v : 100 + i);
        require(value == want, "buffer values preserve ordered copies, explicit initialization and lifetime");
    }
    at1HalBufferRelease(readback);
    std::puts("PASS buffers: ordered producers, native uploads, explicit initialization and released handles");
}

static void host_ranges(Context &c) {
    constexpr std::size_t bytes = 64;
    auto source = c.buffer(bytes, At1HalBufferUsage_CopySrc, At1HalMemory_Upload);
    auto readback = c.buffer(bytes, At1HalBufferUsage_CopyDst, At1HalMemory_Readback);
    auto *host = static_cast<std::uint8_t *>(at1HalBufferHostPointer(source));
    require(host, "persistent upload pointer");
    std::memset(host, 0, bytes);
    require(at1HalBufferFlush(source, 0, bytes), "initialize complete upload allocation");
    const std::array<std::uint32_t, 4> first{101, 102, 103, 104}, last{201, 202, 203, 204};
    for (unsigned round = 0; round < 2; ++round) {
        const std::size_t offset = round == 0 ? 16 : 48;
        std::memcpy(host + offset, round == 0 ? first.data() : last.data(), 16);
        require(at1HalBufferFlush(source, offset, 16), "publish updated upload range");
        auto encoder = c.encoder(); at1HalEncoderCopyBufferToBuffer(encoder, source, 0, readback, 0, bytes);
        const auto producing = c.submit(c.finish(encoder));
        const auto data = c.read(readback, bytes, producing);
        for (unsigned i = 0; i < bytes / 4; ++i) {
            std::uint32_t value{}; std::memcpy(&value, data.data() + i * 4, 4);
            const auto want = i >= 4 && i < 8 ? first[i - 4] : round == 1 && i >= 12 ? last[i - 12] : 0u;
            require(value == want, "range publication preserves previously initialized data");
        }
        // The exact receipt completes the preceding GPU read before the next
        // CPU update to this allocation; no generic map ownership state exists.
    }
    at1HalBufferRelease(source); at1HalBufferRelease(readback);
    std::puts("PASS persistent host ranges: explicit initialization, publication and exact readback receipts");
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
    auto readback = c.buffer(rounds * receipt_bytes, At1HalBufferUsage_CopyDst, At1HalMemory_Readback);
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
    At1HalSubmissionIndex first_fence = 0, producing = 0;
    for (unsigned round = 0; round < rounds; ++round) {
        staging.front() = 0x12340000u + round;
        staging.back() = 0x87650000u + round;
        at1HalUploadBuffer(c.device, source, 0, staging.data(), bytes);
        staging.front() = staging.back() = 0; // caller memory may be reused immediately
        std::array<std::uint32_t, source_start + layers * source_rows * source_pitch> pixels{};
        for (unsigned layer = 0; layer < layers; ++layer)
            for (unsigned y = 0; y < height; ++y)
                for (unsigned x = 0; x < width; ++x)
                    pixels[source_start + (layer * source_rows + y) * source_pitch + x] = pixel(round, layer, y, x);
        const auto dest = image(target);
        const At1HalTexelCopyBufferLayout layout{4 * source_start, 4 * source_pitch, source_rows};
        const At1HalExtent3D image_extent{width, height, layers};
        at1HalUploadTexture(c.device, &dest, pixels.data(), sizeof(pixels), &layout, &image_extent);
        pixels.fill(0);
        const std::uint32_t tail = 0x98760000u + round;
        at1HalUploadBuffer(c.device, source, bytes - 4, &tail, sizeof tail);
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
        const auto fence = at1HalSubmit(c.device, 1, &command);
        require(fence, "upload submission");
        producing = fence;
        at1HalCommandBufferRelease(command);
        if (round == 0) first_fence = fence;
        if (round == 1) at1HalDevicePoll(c.device, true, &first_fence);
    }
    at1HalTextureRelease(target);
    at1HalBufferRelease(source);
    const auto result = c.read(readback, rounds * receipt_bytes, producing);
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
static void copy_read(Context &, At1HalEncoder e, At1HalTexture t, At1HalBuffer b, unsigned offset, unsigned mip = 0, unsigned layer = 0) {
    auto src = image(t, mip, layer); auto dst = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = b; dst.layout = {offset, 256, 4u >> mip};
    const At1HalExtent3D extent{4u >> mip, 4u >> mip, 1}; at1HalEncoderCopyTextureToBuffer(e, &src, &dst, &extent);
}
static void textures(Context &c) {
    auto t = texture(c, At1HalTextureFormat_RGBA8Unorm, At1HalTextureUsage_CopySrc | At1HalTextureUsage_CopyDst, 2, 2);
    const std::array<std::uint32_t, 16> red{0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff};
    auto dest = image(t); const At1HalTexelCopyBufferLayout layout{0, 16, 4}; const At1HalExtent3D full{4,4,1};
    at1HalUploadTexture(c.device, &dest, red.data(), sizeof(red), &layout, &full);
    const std::array<std::uint32_t, 4> green{0xff00ff00,0xff00ff00,0xff00ff00,0xff00ff00};
    dest = image(t, 1); const At1HalTexelCopyBufferLayout small_layout{0, 8, 2}; const At1HalExtent3D small{2,2,1};
    at1HalUploadTexture(c.device, &dest, green.data(), sizeof(green), &small_layout, &small);
    const std::array<std::uint32_t, 4> blue{0xffff0000,0xffff0000,0xffff0000,0xffff0000};
    dest = image(t, 1, 1);
    at1HalUploadTexture(c.device, &dest, blue.data(), sizeof(blue), &small_layout, &small);
    auto b = c.buffer(4096, At1HalBufferUsage_CopyDst, At1HalMemory_Readback);
    auto e = c.encoder();
    copy_read(c,e,t,b,0,0,0); copy_read(c,e,t,b,1024,1,0); copy_read(c,e,t,b,2048,1,1);
    auto src = image(t,1,0); dest = image(t,1,1);
    at1HalEncoderCopyTextureToTexture(e,&src,&dest,&small);
    copy_read(c,e,t,b,3072,1,1);
    auto command = c.finish(e); at1HalTextureRelease(t); const auto producing = c.submit(command);
    const auto data = c.read(b,4096,producing);
    for (unsigned block=0;block<4;++block) {
        const unsigned side=block==0?4:2; const std::uint32_t want=block==0?0xff0000ff:block==2?0xffff0000:0xff00ff00;
        for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){std::uint32_t value{};std::memcpy(&value,data.data()+block*1024+y*256+x*4,4);require(value==want,"independent mip/layer values and texture copy");}
    }
    at1HalBufferRelease(b);
    std::puts("PASS textures: packed queue uploads, independent initialized mip/layers and texture copies");
}

static void attachments(Context &c) {
    auto color=texture(c,At1HalTextureFormat_RGBA8Unorm,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    auto depth=texture(c,At1HalTextureFormat_Depth32Float,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    auto cv=at1HalTextureCreateView(color,nullptr),dv=at1HalTextureCreateView(depth,nullptr);
    auto b=c.buffer(3072,At1HalBufferUsage_CopyDst,At1HalMemory_Readback);
    auto e=c.encoder();
    auto ca=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;ca.view=cv;ca.loadOp=At1HalLoadOp_Clear;ca.storeOp=At1HalStoreOp_Store;ca.clearValue={0.25,0.5,1.0,1.0};
    auto da=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;da.view=dv;da.depthLoadOp=At1HalLoadOp_Clear;da.depthStoreOp=At1HalStoreOp_Store;da.depthClearValue=0.75f;
    auto pd=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;pd.colorAttachmentCount=1;pd.colorAttachments=&ca;pd.depthStencilAttachment=&da;
    da.depthClearValue=0.25f;
    auto pass=at1HalEncoderBeginRenderPass(e,&pd);at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    copy_read(c,e,depth,b,0);
    da.depthClearValue=0.75f;
    pass=at1HalEncoderBeginRenderPass(e,&pd);at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    copy_read(c,e,color,b,1024);copy_read(c,e,depth,b,2048);
    auto command=c.finish(e);at1HalTextureViewRelease(cv);at1HalTextureViewRelease(dv);at1HalTextureRelease(color);at1HalTextureRelease(depth);const auto producing=c.submit(command);
    const auto data=c.read(b,3072,producing);
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){
        float before{},after{};std::memcpy(&before,data.data()+y*256+x*4,4);std::memcpy(&after,data.data()+2048+y*256+x*4,4);
        require(before==0.25f&&after==0.75f,"depth explicit initialization and clear value");
        const auto*p=data.data()+1024+y*256+x*4;require(p[0]==64&&p[1]==128&&p[2]==255&&p[3]==255,"color attachment clear value");
    }
    at1HalBufferRelease(b);std::puts("PASS attachments: render clear, initialized depth contents, released attachment views");
}

static void released_device_recordings(Context &c) {
    for (bool finish : {false, true}) {
        auto dd = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
        dd.uncapturedErrorCallbackInfo.callback = [](At1HalDevice , At1HalErrorType, At1HalStringView, void *) {
            require(false, "recording cleanup after public device release must remain valid");
        };
        const auto device = at1HalCreateDevice(c.instance, &dd);
        require(device, "early release device");
        auto bd = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        bd.size = 64;
        bd.usage = At1HalBufferUsage_CopyDst;
        const auto buffer = at1HalDeviceCreateBuffer(device, &bd);
        require(buffer, "early release buffer");
        const auto encoder = at1HalBeginEncoding(device);
        at1HalEncoderClearBuffer(encoder, buffer, 0, bd.size);
        At1HalCommandBuffer command{};
        if (finish) {
            command = at1HalEncoderFinish(encoder);
            require(command, "early release command buffer");
            at1HalEncoderRelease(encoder);
        }
        at1HalBufferRelease(buffer);

        at1HalDeviceRelease(device);
        // The final recording owns everything needed for cleanup. No queue
        // submission or public device handle is required to abandon its work.
        if (finish) at1HalCommandBufferRelease(command);
        else at1HalEncoderRelease(encoder);
    }
    std::puts("PASS abandoned encoders and unsubmitted commands outlive public device/resource handles");
}

static void error_callback_reentry(Context &c) {
    unsigned errors{};
    auto descriptor = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
    descriptor.uncapturedErrorCallbackInfo.userdata1 = &errors;
    descriptor.uncapturedErrorCallbackInfo.callback = [](At1HalDevice device, At1HalErrorType type,
                                                        At1HalStringView, void *owner) {
        require(type == At1HalErrorType_Validation, "invalid upload reports validation failure");
        (void)at1HalDeviceGetCompletedSubmissionIndex(device);
        ++*static_cast<unsigned *>(owner);
    };
    const auto device = at1HalCreateDevice(c.instance, &descriptor);
    require(device, "callback reentry device");
    auto desc = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    desc.size = 4;
    desc.usage = At1HalBufferUsage_CopyDst;
    const auto buffer = at1HalDeviceCreateBuffer(device, &desc);
    const std::uint32_t pixel = 0xffabcdef;
    at1HalUploadBuffer(device, buffer, 4, &pixel, 4);
    require(errors == 1, "error callback reentered timeline query exactly once");
    at1HalBufferRelease(buffer);

    at1HalDeviceRelease(device);
    std::puts("PASS native validation callback reenters completion without internal locks");
}

static void concurrent_submissions(Context &c) {
    constexpr unsigned lanes = 4, words = 8;
    const auto readback = c.buffer(lanes * words * 4, At1HalBufferUsage_CopyDst, At1HalMemory_Readback);
    for (unsigned round = 0; round < 3; ++round) {
        std::array<At1HalBuffer, lanes> sources{};
        for (unsigned lane = 0; lane < lanes; ++lane) {
            sources[lane] = c.buffer(words * 4, At1HalBufferUsage_CopySrc, At1HalMemory_Upload);
            auto *data = static_cast<std::uint32_t *>(at1HalBufferHostPointer(sources[lane]));
            require(data, "parallel upload mapping");
            for (unsigned i = 0; i < words; ++i) data[i] = round * 1000 + lane * 100 + i + 1;
            require(at1HalBufferFlush(sources[lane], 0, words * 4), "publish parallel upload");
        }
        std::array<At1HalSubmissionIndex, lanes> receipts{};
        std::array<std::thread, lanes> workers;
        for (unsigned lane = 0; lane < lanes; ++lane) {
            workers[lane] = std::thread([&, lane] {
                const auto e = c.encoder();
                at1HalEncoderCopyBufferToBuffer(e, sources[lane], 0, readback, lane * words * 4, words * 4);
                receipts[lane] = c.submit(c.finish(e));
                at1HalBufferRelease(sources[lane]);
            });
        }
        for (auto &worker : workers) worker.join();
        const auto data = c.read(readback, lanes * words * 4, *std::max_element(receipts.begin(), receipts.end()));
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
                                  At1HalBufferUsage_CopyDst, At1HalMemory_Readback);
    std::array<At1HalBuffer, lanes> sources{};
    for (auto &source : sources)
        source = c.buffer(row, At1HalBufferUsage_CopySrc, At1HalMemory_Upload);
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
                    at1HalEncoderReserveUpload(encoder, sources[lane], row));
                require(data, "concurrent retirement returns upload allocation for reuse");
                for (unsigned i = 0; i < words; ++i)
                    data[i] = round * 1000 + lane * 100 + i + 1;
                require(at1HalEncoderSealUpload(encoder, sources[lane], row), "seal concurrent upload");
                at1HalEncoderCopyBufferToBuffer(encoder, sources[lane], 0, readback,
                                               (round * lanes + lane) * row, row);
                const auto command = c.finish(encoder);
                begin();
                auto &receipt = receipts[lane];
                receipt.context = &c;
                receipt.index = c.submit(command);
                require(receipt.index > completed, "concurrent submit follows the previously completed prefix");
                auto callback = AT1_HAL_SUBMISSION_CALLBACK_INFO_INIT;
                callback.userdata1 = &receipt;
                callback.callback = [](At1HalSubmissionStatus status, At1HalStringView, void *out) {
                    auto &receipt = *static_cast<Receipt *>(out);
                    require(status == At1HalSubmissionStatus_Success, "concurrent completion callback status");
                    require(at1HalDeviceGetCompletedSubmissionIndex(receipt.context->device) >= receipt.index,
                            "completion callback cannot precede its submission fence");
                    ++receipt.calls;
                };
                at1HalOnSubmissionComplete(c.device, receipt.index, callback);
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
        // the queue lock. Join every poller before requiring upload reuse.
    }
    const auto data = c.read(readback, rounds * lanes * row, completed);
    for (unsigned round = 0; round < rounds; ++round)
        for (unsigned lane = 0; lane < lanes; ++lane)
            for (unsigned i = 0; i < words; ++i) {
                std::uint32_t value{};
                std::memcpy(&value, data.data() + (round * lanes + lane) * row + i * 4, 4);
                require(value == round * 1000 + lane * 100 + i + 1,
                        "concurrent waits preserve every upload across exact retirement and reuse");
            }
    for (auto source : sources) at1HalBufferRelease(source);
    at1HalBufferRelease(readback);
    std::puts("PASS concurrent indexed waits, polling, submission, callbacks and upload reuse");
}

static void completion(Context &c) {
    auto source=c.buffer(16,At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst);
    auto readback=c.buffer(8,At1HalBufferUsage_CopyDst,At1HalMemory_Readback);
    std::array<unsigned,2> receipts{};
    const auto completed_before = at1HalDeviceGetCompletedSubmissionIndex(c.device);
    At1HalSubmissionIndex submitted = 0;
    for(unsigned i=0;i<2;++i){
        const std::uint32_t value=19+i;at1HalUploadBuffer(c.device,source,0,&value,sizeof(value));
        const auto observed_before_submit = at1HalDeviceGetCompletedSubmissionIndex(c.device);
        auto e=c.encoder();at1HalEncoderCopyBufferToBuffer(e,source,0,readback,i*4,4);submitted=c.submit(c.finish(e));
        require(at1HalDeviceGetCompletedSubmissionIndex(c.device) == observed_before_submit,
                "completion getter only returns the observed fence without polling or waiting");
        auto callback=AT1_HAL_SUBMISSION_CALLBACK_INFO_INIT;callback.userdata1=&receipts[i];
        callback.callback=[](At1HalSubmissionStatus status,At1HalStringView,void*p){require(status==At1HalSubmissionStatus_Success,"queue callback status");++*static_cast<unsigned*>(p);};
        at1HalOnSubmissionComplete(c.device,submitted,callback);
    }
    require(submitted > completed_before, "new submission follows the observed completed prefix");
    // Registering a completion callback may poll and publish newly finished
    // work. Test the passive getter above, before that intentional poll.
    require(at1HalDeviceGetCompletedSubmissionIndex(c.device) >= completed_before,
            "callback registration never moves observed completion backwards");
    const auto bytes=c.read(readback,8,submitted);std::uint32_t values[2]{};std::memcpy(values,bytes.data(),sizeof(values));
    require(values[0]==19&&values[1]==20,"queue upload prefix values");
    require(receipts[0]==1&&receipts[1]==1,"completion callbacks occur once for their queue prefixes");
    const auto completed_after = at1HalDeviceGetCompletedSubmissionIndex(c.device);
    require(completed_after >= submitted, "blocking readback poll publishes its completed prefix");
    at1HalDevicePoll(c.device,false,nullptr);require(receipts[0]==1&&receipts[1]==1,"completion callbacks do not repeat");
    require(at1HalDeviceGetCompletedSubmissionIndex(c.device) >= completed_after,
            "observed completion never moves backwards");
    at1HalBufferRelease(source);at1HalBufferRelease(readback);
    if(c.timestamps){
        auto qd=AT1_HAL_TIMESTAMP_POOL_DESCRIPTOR_INIT;
        qd.count=c.encoder_timestamps ? 4 : 2;
        const auto bytes=qd.count*sizeof(std::uint64_t);
        auto query=at1HalDeviceCreateTimestampPool(c.device,&qd);require(query,"timestamp query");
        auto mapped=c.buffer(bytes,At1HalBufferUsage_CopyDst,At1HalMemory_Readback);
        auto e=c.encoder();
        at1HalEncoderWriteTimestamp(e,query,0);
        at1HalEncoderWriteTimestamp(e,query,1);
        if (c.encoder_timestamps) {
            at1HalEncoderWriteTimestamp(e,query,2);
            at1HalEncoderWriteTimestamp(e,query,3);
        }
        at1HalEncoderResolveTimestampPool(e,query,0,qd.count,mapped,0);
        auto command=c.finish(e);at1HalTimestampPoolRelease(query);const auto producing=c.submit(command);
        const auto data=c.read(mapped,bytes,producing);
        std::uint64_t ticks[4]{};
        std::memcpy(ticks,data.data(),bytes);
        const auto period=at1HalDeviceTimestampPeriod(c.device);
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
    require(at1HalSurfaceGetCapabilities(surface,c.device,&caps)==At1HalStatus_Success &&
            caps.formatCount && caps.alphaModeCount, "surface capabilities");
    auto config = AT1_HAL_SURFACE_CONFIGURATION_INIT;
    config.device=c.device; config.width=64; config.height=64;
    config.format=caps.formats[0]; config.alphaMode=caps.alphaModes[0];
    config.presentMode=At1HalPresentMode_Fifo;
    // Prefer a byte-addressable UNORM surface for an exact readback oracle.
    for(const auto candidate:{At1HalTextureFormat_RGBA8Unorm,At1HalTextureFormat_BGRA8Unorm}) {
        if(std::find(caps.formats,caps.formats+caps.formatCount,candidate)!=caps.formats+caps.formatCount) {
            config.format=candidate;break;
        }
    }
    const bool byte_format=config.format==At1HalTextureFormat_RGBA8Unorm ||
        config.format==At1HalTextureFormat_BGRA8Unorm;
    const bool copy_src=byte_format && (caps.usages&At1HalTextureUsage_CopySrc)!=0;
    config.usage=At1HalTextureUsage_RenderAttachment |
        (copy_src ? At1HalTextureUsage_CopySrc : 0);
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
    // A second independently recorded list must load the first list's color,
    // rather than discarding it by entering from UNDEFINED again.
    const auto first=c.finish(e);
    const auto second_encoder=c.encoder();
    color.loadOp=At1HalLoadOp_Load;
    const auto load=at1HalEncoderBeginRenderPass(second_encoder,&pass_desc);
    require(load,"record independent swapchain load");
    at1HalRenderPassEnd(load);
    at1HalRenderPassRelease(load);
    At1HalBuffer output=nullptr;
    if (copy_src) {
        output=c.buffer(std::uint64_t(at1HalTextureGetWidth(shown))*at1HalTextureGetHeight(shown)*4,
                        At1HalBufferUsage_CopyDst,At1HalMemory_Readback);
        const auto src=image(shown);
        auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
        const At1HalExtent3D extent{at1HalTextureGetWidth(shown),at1HalTextureGetHeight(shown),1};
        dst.buffer=output;dst.layout.bytesPerRow=extent.width*4;dst.layout.rowsPerImage=extent.height;
        at1HalEncoderCopyTextureToBuffer(second_encoder,&src,&dst,&extent);
    }
    const auto second=c.finish(second_encoder);
    const At1HalCommandBuffer batch[]{first,second};
    const auto fence=at1HalSubmit(c.device,2,batch);
    require(fence,"submit both lists on one acquisition");
    at1HalCommandBufferRelease(first);at1HalCommandBufferRelease(second);
    require(at1HalSurfacePresent(surface)==At1HalStatus_Success,"present after discard and reacquire");
    if (output) {
        const auto bytes=c.read(output,std::size_t(at1HalTextureGetWidth(shown))*at1HalTextureGetHeight(shown)*4,fence);
        const bool bgra=config.format==At1HalTextureFormat_BGRA8Unorm;
        const std::uint8_t expected[]{std::uint8_t(bgra?255:64),128,std::uint8_t(bgra?64:255),255};
        for (std::size_t i=0;i<bytes.size();i+=4)
            require(std::memcmp(bytes.data()+i,expected,4)==0,
                    "independent load retains exact clear color from preceding command list");
        at1HalBufferRelease(output);
    }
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

static void upload_reservation(Context &c) {
    constexpr std::size_t row = 16;
    auto target = c.buffer(row, At1HalBufferUsage_CopySrc, At1HalMemory_Upload);
    auto output = c.buffer(row * 3, At1HalBufferUsage_CopyDst, At1HalMemory_Readback);
    auto reserve = [&](At1HalEncoder encoder) {
        return static_cast<std::uint32_t *>(at1HalEncoderReserveUpload(encoder, target, row));
    };
    auto copy = [&](At1HalEncoder encoder, unsigned slot) {
        at1HalEncoderCopyBufferToBuffer(encoder, target, 0, output, row * slot, row);
    };
    const std::uint32_t expected[][4]{{100,200,300,400},{300,400,500,600},{17,29,43,61}};
    auto upload = c.encoder();
    auto *mapped = reserve(upload);
    require(mapped == at1HalBufferHostPointer(target), "reservation exposes the native upload allocation without a transfer");
    std::memcpy(mapped, expected[0], row);
    require(at1HalEncoderSealUpload(upload, target, row), "publish first upload");
    copy(upload, 0);
    auto body = c.finish(upload);
    auto probe = c.encoder();
    require(!reserve(probe), "finished unsubmitted command owns its upload allocation");
    at1HalEncoderRelease(probe);
    const auto fence = c.submit(body);
    require(fence, "submit reserved upload");

    auto next = c.encoder();
    require(!reserve(next), "upload remains reserved until exact retirement is observed");
    (void)at1HalDevicePoll(c.device, true, &fence);
    mapped = reserve(next);
    require(mapped, "exact fence retirement returns upload allocation");
    std::memcpy(mapped, expected[1], row);
    require(at1HalEncoderSealUpload(next, target, row), "publish reused upload");
    copy(next, 1);
    const auto next_fence = c.submit(c.finish(next));
    require(next_fence, "submit reused upload");
    (void)at1HalDevicePoll(c.device, true, &next_fence);

    for (bool finish : {false, true}) {
        auto cancelled = c.encoder();
        mapped = reserve(cancelled);
        require(mapped, "reserve cancelled recording");
        std::memset(mapped, 0xcd, row);
        require(at1HalEncoderSealUpload(cancelled, target, row), "publish cancelled recording");
        if (finish) at1HalCommandBufferRelease(c.finish(cancelled));
        else at1HalEncoderRelease(cancelled);
    }
    auto verify = c.encoder();
    mapped = reserve(verify);
    require(mapped, "discarded recording releases its upload allocation");
    std::memcpy(mapped, expected[2], row);
    require(at1HalEncoderSealUpload(verify, target, row), "publish complete data after cancelled CPU writes");
    copy(verify, 2);
    const auto producing = c.submit(c.finish(verify));
    require(producing, "submit replacement after cancellation");

    const auto bytes = c.read(output, sizeof(expected), producing);
    require(std::memcmp(bytes.data(), expected, sizeof(expected)) == 0,
            "native upload ownership preserves each submitted value across reuse and cancellation");
    at1HalBufferRelease(output); at1HalBufferRelease(target);
    std::puts("PASS native upload reservation: direct address, exact retirement, encoder and command cancellation");
}

static void reader_publication(Context &c) {
    struct Program {
        At1HalDevice device{};
        At1HalDescriptorSetLayout group_layout{};
        At1HalComputePipeline pipeline{};
        Program(At1HalDevice owner, const char *code,
                std::initializer_list<At1HalDescriptorSetLayoutEntry> entries) : device(owner) {
            auto gd = AT1_HAL_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
            gd.entryCount = entries.size(); gd.entries = entries.begin();
            group_layout = at1HalDeviceCreateDescriptorSetLayout(device, &gd);
            require(group_layout, "publication regression descriptor layout");
            auto ld = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
            ld.descriptorSetLayoutCount = 1; ld.descriptorSetLayouts = &group_layout;
            const auto layout = at1HalDeviceCreatePipelineLayout(device, &ld);
            require(layout, "publication regression pipeline layout");
            auto sd = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT; sd.code = text(code);
            const auto shader = at1HalCompileShader(device, &sd);
            require(shader, "publication regression shader");
            auto pd = AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            pd.layout = layout; pd.compute.module = shader; pd.compute.entryPoint = text("run");
            pipeline = at1HalDeviceCreateComputePipeline(device, &pd);
            at1HalShaderModuleRelease(shader); at1HalPipelineLayoutRelease(layout);
            require(pipeline, "publication regression compute pipeline");
        }
        ~Program() {
            at1HalComputePipelineRelease(pipeline); at1HalDescriptorSetLayoutRelease(group_layout);
        }
        void dispatch(At1HalEncoder encoder, std::initializer_list<At1HalDescriptorSetEntry> entries) {
            auto gd = AT1_HAL_DESCRIPTOR_SET_DESCRIPTOR_INIT;
            gd.layout = group_layout; gd.entryCount = entries.size(); gd.entries = entries.begin();
            const auto group = at1HalDeviceCreateDescriptorSet(device, &gd);
            require(group, "publication regression descriptors");
            At1HalComputeDispatch dispatch{};
            dispatch.pipeline=pipeline;
            dispatch.sets[0]={group,0,nullptr};
            dispatch.workgroups[0]=1;
            dispatch.workgroups[1]=1;
            dispatch.workgroups[2]=1;
            at1HalEncoderDispatch(encoder,&dispatch,1);
              at1HalDescriptorSetRelease(group);
        }
    };
    const auto buffer_layout = [](unsigned binding, At1HalBufferBindingType type) {
        auto entry = AT1_HAL_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
        entry.binding = binding; entry.visibility = At1HalShaderStage_Compute; entry.buffer.type = type;
        return entry;
    };
    const auto buffer_entry = [](unsigned binding, At1HalBuffer buffer) {
        auto entry = AT1_HAL_DESCRIPTOR_SET_ENTRY_INIT;
        entry.binding = binding; entry.buffer = buffer; entry.size = 4;
        return entry;
    };
    const auto source = c.buffer(4, At1HalBufferUsage_Storage | At1HalBufferUsage_CopySrc);
    const auto result = c.buffer(4, At1HalBufferUsage_Storage | At1HalBufferUsage_CopySrc);
    const auto receipt = c.buffer(16, At1HalBufferUsage_CopyDst, At1HalMemory_Readback);
    Program buffer_writer(c.device,
        "@group(0) @binding(0) var<storage,read_write> value:array<u32>;"
        "@compute @workgroup_size(1) fn run(){value[0]=0x1234abcdu;}",
        {buffer_layout(0, At1HalBufferBindingType_Storage)});
    Program buffer_reader(c.device,
        "@group(0) @binding(0) var<storage,read> value:array<u32>;"
        "@group(0) @binding(1) var<storage,read_write> result:array<u32>;"
        "@compute @workgroup_size(1) fn run(){result[0]=value[0];}",
        {buffer_layout(0, At1HalBufferBindingType_ReadOnlyStorage), buffer_layout(1, At1HalBufferBindingType_Storage)});
    auto first = c.encoder();
    buffer_writer.dispatch(first, {buffer_entry(0, source)});
    at1HalEncoderCopyBufferToBuffer(first, source, 0, receipt, 0, 4);
    const auto producer = c.finish(first);
    auto second = c.encoder();
    buffer_reader.dispatch(second, {buffer_entry(0, source), buffer_entry(1, result)});
    at1HalEncoderCopyBufferToBuffer(second, result, 0, receipt, 4, 4);
    const auto consumer = c.finish(second);
    const At1HalCommandBuffer buffer_batch[]{producer,consumer};
    const auto buffer_fence=at1HalSubmit(c.device,2,buffer_batch);
    at1HalCommandBufferRelease(producer);at1HalCommandBufferRelease(consumer);
    const auto buffer_bytes = c.read(receipt, 8, buffer_fence);
    const std::uint32_t expected_buffer[]{0x1234abcd, 0x1234abcd};
    require(std::memcmp(buffer_bytes.data(), expected_buffer, sizeof expected_buffer) == 0,
            "a transfer read must not consume visibility needed by a later shader reader");

    auto td = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    td.size = {1,1,1}; td.format = At1HalTextureFormat_R32Uint;
    td.usage = At1HalTextureUsage_StorageBinding | At1HalTextureUsage_TextureBinding | At1HalTextureUsage_CopySrc;
    const auto image = at1HalDeviceCreateTexture(c.device, &td);
    const auto view = at1HalTextureCreateView(image, nullptr);
    auto storage = AT1_HAL_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    storage.binding = 0; storage.visibility = At1HalShaderStage_Compute;
    storage.storageTexture.access = At1HalStorageTextureAccess_WriteOnly;
    storage.storageTexture.format = td.format; storage.storageTexture.viewDimension = At1HalTextureViewDimension_2D;
    auto sampled = AT1_HAL_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    sampled.binding = 0; sampled.visibility = At1HalShaderStage_Compute;
    sampled.texture.sampleType = At1HalTextureSampleType_Uint; sampled.texture.viewDimension = At1HalTextureViewDimension_2D;
    auto texture_entry = AT1_HAL_DESCRIPTOR_SET_ENTRY_INIT;
    texture_entry.binding = 0; texture_entry.textureView = view;
    Program image_writer(c.device,
        "@group(0) @binding(0) var image:texture_storage_2d<r32uint,write>;"
        "@compute @workgroup_size(1) fn run(){textureStore(image,vec2i(0),vec4u(0x5678abcdu));}", {storage});
    Program image_reader(c.device,
        "@group(0) @binding(0) var image:texture_2d<u32>;"
        "@group(0) @binding(1) var<storage,read_write> result:array<u32>;"
        "@compute @workgroup_size(1) fn run(){result[0]=textureLoad(image,vec2i(0),0).x;}",
        {sampled, buffer_layout(1, At1HalBufferBindingType_Storage)});
    first = c.encoder(); image_writer.dispatch(first, {texture_entry});
    auto from = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture = image;
    auto to = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer = receipt; to.layout = {8,256,1};
    const At1HalExtent3D extent{1,1,1}; at1HalEncoderCopyTextureToBuffer(first, &from, &to, &extent);
    const auto image_producer = c.finish(first);
    second = c.encoder(); image_reader.dispatch(second, {texture_entry, buffer_entry(1, result)});
    at1HalEncoderCopyBufferToBuffer(second, result, 0, receipt, 12, 4);
    const auto image_consumer = c.finish(second);
    c.submit(image_producer); const auto image_fence = c.submit(image_consumer);
    const auto image_bytes = c.read(receipt, 16, image_fence);
    const std::uint32_t expected[]{0x1234abcd, 0x1234abcd, 0x5678abcd, 0x5678abcd};
    require(std::memcmp(image_bytes.data(), expected, sizeof expected) == 0,
            "an image transfer read must preserve publication to a later sampled reader");
    at1HalTextureViewRelease(view); at1HalTextureRelease(image);
    at1HalBufferRelease(source); at1HalBufferRelease(result); at1HalBufferRelease(receipt);
    std::puts("PASS write publication survives transfer reads before later-list shader readers");
}

int main(int argc,char**argv){
    // Keep the last completed boundary visible when a driver or native library
    // aborts while the harness redirects stdout to its diagnostic log.
    std::setvbuf(stdout, nullptr, _IOLBF, BUFSIZ);
    {
#ifdef AT1_TEST_XLIB
        // In-flight commands retain native swapchains after SurfaceRelease.
        // Keep their Xlib connection alive through device and instance teardown.
        X11Window x11(argc==3 && std::strcmp(argv[2],"surface-x11")==0);
#endif
        Context c(argc>=2?argv[1]:"vulkan");
        buffers(c);
        upload_reservation(c);
        reader_publication(c);
        host_ranges(c);textures(c);upload_pages(c);attachments(c);released_device_recordings(c);error_callback_reentry(c);concurrent_submissions(c);concurrent_completion(c);completion(c);
#ifdef AT1_TEST_XLIB
        if (x11.display) surface_acquisition(c, x11);
#endif
    }
    std::puts("PASS direct HAL resource semantics");
}
