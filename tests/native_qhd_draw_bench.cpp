// Offscreen component only: include the production TU to access its device and
// the attachment/seal seam without adding a benchmark API to the runtime.
#include "render/gpu/gpu.cpp"

#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

namespace ps2::renderer {
std::uint32_t g_setup_generation{};
std::uint64_t render_source_frame() noexcept { return frame_count(); }
std::uint64_t input_source_frame() noexcept { return frame_count(); }
}

namespace {
using namespace ps2;
using namespace ps2::renderer;
using namespace ps2::renderer::gpu;
using U = std::uint32_t;
using Clock = std::chrono::steady_clock;
constexpr U qhd_w = 2560, qhd_h = 1440, gs_w = 640, gs_h = 448;
constexpr U tex_w = 64, tex_h = 64, first_texture = 1, texture_count = 8;
constexpr U background = 0xff182c41, check_a = 0xff9b6b33, check_b = 0xff26bd6d;
constexpr U batch_size = 8;

void need(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }

double thread_cpu_ms() {
#ifdef _WIN32
    FILETIME created,exited,kernel,user;
    need(GetThreadTimes(GetCurrentThread(),&created,&exited,&kernel,&user),"thread CPU clock");
    const auto ticks=[](FILETIME t){return (std::uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
    return double(ticks(kernel)+ticks(user))*0.0001;
#else
    timespec t{};
    need(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t)==0,"thread CPU clock");
    return t.tv_sec*1000.+t.tv_nsec*0.000001;
#endif
}

template <std::size_t N>
void primitive(U kind, const std::array<std::array<int, 2>, N> &positions, U color,
               U texture = 0, std::int64_t z = -1, bool blend = false) {
    State state{};
    state.prim = kind | (texture ? 0x110u : 0) | (blend ? 0x40u : 0);
    state.colclamp = 1;
    auto &c = state.ctx[0];
    c.frame = 10ull << 16;
    c.native_color=101;c.native_depth=103;c.native_width=gs_w;c.native_height=gs_h;
    c.zbuf = 168u | (z < 0 ? 1ull << 32 : 0);
    c.test = z < 0 ? 0 : z == 0 ? 0x30000u : 0x50000u; // ZTE | ALWAYS/GEQUAL
    if (blend) c.alpha = 0x68u | (64ull << 32); // Cd + Cs * 0.5 (exact destination)
    if (texture) {
        c.tex0 = (1ull << 14) | (6ull << 26) | (6ull << 30) |
                 (1ull << 34) | (1ull << 35); // PSMCT32 RGBA DECAL
    }
    constexpr int ox = 1728, oy = 1824;
    c.xyoffset = (ox * 16ull) | (oy * 16ull) << 32;
    c.scissor = std::uint64_t(gs_w - 1) << 16 | std::uint64_t(gs_h - 1) << 48;
    std::array<Vertex, N> vertices{};
    for (std::size_t i = 0; i < N; ++i) {
        auto &v = vertices[i];
        v.x = (ox + positions[i][0]) * 16;
        v.y = (oy + positions[i][1]) * 16;
        v.r = color; v.g = color >> 8; v.b = color >> 16; v.a = color >> 24;
        v.z = z < 0 ? 0 : static_cast<U>(z); v.q = 1;
        v.u = i == 1 ? tex_w * 16 - 8 : 8;
        v.v = i == N - 1 ? tex_h * 16 - 8 : 8;
    }
    const at1::hud_source::TextureSource sample{c.tex0,texture?scene_source::ImageSource{at1_tim2_transfer::kNativeSourceBit|texture,0,0}:scene_source::ImageSource{}, {}};
    ++g_setup_generation;
    draw(state, vertices.data(), vertices.size(), sample);
}

void rect(int x, int y, int w, int h, U color, U texture = 0, bool blend = false) {
    primitive(6, std::array{std::array{x,y}, std::array{x+w,y+h}}, color, texture, -1, blend);
}

// Publish the source value through the shipping immutable image registry.
void upload(U texture, const std::array<U, tex_w * tex_h> &pixels) {
    publish_image({{at1_tim2_transfer::kNativeSourceBit|texture,0,0},tex_w,tex_h,PSMCT32,
        {reinterpret_cast<const std::uint8_t *>(pixels.data()),sizeof pixels}});
}

const auto textures = [] {
    std::array<std::array<U, tex_w * tex_h>, texture_count> out{};
    for (U i = 0; i < texture_count; ++i) for (U y = 0; y < tex_h; ++y) for (U x = 0; x < tex_w; ++x)
        out[i][y * tex_w + x] = i == 0 ? check_a : i == 1 ? check_b :
            (0xff000000u | ((x * 9 + i * 29) & 255) | (((y * 11 + i * 7) & 255) << 8) |
             (((x * 3 + y * 5 + i * 17) & 255) << 16));
    return out;
}();

void fence() {
    post::drain();
    const auto producing=g_live_submissions.last;
    if(producing)need(at1VkDevicePoll(g_device,true,&producing),"submission completion failed");
}

hw::SceneTexture frame(U phase, bool stream, std::uint64_t id) {
    ps2::tail_trace::source_frame = id;
    if (stream) upload(first_texture + 4, textures[2 + (phase & 1)]);
    // Background, depth-tested textured triangles at overlapping depths,
    // sprites alternating material, and two fractional exact blend regions.
    primitive(6, std::array{std::array{-112,0}, std::array{752,int(gs_h)}}, background, 0, 0);
    for (int i = 0; i < 96; ++i) {
        const int x = (i * 43 + phase * 3) % 605 - 24;
        const int y = 54 + (i * 61 + phase * 5) % 250;
        const U tex = first_texture + 2 * (2 + (i / 4) % 6);
        primitive(3, std::array{std::array{x,y}, std::array{x+83,y+17}, std::array{x+31,y+67}},
                  0xff808080u, tex, 0x40000000 + (i % 5) * 0x01000000);
    }
    for (int i = 0; i < 24; ++i)
        rect(12 + i % 12 * 50, 315 + i / 12 * 41, 42, 33, 0xff808080u,
             first_texture + 2 * (2 + (i + phase) % 6));
    rect(120, 100, 168, 119, 0x7f603820u, 0, true);
    rect(275, 189, 127, 93, 0x60402818u, 0, true);
    // These boundary cells have an independent exact-color oracle; choose
    // colors from actual resident texture reads, not the vertices.
    rect(-96, 12, 64, 28, 0, first_texture + (phase & 1) * 2);
    rect(672, 12, 64, 28, 0, first_texture + ((phase + 1) & 1) * 2);
    flush_all();
    hw::SceneDisplay display{};display.color_resource=101;display.width=gs_w;display.height=gs_h;display.source_frame=id;
    const auto picture = hw::scene_picture(display, true);
    if (picture.width != qhd_w || picture.height != qhd_h || picture.triangles < 96 || picture.sprites < 24)
        std::fprintf(stderr, "native picture: %ux%u, triangles=%u sprites=%u (%s)\n", picture.width,
                     picture.height, picture.triangles, picture.sprites,
                     hw::scene_picture(display, true, true).reason);
    need(picture.width == qhd_w && picture.height == qhd_h && picture.triangles >= 96 && picture.sprites >= 24,
         "expected native QHD triangle/sprite attachment");
    hw::scene_position(static_cast<U>(g_commands.size()));
    auto seal = hw::scene_seal_texture();
    need(bool(seal) && seal.color && seal.width == qhd_w && seal.height == qhd_h, "invalid QHD texture seal");
    flush();
    // A sealed picture may still have deferred visual draws. Materialize this
    // frame even in the timed loop, where we do not copy pixels back to the CPU.
    need(bool(hw::scene_read_surface(display.color_resource)), "resolve QHD scene");
    submit();
    return seal;
}

std::uint64_t verify(const hw::SceneTexture &seal, U phase) {
    auto bd = AT1_VK_BUFFER_DESCRIPTOR_INIT;
    bd.size = std::uint64_t(qhd_w) * qhd_h * 4;
    bd.usage = At1VkBufferUsage_CopyDst;
    bd.memory = At1VkMemory_Readback;
    auto buf = at1VkDeviceCreateBuffer(g_device, &bd);
    auto enc = at1VkBeginEncoding(g_device);
    auto src = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    src.texture = seal.color;
    auto dst = AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = buf;
    dst.layout.bytesPerRow = qhd_w * 4;
    dst.layout.rowsPerImage = qhd_h;
    const At1VkExtent3D size{qhd_w, qhd_h, 1};
    at1VkEncoderCopyTextureToBuffer(enc, &src, &dst, &size);
    auto cmd = at1VkEncoderFinish(enc);
    const auto producing = at1VkSubmit(g_device, 1, &cmd);
    need(producing, "submit texture readback");
    at1VkCommandBufferRelease(cmd);
    at1VkEncoderRelease(enc);
    need(at1VkDevicePoll(g_device, true, &producing), "complete texture readback");
    need(at1VkBufferInvalidate(buf, 0, bd.size), "invalidate texture readback");
    const auto *bytes = static_cast<const std::uint8_t *>(at1VkBufferHostPointer(buf));
    need(bytes != nullptr, "missing texture map");
    const auto check = [&](U x, U y, U want) {
        const auto *p = bytes + (y * qhd_w + x) * 4;
        const U got = U(p[0]) | U(p[1]) << 8 | U(p[2]) << 16;
        if (got != (want & 0xffffffu)) {
            std::fprintf(stderr, "texture pixel (%u,%u) got %06x expected %06x\n", x, y, got, want & 0xffffffu);
            throw std::runtime_error("native texture oracle mismatch");
        }
    };
    check(qhd_w / 24, 64, phase & 1 ? check_b : check_a);
    check(qhd_w - qhd_w / 24, 64, phase & 1 ? check_a : check_b);
    check(qhd_w / 2, 64, background);
    std::uint64_t hash = 14695981039346656037ull;
    for (std::size_t i = 0; i < bd.size; ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
    at1VkBufferRelease(buf);
    return hash;
}

U count(const char *arg) {
    const std::string_view raw(arg);
    U value{};
    const auto [end, err] = std::from_chars(raw.data(), raw.data() + raw.size(), value);
    need(err == std::errc{} && end == raw.data() + raw.size() && value > 0 && value <= 4096, "invalid count");
    return value;
}

void prove_adapter() {
    auto info = AT1_VK_DEVICE_INFO_INIT;
    need(at1VkDeviceGetInfo(g_device, &info) == At1VkStatus_Success, "adapter query failed");
    const auto sv = [](At1VkStringView s) { return s.data ? std::string_view(s.data, s.length) : std::string_view(""); };
    std::printf("ADAPTER vendor=%04x device=%04x type=%d vulkan_api=%u name=%.*s driver=%.*s\n",
                info.vendorID, info.deviceID, info.deviceType, info.apiVersion,
                int(sv(info.device).size()), sv(info.device).data(), int(sv(info.description).size()), sv(info.description).data());
    std::fflush(stdout);
    const auto *requested = std::getenv("AT1_TEST_SOFTWARE_ADAPTER");
    if (requested && std::string_view(requested) == "1") {
        need(info.deviceType == At1VkDeviceType_CPU, "software benchmark requires a CPU Vulkan device");
    } else {
        need(info.deviceType == At1VkDeviceType_DiscreteGPU || info.deviceType == At1VkDeviceType_IntegratedGPU,
             "hardware benchmark requires a physical Vulkan GPU");
    }

    need(!g_surface && g_scale == 1, "surface or noncanonical GS scale");
}
} // namespace

// Fixture host boundaries use this without running the scheduler.
namespace fixture { extern std::uint64_t source_frame; }

int main(int argc, char **argv) try {
    need(argc == 4, "expected workload warmup_batches timed_batches");
    const std::string_view workload(argv[1]);
    need(workload == "resident" || workload == "stream", "invalid workload");
    const auto warmup = count(argv[2]), samples = count(argv[3]);
    const bool stream = workload == "stream";
    using Dur = std::chrono::duration<double, std::milli>;
    const auto init_begin = Clock::now();
    const auto init_cpu_begin = thread_cpu_ms();
    need(init(Mode::primary, nullptr), "headless GPU init failed");
    const auto init_end = Clock::now();
    const auto init_cpu = thread_cpu_ms() - init_cpu_begin;
    prove_adapter();
    native_scene_extent(qhd_w, qhd_h, gs_w, gs_h, true);
    hw::scene_surface_bindings({hw::SceneSurfaceBinding{101,103,PSMCT32,PSMZ32,gs_w,gs_h},
        hw::SceneSurfaceBinding{102,103,PSMCT32,PSMZ32,gs_w,gs_h}});
    for(auto color:{101u,102u}) {
        hw::SceneBatch target{};target.color_resource=color;target.depth_resource=103;
        target.width=gs_w;target.height=gs_h;
        target.color_format=PSMCT32;target.depth_format=PSMZ32;target.initialize_surfaces=true;
        hw::scene_display_target(target);
    }
    for (U i = 0; i < texture_count; ++i) upload(first_texture + 2 * i, textures[i]);
    wait_idle();
    hw::SceneTexture seal;
    const auto render = [&](U phase) { seal = frame(phase, stream, ++fixture::source_frame); };
    // Preflight boundary/texture oracle; then warm all eight input phases.
    render(0);
    fence();
    const auto first_frame_end = Clock::now();
    const auto before = verify(seal, 0);
    std::printf("STARTUP %.6f %.6f %.6f\n", Dur(init_end - init_begin).count(),
                init_cpu, Dur(first_frame_end - init_begin).count());
    for (U sample = 0; sample < warmup; ++sample) {
        for (U phase = 0; phase < batch_size; ++phase) render(phase);
        fence();
    }
    std::vector<std::array<double, 3>> times(samples);
    for (auto &sample : times) {
        const auto cpu = thread_cpu_ms();
        const auto start = Clock::now();
        for (U phase = 0; phase < batch_size; ++phase) render(phase);
        const auto submitted = Clock::now();
        const auto cpu_elapsed = thread_cpu_ms() - cpu;
        fence();
        const auto completed = Clock::now();
        sample = {Dur(submitted - start).count(), Dur(completed - start).count(), cpu_elapsed};
    }
    // No staging, mapping or printf in the timed loop. Compare a fresh phase
    // zero and also check the last phase that was actually timed.
    const auto last = verify(seal, batch_size - 1);
    render(0);
    fence();
    const auto after = verify(seal, 0);
    need(before == after, "phase zero changed after benchmark");
    std::printf("TEXTURE %ux%u warmup=%u batch=%u samples=%u workload=%s hash0=%016llx hash7=%016llx\n",
                qhd_w, qhd_h, warmup, batch_size, samples, argv[1], (unsigned long long)after, (unsigned long long)last);
    for (const auto &sample : times) std::printf("SAMPLE %.6f %.6f %.6f\n", sample[0], sample[1], sample[2]);
    return 0;
} catch (const std::exception &e) {
    std::fprintf(stderr, "FAIL: %s\n", e.what());
    return 1;
}
