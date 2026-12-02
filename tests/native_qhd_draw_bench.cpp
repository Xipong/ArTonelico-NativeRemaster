// Offscreen component only: include the production TU to access its device and
// the attachment/seal seam without adding a benchmark API to the runtime.
#include "render/gpu/gpu.cpp"

#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace ps2::renderer {
std::uint32_t g_setup_generation{};
at1::hud_source::TextureSource benchmark_texture;
std::uint64_t input_source_frame() noexcept { return frame_count()+1; }
bool world_publication_waiting() noexcept {return false;}
at1::hud_source::TextureSource source_texture(unsigned) {return benchmark_texture;}
std::array<scene_source::ImageSource,6> source_texture_mips(unsigned) {return {};}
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
    benchmark_texture={c.tex0,texture?scene_source::ImageSource{at1_tim2_transfer::kNativeSourceBit|texture,0,0}:scene_source::ImageSource{}, {}};
    ++g_setup_generation;
    draw(state, vertices.data(), vertices.size());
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
    At1HalQueueWorkDoneStatus status{};
    bool done = false;
    struct Wait { At1HalQueueWorkDoneStatus &status; bool &done; } wait{status, done};
    auto info = AT1_HAL_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    info.userdata1 = &wait;
    info.callback = [](At1HalQueueWorkDoneStatus s, At1HalStringView, void *opaque) {
        auto &state = *static_cast<Wait *>(opaque);
        state.status = s;
        state.done = true;
    };
    at1HalQueueOnSubmittedWorkDone(g_queue, info);
    at1HalDevicePoll(g_device, true, nullptr);
    wait_until(done);
    need(status == At1HalQueueWorkDoneStatus_Success, "queue completion failed");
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
    return seal;
}

std::uint64_t verify(const hw::SceneTexture &seal, U phase) {
    auto bd = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    bd.size = std::uint64_t(qhd_w) * qhd_h * 4;
    bd.usage = At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead;
    auto buf = at1HalDeviceCreateBuffer(g_device, &bd);
    auto enc = at1HalBeginEncoding(g_device, nullptr);
    auto src = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
    src.texture = seal.color;
    auto dst = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = buf;
    dst.layout.bytesPerRow = qhd_w * 4;
    dst.layout.rowsPerImage = qhd_h;
    const At1HalExtent3D size{qhd_w, qhd_h, 1};
    at1HalEncoderCopyTextureToBuffer(enc, &src, &dst, &size);
    auto cmd = at1HalEncoderFinish(enc, nullptr);
    at1HalSubmit(g_queue, 1, &cmd);
    at1HalCommandBufferRelease(cmd);
    at1HalEncoderRelease(enc);
    At1HalMapAsyncStatus status{};
    auto info = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    info.userdata1 = &status;
    info.callback = [](At1HalMapAsyncStatus s, At1HalStringView, void *out) { *static_cast<At1HalMapAsyncStatus *>(out) = s; };
    at1HalBufferMapAsync(buf, At1HalMapMode_Read, 0, bd.size, info);
    at1HalDevicePoll(g_device, true, nullptr);
    while (!status) at1HalDevicePoll(g_device, true, nullptr);
    need(status == At1HalMapAsyncStatus_Success, "texture map failed");
    const auto *bytes = static_cast<const std::uint8_t *>(at1HalBufferGetConstMappedRange(buf, 0, bd.size));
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
    at1HalBufferUnmap(buf);
    at1HalBufferRelease(buf);
    return hash;
}

U count(const char *arg) {
    const std::string_view raw(arg);
    U value{};
    const auto [end, err] = std::from_chars(raw.data(), raw.data() + raw.size(), value);
    need(err == std::errc{} && end == raw.data() + raw.size() && value > 0 && value <= 4096, "invalid count");
    return value;
}

void prove_adapter(std::string_view backend) {
    auto info = AT1_HAL_ADAPTER_INFO_INIT;
    need(at1HalAdapterGetInfo(g_adapter, &info) == At1HalStatus_Success, "adapter query failed");
    const auto sv = [](At1HalStringView s) { return s.data ? std::string_view(s.data, s.length) : std::string_view(""); };
    std::printf("ADAPTER vendor=%04x device=%04x type=%d backend=%d hal_abi=%u name=%.*s driver=%.*s\n",
                info.vendorID, info.deviceID, info.adapterType, info.backendType, at1HalAbiVersion(),
                int(sv(info.device).size()), sv(info.device).data(), int(sv(info.description).size()), sv(info.description).data());
    std::fflush(stdout);
    need(at1HalAbiVersion() == 2, "expected project direct HAL implementation");
    need(info.backendType == (backend == "dx12" ? At1HalBackendType_D3D12 : At1HalBackendType_Vulkan),
         "wrong adapter backend");
#ifdef _WIN32
    need(info.vendorID == 0x1002 && info.deviceID == 0x73bf && info.adapterType == At1HalAdapterType_DiscreteGPU &&
         sv(info.device).find("RX 6800 XT") != std::string_view::npos, "expected physical RX 6800 XT");
#endif
    at1HalAdapterInfoFreeMembers(info);
    need(!g_surface && g_scale == 1, "surface or noncanonical GS scale");
}
} // namespace

// Fixture host boundaries use this without running the scheduler.
std::uint64_t benchmark_source_id = 0;

int main(int argc, char **argv) try {
    need(argc == 5, "expected backend workload warmup_batches timed_batches");
    const std::string_view backend(argv[1]), workload(argv[2]);
    need(backend == "vulkan" || backend == "dx12", "invalid backend");
    need(workload == "resident" || workload == "stream", "invalid workload");
    const auto warmup = count(argv[3]), samples = count(argv[4]);
    const bool stream = workload == "stream";
    need(init(Mode::primary, nullptr), "headless GPU init failed");
    prove_adapter(backend);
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
    const auto render = [&](U phase) { seal = frame(phase, stream, ++benchmark_source_id); };
    // Preflight boundary/texture oracle; then warm all eight input phases.
    render(0);
    fence();
    const auto before = verify(seal, 0);
    for (U sample = 0; sample < warmup; ++sample) {
        for (U phase = 0; phase < batch_size; ++phase) render(phase);
        fence();
    }
    using Dur = std::chrono::duration<double, std::milli>;
    std::vector<std::array<double, 2>> times(samples);
    for (auto &sample : times) {
        const auto start = Clock::now();
        for (U phase = 0; phase < batch_size; ++phase) render(phase);
        const auto submitted = Clock::now();
        fence();
        const auto completed = Clock::now();
        sample = {Dur(submitted - start).count(), Dur(completed - start).count()};
    }
    // No staging, mapping or printf in the timed loop. Compare a fresh phase
    // zero and also check the last phase that was actually timed.
    const auto last = verify(seal, batch_size - 1);
    render(0);
    fence();
    const auto after = verify(seal, 0);
    need(before == after, "phase zero changed after benchmark");
    std::printf("TEXTURE %ux%u warmup=%u batch=%u samples=%u workload=%s hash0=%016llx hash7=%016llx\n",
                qhd_w, qhd_h, warmup, batch_size, samples, argv[2], (unsigned long long)after, (unsigned long long)last);
    for (const auto &sample : times) std::printf("SAMPLE %.6f %.6f\n", sample[0], sample[1]);
    return 0;
} catch (const std::exception &e) {
    std::fprintf(stderr, "FAIL: %s\n", e.what());
    return 1;
}
