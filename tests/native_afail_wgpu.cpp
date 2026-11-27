// Real scene consumer, with the three actual render attachments read back.
#define main ct16_fixture_main
#include "native_ct16_consumer_wgpu.cpp"
#undef main

#include <bit>
#include <fstream>

namespace ps2::gs { extern std::uint32_t g_offz32[32][64]; }

namespace {
constexpr unsigned w = 64, h = 48;
constexpr std::array formats{WGPUTextureFormat_RGBA8Unorm, WGPUTextureFormat_R32Uint,
                             WGPUTextureFormat_Depth32Float};
std::array<WGPUTexture, 3> planes{};
bool capture_targets{};
unsigned draw_calls{};
}

extern "C" WGPUTexture __real_wgpuDeviceCreateTexture(WGPUDevice, const WGPUTextureDescriptor *);
extern "C" WGPUTexture __wrap_wgpuDeviceCreateTexture(WGPUDevice device, const WGPUTextureDescriptor *desc) {
    auto texture = __real_wgpuDeviceCreateTexture(device, desc);
    if (capture_targets && desc->size.width == w && desc->size.height == h &&
        (desc->usage & WGPUTextureUsage_RenderAttachment) && (desc->usage & WGPUTextureUsage_CopySrc)) {
        for (unsigned i = 0; i < formats.size(); ++i) {
            if (desc->format != formats[i]) continue;
            if (!texture || planes[i]) std::terminate(); // exactly one real attachment per format
            wgpuTextureAddRef(texture);
            planes[i] = texture;
        }
    }
    return texture;
}

extern "C" void __real_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder, uint32_t, uint32_t, uint32_t, uint32_t);
extern "C" void __wrap_wgpuRenderPassEncoderDraw(WGPURenderPassEncoder pass, uint32_t vertices,
                                                uint32_t instances, uint32_t first, uint32_t base) {
    ++draw_calls;
    __real_wgpuRenderPassEncoderDraw(pass, vertices, instances, first, base);
}

