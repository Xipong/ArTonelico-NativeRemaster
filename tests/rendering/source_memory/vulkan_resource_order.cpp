// Observable queue/resource contracts for the game's Vulkan renderer C interface.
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
#include <X11/Xutil.h>
#include <chrono>
#endif

static void require(bool value, const char *message) {
    if (!value) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}
static At1VkStringView text(const char *s) { return {s, std::strlen(s)}; }
struct Context {
    At1VkInstance instance{};

    At1VkDevice device{};
    bool expect_validation{};
    unsigned validations{};
    explicit Context(const char *backend) {
        const bool software = std::strcmp(backend, "vulkan-cpu") == 0 || std::strcmp(backend, "--software") == 0;

        auto id = AT1_VK_INSTANCE_DESCRIPTOR_INIT;

        instance = at1VkCreateInstance(&id);
        require(instance, "Vulkan instance");

        auto dd = AT1_VK_DEVICE_DESCRIPTOR_INIT;
        dd.preference = software ? At1VkDevicePreference_Software : At1VkDevicePreference_HighPerformance;
        dd.uncapturedErrorCallbackInfo.userdata1 = this;
        dd.uncapturedErrorCallbackInfo.callback = [](At1VkDevice , At1VkErrorType type, At1VkStringView message, void *userdata) {
            auto &context = *static_cast<Context *>(userdata);
            if (context.expect_validation && type == At1VkErrorType_Validation) {
                ++context.validations;
                return;
            }
            std::fprintf(stderr, "Vulkan error: %.*s\n", int(message.length), message.data); std::abort();
        };
        device = at1VkCreateDevice(instance, &dd);
        require(device, "Vulkan device");
        auto info = AT1_VK_DEVICE_INFO_INIT;
        require(at1VkDeviceGetInfo(device, &info)==At1VkStatus_Success,
                "requested Vulkan backend is active");
        std::printf("Vulkan backend %s: %.*s (vendor %04x, device %04x)\n", backend,
                    int(info.device.length), info.device.data, info.vendorID, info.deviceID);

    }
    ~Context() {
        at1VkDevicePoll(device, true, nullptr);
         at1VkDeviceRelease(device);
         at1VkInstanceRelease(instance);
    }
    At1VkBuffer buffer(std::uint64_t size, At1VkBufferUsage usage, At1VkMemory memory = At1VkMemory_Device) {
        auto d = AT1_VK_BUFFER_DESCRIPTOR_INIT; d.size = size; d.usage = usage; d.memory = memory;
        auto b = at1VkDeviceCreateBuffer(device, &d); require(b, "create buffer"); return b;
    }
    At1VkEncoder encoder() { return at1VkBeginEncoding(device); }
    At1VkCommandBuffer finish(At1VkEncoder encoder) {
        auto command = at1VkEncoderFinish(encoder);
        require(command, "finish command encoder"); at1VkEncoderRelease(encoder); return command;
    }
    At1VkSubmissionIndex submit(At1VkCommandBuffer command) {
        const auto index = at1VkSubmit(device, 1, &command);
        at1VkCommandBufferRelease(command);
        return index;
    }
    std::vector<std::uint8_t> read(At1VkBuffer buffer, std::size_t bytes, At1VkSubmissionIndex producing) {
        require(producing, "readback has a producing submission");
        at1VkDevicePoll(device, true, &producing);
        require(at1VkBufferInvalidate(buffer, 0, bytes), "invalidate completed readback");
        const auto *p = static_cast<const std::uint8_t *>(at1VkBufferHostPointer(buffer));
        require(p, "persistent readback address");
        return {p, p + bytes};
    }
};

static void buffers(Context &c) {
    constexpr std::size_t bytes = 64;
    auto target = c.buffer(bytes, At1VkBufferUsage_CopySrc | At1VkBufferUsage_CopyDst);
    auto readback = c.buffer(bytes * 5, At1VkBufferUsage_CopyDst, At1VkMemory_Readback);
    auto initial = c.buffer(bytes, At1VkBufferUsage_CopySrc, At1VkMemory_Upload);
    auto *mapped = static_cast<std::uint32_t *>(at1VkBufferHostPointer(initial));
    require(mapped, "native upload allocation has a persistent CPU address");
    for (unsigned i = 0; i < bytes / 4; ++i) mapped[i] = 100 + i;
    require(at1VkBufferFlush(initial, 0, bytes), "publish initial buffer contents");

    // The engine owns producer/consumer order. Encoded work retains sources
    // after their public handles have been released.
    auto a = c.encoder(); at1VkEncoderCopyBufferToBuffer(a, initial, 0, target, 0, bytes);
    auto first = c.finish(a); at1VkBufferRelease(initial);
    auto b = c.encoder(); at1VkEncoderCopyBufferToBuffer(b, target, 0, readback, 0, bytes);
    auto second = c.finish(b);
    const At1VkCommandBuffer commands[]{first, second};
    const auto fence = at1VkSubmit(c.device, 2, commands);
    require(fence != 0, "submission fence");
    at1VkCommandBufferRelease(first); at1VkCommandBufferRelease(second);

    const std::uint32_t v = 47;
    at1VkUploadBuffer(c.device, target, 0, &v, sizeof(v));
    auto after_write = c.encoder(); at1VkEncoderCopyBufferToBuffer(after_write, target, 0, readback, bytes, bytes);
    c.submit(c.finish(after_write));

    auto zero = c.buffer(bytes, At1VkBufferUsage_CopyDst | At1VkBufferUsage_CopySrc);
    auto z = c.encoder();
    at1VkEncoderClearBuffer(z, zero, 0, bytes);
    at1VkEncoderCopyBufferToBuffer(z, zero, 0, readback, bytes * 2, bytes);
    c.submit(c.finish(z)); at1VkBufferRelease(zero);

    auto partial = c.buffer(bytes, At1VkBufferUsage_CopyDst | At1VkBufferUsage_CopySrc);
    std::array<std::uint32_t, bytes / 4> initialized{};
    at1VkUploadBuffer(c.device, partial, 0, initialized.data(), bytes);
    at1VkUploadBuffer(c.device, partial, 8, &v, sizeof(v));
    auto p = c.encoder(); at1VkEncoderCopyBufferToBuffer(p, partial, 0, readback, bytes * 3, bytes);
    auto pc = c.finish(p); at1VkBufferRelease(partial); c.submit(pc);

    (void)at1VkDevicePoll(c.device, true, &fence);
    auto final = c.encoder(); at1VkEncoderCopyBufferToBuffer(final, target, 0, readback, bytes * 4, bytes);
    const auto producing = c.submit(c.finish(final)); at1VkBufferRelease(target);
    const auto data = c.read(readback, bytes * 5, producing);
    for (unsigned row = 0; row < 5; ++row) for (unsigned i = 0; i < bytes / 4; ++i) {
        std::uint32_t value{}; std::memcpy(&value, data.data() + row * bytes + i * 4, 4);
        const auto want = row == 0 ? 100 + i : row == 2 ? 0u : row == 3 ? (i == 2 ? v : 0u) : (i == 0 ? v : 100 + i);
        require(value == want, "buffer values preserve ordered copies, explicit initialization and lifetime");
    }
    at1VkBufferRelease(readback);
    std::puts("PASS buffers: ordered producers, native uploads, explicit initialization and released handles");
}

static void host_ranges(Context &c) {
    constexpr std::size_t bytes = 64;
    auto source = c.buffer(bytes, At1VkBufferUsage_CopySrc, At1VkMemory_Upload);
    auto readback = c.buffer(bytes, At1VkBufferUsage_CopyDst, At1VkMemory_Readback);
    auto *host = static_cast<std::uint8_t *>(at1VkBufferHostPointer(source));
    require(host, "persistent upload pointer");
    std::memset(host, 0, bytes);
    require(at1VkBufferFlush(source, 0, bytes), "initialize complete upload allocation");
    const std::array<std::uint32_t, 4> first{101, 102, 103, 104}, last{201, 202, 203, 204};
    for (unsigned round = 0; round < 2; ++round) {
        const std::size_t offset = round == 0 ? 16 : 48;
        std::memcpy(host + offset, round == 0 ? first.data() : last.data(), 16);
        require(at1VkBufferFlush(source, offset, 16), "publish updated upload range");
        auto encoder = c.encoder(); at1VkEncoderCopyBufferToBuffer(encoder, source, 0, readback, 0, bytes);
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
    at1VkBufferRelease(source); at1VkBufferRelease(readback);
    std::puts("PASS persistent host ranges: explicit initialization, publication and exact readback receipts");
}

static At1VkTexture texture(Context &c, At1VkTextureFormat format, At1VkTextureUsage usage, unsigned layers = 1, unsigned mips = 1, bool track = false) {
    auto d = AT1_VK_TEXTURE_DESCRIPTOR_INIT; d.size = {4, 4, layers}; d.format = format; d.usage = usage; d.mipLevelCount = mips;
    d.trackDisplayPaint=track;
    auto t = at1VkDeviceCreateTexture(c.device, &d); require(t, "texture creation"); return t;
}
static At1VkTexelCopyTextureInfo image(At1VkTexture texture, unsigned mip = 0, unsigned layer = 0) {
    auto info = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT; info.texture = texture; info.mipLevel = mip; info.origin.z = layer; return info;
}
static void upload_pages(Context &c) {
    constexpr unsigned rounds = 4, layers = 3, width = 3, height = 3;
    constexpr std::size_t bytes = 4 * 1024 * 1024 + 64;
    constexpr unsigned pitch = 256, layer_bytes = 1024, receipt_bytes = 4096;
    constexpr unsigned source_pitch = 5, source_rows = 4;
    constexpr unsigned source_start = 2;
    auto source = c.buffer(bytes, At1VkBufferUsage_CopySrc | At1VkBufferUsage_CopyDst);
    auto readback = c.buffer(rounds * receipt_bytes, At1VkBufferUsage_CopyDst, At1VkMemory_Readback);
    auto desc = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size = {width, height, layers};
    desc.format = At1VkTextureFormat_RGBA8Unorm;
    desc.usage = At1VkTextureUsage_CopyDst | At1VkTextureUsage_CopySrc;
    auto target = at1VkDeviceCreateTexture(c.device, &desc);
    require(target, "array texture for upload");
    std::vector<std::uint32_t> staging(bytes / 4);
    const auto pixel = [](unsigned round, unsigned layer, unsigned y, unsigned x) {
        return 0xff000000u | ((round + 1) << 16) | ((layer + 1) << 8) | (y * width + x);
    };
    At1VkSubmissionIndex first_fence = 0, producing = 0;
    for (unsigned round = 0; round < rounds; ++round) {
        staging.front() = 0x12340000u + round;
        staging.back() = 0x87650000u + round;
        at1VkUploadBuffer(c.device, source, 0, staging.data(), bytes);
        staging.front() = staging.back() = 0; // caller memory may be reused immediately
        std::array<std::uint32_t, source_start + layers * source_rows * source_pitch> pixels{};
        for (unsigned layer = 0; layer < layers; ++layer)
            for (unsigned y = 0; y < height; ++y)
                for (unsigned x = 0; x < width; ++x)
                    pixels[source_start + (layer * source_rows + y) * source_pitch + x] = pixel(round, layer, y, x);
        const auto dest = image(target);
        const At1VkTexelCopyBufferLayout layout{4 * source_start, 4 * source_pitch, source_rows};
        const At1VkExtent3D image_extent{width, height, layers};
        at1VkUploadTexture(c.device, &dest, pixels.data(), sizeof(pixels), &layout, &image_extent);
        pixels.fill(0);
        const std::uint32_t tail = 0x98760000u + round;
        at1VkUploadBuffer(c.device, source, bytes - 4, &tail, sizeof tail);
        const auto e = c.encoder();
        const auto base = round * receipt_bytes;
        at1VkEncoderCopyBufferToBuffer(e, source, 0, readback, base, 4);
        at1VkEncoderCopyBufferToBuffer(e, source, bytes - 4, readback, base + 4, 4);
        const At1VkExtent3D area{width, height, 1};
        for (unsigned layer = 0; layer < layers; ++layer) {
            auto from = image(target, 0, layer);
            auto to = AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
            to.buffer = readback;
            to.layout = {base + (layer + 1) * layer_bytes, pitch, height};
            at1VkEncoderCopyTextureToBuffer(e, &from, &to, &area);
        }
        const auto command = c.finish(e);
        const auto fence = at1VkSubmit(c.device, 1, &command);
        require(fence, "upload submission");
        producing = fence;
        at1VkCommandBufferRelease(command);
        if (round == 0) first_fence = fence;
        if (round == 1) at1VkDevicePoll(c.device, true, &first_fence);
    }
    at1VkTextureRelease(target);
    at1VkBufferRelease(source);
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
    at1VkBufferRelease(readback);
    std::puts("PASS staged uploads: oversized buffers, strided array layers, caller reuse and indexed retirement");
}
static void copy_read(Context &, At1VkEncoder e, At1VkTexture t, At1VkBuffer b, unsigned offset, unsigned mip = 0, unsigned layer = 0) {
    auto src = image(t, mip, layer); auto dst = AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = b; dst.layout = {offset, 256, 4u >> mip};
    const At1VkExtent3D extent{4u >> mip, 4u >> mip, 1}; at1VkEncoderCopyTextureToBuffer(e, &src, &dst, &extent);
}
static void textures(Context &c) {
    auto t = texture(c, At1VkTextureFormat_RGBA8Unorm, At1VkTextureUsage_CopySrc | At1VkTextureUsage_CopyDst, 2, 2);
    const std::array<std::uint32_t, 16> red{0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff,0xff0000ff};
    auto dest = image(t); const At1VkTexelCopyBufferLayout layout{0, 16, 4}; const At1VkExtent3D full{4,4,1};
    at1VkUploadTexture(c.device, &dest, red.data(), sizeof(red), &layout, &full);
    const std::array<std::uint32_t, 4> green{0xff00ff00,0xff00ff00,0xff00ff00,0xff00ff00};
    dest = image(t, 1); const At1VkTexelCopyBufferLayout small_layout{0, 8, 2}; const At1VkExtent3D small{2,2,1};
    at1VkUploadTexture(c.device, &dest, green.data(), sizeof(green), &small_layout, &small);
    const std::array<std::uint32_t, 4> blue{0xffff0000,0xffff0000,0xffff0000,0xffff0000};
    dest = image(t, 1, 1);
    at1VkUploadTexture(c.device, &dest, blue.data(), sizeof(blue), &small_layout, &small);
    auto b = c.buffer(4096, At1VkBufferUsage_CopyDst, At1VkMemory_Readback);
    auto e = c.encoder();
    copy_read(c,e,t,b,0,0,0); copy_read(c,e,t,b,1024,1,0); copy_read(c,e,t,b,2048,1,1);
    auto src = image(t,1,0); dest = image(t,1,1);
    at1VkEncoderCopyTextureToTexture(e,&src,&dest,&small);
    copy_read(c,e,t,b,3072,1,1);
    auto command = c.finish(e); at1VkTextureRelease(t); const auto producing = c.submit(command);
    const auto data = c.read(b,4096,producing);
    for (unsigned block=0;block<4;++block) {
        const unsigned side=block==0?4:2; const std::uint32_t want=block==0?0xff0000ff:block==2?0xffff0000:0xff00ff00;
        for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x){std::uint32_t value{};std::memcpy(&value,data.data()+block*1024+y*256+x*4,4);require(value==want,"independent mip/layer values and texture copy");}
    }
    at1VkBufferRelease(b);
    std::puts("PASS textures: packed queue uploads, independent initialized mip/layers and texture copies");
}

static void attachments(Context &c) {
    auto color=texture(c,At1VkTextureFormat_RGBA8Unorm,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    auto depth=texture(c,At1VkTextureFormat_Depth32Float,At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_CopySrc);
    auto cv=at1VkTextureAddRef(color),dv=at1VkTextureAddRef(depth);
    auto b=c.buffer(3072,At1VkBufferUsage_CopyDst,At1VkMemory_Readback);
    auto e=c.encoder();
    auto ca=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;ca.view=cv;ca.loadOp=At1VkLoadOp_Clear;ca.storeOp=At1VkStoreOp_Store;ca.clearValue={0.25,0.5,1.0,1.0};
    auto da=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;da.view=dv;da.depthLoadOp=At1VkLoadOp_Clear;da.depthStoreOp=At1VkStoreOp_Store;da.depthClearValue=0.75f;
    auto pd=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;pd.colorAttachmentCount=1;pd.colorAttachments=&ca;pd.depthStencilAttachment=&da;
    da.depthClearValue=0.25f;
    auto pass=at1VkEncoderBeginRenderPass(e,&pd);at1VkRenderPassEnd(pass);
    copy_read(c,e,depth,b,0);
    da.depthClearValue=0.75f;
    pass=at1VkEncoderBeginRenderPass(e,&pd);at1VkRenderPassEnd(pass);
    copy_read(c,e,color,b,1024);copy_read(c,e,depth,b,2048);
    auto command=c.finish(e);at1VkTextureRelease(cv);at1VkTextureRelease(dv);at1VkTextureRelease(color);at1VkTextureRelease(depth);const auto producing=c.submit(command);
    const auto data=c.read(b,3072,producing);
    for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){
        float before{},after{};std::memcpy(&before,data.data()+y*256+x*4,4);std::memcpy(&after,data.data()+2048+y*256+x*4,4);
        require(before==0.25f&&after==0.75f,"depth explicit initialization and clear value");
        const auto*p=data.data()+1024+y*256+x*4;require(p[0]==64&&p[1]==128&&p[2]==255&&p[3]==255,"color attachment clear value");
    }
    at1VkBufferRelease(b);std::puts("PASS attachments: render clear, initialized depth contents, released attachment views");
}