namespace ps2::gs::gpu {
namespace {
constexpr unsigned z_page = 0x80;
constexpr unsigned near_z = 0x00345678, far_z = 0xa0000123;
constexpr unsigned leg_x = 14, leg_y = 5;
constexpr unsigned background(unsigned x, unsigned y) { return 0x8b302000 + x + 0x100 * y; }
constexpr unsigned initial_z(unsigned y) { return y < 24 ? near_z : far_z; }

struct Stamp {
    unsigned x, y, color, z, afail;
    bool greater = false;
};

void triangle(const Stamp &s, unsigned at) {
    auto gs = state(0, PSMCT32);
    gs.prim = 3; // ordinary, flat-shaded triangle; no overlapping geometry inside a shape
    gs.ctx[0].zbuf = z_page; // disjoint, unmasked Z32
    gs.ctx[0].test = (s.greater ? 0x70000u : 0x50000u) | (s.afail << 12) | (64u << 4) | (5u << 1) | 1u;
    if (!s.afail) gs.ctx[0].test = 0x50000; // ordinary Z32 seed, not a whole-surface clear
    std::array<Vertex, 3> v{};
    for (unsigned i = 0; i < v.size(); ++i) {
        v[i].x = 16 * (s.x + (i == 1 ? leg_x : 0));
        v[i].y = 16 * (s.y + (i == 2 ? leg_y : 0));
        v[i].z = s.z;
        v[i].q = 1;
        v[i].r = s.color; v[i].g = s.color >> 8; v[i].b = s.color >> 16; v[i].a = s.color >> 24;
    }
    ++g_setup_generation;
    draw(gs, v.data(), v.size());
    auto &b = g_batch;
    need(b.prims.size() == kPrimWords && b.setups.size() == kSetupWords, "expected one ordinary source triangle");
    hw::scene_position(at);
    hw::scene_batch({b.prims.data(), 1, b.setups.data(), 1, b.fbp, b.fbw, b.fpsm, b.zbp, b.zpsm,
                    b.zte, b.zwrite, b.minx, b.miny, b.maxx, b.maxy, nullptr, 0, 1}, false);
    reset_batch();
}

void run_afail(const char *output, unsigned expected_draws) {
    build_tables();
    need(init(Mode::primary) && g_scale == 1 && g_pc_scene, "production headless scene initialization");
    hw::scene_extent(w, h, w, h);

    // A real full packed import establishes the float-depth contract. Each
    // later depth producer is also unmasked Z32. High Zs differ by one even
    // though their Depth32Float values all saturate to the same float.
    constexpr unsigned page_bytes = 8192;
    std::array<unsigned, 2 * page_bytes / 4> rgba{}, z{};
    for (unsigned y = 0; y < h; ++y) for (unsigned x = 0; x < w; ++x) {
        rgba[address32(0, 1, x, y) / 4] = background(x, y);
        z[((y / 32) * page_bytes + g_offz32[y % 32][x]) / 4] = initial_z(y);
    }
    wgpuQueueWriteBuffer(g_queue, g_vram, 0, rgba.data(), sizeof rgba);
    wgpuQueueWriteBuffer(g_queue, g_vram, z_page * page_bytes, z.data(), sizeof z);
    hw::source_memory_written();

    std::vector<Stamp> stamps{{0, 0, 0xd719c345, near_z, 0}};
    for (unsigned band = 0; band < 6; ++band) {
        const unsigned y = 2 + band * 8, base = initial_z(y), mode = band % 3 + 1;
        stamps.push_back({4, y, 0x9ee13271, base + 1, mode}); // alpha pass: write both
        stamps.push_back({10, y, 0x2cf87e44, base + 2, mode}); // alpha fail: mode-specific writes
        stamps.push_back({16, y, 0xbb2b7719, base + 1, mode}); // reject over the failed AFAIL2 write
        stamps.push_back({22, y, 0x1ad5418c, base, mode, true}); // reject even at equal exact Z
        stamps.push_back({28, y, 0xd7227ab4, base, mode}); // GEQUAL admits equal exact Z
    }
    capture_targets = true;
    triangle(stamps.front(), 0);
    capture_targets = false;
    for (auto texture : planes) need(texture, "scene did not allocate all three readback attachments");
    const auto attachment = hw::scene_attachment();
    need(attachment.generation && attachment.color && attachment.depth, "ordinary seed did not select a native target");
    for (unsigned i = 1; i < stamps.size(); ++i) triangle(stamps[i], i);
    need(hw::scene_attachment().generation == attachment.generation, "ordered triangles changed target generation");

    hw::scene_prepare(nullptr);
    auto encoder = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    need(!hw::scene_encode(encoder, 0, nullptr, nullptr), "seed encode left a compute pass open");
    for (unsigned i = 1; i < stamps.size(); ++i) {
        const auto before = draw_calls;
        need(!hw::scene_encode(encoder, i, nullptr, nullptr), "AFAIL encode left a compute pass open");
        if (const auto count = draw_calls - before; count != expected_draws) {
            throw std::runtime_error("AFAIL" + std::to_string(stamps[i].afail) + " draw at position " +
                std::to_string(i) + ": expected " + std::to_string(expected_draws) +
                " calls to wgpuRenderPassEncoderDraw, got " + std::to_string(count));
        }
    }

    constexpr std::size_t plane_bytes = w * h * sizeof(unsigned);
    const auto buf = make_buffer(plane_bytes * planes.size(), WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    for (unsigned i = 0; i < planes.size(); ++i) {
        auto from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture = planes[i];
        if (formats[i] == WGPUTextureFormat_Depth32Float) from.aspect = WGPUTextureAspect_DepthOnly;
        auto to = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        to.buffer = buf; to.layout.offset = plane_bytes * i; to.layout.bytesPerRow = w * sizeof(unsigned);
        to.layout.rowsPerImage = h;
        const WGPUExtent3D size{w, h, 1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &from, &to, &size);
    }
    const auto commands = wgpuCommandEncoderFinish(encoder, nullptr);
    wgpuQueueSubmit(g_queue, 1, &commands);
    hw::scene_submitted();
    wgpuCommandBufferRelease(commands);
    wgpuCommandEncoderRelease(encoder);

    std::array<unsigned, 3 * w * h> actual{};
    need(read_replay_buffer(buf, sizeof actual, actual.data()), "native attachment readback");
    wgpuBufferRelease(buf);
    for (auto texture : planes) wgpuTextureRelease(texture);

    // Independent pixel oracle: coverage at sample centres, followed by
    // the GS attachment write truth table. No edge can hit the diagonal
    // exactly (leg_x is even and leg_y is odd).
    for (unsigned y = 0; y < h; ++y) for (unsigned x = 0; x < w; ++x) {
        unsigned color = background(x, y), depth = initial_z(y);
        for (const auto &s : stamps) {
            if (x < s.x || y < s.y ||
                (2 * (x - s.x) + 1) * leg_y + (2 * (y - s.y) + 1) * leg_x >= 2 * leg_x * leg_y ||
                s.z < depth || (s.greater && s.z == depth)) continue;
            if ((s.color >> 24) >= 64 || !s.afail) { color = s.color; depth = s.z; }
            else if (s.afail == 1) color = s.color;
            else if (s.afail == 2) depth = s.z;
            else if (s.afail == 3) color = (color & 0xff000000u) | (s.color & 0xffffffu);
        }
        const auto index = y * w + x;
        const std::array expected{color, depth, std::bit_cast<unsigned>(float(std::min(depth, 0xffffffu)) / 16777216.f)};
        for (unsigned plane = 0; plane < planes.size(); ++plane) {
            const auto pixel = actual[plane * w * h + index];
            if (pixel != expected[plane]) {
                std::cerr << "pixel " << x << ',' << y << " plane " << plane << " got 0x" << std::hex << pixel
                          << " expected 0x" << expected[plane] << '\n';
                throw std::runtime_error("native AFAIL differs from pixel oracle");
            }
        }
    }
    std::ofstream file(output, std::ios::binary);
    file.write(reinterpret_cast<const char *>(actual.data()), sizeof actual);
    file.close();
    need(bool(file), "write three-plane result for bitwise A/B");
    std::cout << "PASS AFAIL1/2/3: " << stamps.size() - 1 << " ordered triangles at " << expected_draws
              << " draw calls each; all " << w * h << " RGBA8, R32Uint and Depth32Float pixels match oracle\n";
}
}
}

#ifndef AT1_NATIVE_AFAIL_HELPERS
int main(int argc, char **argv) try {
    if (argc != 3) throw std::runtime_error("usage: native-afail OUTPUT DRAW_CALLS_PER_SHAPE");
    ps2::gs::gpu::run_afail(argv[1], std::stoul(argv[2]));
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
#endif