static void rectangular_clears(Context &c) {
    const auto usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc;
    const auto color=texture(c,At1VkTextureFormat_RGBA8Unorm,usage,1,1,true);
    const auto raw=texture(c,At1VkTextureFormat_R32Uint,usage);
    const auto depth=texture(c,At1VkTextureFormat_Depth32Float,At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_CopySrc);
    const auto output=c.buffer(3072,At1VkBufferUsage_CopyDst,At1VkMemory_Readback);
    At1VkRenderPassColorAttachment colors[]{AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    colors[0].view=color;colors[1].view=raw;
    for (auto &a:colors) a.storeOp=At1VkStoreOp_Store;
    auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    z.view=depth;z.depthStoreOp=At1VkStoreOp_Store;
    auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount=2;desc.colorAttachments=colors;desc.depthStencilAttachment=&z;
    for (const bool deferred:{false,true}) {
        const auto initialize=c.encoder();
        colors[0].loadOp=colors[1].loadOp=z.depthLoadOp=At1VkLoadOp_Clear;
        colors[0].clearValue={1,0,0,1};colors[1].clearValue.r=0x12345678;z.depthClearValue=0.25f;
        const auto pass=at1VkEncoderBeginRenderPass(initialize,&desc);
        require(pass,"initialize all three planes");at1VkRenderPassEnd(pass);
        c.submit(c.finish(initialize));
        const auto initial_version=at1VkTextureDisplayPaint(color);
        const auto encoder=deferred ? at1VkBeginDeferredEncoding(c.device) : c.encoder();
        colors[0].loadOp=colors[1].loadOp=z.depthLoadOp=At1VkLoadOp_Load;
        colors[0].clearValue={0,1,0,1};colors[1].clearValue.r=0xfedcba98;z.depthClearValue=0.75f;
        require(at1VkEncoderClearRenderRectangles(encoder,&desc,0,nullptr),"empty clear preserves the published paint");
        require(at1VkTextureDisplayPaint(color)==initial_version,"empty clear leaves color version intact");
        At1VkRect2D rects[]{{1,1,2,1},{2,3,1,1}};
        require(at1VkEncoderClearRenderRectangles(encoder,&desc,2,rects),"record disjoint rectangular clears");
        require(!at1VkTextureDisplayPaint(color),"unsubmitted sparse clear owns the next color version");
        rects[0]=rects[1]={0,0,4,4}; // The deferred packet owns its rectangles.
        copy_read(c,encoder,color,output,0);copy_read(c,encoder,raw,output,1024);copy_read(c,encoder,depth,output,2048);
        const auto bytes=c.read(output,3072,c.submit(c.finish(encoder)));
        require(at1VkTextureDisplayPaint(color)!=initial_version,"submitted rectangle clear publishes its color");
        for(unsigned y=0;y<4;++y) for(unsigned x=0;x<4;++x) {
            const bool changed=(y==1 && x>=1 && x<=2) || (y==3 && x==2);
            const auto offset=y*256+x*4;
            const std::uint8_t red[]{255,0,0,255},green[]{0,255,0,255};
            std::uint32_t bits;float value;
            std::memcpy(&bits,bytes.data()+1024+offset,4);std::memcpy(&value,bytes.data()+2048+offset,4);
            require(!std::memcmp(bytes.data()+offset,changed?green:red,4) &&
                    bits==(changed?0xfedcba98u:0x12345678u) && value==(changed?0.75f:0.25f),
                    "sparse clear preserves holes and border of all three planes");
        }
    }
    const auto invalid=at1VkBeginDeferredEncoding(c.device);
    desc.renderArea[0]=desc.renderArea[1]=1;desc.renderArea[2]=desc.renderArea[3]=2;
    const At1VkRect2D outside{0,0,1,1};
    const auto old_errors=c.validations;c.expect_validation=true;
    require(!at1VkEncoderClearRenderRectangles(invalid,&desc,1,&outside),"reject clear outside caller's render area");
    require(c.validations==old_errors+1 && !at1VkEncoderFinish(invalid),"invalid clear cannot be submitted");
    c.expect_validation=false;
    at1VkEncoderRelease(invalid);
    at1VkBufferRelease(output);at1VkTextureRelease(color);at1VkTextureRelease(raw);at1VkTextureRelease(depth);
    std::puts("PASS rectangular color, integer and native depth clears, immediate and deferred");
}

static void discard_rectangles_and_restore_seed(Context &c) {
    const std::array formats{At1VkTextureFormat_RGBA8Unorm,At1VkTextureFormat_R32Uint,At1VkTextureFormat_Depth32Float};
    std::array<At1VkTexture,3> targets{},seed{};
    for(unsigned i=0;i<3;++i) {
        const auto usage=i==2 ? At1VkTextureUsage_DepthStencilAttachment : At1VkTextureUsage_ColorAttachment;
        targets[i]=texture(c,formats[i],usage|At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst,1,1,i==0);
        seed[i]=texture(c,formats[i],usage|At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst);
    }
    const auto output=c.buffer(3072,At1VkBufferUsage_CopyDst,At1VkMemory_Readback);
    At1VkRenderPassColorAttachment colors[]{AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    for(auto &color:colors)color.storeOp=At1VkStoreOp_Store;
    depth.depthStoreOp=At1VkStoreOp_Store;
    auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachments=colors;desc.colorAttachmentCount=2;desc.depthStencilAttachment=&depth;
    const auto paint=[&](At1VkEncoder e,const auto &views,At1VkColor color,unsigned raw,float z) {
        colors[0].view=views[0];colors[1].view=views[1];depth.view=views[2];
        colors[0].loadOp=colors[1].loadOp=depth.depthLoadOp=At1VkLoadOp_Clear;
        colors[0].clearValue=color;colors[1].clearValue.r=raw;depth.depthClearValue=z;
        const auto pass=at1VkEncoderBeginRenderPass(e,&desc);
        require(pass,"initialize sparse seed planes");at1VkRenderPassEnd(pass);
    };
    const auto prepare=c.encoder();
    paint(prepare,seed,{0,0,1,1},0xfedcba98u,0.75f);
    c.submit(c.finish(prepare));
    const At1VkRect2D ring[]{{1,1,3,1},{1,3,3,1},{1,2,1,1},{3,2,1,1}};
    for(bool deferred:{false,true}) for(unsigned discard=0;discard<8;++discard) {
        const auto e=deferred ? at1VkBeginDeferredEncoding(c.device) : c.encoder();
        paint(e,targets,{1,0,0,1},0x12345678u,0.25f);
        const auto load=[&](unsigned plane){return (discard & (1u<<plane)) ? At1VkLoadOp_Undefined : At1VkLoadOp_Load;};
        colors[0].loadOp=load(0);colors[1].loadOp=load(1);depth.depthLoadOp=load(2);
        colors[0].clearValue={0,1,0,1};colors[1].clearValue.r=0xabcdef01u;depth.depthClearValue=0.5f;
        require(at1VkEncoderClearRenderRectangles(e,&desc,0,nullptr),"empty discard preserves initialized pixels");
        require(at1VkEncoderClearRenderRectangles(e,&desc,std::size(ring),ring),"clear ring with independent attachment load policies");
        // Only discarded holes receive replacement pixels. A LOAD hole must
        // preserve its original bits without any seed write.
        for(unsigned plane=0;plane<3;++plane) if(discard & (1u<<plane)) {
            auto from=image(seed[plane]),to=image(targets[plane]);
            to.origin={2,2,0};
            if(plane==2)from.aspect=to.aspect=At1VkTextureAspect_DepthOnly;
            const At1VkExtent3D extent{1,1,1};
            at1VkEncoderCopyTextureToTexture(e,&from,&to,&extent);
        }
        for(unsigned plane=0;plane<3;++plane)copy_read(c,e,targets[plane],output,plane*1024);
        const auto bytes=c.read(output,3072,c.submit(c.finish(e)));
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x) {
            const bool hole=x==2 && y==2;
            const bool cleared=x>=1 && y>=1 && !hole;
            const auto offset=y*256+x*4;
            const std::uint8_t red[]{255,0,0,255},green[]{0,255,0,255},blue[]{0,0,255,255};
            std::uint32_t bits{};float z{};
            std::memcpy(&bits,bytes.data()+1024+offset,4);std::memcpy(&z,bytes.data()+2048+offset,4);
            require(!std::memcmp(bytes.data()+offset,cleared?green:hole && (discard&1)?blue:red,4)
                && bits==(cleared?0xabcdef01u:hole && (discard&2)?0xfedcba98u:0x12345678u)
                && z==(cleared?0.5f:hole && (discard&4)?0.75f:0.25f),
                "read correct color and both depth planes at the ring, untouched border and restored hole");
        }
    }
    auto fork=targets;
    fork[1]=texture(c,formats[1],At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst);
    const At1VkExtent3D extent{4,4,1};
    const std::array live{image(targets[0]),image(targets[1]),image(targets[2])};
    const std::array saved{image(seed[0]),image(seed[1]),image(seed[2])};
    for(bool deferred:{false,true}) for(unsigned writer=0;writer<4;++writer) {
        const auto e=deferred ? at1VkBeginDeferredEncoding(c.device) : c.encoder();
        if(writer==3)paint(e,fork,{0,1,0,1},0x98765432u,0.75f);
        paint(e,targets,{1,0,0,1},0x12345678u,0.25f);
        at1VkEncoderCopyTextureTriple(e,live.data(),saved.data(),&extent);
        if(writer==1 || writer==2) paint(e,writer==1 ? targets : seed,{0,1,0,1},0xfedcba98u,0.75f);
        const auto &destination=writer==3 ? fork : targets;
        const std::array restored{image(destination[0]),image(destination[1]),image(destination[2])};
        at1VkEncoderCopyTextureTriple(e,saved.data(),restored.data(),&extent);
        for(unsigned i=0;i<3;++i)copy_read(c,e,destination[i],output,i*1024);
        const auto bytes=c.read(output,3072,c.submit(c.finish(e)));
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x) {
            const unsigned offset=y*256+x*4;
            std::uint32_t color,raw;
            float z;
            std::memcpy(&color,bytes.data()+offset,4);
            std::memcpy(&raw,bytes.data()+1024+offset,4);
            std::memcpy(&z,bytes.data()+2048+offset,4);
            require(color==(writer==2?0xff00ff00u:0xff0000ffu) &&
                raw==(writer==2?0xfedcba98u:0x12345678u) && z==(writer==2?0.75f:0.25f),
                "seed restore observes writes to either tuple on immediate and deferred recorders");
        }
    }
    at1VkTextureRelease(fork[1]);
    const auto serial=at1VkTextureDisplayPaint(targets[0]);
    const auto abandoned=at1VkBeginDeferredEncoding(c.device);
    at1VkEncoderCopyTextureTriple(abandoned,live.data(),saved.data(),&extent);
    at1VkEncoderCopyTextureTriple(abandoned,saved.data(),live.data(),&extent);
    require(serial && !at1VkTextureDisplayPaint(targets[0]),"pending identical restore owns the display write");
    at1VkEncoderRelease(abandoned);
    require(at1VkTextureDisplayPaint(targets[0])==serial,"cancelled restore publishes no display paint");

    const auto readonly=c.encoder();
    depth.depthReadOnly=true;c.expect_validation=true;
    const auto errors=c.validations;
    require(!at1VkEncoderClearRenderRectangles(readonly,&desc,4,ring) && c.validations==errors+1,
            "reject rectangular writes to readonly native depth");
    at1VkEncoderRelease(readonly);c.expect_validation=false;
    for(auto target:targets)at1VkTextureRelease(target);
    for(auto sample:seed)at1VkTextureRelease(sample);
    at1VkBufferRelease(output);
    std::puts("PASS sparse LOAD/discard across 8 per-plane policies, three seed writes, immediate and deferred");
}

static void reused_scene_targets(Context &c) {
    // The same storage-capable color and depth targets are loaded in adjacent
    // passes, read by transfer, then reused in another submission. Record the
    // consumer first to ensure the recorder never relies on CPU record order.
    auto color=texture(c,At1VkTextureFormat_RGBA8Unorm,At1VkTextureUsage_ColorAttachment
        |At1VkTextureUsage_StorageBinding|At1VkTextureUsage_CopySrc,1,1,true);
    const auto first_version=at1VkTextureDisplayPaint(color);
    require(!first_version,"unwritten allocation has no submitted paint");
    auto depth=texture(c,At1VkTextureFormat_Depth32Float,At1VkTextureUsage_DepthStencilAttachment
        |At1VkTextureUsage_CopySrc);
    auto receipt=c.buffer(4096,At1VkBufferUsage_CopyDst,At1VkMemory_Readback);
    auto ca=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    ca.view=color; ca.storeOp=At1VkStoreOp_Store;
    auto da=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    da.view=depth; da.depthStoreOp=At1VkStoreOp_Store;
    auto pd=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    pd.colorAttachmentCount=1; pd.colorAttachments=&ca; pd.depthStencilAttachment=&da;
    auto paint=[&](At1VkEncoder e, bool clear) {
        ca.loadOp=clear?At1VkLoadOp_Clear:At1VkLoadOp_Load;
        da.depthLoadOp=ca.loadOp;
        auto pass=at1VkEncoderBeginRenderPass(e,&pd);
        require(pass,"open reused scene target");
        at1VkRenderPassEnd(pass);
    };

    auto consumer=c.encoder();
    paint(consumer,false);
    copy_read(c,consumer,color,receipt,0);
    copy_read(c,consumer,depth,receipt,1024);
    ca.clearValue={0,1,0,1}; da.depthClearValue=0.75f;
    paint(consumer,true);
    paint(consumer,false);
    copy_read(c,consumer,color,receipt,2048);
    copy_read(c,consumer,depth,receipt,3072);
    auto reads=c.finish(consumer);
    require(!at1VkTextureDisplayPaint(color),"unsubmitted color write invalidates the proof");

    auto producer=c.encoder();
    ca.clearValue={0,0,1,1}; da.depthClearValue=1.0f;
    paint(producer,true);
    ca.clearValue={1,0,0,1}; da.depthClearValue=0.25f;
    paint(producer,true);
    paint(producer,false);
    c.submit(c.finish(producer));
    require(!at1VkTextureDisplayPaint(color),"another writer remains unsubmitted");
    const auto fence=c.submit(reads);
    const auto painted=at1VkTextureDisplayPaint(color);
    require(painted && painted!=first_version,"queued color writes receive a new version");
    const auto bytes=c.read(receipt,4096,fence);
    for (unsigned y=0;y<4;++y) for (unsigned x=0;x<4;++x) {
        const auto offset=y*256+x*4;
        const std::uint8_t red[]{255,0,0,255}, green[]{0,255,0,255};
        require(std::memcmp(bytes.data()+offset,red,4)==0 &&
                std::memcmp(bytes.data()+2048+offset,green,4)==0,
                "load and readback preserve the correct scene color");
        float first{},second{};
        std::memcpy(&first,bytes.data()+1024+offset,4);
        std::memcpy(&second,bytes.data()+3072+offset,4);
        require(first==0.25f && second==0.75f,"load and readback preserve the correct scene depth");
    }
    auto reader=c.encoder();
    copy_read(c,reader,color,receipt,0);
    require(at1VkTextureDisplayPaint(color)==painted,"reading a picture preserves its version");
    at1VkEncoderRelease(reader);
    auto abandoned=c.encoder();
    paint(abandoned,true);
    at1VkEncoderRelease(abandoned);
    require(at1VkTextureDisplayPaint(color)==painted,"discarded writer restores the submitted paint");
    at1VkTextureRelease(depth); at1VkTextureRelease(color); at1VkBufferRelease(receipt);
    std::puts("PASS reused scene targets: adjacent loads, explicit copy, reverse recording order");
}

static void released_device_recordings(Context &c) {
    for (bool finish : {false, true}) {
        auto dd = AT1_VK_DEVICE_DESCRIPTOR_INIT;
        dd.uncapturedErrorCallbackInfo.callback = [](At1VkDevice , At1VkErrorType, At1VkStringView, void *) {
            require(false, "recording cleanup after public device release must remain valid");
        };
        const auto device = at1VkCreateDevice(c.instance, &dd);
        require(device, "early release device");
        auto bd = AT1_VK_BUFFER_DESCRIPTOR_INIT;
        bd.size = 64;
        bd.usage = At1VkBufferUsage_CopyDst;
        const auto buffer = at1VkDeviceCreateBuffer(device, &bd);
        require(buffer, "early release buffer");
        const auto encoder = at1VkBeginEncoding(device);
        at1VkEncoderClearBuffer(encoder, buffer, 0, bd.size);
        At1VkCommandBuffer command{};
        if (finish) {
            command = at1VkEncoderFinish(encoder);
            require(command, "early release command buffer");
            at1VkEncoderRelease(encoder);
        }
        at1VkBufferRelease(buffer);

        at1VkDeviceRelease(device);
        // The final recording owns everything needed for cleanup. No queue
        // submission or public device handle is required to abandon its work.
        if (finish) at1VkCommandBufferRelease(command);
        else at1VkEncoderRelease(encoder);
    }
    std::puts("PASS abandoned encoders and unsubmitted commands outlive public device/resource handles");
}

static void error_callback_reentry(Context &c) {
    unsigned errors{};
    auto descriptor = AT1_VK_DEVICE_DESCRIPTOR_INIT;
    descriptor.uncapturedErrorCallbackInfo.userdata1 = &errors;
    descriptor.uncapturedErrorCallbackInfo.callback = [](At1VkDevice device, At1VkErrorType type,
                                                        At1VkStringView, void *owner) {
        require(type == At1VkErrorType_Validation, "invalid upload reports validation failure");
        (void)at1VkDeviceGetCompletedSubmissionIndex(device);
        ++*static_cast<unsigned *>(owner);
    };
    const auto device = at1VkCreateDevice(c.instance, &descriptor);
    require(device, "callback reentry device");
    auto desc = AT1_VK_BUFFER_DESCRIPTOR_INIT;
    desc.size = 4;
    desc.usage = At1VkBufferUsage_CopyDst;
    const auto buffer = at1VkDeviceCreateBuffer(device, &desc);
    const std::uint32_t pixel = 0xffabcdef;
    at1VkUploadBuffer(device, buffer, 4, &pixel, 4);
    require(errors == 1, "error callback reentered timeline query exactly once");
    at1VkBufferRelease(buffer);

    at1VkDeviceRelease(device);
    std::puts("PASS native validation callback reenters completion without internal locks");
}

static void concurrent_submissions(Context &c) {
    constexpr unsigned lanes = 4, words = 8;
    const auto readback = c.buffer(lanes * words * 4, At1VkBufferUsage_CopyDst, At1VkMemory_Readback);
    for (unsigned round = 0; round < 3; ++round) {
        std::array<At1VkBuffer, lanes> sources{};
        for (unsigned lane = 0; lane < lanes; ++lane) {
            sources[lane] = c.buffer(words * 4, At1VkBufferUsage_CopySrc, At1VkMemory_Upload);
            auto *data = static_cast<std::uint32_t *>(at1VkBufferHostPointer(sources[lane]));
            require(data, "parallel upload mapping");
            for (unsigned i = 0; i < words; ++i) data[i] = round * 1000 + lane * 100 + i + 1;
            require(at1VkBufferFlush(sources[lane], 0, words * 4), "publish parallel upload");
        }
        std::array<At1VkSubmissionIndex, lanes> receipts{};
        std::array<std::thread, lanes> workers;
        for (unsigned lane = 0; lane < lanes; ++lane) {
            workers[lane] = std::thread([&, lane] {
                const auto e = c.encoder();
                at1VkEncoderCopyBufferToBuffer(e, sources[lane], 0, readback, lane * words * 4, words * 4);
                receipts[lane] = c.submit(c.finish(e));
                at1VkBufferRelease(sources[lane]);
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
    at1VkBufferRelease(readback);
    std::puts("PASS parallel recording/submission, resource release and repeated buffer reuse");
}

static void concurrent_completion(Context &c) {
    constexpr unsigned lanes = 4, rounds = 8, words = 8;
    constexpr std::size_t row = words * sizeof(std::uint32_t);
    const auto readback = c.buffer(rounds * lanes * row,
                                  At1VkBufferUsage_CopyDst, At1VkMemory_Readback);
    std::array<At1VkBuffer, lanes> sources{};
    for (auto &source : sources)
        source = c.buffer(row, At1VkBufferUsage_CopySrc, At1VkMemory_Upload);
    auto completed = at1VkDeviceGetCompletedSubmissionIndex(c.device);
    for (unsigned round = 0; round < rounds; ++round) {
        struct Receipt {
            Context *context{};
            At1VkSubmissionIndex index{};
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
                at1VkDevicePoll(c.device, false, nullptr);
                const auto current = at1VkDeviceGetCompletedSubmissionIndex(c.device);
                require(current >= previous, "concurrent polling never regresses observed completion");
                previous = current;
                std::this_thread::yield();
            }
            at1VkDevicePoll(c.device, true, nullptr);
        });
        std::array<std::thread, lanes> workers;
        for (unsigned lane = 0; lane < lanes; ++lane) {
            workers[lane] = std::thread([&, lane] {
                const auto encoder = c.encoder();
                auto *data = static_cast<std::uint32_t *>(
                    at1VkEncoderReserveUpload(encoder, sources[lane], row));
                require(data, "concurrent retirement returns upload allocation for reuse");
                for (unsigned i = 0; i < words; ++i)
                    data[i] = round * 1000 + lane * 100 + i + 1;
                require(at1VkEncoderSealUpload(encoder, sources[lane], row), "seal concurrent upload");
                at1VkEncoderCopyBufferToBuffer(encoder, sources[lane], 0, readback,
                                               (round * lanes + lane) * row, row);
                const auto command = c.finish(encoder);
                begin();
                auto &receipt = receipts[lane];
                receipt.context = &c;
                receipt.index = c.submit(command);
                require(receipt.index > completed, "concurrent submit follows the previously completed prefix");
                auto callback = AT1_VK_SUBMISSION_CALLBACK_INFO_INIT;
                callback.userdata1 = &receipt;
                callback.callback = [](At1VkSubmissionStatus status, At1VkStringView, void *out) {
                    auto &receipt = *static_cast<Receipt *>(out);
                    require(status == At1VkSubmissionStatus_Success, "concurrent completion callback status");
                    require(at1VkDeviceGetCompletedSubmissionIndex(receipt.context->device) >= receipt.index,
                            "completion callback cannot precede its submission fence");
                    ++receipt.calls;
                };
                at1VkOnSubmissionComplete(c.device, receipt.index, callback);
                at1VkDevicePoll(c.device, true, &receipt.index);
                require(at1VkDeviceGetCompletedSubmissionIndex(c.device) >= receipt.index,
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
        completed = at1VkDeviceGetCompletedSubmissionIndex(c.device);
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
    for (auto source : sources) at1VkBufferRelease(source);
    at1VkBufferRelease(readback);
    std::puts("PASS concurrent indexed waits, polling, submission, callbacks and upload reuse");
}

static void completion(Context &c) {
    auto source=c.buffer(16,At1VkBufferUsage_CopySrc|At1VkBufferUsage_CopyDst);
    auto readback=c.buffer(8,At1VkBufferUsage_CopyDst,At1VkMemory_Readback);
    std::array<unsigned,2> receipts{};
    const auto completed_before = at1VkDeviceGetCompletedSubmissionIndex(c.device);
    At1VkSubmissionIndex submitted = 0;
    for(unsigned i=0;i<2;++i){
        const std::uint32_t value=19+i;at1VkUploadBuffer(c.device,source,0,&value,sizeof(value));
        const auto observed_before_submit = at1VkDeviceGetCompletedSubmissionIndex(c.device);
        auto e=c.encoder();at1VkEncoderCopyBufferToBuffer(e,source,0,readback,i*4,4);submitted=c.submit(c.finish(e));
        require(at1VkDeviceGetCompletedSubmissionIndex(c.device) == observed_before_submit,
                "completion getter only returns the observed fence without polling or waiting");
        auto callback=AT1_VK_SUBMISSION_CALLBACK_INFO_INIT;callback.userdata1=&receipts[i];
        callback.callback=[](At1VkSubmissionStatus status,At1VkStringView,void*p){require(status==At1VkSubmissionStatus_Success,"queue callback status");++*static_cast<unsigned*>(p);};
        at1VkOnSubmissionComplete(c.device,submitted,callback);
    }
    require(submitted > completed_before, "new submission follows the observed completed prefix");
    // Registering a completion callback may poll and publish newly finished
    // work. Test the passive getter above, before that intentional poll.
    require(at1VkDeviceGetCompletedSubmissionIndex(c.device) >= completed_before,
            "callback registration never moves observed completion backwards");
    const auto bytes=c.read(readback,8,submitted);std::uint32_t values[2]{};std::memcpy(values,bytes.data(),sizeof(values));
    require(values[0]==19&&values[1]==20,"queue upload prefix values");
    require(receipts[0]==1&&receipts[1]==1,"completion callbacks occur once for their queue prefixes");
    const auto completed_after = at1VkDeviceGetCompletedSubmissionIndex(c.device);
    require(completed_after >= submitted, "blocking readback poll publishes its completed prefix");
    at1VkDevicePoll(c.device,false,nullptr);require(receipts[0]==1&&receipts[1]==1,"completion callbacks do not repeat");
    require(at1VkDeviceGetCompletedSubmissionIndex(c.device) >= completed_after,
            "observed completion never moves backwards");
    at1VkBufferRelease(source);at1VkBufferRelease(readback);
    std::puts("PASS completion: indexed queue prefix callbacks");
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
    bool shows(unsigned long pixel) const {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
        do {
            auto *image=XGetImage(display,window,0,0,64,64,AllPlanes,ZPixmap);
            require(image,"read displayed X11 window");
            bool matches=true;
            for(int y=0;y<image->height && matches;++y)
                for(int x=0;x<image->width;++x)
                    if(XGetPixel(image,x,y)!=pixel) { matches=false;break; }
            XDestroyImage(image);
            if(matches)return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while (std::chrono::steady_clock::now()<deadline);
        return false;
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
    const At1VkSurfaceDescriptor desc{At1VkNativeSurfaceKind_Xlib, x11.display, nullptr, x11.window};
    const auto surface = at1VkCreateSurface(c.instance, &desc);
    require(surface, "X11 surface");
    auto caps = AT1_VK_SURFACE_CAPABILITIES_INIT;
    require(at1VkSurfaceGetCapabilities(surface,c.device,&caps)==At1VkStatus_Success &&
            caps.formatCount && caps.alphaModeCount, "surface capabilities");
    auto config = AT1_VK_SURFACE_CONFIGURATION_INIT;
    config.device=c.device; config.width=64; config.height=64;
    config.format=caps.formats[0]; config.alphaMode=caps.alphaModes[0];
    config.presentMode=At1VkPresentMode_Fifo;
    // Prefer a byte-addressable UNORM surface for an exact readback oracle.
    for(const auto candidate:{At1VkTextureFormat_RGBA8Unorm,At1VkTextureFormat_BGRA8Unorm}) {
        if(std::find(caps.formats,caps.formats+caps.formatCount,candidate)!=caps.formats+caps.formatCount) {
            config.format=candidate;break;
        }
    }
    const bool byte_format=config.format==At1VkTextureFormat_RGBA8Unorm ||
        config.format==At1VkTextureFormat_BGRA8Unorm;
    const bool copy_src=byte_format && (caps.usages&At1VkTextureUsage_CopySrc)!=0;
    config.usage=At1VkTextureUsage_ColorAttachment |
        (copy_src ? At1VkTextureUsage_CopySrc : 0);
    at1VkSurfaceCapabilitiesFreeMembers(caps);
    at1VkSurfaceConfigure(surface,&config);
    const auto next = [&] {
        auto result = AT1_VK_SURFACE_TEXTURE_INIT;
        at1VkSurfaceGetCurrentTexture(surface,true,&result);
        return result;
    };
    const auto acquire = [&](const char *reason = "surface acquisition") {
        auto result = next();
        require(result.texture && (result.status==At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal ||
                result.status==At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal), reason);
        return result.texture;
    };
    at1VkTextureRelease(acquire());
    const auto shown = acquire("native discard returns its image without swapchain reconfiguration");
    at1VkTextureAddRef(shown);
    at1VkTextureRelease(shown);
    auto view = at1VkTextureAddRef(shown);
    require(view, "remaining public reference keeps current frame usable");
    auto color = AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view=view; color.loadOp=At1VkLoadOp_Clear; color.storeOp=At1VkStoreOp_Store;
    color.clearValue={0.25,0.5,1.0,1.0};
    auto pass_desc = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    pass_desc.colorAttachmentCount=1; pass_desc.colorAttachments=&color;
    const At1VkExtent3D extent{at1VkTextureGetWidth(shown),at1VkTextureGetHeight(shown),1};
    const auto bytes=std::size_t(extent.width)*extent.height*4;
    auto output=copy_src ? c.buffer(bytes,At1VkBufferUsage_CopyDst,At1VkMemory_Readback) : nullptr;
    const auto copy_pixels = [&](At1VkEncoder encoder,At1VkTexture texture) {
        if (!output) return;
        const auto src=image(texture);
        auto dst=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
        dst.buffer=output;dst.layout.bytesPerRow=extent.width*4;dst.layout.rowsPerImage=extent.height;
        at1VkEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
    };
    const auto check_pixels = [&](At1VkSubmissionIndex fence) {
        if (!output) return;
        const auto pixels=c.read(output,bytes,fence);
        const bool bgra=config.format==At1VkTextureFormat_BGRA8Unorm;
        const std::uint8_t expected[]{std::uint8_t(bgra?255:64),128,std::uint8_t(bgra?64:255),255};
        for (std::size_t i=0;i<pixels.size();i+=4)
            require(std::memcmp(pixels.data()+i,expected,4)==0,"load retains exact clear color across entire surface");
    };
    const auto e=c.encoder();
    const auto pass=at1VkEncoderBeginRenderPass(e,&pass_desc);
    require(pass, "record swapchain clear");
    at1VkRenderPassEnd(pass);
    // A second independently recorded list must load the first list's color,
    // rather than discarding it by entering from UNDEFINED again.
    const auto first=c.finish(e);
    const auto second_encoder=c.encoder();
    color.loadOp=At1VkLoadOp_Load;
    const auto load=at1VkEncoderBeginRenderPass(second_encoder,&pass_desc);
    require(load,"record independent swapchain load");
    at1VkRenderPassEnd(load);
    copy_pixels(second_encoder,shown);
    const auto second=c.finish(second_encoder);
    const At1VkCommandBuffer batch[]{first,second};
    const auto fence=at1VkSubmit(c.device,2,batch);
    require(fence,"submit both lists on one acquisition");
    at1VkCommandBufferRelease(first);at1VkCommandBufferRelease(second);
    require(at1VkSurfacePresent(surface)==At1VkStatus_Success,"present after discard and reacquire");
    check_pixels(fence);
    at1VkTextureRelease(view);
    const auto current=acquire();
    at1VkTextureRelease(shown);
    view=at1VkTextureAddRef(current);
    require(view,"new frame survives release of the previously presented frame");
    at1VkTextureRelease(view);
    at1VkTextureRelease(current);
    at1VkSurfaceConfigure(surface,&config);
    at1VkTextureRelease(acquire("acquire after explicit swapchain reconfiguration"));
    at1VkSurfaceConfigurePreservingContents(surface,&config);
    constexpr std::uint64_t tag=17;
    const auto abandoned=acquire();
    require(at1VkTextureSetPresentationContent(abandoned,tag+1)==0,"new generation has unknown contents");
    at1VkTextureRelease(abandoned);
    unsigned hits=0;
    for (unsigned round=0;round<16;++round) {
        const auto texture=acquire();
        const auto prior=at1VkTextureSetPresentationContent(texture,tag);
        require(prior==0 || prior==tag,"abandoned image cannot publish a content tag");
        const bool same=prior==tag;
        hits+=same;
        color.view=texture;
        color.loadOp=same ? At1VkLoadOp_Load : At1VkLoadOp_Clear;
        pass_desc.renderArea[2]=pass_desc.renderArea[3]=same ? 1 : 0;
        const auto encoder=c.encoder();
        const bool untouched=at1VkEncoderReusePresentation(encoder,texture,tag);
        require(untouched==same,"only a known matching image can be submitted without a pass");
        if (!untouched) {
            const auto paint=at1VkEncoderBeginRenderPass(encoder,&pass_desc);
            require(paint,"initialize preserving swapchain image");
            at1VkRenderPassEnd(paint);
        }
        copy_pixels(encoder,texture);
        const auto submission=c.submit(c.finish(encoder));
        require(submission && at1VkSurfacePresent(surface)==At1VkStatus_Success,"present preserving swapchain image");
        check_pixels(submission);
        at1VkTextureRelease(texture);
    }
    require(hits,"a reacquired image retains its tag and all pixels");
    // Read the display server's window after each presentation. Pre-present
    // Vulkan readback cannot detect a wrongly shortened damage region.
    struct Display { std::uint64_t tag; bool white; };
    std::vector<Display> displays{{21,true},{21,true},{22,false},{21,true},{0,false},{21,true}};
    displays.insert(displays.end(),16,Display{21,true});
    unsigned retained_presents=0;
    for(const auto &frame:displays) {
        color.view=acquire();
        at1VkTextureSetPresentationContent(color.view,frame.tag);
        color.loadOp=At1VkLoadOp_Clear;
        color.clearValue=frame.white ? At1VkColor{1,1,1,1} : At1VkColor{0,0,0,1};
        pass_desc.renderArea[2]=pass_desc.renderArea[3]=0;
        const auto encoder=at1VkBeginDeferredEncoding(c.device);
        require(encoder,"record the scheduled drawable");
        if (at1VkEncoderReusePresentation(encoder,color.view,frame.tag)) {
            ++retained_presents;
        } else {
            const auto paint=at1VkEncoderBeginRenderPass(encoder,&pass_desc);
            require(paint,"record displayed color");
            at1VkRenderPassEnd(paint);
        }
        require(c.submit(c.finish(encoder)) && at1VkSurfacePresent(surface)==At1VkStatus_Success,
                "present colored window");
        const auto pixel=frame.white ? WhitePixel(x11.display,DefaultScreen(x11.display)) :
                                       BlackPixel(x11.display,DefaultScreen(x11.display));
        require(x11.shows(pixel),"every displayed pixel matches the current frame");
        at1VkTextureRelease(color.view);
    }
    require(retained_presents,"reacquired a matching image on the deferred presentation path");
    at1VkSurfaceConfigure(surface,&config);
    const auto fresh=acquire();
    require(at1VkTextureSetPresentationContent(fresh,tag)==0,"ordinary reconfiguration discards old content tags");
    at1VkTextureRelease(fresh);
    if (output) at1VkBufferRelease(output);
    at1VkSurfaceRelease(surface);
    std::puts("PASS X11 swapchain discard, direct reacquisition, reconfiguration and present");
}
#endif

static void upload_reservation(Context &c) {
    constexpr std::size_t row = 16;
    auto target = c.buffer(row, At1VkBufferUsage_CopySrc, At1VkMemory_Upload);
    auto output = c.buffer(row * 3, At1VkBufferUsage_CopyDst, At1VkMemory_Readback);
    auto reserve = [&](At1VkEncoder encoder) {
        return static_cast<std::uint32_t *>(at1VkEncoderReserveUpload(encoder, target, row));
    };
    auto copy = [&](At1VkEncoder encoder, unsigned slot) {
        at1VkEncoderCopyBufferToBuffer(encoder, target, 0, output, row * slot, row);
    };
    const std::uint32_t expected[][4]{{100,200,300,400},{300,400,500,600},{17,29,43,61}};
    auto upload = c.encoder();
    auto *mapped = reserve(upload);
    require(mapped == at1VkBufferHostPointer(target), "reservation exposes the native upload allocation without a transfer");
    std::memcpy(mapped, expected[0], row);
    require(at1VkEncoderSealUpload(upload, target, row), "publish first upload");
    copy(upload, 0);
    auto body = c.finish(upload);
    auto probe = c.encoder();
    require(!reserve(probe), "finished unsubmitted command owns its upload allocation");
    at1VkEncoderRelease(probe);
    const auto fence = c.submit(body);
    require(fence, "submit reserved upload");

    auto next = c.encoder();
    require(!reserve(next), "upload remains reserved until exact retirement is observed");
    (void)at1VkDevicePoll(c.device, true, &fence);
    mapped = reserve(next);
    require(mapped, "exact fence retirement returns upload allocation");
    std::memcpy(mapped, expected[1], row);
    require(at1VkEncoderSealUpload(next, target, row), "publish reused upload");
    copy(next, 1);
    const auto next_fence = c.submit(c.finish(next));
    require(next_fence, "submit reused upload");
    (void)at1VkDevicePoll(c.device, true, &next_fence);

    for (bool finish : {false, true}) {
        auto cancelled = c.encoder();
        mapped = reserve(cancelled);
        require(mapped, "reserve cancelled recording");
        std::memset(mapped, 0xcd, row);
        require(at1VkEncoderSealUpload(cancelled, target, row), "publish cancelled recording");
        if (finish) at1VkCommandBufferRelease(c.finish(cancelled));
        else at1VkEncoderRelease(cancelled);
    }
    auto verify = c.encoder();
    mapped = reserve(verify);
    require(mapped, "discarded recording releases its upload allocation");
    std::memcpy(mapped, expected[2], row);
    require(at1VkEncoderSealUpload(verify, target, row), "publish complete data after cancelled CPU writes");
    copy(verify, 2);
    const auto producing = c.submit(c.finish(verify));
    require(producing, "submit replacement after cancellation");

    const auto bytes = c.read(output, sizeof(expected), producing);
    require(std::memcmp(bytes.data(), expected, sizeof(expected)) == 0,
            "native upload ownership preserves each submitted value across reuse and cancellation");
    at1VkBufferRelease(output); at1VkBufferRelease(target);
    std::puts("PASS native upload reservation: direct address, exact retirement, encoder and command cancellation");
}

static void reader_publication(Context &c) {
    struct Program {
        At1VkDevice device{};
        At1VkDescriptorSetLayout group_layout{};
        At1VkComputePipeline pipeline{};
        Program(At1VkDevice owner, At1VkShaderProgram program,
                std::initializer_list<At1VkDescriptorSetLayoutEntry> entries) : device(owner) {
            auto gd = AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
            gd.entryCount = entries.size(); gd.entries = entries.begin();
            group_layout = at1VkDeviceCreateDescriptorSetLayout(device, &gd);
            require(group_layout, "publication regression descriptor layout");
            auto ld = AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
            ld.descriptorSetLayoutCount = 1; ld.descriptorSetLayouts = &group_layout;
            const auto layout = at1VkDeviceCreatePipelineLayout(device, &ld);
            require(layout, "publication regression pipeline layout");
            const auto shader = at1VkLoadShaderProgram(device, program);
            require(shader, "publication regression shader");
            auto pd = AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            pd.layout = layout; pd.compute.module = shader; pd.compute.entryPoint = text("run");
            pipeline = at1VkDeviceCreateComputePipeline(device, &pd);
            at1VkShaderModuleRelease(shader); at1VkPipelineLayoutRelease(layout);
            require(pipeline, "publication regression compute pipeline");
        }
        ~Program() {
            at1VkComputePipelineRelease(pipeline); at1VkDescriptorSetLayoutRelease(group_layout);
        }
        void dispatch(At1VkEncoder encoder, std::initializer_list<At1VkDescriptorSetEntry> entries,
                      std::initializer_list<At1VkComputeUse> uses) {
            auto gd = AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
            gd.layout = group_layout; gd.entryCount = entries.size(); gd.entries = entries.begin();
            const auto group = at1VkDeviceCreateDescriptorSet(device, &gd);
            require(group, "publication regression descriptors");
            At1VkComputeDispatch dispatch{};
            dispatch.pipeline=pipeline;
            dispatch.sets[0]={group,0,nullptr};
            dispatch.workgroups[0]=1;
            dispatch.workgroups[1]=1;
            dispatch.workgroups[2]=1;
            at1VkEncoderDispatch(encoder,&dispatch,1,uses.begin(),uses.size());
              at1VkDescriptorSetRelease(group);
        }
    };
    const auto buffer_layout = [](unsigned binding, At1VkDescriptorType type) {
        auto entry = AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
        entry.binding = binding; entry.visibility = At1VkShaderStage_Compute; entry.type = type;
        return entry;
    };
    const auto buffer_entry = [](unsigned binding, At1VkBuffer buffer) {
        auto entry = AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
        entry.binding = binding; entry.buffer = buffer; entry.size = 4;
        return entry;
    };
    const auto source = c.buffer(4, At1VkBufferUsage_Storage | At1VkBufferUsage_CopySrc | At1VkBufferUsage_CopyDst);
    const auto result = c.buffer(4, At1VkBufferUsage_Storage | At1VkBufferUsage_CopySrc);
    const auto receipt = c.buffer(16, At1VkBufferUsage_CopyDst, At1VkMemory_Readback);
    Program buffer_writer(c.device,
        At1VkShaderProgram_FixtureBufferWrite,
        {buffer_layout(0, At1VkDescriptor_StorageBuffer)});
    Program buffer_reader(c.device,
        At1VkShaderProgram_FixtureBufferRead,
        {buffer_layout(0, At1VkDescriptor_StorageBuffer), buffer_layout(1, At1VkDescriptor_StorageBuffer)});
    auto first = c.encoder();
    buffer_writer.dispatch(first, {buffer_entry(0, source)}, {{.buffer=source,.writable=true}});
    at1VkEncoderCopyBufferToBuffer(first, source, 0, receipt, 0, 4);
    const auto producer = c.finish(first);
    auto second = c.encoder();
    // The first list already consumed the producer through COPY. An implicit
    // shader reader in a separate list must still see it, before the next overwrite.
    buffer_reader.dispatch(second, {buffer_entry(0, source), buffer_entry(1, result)}, {{.buffer=result,.writable=true}});
    at1VkEncoderCopyBufferToBuffer(second, result, 0, receipt, 4, 4);
    at1VkEncoderClearBuffer(second, source, 0, 4);
    at1VkEncoderCopyBufferToBuffer(second, source, 0, receipt, 8, 4);
    const auto consumer = c.finish(second);
    const At1VkCommandBuffer buffer_batch[]{producer,consumer};
    const auto buffer_fence=at1VkSubmit(c.device,2,buffer_batch);
    at1VkCommandBufferRelease(producer);at1VkCommandBufferRelease(consumer);
    const auto buffer_bytes = c.read(receipt, 12, buffer_fence);
    const std::uint32_t expected_buffer[]{0x1234abcd, 0x1234abcd, 0};
    require(std::memcmp(buffer_bytes.data(), expected_buffer, sizeof expected_buffer) == 0,
            "a transfer read must not consume visibility needed by a later shader reader");

    auto td = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.size = {1,1,1}; td.format = At1VkTextureFormat_R32Uint; td.trackDisplayPaint = true;
    td.usage = At1VkTextureUsage_StorageBinding | At1VkTextureUsage_TextureBinding | At1VkTextureUsage_CopySrc;
    const auto image = at1VkDeviceCreateTexture(c.device, &td);
    const auto view = at1VkTextureAddRef(image);
    auto storage = AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    storage.binding = 0; storage.visibility = At1VkShaderStage_Compute;
    storage.type = At1VkDescriptor_StorageImage;
    auto sampled = AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    sampled.binding = 0; sampled.visibility = At1VkShaderStage_Compute;
    sampled.type = At1VkDescriptor_SampledImage;
    auto texture_entry = AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
    texture_entry.binding = 0; texture_entry.textureView = view;
    Program image_writer(c.device,
        At1VkShaderProgram_FixtureImageWrite, {storage});
    Program image_reader(c.device,
        At1VkShaderProgram_FixtureImageRead,
        {sampled, buffer_layout(1, At1VkDescriptor_StorageBuffer)});
    first = c.encoder(); image_writer.dispatch(first, {texture_entry}, {{.image=image,.writable=true}});
    auto from = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT; from.texture = image;
    auto to = AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT; to.buffer = receipt; to.layout = {8,256,1};
    const At1VkExtent3D extent{1,1,1}; at1VkEncoderCopyTextureToBuffer(first, &from, &to, &extent);
    const auto image_producer = c.finish(first);
    second = c.encoder(); image_reader.dispatch(second, {texture_entry, buffer_entry(1, result)}, {{.image=image},{.buffer=result,.writable=true}});
    at1VkEncoderCopyBufferToBuffer(second, result, 0, receipt, 12, 4);
    const auto image_consumer = c.finish(second);
    require(!at1VkTextureDisplayPaint(image), "unsubmitted writers cannot certify display pixels");
    c.submit(image_producer);
    const auto paint = at1VkTextureDisplayPaint(image);
    require(paint, "a submitted image writer establishes a paint");
    const auto image_fence = c.submit(image_consumer);
    require(at1VkTextureDisplayPaint(image)==paint, "sampling preserves the submitted paint");
    const auto image_bytes = c.read(receipt, 16, image_fence);
    const std::uint32_t expected[]{0x1234abcd, 0x1234abcd, 0x5678abcd, 0x5678abcd};
    require(std::memcmp(image_bytes.data(), expected, sizeof expected) == 0,
            "an image transfer read must preserve publication to a later sampled reader");
    const auto pending_write = [&] {
        const auto encoder = c.encoder();
        image_writer.dispatch(encoder, {texture_entry}, {{.image=image,.writable=true}});
        return encoder;
    };
    const auto abandoned = pending_write();
    const auto recorded = c.finish(pending_write());
    at1VkEncoderRelease(abandoned);
    require(!at1VkTextureDisplayPaint(image), "an outstanding command list still owns a writer");
    at1VkCommandBufferRelease(recorded);
    require(at1VkTextureDisplayPaint(image)==paint, "abandoning all writers restores the prior paint");
    require(c.submit(c.finish(pending_write())), "submit the replacement paint");
    const auto next = at1VkTextureDisplayPaint(image);
    require(next && next!=paint, "each submitted writer retires its predecessor's paint");
    // A transfer can leave an image in a non-sampleable layout across an
    // unrelated buffer-only dispatch, clear and copy. The first actual sampled reader must
    // see its new pixels even when only its *buffer* write is declared.
    const auto upload=c.buffer(4,At1VkBufferUsage_CopySrc,At1VkMemory_Upload);
    td.usage=At1VkTextureUsage_CopyDst|At1VkTextureUsage_TextureBinding|At1VkTextureUsage_ColorAttachment;
    const auto copied=at1VkDeviceCreateTexture(c.device,&td);
    texture_entry.textureView=copied;
    auto input=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;input.buffer=upload;
    auto dst=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;dst.texture=copied;
    unsigned stamp=0xbadc0000;
    for (bool deferred:{false,true}) for (bool split:{false,true}) {
        ++stamp; std::memcpy(at1VkBufferHostPointer(upload),&stamp,4);
        require(at1VkBufferFlush(upload,0,4),"publish distinct image texel");
        const auto make=[&](){return deferred?at1VkBeginDeferredEncoding(c.device):c.encoder();};
        auto e=make();
        require(at1VkEncoderCopyBufferToTexture(e,&input,&dst,&extent),"record image upload");
        buffer_writer.dispatch(e,{buffer_entry(0,source)},{{.buffer=source,.writable=true}});
        at1VkEncoderClearBuffer(e,receipt,0,8);
        at1VkEncoderCopyBufferToBuffer(e,source,0,receipt,4,4);
        if(split){c.submit(c.finish(e));e=make();}
        image_reader.dispatch(e,{texture_entry,buffer_entry(1,result)},{{.buffer=result,.writable=true}});
        at1VkEncoderCopyBufferToBuffer(e,result,0,receipt,0,4);
        const auto bytes=c.read(receipt,8,c.submit(c.finish(e)));
        const std::uint32_t expected[]{stamp,0x1234abcdu};
        require(!std::memcmp(bytes.data(),expected,sizeof expected),
                "unrelated buffer commands preserve the uploaded image for the first implicit sampler");
    }
    // Reverse the dependency: an independent image copy or attachment clear
    // must not hide a buffer write from its next implicit reader or overwrite.
    auto copy_from=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;copy_from.texture=image;
    auto clear=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;clear.view=copied;
    clear.loadOp=At1VkLoadOp_Clear;clear.storeOp=At1VkStoreOp_Store;
    auto clear_pass=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    clear_pass.colorAttachmentCount=1;clear_pass.colorAttachments=&clear;
    for (bool deferred:{false,true}) for (bool split:{false,true})
    for (bool overwrite:{false,true}) for (bool attachment:{false,true}) {
        ++stamp; std::memcpy(at1VkBufferHostPointer(upload),&stamp,4);
        require(at1VkBufferFlush(upload,0,4),"publish distinct buffer word");
        const auto make=[&](){return deferred?at1VkBeginDeferredEncoding(c.device):c.encoder();};
        auto e=make();
        at1VkEncoderCopyBufferToBuffer(e,upload,0,source,0,4);
        if (attachment) {
            clear.clearValue.r=stamp;
            auto p=at1VkEncoderBeginRenderPass(e,&clear_pass);require(p,"begin independent clear");
            at1VkRenderPassEnd(p);
        } else { at1VkEncoderCopyTextureToTexture(e,&copy_from,&dst,&extent); }
        if(split){c.submit(c.finish(e));e=make();}
        if(overwrite) at1VkEncoderClearBuffer(e,source,0,4);
        buffer_reader.dispatch(e,{buffer_entry(0,source),buffer_entry(1,result)},{{.buffer=result,.writable=true}});
        at1VkEncoderCopyBufferToBuffer(e,result,0,receipt,0,4);
        image_reader.dispatch(e,{texture_entry,buffer_entry(1,result)},{{.buffer=result,.writable=true}});
        at1VkEncoderCopyBufferToBuffer(e,result,0,receipt,4,4);
        const auto bytes=c.read(receipt,8,c.submit(c.finish(e)));
        const std::uint32_t expected[]{overwrite?0u:stamp,attachment?stamp:0x5678abcdu};
        require(!std::memcmp(bytes.data(),expected,sizeof expected),
                "implicit buffer and image readers observe their independent producers");
    }
    at1VkTextureRelease(copied);at1VkBufferRelease(upload);

    // Ordered attachment -> sampled read -> unrelated work -> another
    // attachment write. The first sampled read must observe the old texel,
    // and a later implicit sampler and transfer must both see the new one.
    td.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopySrc;
    const auto target=at1VkDeviceCreateTexture(c.device,&td);
    texture_entry.textureView=target;
    auto attachment=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    attachment.view=target;attachment.loadOp=At1VkLoadOp_Clear;attachment.storeOp=At1VkStoreOp_Store;
    auto pass=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    pass.colorAttachmentCount=1;pass.colorAttachments=&attachment;
    from.texture=target;
    for (bool deferred:{false,true}) for (bool split:{false,true}) {
        auto make=[&](){return deferred?at1VkBeginDeferredEncoding(c.device):c.encoder();};
        auto e=make();
        const auto paint=[&](unsigned pixel){
            attachment.clearValue.r=pixel;
            const auto render=at1VkEncoderBeginRenderPass(e,&pass);
            require(render,"begin integer attachment write");at1VkRenderPassEnd(render);
        };
        paint(0x01234567u);
        image_reader.dispatch(e,{texture_entry,buffer_entry(1,result)},{{.image=target},{.buffer=result,.writable=true}});
        buffer_writer.dispatch(e,{buffer_entry(0,source)},{{.buffer=source,.writable=true}});
        if(split){c.submit(c.finish(e));e=make();}
        paint(0x89abcdefu);
        at1VkEncoderCopyBufferToBuffer(e,result,0,receipt,0,4);
        image_reader.dispatch(e,{texture_entry,buffer_entry(1,result)},{{.buffer=result,.writable=true}});
        at1VkEncoderCopyBufferToBuffer(e,result,0,receipt,4,4);
        at1VkEncoderCopyTextureToBuffer(e,&from,&to,&extent);
        const auto bytes=c.read(receipt,12,c.submit(c.finish(e)));
        const std::uint32_t expected[]{0x01234567u,0x89abcdefu,0x89abcdefu};
        require(!std::memcmp(bytes.data(),expected,sizeof expected),
                "stable read observes the first paint before overwrite and publishes the second paint");
    }
    at1VkTextureRelease(target);
    at1VkTextureRelease(view); at1VkTextureRelease(image);
    at1VkBufferRelease(source); at1VkBufferRelease(result); at1VkBufferRelease(receipt);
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
        reused_scene_targets(c);
        host_ranges(c);textures(c);upload_pages(c);attachments(c);rectangular_clears(c);discard_rectangles_and_restore_seed(c);released_device_recordings(c);error_callback_reentry(c);concurrent_submissions(c);concurrent_completion(c);completion(c);
#ifdef AT1_TEST_XLIB
        if (x11.display) surface_acquisition(c, x11);
#endif
    }
    std::puts("PASS Vulkan renderer resource semantics");
}
