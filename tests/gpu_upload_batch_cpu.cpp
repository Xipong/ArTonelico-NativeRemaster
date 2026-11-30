#include <deque>
// Actual production upload, cache ring, pre-op grouping, submit and download.
// Only the WebGPU C boundary is interpreted on the CPU; no graphics API opens.
#include "gs/gpu/gpu.cpp"
#ifdef AT1_HSE_SCENE_FIXTURE
#include "hse_scene_memory.inc" // unchanged physical address/texel helpers, no draw
#else
#include "gs/gs.cpp"
#endif
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>

struct WGPUBufferImpl {
    std::vector<std::uint8_t> bytes;
    std::uint8_t *external = nullptr;
    enum Map { unmapped, pending, mapped, failed } map = unmapped;
    int copy_submit = 0;
    std::uint8_t *data() { return external ? external : bytes.data(); }
};
struct WGPUBindGroupImpl { WGPUBuffer buffers[8] = {}; };
struct WGPUCommandEncoderImpl { std::vector<std::function<void()>> ops; bool compute_open = false; };
struct WGPUQuerySetImpl { std::uint32_t count; };
struct WGPUComputePassEncoderImpl {
    WGPUCommandEncoder encoder;
    WGPUBindGroup group = nullptr;
    WGPUComputePipeline pipeline = nullptr;
    std::uint32_t offset = 0;
};
struct WGPUCommandBufferImpl { std::vector<std::function<void()>> ops; };
struct WGPURenderPassEncoderImpl {
    WGPUCommandEncoder encoder;
    ps2::native_video::Rect rect{};
};

namespace fake {
// The GPU is free to schedule independent IMAGE records in a dispatch in any
// order. The planner scenario exercises a second legal order at this boundary.
bool reverse_upload_records = false;

using namespace ps2::gs;
using namespace ps2::gs::gpu;
int checks = 0, submits = 0, cache_writes = 0, uploads = 0, cluts = 0, copies = 0;
int blit_writes = 0;
std::uint32_t look = 0;
int resolves = 0, buffer_copies = 0, maps = 0, map_completions = 0, unmaps = 0, blocking_polls = 0;
bool defer_maps = false, null_range = false;
bool hold_fences = false, empty_on_wait = false;
unsigned observed_fence_budget = 2;
WGPUSubmissionIndex retired = 0;
std::vector<WGPUSubmissionIndex> oldest_waits;
std::function<void()> finish_hook;
std::function<void()> submit_hook, indexed_wait_hook;
thread_local bool refuse_finish{};
std::function<void()> scene_cut_hook, present_record_hook, scene_pending_hook;
std::function<void()> gpu_boundary_hook;
WGPUMapAsyncStatus next_map_status = WGPUMapAsyncStatus_Success;
struct MapRequest { WGPUBuffer buffer; WGPUBufferMapCallbackInfo callback; WGPUMapAsyncStatus status; };
struct BufferCopy { WGPUBuffer from, to; std::uint64_t offset, destination, bytes; int submit; };
std::vector<MapRequest> pending_maps;
std::vector<BufferCopy> copy_records;
std::vector<std::unique_ptr<WGPUQuerySetImpl>> owned_queries;
std::uint64_t cache_bytes = 0, arena_upload_bytes = 0;
std::vector<std::vector<std::uint32_t>> observed_cluts, scene_palettes;
std::vector<Pipeline> executed;
// Record native operations at the positions emitted by gpu.cpp. Execute
// the test observer only when the command buffer reaches QueueSubmit.
std::function<void(const hw::SceneBatch &)> scene_input_observer;
std::function<void()> scene_draw_observer;
std::function<void(bool)> scene_reset_observer;
struct SceneOp { unsigned at, slot; std::function<void()> observe; };
std::vector<SceneOp> scene_ops;
std::size_t scene_cursor = 0;
unsigned scene_at = 0;
bool observe_scene_palettes = false;
std::uint64_t test_motion_seal{};
bool scene_prepared = false, scene_closed = false, force_scene_chunk = false;
int scene_draws = 0, scene_encode_calls = 0;
std::bitset<512> native_dirty_pages, next_scene_dirty_pages;
struct Picture { ps2::native_video::Rect rect; std::uint32_t width, height; };
std::vector<Picture> pictures;
std::vector<std::pair<std::uint64_t, bool>> acknowledgements;
std::vector<std::unique_ptr<WGPUBufferImpl>> owned_buffers;
std::vector<std::unique_ptr<WGPUBindGroupImpl>> owned_groups;
void check(bool ok, const char *why) {
    std::atomic_ref(checks).fetch_add(1,std::memory_order_relaxed); // read only after post::drain()
    if (!ok) throw std::runtime_error(why);
}
void forbidden() { throw std::runtime_error("unrelated hardware/worker route was executed"); }
[[noreturn]] void unexpected_motion() noexcept {
    std::fputs("GPU upload batching CPU: unexpected native motion rendering\n", stderr);
    std::abort();
}
void gpu_boundary() { if (gpu_boundary_hook) gpu_boundary_hook(); }
WGPUBuffer buffer(std::size_t bytes) {
    auto b = std::make_unique<WGPUBufferImpl>(); b->bytes.resize(bytes);
    const auto ptr = b.get(); owned_buffers.push_back(std::move(b)); return ptr;
}
std::uint32_t bits(const std::uint8_t *data, std::size_t bit, std::uint32_t count) {
    std::uint32_t result = 0;
    for (std::uint32_t k = 0; k < count; ++k) result |= std::uint32_t((data[(bit + k) / 8] >> ((bit + k) % 8)) & 1u) << k;
    return result;
}
std::uint32_t word(WGPUBuffer b, std::size_t n) { std::uint32_t v; std::memcpy(&v, b->data() + n * 4, 4); return v; }
void put(WGPUBuffer b, std::size_t n, std::uint32_t value) { std::memcpy(b->data() + n * 4, &value, 4); }
void complete_maps() {
    auto requests = std::move(pending_maps);
    pending_maps.clear();
    for (const auto &r : requests) {
        r.buffer->map = r.status == WGPUMapAsyncStatus_Success ? WGPUBufferImpl::mapped : WGPUBufferImpl::failed;
        ++map_completions;
        r.callback.callback(r.status, {}, r.callback.userdata1, r.callback.userdata2);
    }
}
void compute(WGPUBindGroup group, WGPUComputePipeline pipeline, std::uint32_t offset, std::uint32_t x, std::uint32_t y) {
    const auto kind = static_cast<Pipeline>(reinterpret_cast<std::uintptr_t>(pipeline) - 1);
    const auto prm = [&](std::uint32_t n) { return word(group->buffers[2], offset / 4 + n); };
    WGPUBuffer data = group->buffers[3];
    executed.push_back(kind);
    check(pipeline && !native_command(kind), "native draw was dispatched as a transfer pipeline");
    if (kind == kResolve) {
        // Boundary interpreter of resolve's first-sample load, NOT GPU/WGSL validation.
        ++resolves;
        for (std::uint32_t k = 0; k < x * y * 64 && prm(0) + k < kMemorySize / 4; ++k)
            put(group->buffers[5], prm(0) + k, word(group->buffers[0], (prm(0) + k) * g_scale * g_scale));
    } else if (kind == kUpload) {
        ++uploads;
        for (std::uint32_t i = 0; i < prm(1); ++i) {
            const auto j = reverse_upload_records ? prm(1) - 1 - i : i;
            const std::uint32_t r = prm(0) + j * 12;
            const auto rec = [&](std::uint32_t n) { return word(data, r + n); };
            WGPUBuffer source = group->buffers[(rec(10) & 0x80000000u) ? 6 : 3];
            for (std::uint32_t k = 0; k < rec(7); ++k) {
                const auto value = bits(source->data() + rec(8) * 4, rec(9) + std::size_t(k) * (rec(10) & 255u), rec(10) & 255u);
                const auto p = rec(6) + k;
                write_pixel(rec(2), rec(0), rec(1), (rec(3) + p % rec(5)) & 2047u, (rec(4) + p / rec(5)) & 2047u, value);
            }
        }
    } else if (kind == kLoadClut) {
        ++cluts;
        WGPUBuffer clut = group->buffers[4];
        for (std::uint32_t j = 0; j < prm(1); ++j) {
            const auto r = prm(0) + j * 12;
            const auto rec = [&](std::uint32_t n) { return word(data, r + n); };
            const std::uint32_t from = rec(0) * 512, to = rec(1) * 512;
            for (std::uint32_t k = 0; k < 512; ++k) put(clut, to + k, word(clut, from + k));
            const bool eight = rec(6) != 0, csm = rec(4) != 0;
            for (std::uint32_t k = 0; k < (eight ? 256u : 16u); ++k) {
                const std::uint32_t jx = eight ? (k & ~0x18u) | ((k & 8u) << 1) | ((k & 16u) >> 1) : k;
                const auto x = csm ? rec(8) * 16 + k : eight ? jx & 15u : k & 7u;
                const auto y = csm ? rec(9) : eight ? jx >> 4 : k >> 3;
                const auto slot = csm ? (rec(5) * 16 + k) & 511u : eight ? k : (rec(5) & 15u) * 16 + k;
                put(clut, to + slot, read_pixel(rec(3), rec(2), csm ? rec(7) : 1, x, y));
            }
            std::vector<std::uint32_t> snapshot(512);
            for (std::uint32_t k = 0; k < 512; ++k) snapshot[k] = word(clut, to + k);
            observed_cluts.push_back(std::move(snapshot));
        }
    } else if (kind == kCopyRead || kind == kCopyWrite) {
        ++copies;
        for (std::uint32_t k = 0; k < prm(5) * prm(6); ++k) {
            if (kind == kCopyRead) put(group->buffers[5], k, read_pixel(prm(2), prm(0), prm(1), prm(3) + k % prm(5), prm(4) + k / prm(5)));
            else write_pixel(prm(2), prm(0), prm(1), prm(3) + k % prm(5), prm(4) + k / prm(5), word(group->buffers[5], k));
        }
    } else if (kind != kDisplay) forbidden(); // aspect fixture records display params, not shader pixel math
}
void init() {
    ps2::gs::build_tables();
    swizzle_tables(g_swizzle);
    g_video_limits.maxStorageBufferBindingSize = 512ull << 20;
    g_video_limits.maxBufferSize = 1ull << 30;
    g_vram = buffer(kMemorySize); g_vram->external = ps2::gs::memory();
    g_readback = buffer(kMemorySize); g_scratch = buffer(kMemorySize);
    g_clut = buffer(kClutSlots * kClutEntries * 4);
    g_cache = buffer(kCacheWords * 4); g_cache_copy.resize(kCacheWords);
    g_params_size = 1 << 20; g_params = buffer(g_params_size);
    g_data_size = 8 << 20; g_data = buffer(g_data_size);
    g_blit_params = buffer(32);
    g_group = make_group(g_params, g_data);
    for (int k = 0; k < kPipelines; ++k)
        if (!native_command(static_cast<Pipeline>(k)))
            g_pipelines[k] = reinterpret_cast<WGPUComputePipeline>(std::uintptr_t(k + 1));
    reset_source_writes();
}
void finish() { flush_all(); submit(); post::drain(); }
State state(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h) {
    State s{};
    s.bitbltbuf = std::uint64_t(bp) << 32 | std::uint64_t(bw) << 48 | std::uint64_t(psm) << 56;
    s.trxpos = std::uint64_t(x) << 32 | std::uint64_t(y) << 48;
    s.trxreg = w | std::uint64_t(h) << 32;
    return s;
}
void rendered_pages() {
    // DBP/TBP are 256-byte blocks, while the rendered-source map uses pages.
    // A local copy at DBP=1 straddles two physical pages even at a 64x32 extent.
    for (const auto bp : {1u, 16383u}) {
        std::fill(std::begin(g_rendered), std::end(g_rendered), false);
        local_copy(state(PSMCT32, bp, 1, 0, 0, 64, 32));
        const auto first = (bp * 256u) >> 13;
        const auto last = (first + 1) & 511u;
        check(g_rendered[first] && g_rendered[last], "local copy missed its final physical page");
        const auto footprint = pages(bp, 1, PSMCT32, 0, 0, 63, 31);
        g_rendered[first] = false;
        check(rendered(footprint), "texture footprint missed its rendered tail page");
        check(!rendered({std::uint64_t(last + 1u) * 8192, std::uint64_t(last + 2u) * 8192}),
              "unrelated page inherited a rendered-source flag");
        finish();
    }
    check(!rendered({8192, 8192}) && !rendered({8192, 4096}), "empty rendered range was read");
}
std::vector<std::uint8_t> bytes(std::size_t n, std::uint32_t seed) {
    std::vector<std::uint8_t> out(n);
    for (auto &b : out) { seed = seed * 1664525u + 1013904223u; b = static_cast<std::uint8_t>(seed >> 24); }
    return out;
}
void feed(const State &s, const std::vector<std::uint8_t> &b, bool split = false) {
    image_begin(s);
    if (split) { image_data(b.data(), 1); image_data(b.data() + 1, b.size() - 1); }
    else image_data(b.data(), b.size());
}
void transfer_shadow(bool copy) {
    // Exercise the production transfer boundary and both independent CPU
    // witnesses. The fake GPU deliberately chooses one serial write order;
    // that choice cannot certify a real unordered, self-aliasing dispatch.
    g_hd.enable_original_tracking(true);
    g_battle_probe.enable_original_tracking(true);
    constexpr unsigned destination = 256, source = 2048, unrelated = 3072, palette = 1024;
    at1::hd::Request color;
    color.tex0 = destination | (1ull<<14) | (6ull<<26) | (6ull<<30);
    auto high = color;
    high.tex0 |= (std::uint64_t(PSMT8H)<<20) | (std::uint64_t(palette)<<37);
    auto separate = color;
    separate.tex0 = (separate.tex0&~16383ull) | unrelated;
    const auto original = bytes(64*64*4,71);
    feed(state(PSMCT32,unrelated,1,0,0,64,64),original);
    feed(state(PSMCT32,palette,1,0,0,16,16),bytes(16*16*4,93));
    load_clut(high.tex0,0);
    high.slot = g_clut_slot;
    finish();
    auto low = color;
    low.tex0 |= std::uint64_t(PSMCT24)<<20;
    low.texa = 0x80;
    auto lower = high, upper = high;
    lower.tex0 = (lower.tex0&~(63ull<<20)) | (std::uint64_t(PSMT4HL)<<20);
    upper.tex0 = (upper.tex0&~(63ull<<20)) | (std::uint64_t(PSMT4HH)<<20);
    const std::array views{color,low,high,lower,upper};
    struct TransferFormat { unsigned psm; std::array<bool,5> preserved; };
    // Columns: full word, low24, high8, high-low nibble, high-high nibble.
    // Each row states which independent texture views the writer cannot alter.
    constexpr std::array formats{
        TransferFormat{PSMCT24,{false,false,true,true,true}},
        TransferFormat{PSMCT32,{false,false,false,false,false}},
        TransferFormat{PSMT8H,{false,true,false,false,false}},
        TransferFormat{PSMT4HL,{false,true,false,false,true}},
        TransferFormat{PSMT4HH,{false,true,false,true,false}},
    };
    const std::array consumers{&g_hd,&g_battle_probe};
    const auto ready = [&](auto *consumer,const auto &request) {
        auto snapshot = consumer->snapshot(request);
        check(bool(snapshot),"unambiguous upload did not establish texture evidence");
        return snapshot->pixels;
    };
    const auto untouched = ready(&g_hd,separate);
    // Narrow writes must preserve every untouched byte/nibble, while a
    // whole-word write must invalidate all views. Check with and without the
    // native scene route: the source-memory transfer authority is identical in both.
    for (const bool scene : {false,true}) for (const auto &[psm,preserved] : formats) {
        for (const bool wraps : {false,true}) {
            feed(state(PSMCT32,destination,1,0,0,64,64),original);
            if (copy) feed(state(PSMCT32,source,2,0,0,128,64),bytes(128*64*4,121));
            finish();
            std::array<std::vector<std::uint32_t>,views.size()> before;
            for (unsigned i=0;i<views.size();++i) {
                before[i]=ready(&g_hd,views[i]);
                check(ready(&g_battle_probe,views[i])==before[i],"texture witnesses disagree before transfer");
            }
            // X beyond the declared pitch aliases rows; crossing Y=2048
            // wraps into the first row. Neither permits a serial CPU witness.
            const unsigned width=wraps?8:128, height=wraps?16:64, y=wraps?2040:0;
            auto transfer=state(psm,destination,1,0,y,width,height);
            g_pc_scene=scene;
            if (copy) {
                transfer.bitbltbuf |= source | (2ull<<16) | (std::uint64_t(psm)<<24);
                ps2::gs::gpu::local_copy(transfer);
            } else feed(transfer,bytes(std::size_t(width)*height*ps2::gs::gpu::bits_per_pixel(psm)/8,155));
            g_pc_scene=false;
            for (auto *consumer : consumers) {
                for (unsigned i=0;i<views.size();++i) {
                    at1::hd::SnapshotStatus status{};
                    if (preserved[i]) check(ready(consumer,views[i])==before[i],"transfer discarded untouched bitplanes");
                    else check(!consumer->snapshot(views[i],&status) && status==at1::hd::SnapshotStatus::unknown_texel,
                               copy?"ambiguous local copy certified a texture":"ambiguous IMAGE certified a texture");
                }
                check(ready(consumer,separate)==untouched,"transfer invalidated unrelated texture pages");
            }
            finish();
            feed(state(PSMCT32,destination,1,0,0,64,64),original);
            finish();
            for (auto *consumer : consumers) {
                const auto restored=ready(consumer,color);
                check(restored.size()*4==original.size() &&
                      std::memcmp(restored.data(),original.data(),original.size())==0,
                      "unambiguous re-upload failed to restore exact texture evidence");
            }
        }
    }
    if (copy) {
        // Ordinary overlapping source/destination rectangles are safe: the
        // real copy takes a complete source snapshot before writing it back.
        auto transfer=state(PSMCT32,destination,1,16,16,32,32);
        transfer.bitbltbuf |= destination | (1ull<<16);
        ps2::gs::gpu::local_copy(transfer);
        finish();
        auto expected=original;
        for (unsigned y=0;y<32;++y)
            std::memcpy(expected.data()+((y+16)*64+16)*4,original.data()+y*64*4,32*4);
        for (auto *consumer : consumers) {
            const auto actual=ready(consumer,color);
            check(std::memcmp(actual.data(),expected.data(),expected.size())==0,
                  "safe overlapping local copy lost its complete source witness");
        }
    }
}
void reference(const State &s, const std::vector<std::uint8_t> &b) {
    const auto psm = std::uint32_t(s.bitbltbuf >> 56), w = std::uint32_t(s.trxreg), h = std::uint32_t(s.trxreg >> 32);
    const auto bpp = ps2::gs::gpu::bits_per_pixel(psm);
    for (std::uint32_t k = 0; k < w * h; ++k)
        write_pixel(psm, std::uint32_t(s.bitbltbuf >> 32) & 16383u, std::uint32_t(s.bitbltbuf >> 48) & 63u,
                    (std::uint32_t(s.trxpos >> 32) + k % w) & 2047u, (std::uint32_t(s.trxpos >> 48) + k / w) & 2047u,
                    bits(b.data(), std::size_t(k) * bpp, bpp));
}
std::vector<std::uint8_t> snapshot() { return {ps2::gs::memory(), ps2::gs::memory() + kMemorySize}; }
void physical_wrap_shadow() {
    g_hd.enable_original_tracking(true);
    g_battle_probe.enable_original_tracking(true);
    constexpr unsigned destination=16383, width=64, height=64;
    at1::hd::Request color;
    color.tex0=destination | (1ull<<14) | (6ull<<26) | (6ull<<30);
    const auto seed=bytes(width*height*4,47);
    const std::array consumers{&g_hd,&g_battle_probe};
    for (const bool scene : {false,true}) {
        for (const auto psm : {PSMCT32,PSMCT24,PSMCT16,PSMCT16S,PSMT8,PSMT4,PSMT8H,PSMT4HL,PSMT4HH}) {
            feed(state(PSMCT32,destination,1,0,0,width,height),seed);
            finish();
            g_pc_scene=scene;
            feed(state(psm,destination,1,0,0,width,height),
                 bytes(std::size_t(width)*height*ps2::gs::gpu::bits_per_pixel(psm)/8,psm+131));
            g_pc_scene=false;
            finish();
            for (auto *consumer : consumers) {
                const auto observed=consumer->snapshot(color);
                check(bool(observed),"one-to-one physical wrap discarded texture evidence");
                for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
                    check(observed->pixels[y*width+x]==read_pixel(PSMCT32,destination,1,x,y),
                          "wrapped texture evidence disagrees with executed bitplane writes");
            }
        }
        // Coordinates stay within pitch and 2048, but this one dispatch writes
        // more than 4 MiB. Different texels now share physical destinations;
        // the fake GPU's serial order must not certify either CPU witness.
        g_pc_scene=scene;
        feed(state(PSMCT32,0,32,0,0,2048,544),bytes(2048u*544*4,193));
        g_pc_scene=false;
        for (auto *consumer : consumers) {
            at1::hd::SnapshotStatus status{};
            check(!consumer->snapshot(color,&status) && status==at1::hd::SnapshotStatus::unknown_texel,
                  "multi-wrap IMAGE certified a serial texture witness");
        }
        finish();
    }
}
void rendered_page_provenance() {
    // A GS texture base is aligned to 256 bytes, not necessarily to an 8-KiB
    // physical page. Derive the touched pages from actual swizzled texels.
    for (const auto psm : {PSMCT32, PSMCT16, PSMCT16S, PSMT8, PSMT4, PSMZ32, PSMZ16, PSMZ16S})
        for (const unsigned bp : {0u, 1u, 31u, 32u, 16352u, 16383u}) {
            unsigned width, height;
            page_size(psm, width, height);
            const auto bw = width / 64;
            std::array<bool, 512> touched{};
            for (unsigned y = 0; y < height; ++y)
                for (unsigned x = 0; x < width; ++x)
                    touched[hd_locate(psm, bp, bw, x, y).word / 2048] = true;
            const auto range = pages(bp, bw, psm, 0, 0, width - 1, height - 1);
            std::fill(std::begin(g_rendered), std::end(g_rendered), false);
            mark_rendered(range);
            check(std::equal(std::begin(g_rendered), std::end(g_rendered), touched.begin()),
                  "rendered source lost the final unaligned or wrapped physical page");
            // A reader of this texture can depend on either physical page,
            // including only the page that follows its unaligned base.
            std::fill(std::begin(g_rendered), std::end(g_rendered), false);
            for (unsigned page = 0; page < touched.size(); ++page) {
                g_rendered[page] = true;
                check(rendered(range) == touched[page], "rendered texture query missed a physical page");
                g_rendered[page] = false;
            }
            // A complete host upload replaces every subpixel of these words.
            // The untouched neighbouring pages must keep their provenance.
            std::fill(std::begin(g_rendered), std::end(g_rendered), true);
            feed(state(psm, bp, bw, 0, 0, width, height),
                 bytes(std::size_t(width) * height * ps2::gs::gpu::bits_per_pixel(psm) / 8, bp + psm + 1));
            finish();
            for (unsigned page = 0; page < touched.size(); ++page)
                check(g_rendered[page] == !touched[page], "completed upload kept stale rendered-page provenance");
            // Small uploads cannot clear the other half of an unaligned
            // logical page; coordinate wrap must not clear a different bank.
            for (const unsigned start : {0u, 24u, 2040u}) {
                touched.fill(false);
                for (unsigned y = 0; y < 16; ++y)
                    for (unsigned x = 0; x < 16; ++x)
                        touched[hd_locate(psm, bp, bw, (start + x) & 2047u, (start + y) & 2047u).word / 2048] = true;
                std::fill(std::begin(g_rendered), std::end(g_rendered), true);
                feed(state(psm, bp, bw, start, start, 16, 16),
                     bytes(16 * 16 * ps2::gs::gpu::bits_per_pixel(psm) / 8, bp + psm + start + 1));
                finish();
                for (unsigned page = 0; page < touched.size(); ++page)
                    check(g_rendered[page] == !touched[page], "partial or wrapped upload cleared an untouched physical page");
            }
        }
    std::fill(std::begin(g_rendered), std::end(g_rendered), false);
    for (const Range empty : {Range{}, Range{8193, 8193}, Range{8194, 8193}}) {
        mark_rendered(empty);
        check(!rendered(empty), "empty physical range was treated as rendered");
    }
    check(std::none_of(std::begin(g_rendered), std::end(g_rendered), [](bool value) { return value; }),
          "empty physical range changed page provenance");
    mark_rendered({kMemorySize - 256, 2 * kMemorySize + 256});
    check(std::all_of(std::begin(g_rendered), std::end(g_rendered), [](bool value) { return value; }),
          "multi-wrap range failed to mark the complete physical memory");
}
void bulk() {
    constexpr int count = 1120;
    std::vector<State> states;
    std::vector<std::vector<std::uint8_t>> data;
    for (int i = 0; i < count; ++i) {
        states.push_back(state(PSMCT32, 0, 8, (i % 32) * 16, (i / 32) * 16, 16, 16));
        data.push_back(bytes(1024, i + 1));
        reference(states.back(), data.back());
    }
    const auto expected = snapshot();
    std::memset(ps2::gs::memory(), 0, kMemorySize);
    for (int pass = 0; pass < 3; ++pass) {
        const auto before = submits, writes_before = cache_writes, dispatch_before = uploads;
        for (int i = 0; i < count; ++i) feed(states[i], data[i]);
        finish();
        check(snapshot() == expected, "bulk VRAM differs from ordered software writes");
        std::printf("bulk pass=%d mode=%d uploads=%d submits=%d cache-writes=%d cache-bytes=%llu ring=%zu\n", pass, post::mode(), uploads - dispatch_before,
                    submits - before, cache_writes - writes_before, static_cast<unsigned long long>(cache_bytes), g_cache_ring.size());
        check(submits - before == 1, "non-overlapping small cache allocations forced per-upload submits");
        check(uploads - dispatch_before == 1, "non-overlapping upload records were not grouped into one dispatch");
        check(cache_writes - writes_before == (pass == 1 ? 1 : 0), "adjacent cache inserts were not combined into one bounded write");
        if (pass) check(g_cache_ring.size() == count, "cache lost disjoint entries behind its allocation head");
    }
}
void resident_images() {
    g_pc_scene=true;
    const auto target=state(PSMCT32,128,1,0,0,16,16);
    const auto payload=bytes(1024,82);
    reference(target,payload);
    const auto expected=snapshot();
    std::memset(ps2::gs::memory(),0,kMemorySize);
    feed(target,payload);finish();
    check(snapshot()==expected,"resident texture cold upload differs");
    const auto cold_uploads=uploads,cold_writes=cache_writes;
    for (unsigned frame=0;frame<32;++frame) { feed(target,payload);finish(); }
    check(uploads==cold_uploads && cache_writes==cold_writes,
          "unchanged resident texture submitted another transfer");
    check(snapshot()==expected,"unchanged texture changed resident pixels");
    // Source tracking may start after the image became resident. Its new
    // CPU witness must receive the payload even when physical VRAM did not
    // change; the next identical source is resident again.
    g_battle_probe.enable_original_tracking(true);
    feed(target,payload);finish();
    check(uploads==cold_uploads+1,"late source tracking did not receive resident image");
    feed(target,payload);finish();
    check(uploads==cold_uploads+1,"valid source witness forced another upload");
    g_battle_probe.reset();
    feed(target,payload);finish();
    check(uploads==cold_uploads+2,"reset source witness reused stale image ownership");
    // Actual intervening IMAGE writes revoke the destination even when the
    // original source payload remains byte-identical and resident.
    feed(target,bytes(1024,83));finish();
    const auto changed=uploads;
    feed(target,payload);finish();
    check(uploads==changed+1 && snapshot()==expected,"dirty texture destination was incorrectly reused");
    const auto restored=uploads;
    feed(target,payload);finish();
    check(uploads==restored,"restored texture was not resident");
    reset_source_writes();
    feed(target,payload);finish();
    check(uploads==restored+1,"reset reused an expired texture destination");
}
void ring() {
    // Prime variable-sized entries, then cross both the physical end and old entries.
    // Cache hashes are deliberately identical: byte comparisons must still decide hits.
    std::vector<std::vector<std::uint8_t>> values;
    std::vector<std::uint32_t> offsets;
    for (int i = 0; i < 5; ++i) {
        values.push_back(bytes((700000u + i * 170000u) & ~3u, 200 + i));
        std::uint32_t at = 0;
        check(cache_insert(7, values.back().data(), values.back().size(), at), "disjoint variable-sized cache entry refused");
        offsets.push_back(at);
    }
    // No valid allocation can evict a current-serial entry or modify its bytes.
    auto large = bytes(4u << 20, 333);
    std::uint32_t at = 0;
    bool refused = false;
    for (int i = 0; i < 5; ++i) if (!cache_insert(7, large.data(), large.size() - 4, at)) { refused = true; break; }
    check(refused, "full ring overwrote a current-serial reader");
    for (std::size_t i = 0; i < values.size(); ++i)
        check(std::memcmp(g_cache_copy.data() + offsets[i], values[i].data(), values[i].size()) == 0, "failed ring allocation changed pinned contents");
    // A real submit flushes pending writes and advances the pin epoch.
    g_commands.push_back({kUpload, 1, 1, push_params({0, 0, 0})}); submit(); post::drain();
    for (int i = 0; i < 9; ++i) {
        auto v = bytes(2u << 20, 400 + i);
        check(cache_insert(7, v.data(), v.size(), at), "old ring entries could not be retired after submit");
        std::uint32_t found = 0;
        check(cache_find(7, v.data(), v.size(), found) && found == at, "byte-exact cache lookup failed at wrap");
        auto collision = v; collision[0] ^= 1;
        check(!cache_find(7, collision.data(), collision.size(), found), "cache hash collision bypassed byte comparison");
        check(std::memcmp(g_cache_copy.data() + at, v.data(), v.size()) == 0, "ring payload changed");
        g_commands.push_back({kUpload, 1, 1, push_params({0, 0, 0})}); submit(); post::drain();
        check(std::memcmp(g_cache->data() + at * 4, v.data(), v.size()) == 0, "dirty cache span was not uploaded before submit");
    }
    auto too_big = bytes((4u << 20) + 4, 888);
    check(!cache_insert(7, too_big.data(), too_big.size(), at), "oversize entry should use the arena path");
    // A fresh sequence with two dirty spans in ONE submit, not a full-ring write.
    g_cache_ring.clear(); g_cache_index.clear(); g_cache_head = 0;
    for (int i = 0; i < 3; ++i) {
        check(cache_insert(7, large.data(), large.size() - 4, at), "ring setup insert failed");
    }
    g_commands.push_back({kUpload, 1, 1, push_params({0, 0, 0})}); submit(); post::drain();
    const auto before = cache_writes; const auto bytes_before = cache_bytes;
    auto tail = bytes(2u << 20, 901), front = bytes((4u << 20) - 4, 902);
    std::uint32_t tail_at = 0, front_at = 0;
    check(cache_insert(7, tail.data(), tail.size(), tail_at), "tail insert failed");
    check(cache_insert(7, front.data(), front.size(), front_at) && front_at == 0, "wrap did not retire old intersecting entries");
    g_commands.push_back({kUpload, 1, 1, push_params({0, 0, 0})}); submit(); post::drain();
    check(cache_writes - before == 2, "wrapped insert run did not use exactly two bounded writes");
    check(cache_bytes - bytes_before == tail.size() + front.size() + 8, "wrap uploaded unrelated cache contents");
    check(std::memcmp(g_cache->data() + tail_at * 4, tail.data(), tail.size()) == 0 &&
          std::memcmp(g_cache->data(), front.data(), front.size()) == 0, "wrapped cache writes changed payload bytes");
    std::printf("ring submits=%d cache-writes=%d (variable sizes, wrap, pins, hash collisions)\n", submits, cache_writes);
}
void ordering() {
    const auto a = bytes(1024, 100), b = bytes(768, 101), c = bytes(513, 102), d = bytes(1024, 103);
    const auto sa = state(PSMCT32, 128, 1, 0, 0, 16, 16);
    const auto sb = state(PSMCT24, 128, 1, 0, 0, 16, 16); // different layout, same words/alpha preserved
    const auto sc = state(PSMT4, 128, 2, 0, 0, 57, 18); // odd rows/nibbles, aliases the colour upload
    const auto sd = state(PSMCT32, 256, 1, 0, 0, 16, 16);
    for (int pass = 0; pass < 2; ++pass) {
        // Build an independent ordered software oracle including the CLUT's earlier view.
        std::memset(ps2::gs::memory(), 0, kMemorySize);
        reference(sa, a);
        std::vector<std::uint32_t> palette(16);
        for (std::uint32_t k = 0; k < 16; ++k) palette[k] = read_pixel(PSMCT32, 128, 1, k & 7u, k >> 3);
        reference(sb, b); reference(sc, c); reference(sd, d);
        for (std::uint32_t y = 0; y < 16; ++y)
            for (std::uint32_t x = 0; x < 16; ++x) write_pixel(PSMCT32, 384, 1, x, y, read_pixel(PSMCT32, 256, 1, x, y));
        const auto expected = snapshot();
        std::memset(ps2::gs::memory(), 0, kMemorySize);
        feed(sa, a);
        load_clut(std::uint64_t(PSMT4) << 20 | std::uint64_t(128) << 37, 0);
        feed(sb, b, true); feed(sc, c, true); feed(sd, d);
        State copy{};
        copy.bitbltbuf = 256u | std::uint64_t(1) << 16 | std::uint64_t(384) << 32 | std::uint64_t(1) << 48;
        copy.trxreg = 16u | std::uint64_t(16) << 32;
        local_copy(copy);
        // download() must flush both deferred cache data and partial IMAGE bytes
        // before the readback copy, with no separate fixture flush beforehand.
        std::vector<std::uint8_t> downloaded(kMemorySize, 0xCC);
        download(downloaded.data());
        check(downloaded == expected && snapshot() == expected, "alias/copy/readback order changed ordered VRAM writes");
        check(!observed_cluts.empty(), "palette load disappeared");
        for (std::uint32_t k = 0; k < 16; ++k) check(observed_cluts.back()[k] == palette[k], "CLUT saw a later aliased image instead of its earlier upload");
    }
    check(cache_writes > 0, "ordering fixture never exercised deferred cache writes");
    check(uploads >= 6 && copies == 4 && cluts == 2, "alias/CLUT/copy command boundaries were merged away");
    std::printf("ordering mode=%d submits=%d upload-dispatches=%d cluts=%d copies=%d cache-writes=%d (full VRAM exact)\n", post::mode(), submits, uploads, cluts, copies, cache_writes);
}
void wrapped_reader_order() {
    // This pending point samples physical word zero through a wrapped TBP.
    // The fake boundary observes ordering; it does not emulate native sampling.
    check(address32(16383, 1, 8, 0) == 0, "wrapped source fixture address changed");
    constexpr std::uint32_t earlier = 0x80112233, later = 0x80776655;
    write_pixel(PSMCT32, 0, 1, 0, 0, earlier);
    State s{};
    s.prim = 0x110; s.prmodecont = 1;
    s.ctx[0].frame = 4u | 1ull << 16;
    s.ctx[0].tex0 = 16383u | 1ull << 14 | 6ull << 26 | 5ull << 30;
    s.ctx[0].zbuf = 1ull << 32;
    auto &b = g_batch;
    std::uint32_t point[kPrimWords]{}; point[1] = 3;
    b.prims.append(point, kPrimWords);
    b.setups.resize(kSetupWords); make_setup(s, s.prim, b.setups.data());
    b.fbp = 128; b.fbw = 1; b.fpsm = PSMCT32;
    b.minx = b.maxx = b.miny = b.maxy = 0;
    g_batch_reads.push_back(region(16383, 1, PSMCT32, 0, 0, 63, 31));
    g_pc_scene = true;
    std::uint32_t observed = 0;
    scene_draw_observer = [&] { observed = read_pixel(PSMCT32, 16383, 1, 8, 0); };
    const auto payload = [](std::uint32_t value) {
        std::vector<std::uint8_t> out(4); std::memcpy(out.data(), &value, 4); return out;
    };
    feed(state(PSMCT32, 256, 1, 0, 0, 1, 1), payload(0x80445566));
    check(!b.prims.empty(), "unrelated upload unnecessarily split a wrapped reader");
    feed(state(PSMCT32, 0, 1, 0, 0, 1, 1), payload(later));
    finish();
    check(observed == earlier, "wrapped texture reader saw a later upload");
    check(read_pixel(PSMCT32, 0, 1, 0, 0) == later, "later upload lost its final contents");
    scene_draw_observer = {};
}
void wrapped_feedback() {
    struct Case { unsigned source, target, top, bottom; bool depth, feedback; };
    const Case cases[]{
        {16383, 0, 0, 31, false, true},     // wrapped texture into ordinary color
        {0, 16352, 32, 63, false, true},     // wrapped color into ordinary texture
        {0, 16352, 32, 63, true, true},      // wrapped writable depth
        {16383, 16352, 0, 63, false, true},  // intersection on both physical ends
        {16383, 256, 0, 31, false, false},   // disjoint native memory
    };
    g_pc_scene = true;
    for (const auto &item : cases) {
        State s{}; s.prim = 0x110; s.prmodecont = 1;
        s.ctx[0].tex0 = item.source | 1ull << 14 | 6ull << 26 | 5ull << 30;
        auto &b = g_batch;
        std::uint32_t point[kPrimWords]{}; point[1] = 3;
        b.prims.append(point, kPrimWords);
        b.setups.resize(kSetupWords); make_setup(s, s.prim, b.setups.data());
        b.fbw = 1; b.fpsm = PSMCT32;
        b.fbp = item.depth ? 512 : item.target;
        b.zbp = item.target; b.zpsm = PSMZ32; b.zwrite = item.depth;
        b.minx = 0; b.maxx = 63; b.miny = item.top; b.maxy = item.bottom;
        g_batch_reads.push_back(region(item.source, 1, PSMCT32, 0, 0, 63, 31));
        const auto before = scene_draws;
        scene_input_observer = [&](const hw::SceneBatch &batch) {
            check(batch.frozen_snapshot == item.feedback,
                  "wrapped feedback classification did not reach the native owner");
        };
        finish();
        check(scene_draws == before + 1, "feedback draw was dropped or replayed");
    }
    scene_input_observer = {};
}
void wrapped_draw_order() {
    struct Case { unsigned source, target, y, u, v; bool depth; };
    const Case cases[]{
        {16383, 0, 0, 8, 0, false},       // wrapped texture reads ordinary color
        {0, 16352, 32, 0, 0, false},      // ordinary texture reads wrapped color
        {0, 16352, 32, 32, 16, true},     // ordinary texture reads wrapped depth
    };
    g_pc_scene = true;
    for (const auto &item : cases) {
        constexpr std::uint32_t earlier = 0x80112233, produced = 0x80776655;
        const auto psm = item.depth ? PSMZ32 : PSMCT32;
        write_pixel(psm, item.target, 1, 0, item.y, earlier);
        check(read_pixel(PSMCT32, item.source, 1, item.u, item.v) == earlier,
              "wrapped draw fixture source does not alias producer");
        State s{}; s.prmodecont = 1;
        auto &c = s.ctx[0];
        c.frame = (item.depth ? 4u : item.target / 32) | 1ull << 16;
        c.zbuf = item.target / 32 | (item.depth ? 0ull : 1ull << 32);
        c.test = item.depth ? 3u << 16 : 0;
        c.scissor = 2047ull << 16 | 2047ull << 48;
        c.tex0 = item.source | 1ull << 14 | 6ull << 26 | 5ull << 30;
        Vertex point{}; point.y = item.y * 16; point.q = 1;
        point.u = item.u * 16; point.v = item.v * 16;
        unsigned draws = 0; std::uint32_t sampled = 0;
        scene_draw_observer = [&] {
            if (++draws == 1) write_pixel(psm, item.target, 1, 0, item.y, produced);
            else sampled = read_pixel(PSMCT32, item.source, 1, item.u, item.v);
        };
        ++g_setup_generation; draw(s, &point, 1);
        s.prim = 0x110; point.x = 16;
        draw(s, &point, 1);
        check(g_batch.prims.size() == kPrimWords,
              "wrapped draw dependency merged producer and consumer into one snapshot");
        finish();
        check(draws == 2 && sampled == produced, "wrapped draw sampled an earlier physical source version");
        scene_draw_observer = {};
    }
    State disjoint{}; disjoint.prmodecont = 1;
    disjoint.ctx[0].frame = 4u | 1ull << 16;
    disjoint.ctx[0].zbuf = 1ull << 32;
    disjoint.ctx[0].tex0 = 16383u | 1ull << 14 | 6ull << 26 | 5ull << 30;
    Vertex point{}; point.q = 1;
    ++g_setup_generation; draw(disjoint, &point, 1);
    disjoint.prim = 0x110; draw(disjoint, &point, 1);
    check(g_batch.prims.size() == 2 * kPrimWords && g_commands.empty(),
          "disjoint wrapped texture unnecessarily split a draw batch");
    reset_batch();
}
void readback(bool profile) {
    defer_maps = true;
    g_device = reinterpret_cast<WGPUDevice>(1); // fake handle selects native pump()->DevicePoll(wait=true)
    if (profile) {
        WGPUQuerySetDescriptor queries = WGPU_QUERY_SET_DESCRIPTOR_INIT;
        queries.count = 2;
        g_queries = wgpuDeviceCreateQuerySet(g_device, &queries);
        g_query_resolve = buffer(16);
        g_query_read = buffer(16);
        g_timestamps = true;
    }
    const auto assert_copy = [&](int before, WGPUBuffer source, WGPUBuffer target, std::uint32_t offset, std::uint32_t size, const char *why) {
        check(submits - before == 1, why); // ALL QueueSubmit calls, including those outside g_submits
        const auto found = std::find_if(copy_records.rbegin(), copy_records.rend(), [&](const BufferCopy &c) { return c.to == target; });
        check(found != copy_records.rend(), "download lost its copy tail");
        const auto &c = *found;
        check(c.from == source && c.to == target && c.offset == offset && c.destination == 0 && c.bytes == size && c.submit == submits,
              "readback changed source, offsets, target, byte count or submit order");
    };
    const auto expected_region = [&](WGPUBuffer source, std::uint32_t offset, std::uint32_t size) {
        std::vector<std::uint8_t> result(kMemorySize, 0xCC);
        for (std::uint32_t k = offset / 4; k < (offset + size) / 4; ++k) {
            const auto v = word(source, k * g_scale * g_scale);
            std::memcpy(result.data() + k * 4, &v, 4);
        }
        return result;
    };
    for (const std::uint32_t scale : {1u, 4u}) {
        g_scale = scale;
        g_vram = buffer(std::size_t(kMemorySize) * scale * scale);
        rebuild_group();
        constexpr std::uint32_t offset = 4108;
        const std::uint32_t size = 516 * scale;
        for (std::uint32_t k = 0; k < 4096 * scale * scale; ++k) put(g_vram, k, 0x6D000000u + k * 17u);
        std::fill(g_scratch->bytes.begin(), g_scratch->bytes.end(), 0xA5);
        auto expected = expected_region(g_vram, offset, size);
        std::vector<std::uint8_t> actual(kMemorySize, 0xCC);
        auto before = submits;
        const auto completed_before = map_completions;
        const auto resolved_before = resolves;
        download(actual.data(), offset, size); // scale 1: empty-command copy tail
        check(actual == expected, "sync nonzero readback or untouched destination bytes differ");
        check(map_completions > completed_before && pending_maps.empty(), "sync returned before deferred map completion");
        check(resolves - resolved_before == (scale == 4 ? 1 : 0), "resolve command was skipped or added at scale 1");
        check(g_commands.empty(), "copy-tail submit did not retire its commands");
        assert_copy(before, scale == 1 ? g_vram : g_scratch, g_readback, offset, size, "sync resolve and copy used more than one QueueSubmit");

        // Real pending pre-op, not just a resolve-only command stream.
        reset_source_writes();
        load_clut(std::uint64_t(PSMT4) << 20 | std::uint64_t(128) << 37, 0);
        const auto commands_before = executed.size();
        before = submits;
        actual.assign(kMemorySize, 0xCC);
        check(download_async(actual.data(), offset, size, 71), "async request refused while idle");
        check(executed.size() == commands_before + (scale == 1 ? 1 : 2) && executed[commands_before] == kLoadClut
              && (scale == 1 || executed.back() == kResolve), "download reordered or dropped its pending pre-op/resolve");
        assert_copy(before, scale == 1 ? g_vram : g_scratch, g_pending.buffer, offset, size, "async resolve and copy used more than one QueueSubmit");
        check(g_pending.busy && !g_pending.ready &&
              std::count_if(pending_maps.begin(), pending_maps.end(), [](const MapRequest &request) {
                  return request.buffer == g_pending.buffer;
              }) == 1, "async did not retain exactly one deferred readback map");
        check(actual == std::vector<std::uint8_t>(kMemorySize, 0xCC), "async copied CPU memory before map completion");
        const auto held = g_pending.buffer;
        check(!download_async(actual.data(), offset, size * 2, 72) && g_pending.buffer == held && submits == before + 1,
              "busy async request submitted work or replaced an in-flight buffer");
        check(!finish_download(72) && g_pending.busy && !g_pending.ready, "wrong serial consumed another request");
        check(finish_download(71) && !g_pending.busy && !g_pending.ready && actual == expected, "finish_download lost serial/ready/copy/unmap semantics");
        check(!finish_download(71), "finished serial was consumable twice");

        // Completion may be pumped by the caller before collect_download().
        actual.assign(kMemorySize, 0xCC);
        before = submits;
        check(download_async(actual.data(), offset, size, 73), "second async request refused");
        pump();
        check(g_pending.ready && g_pending.busy && actual[offset] == 0xCC, "map completion bypassed collect_download");
        collect_download();
        check(actual == expected && !g_pending.busy && !g_pending.ready, "ready download was not collected");
        assert_copy(before, scale == 1 ? g_vram : g_scratch, held, offset, size, "ready/collect path duplicated its submit");

        // Failed async maps keep the existing synchronous fallback usable.
        actual.assign(kMemorySize, 0xCC);
        next_map_status = WGPUMapAsyncStatus_Error;
        check(download_async(actual.data(), offset, size, 74), "failed-map request was not started");
        check(!finish_download(74) && !g_pending.busy && !g_pending.ready, "failed map incorrectly reported a ready download");
        check(actual == std::vector<std::uint8_t>(kMemorySize, 0xCC), "failed map changed the CPU destination");
        download(actual.data(), offset, size);
        check(actual == expected, "sync fallback after map failure lost bytes");

        // Grow only after retirement, then finish against the new stable buffer.
        before = submits;
        actual.assign(kMemorySize, 0xCC);
        check(download_async(actual.data(), offset, size * 2, 75), "retired async buffer could not grow");
        check(g_pending.buffer != held && g_pending.capacity >= size * 2, "async buffer growth did not occur after retirement");
        check(finish_download(75) && actual == expected_region(g_vram, offset, size * 2), "grown async readback differs");
        assert_copy(before, scale == 1 ? g_vram : g_scratch, g_pending.buffer, offset, size * 2, "grown readback duplicated its submit");
    }
    // Standalone read_back callers (e.g. CLUT/state/bench) keep their copy path.
    std::vector<std::uint32_t> standalone(7);
    for (std::uint32_t k = 0; k < 7; ++k) put(g_clut, k + 9, 0x81000000u + k);
    const auto before = submits;
    read_back(g_clut, standalone.size() * 4, standalone.data(), 9 * 4);
    check(submits == before + 1, "standalone read_back no longer submits its own copy");
    for (std::uint32_t k = 0; k < 7; ++k) check(standalone[k] == 0x81000000u + k, "standalone source/offset changed");
    check(pending_maps.empty(), "readback left a dangling map callback");
    check(blocking_polls > 0, "deferred maps never exercised the native blocking poll");
    check(submits == 13, "download lifecycle submitted extra queue work");
    if (profile) check(g_query_read->copy_submit > 0, "timestamp profiling never encoded a query copy");
    std::printf("readback%s mode=%d scales=1/4 submits=%d resolves=%d copies=%d maps=%d completions=%d unmaps=%d (deferred maps, nonzero offsets, serial/busy/failure/growth, full destination exact)\n",
                profile ? "-profile" : "", post::mode(), submits, resolves, buffer_copies, maps, map_completions, unmaps);
}
void clut_reuse() {
    // Raw entries (including alpha/high bits), not converted RGBA equality.
    for (std::uint32_t k = 0; k < kMemorySize / 4; ++k) put(g_vram, k, 0x9E3779B9u * (k + 1));
    std::vector<std::uint32_t> expected(512);
    for (std::uint32_t k = 0; k < 512; ++k) put(g_clut, k, expected[k] = 0x81000000u + k);
    const auto tex = [](std::uint32_t bp, std::uint32_t cpsm = PSMCT32, bool eight = false, bool csm = false, std::uint32_t csa = 0) {
        return std::uint64_t(eight ? PSMT8 : PSMT4) << 20 | std::uint64_t(bp) << 37 |
               std::uint64_t(cpsm) << 51 | std::uint64_t(csm) << 55 | std::uint64_t(csa) << 56;
    };
    const auto oracle = [&](std::uint64_t t, std::uint64_t tc) {
        const auto bp = std::uint32_t(t >> 37) & 16383u, psm = std::uint32_t(t >> 51) & 15u;
        const bool csm = (t >> 55) & 1u, eight = ((t >> 20) & 63u) == PSMT8;
        const auto csa = std::uint32_t(t >> 56) & 31u;
        for (std::uint32_t k = 0; k < (eight ? 256u : 16u); ++k) {
            const auto j = eight ? (k & ~24u) | ((k & 8u) << 1) | ((k & 16u) >> 1) : k;
            const auto x = csm ? ((tc >> 6) & 63u) * 16 + k : eight ? j & 15u : k & 7u;
            const auto y = csm ? (tc >> 12) & 1023u : eight ? j >> 4 : k >> 3;
            const auto dst = csm ? (csa * 16 + k) & 511u : eight ? k : (csa & 15u) * 16 + k;
            expected[dst] = read_pixel(psm, bp, csm ? tc & 63u : 1u, x, y);
        }
    };
    const auto exact = [&] {
        for (std::uint32_t k = 0; k < 512; ++k)
            check(word(g_clut, g_clut_slot * 512 + k) == expected[k], "raw palette or inherited entries changed");
    };
    const auto t = tex(128);
    oracle(t, 0);
    for (int i = 0; i < 1902; ++i) { load_clut(t, 0); emit_pre(); }
    finish(); exact();
    check(cluts == 1, "1902 identical, source-valid CLUT requests still emitted 1902 commands");
    check(g_clut_loads == 0, "submit did not retire the CLUT allocation epoch");
    const auto historical = g_clut_slot;
    const auto old = expected;
    const auto before = cluts;
    feed(state(PSMCT32, 2048, 1, 0, 0, 8, 8), bytes(256, 44));
    load_clut(t, 0); finish(); exact();
    check(cluts == before && g_clut_slot == historical, "unrelated upload prevented safe current-slot reuse");

    // Deferred partial IMAGE aliases the palette; the load must see it in order.
    const auto alias = state(PSMCT24, 128, 1, 0, 0, 8, 2);
    const auto payload = bytes(48, 91), saved = snapshot();
    reference(alias, payload); oracle(t, 0); const auto changed = snapshot();
    std::memcpy(ps2::gs::memory(), saved.data(), saved.size());
    feed(alias, payload, true); load_clut(t, 0); finish(); exact();
    check(snapshot() == changed && cluts == before + 1, "source generation missed a partial/aliased upload");
    for (std::uint32_t k = 0; k < 512; ++k)
        check(word(g_clut, historical * 512 + k) == old[k], "reuse overwrote a historical raw palette slot");

    // Complete source identity includes format, CSM, CSA, CBW/COU/COV and 8-bit shape.
    for (const auto variant : {tex(128, PSMCT32, false, false, 1), tex(128, PSMCT16S, true),
                               tex(16380, PSMCT16, true, true, 31)}) {
        const std::uint64_t tc = 1u | 3u << 6 | 9u << 12;
        oracle(variant, tc); const auto n = cluts;
        load_clut(variant, tc); emit_pre(); load_clut(variant, tc); finish(); exact();
        check(cluts == n + 1, "parameter/format identity or immediate reuse changed");
    }
    // CSM2 source spans multiple physical pages and wraps VRAM. A write to
    // its LAST source page (not CBP's page) must also invalidate the certificate.
    const auto wrapped = tex(16380, PSMCT16, true, true, 31);
    const std::uint64_t wrapped_tc = 1u | 3u << 6 | 9u << 12;
    const auto far_source = state(PSMCT16, 16380, 1, 303, 9, 1, 1);
    const auto far_bytes = bytes(2, 90), far_saved = snapshot();
    reference(far_source, far_bytes); oracle(wrapped, wrapped_tc);
    std::memcpy(ps2::gs::memory(), far_saved.data(), far_saved.size());
    const auto far_before = cluts;
    feed(far_source, far_bytes); load_clut(wrapped, wrapped_tc); finish(); exact();
    check(cluts == far_before + 1, "only CBP's first page was checked for source writes");

    // A -> B -> A does not reuse a stale partial palette (the untouched tail matters).
    oracle(t, 0); load_clut(t, 0); finish(); exact();
    const auto n = cluts;
    reset_source_writes(); load_clut(t, 0); finish(); exact();
    check(cluts == n + 1, "state/reset generation incorrectly retained a CLUT certificate");

    // Real local-copy owner stamps the destination before the following load.
    State copy{};
    copy.bitbltbuf = 2048u | std::uint64_t(1) << 16 | std::uint64_t(128) << 32 | std::uint64_t(1) << 48;
    copy.trxreg = 8u | std::uint64_t(2) << 32;
    auto memory_before = snapshot();
    for (std::uint32_t y = 0; y < 2; ++y)
        for (std::uint32_t x = 0; x < 8; ++x) write_pixel(PSMCT32, 128, 1, x, y, read_pixel(PSMCT32, 2048, 1, x, y));
    oracle(t, 0); const auto copy_expected = snapshot();
    std::memcpy(ps2::gs::memory(), memory_before.data(), memory_before.size());
    local_copy(copy); load_clut(t, 0); finish(); exact();
    check(snapshot() == copy_expected && cluts == n + 2, "local-copy source invalidation/order changed");

    // An open batch is not stamped yet. Its pending write must block reuse,
    // preserve the old slot for its consumer, then stamp through flush_batch().
    g_pc_scene = true;
    auto &b = g_batch;
    std::uint32_t shape[kPrimWords] = {}; shape[1] = 3;
    b.prims.append(shape, kPrimWords); b.setups.assign(kSetupWords, 0); b.setups[22] = g_clut_slot;
    b.fbp = 128; b.fbw = 1; b.fpsm = PSMCT32; b.minx = b.miny = b.maxx = b.maxy = 0;
    observe_scene_palettes = true;
    const auto commands_before = executed.size(), draws_before = scene_palettes.size();
    load_clut(t, 0); finish(); exact();
    check(cluts == n + 3 && scene_palettes.size() == draws_before + 1 && scene_palettes.back() == expected,
          "pending draw was skipped or read a different historical palette");
    check(executed[commands_before] == kSceneDraw && executed[commands_before + 1] == kLoadClut,
          "CLUT moved ahead of its pending source writer");

    // Distinct requests must still advance/retire the real slot ring safely.
    const auto ring_before = cluts;
    for (std::uint32_t i = 0; i < kClutSlots + 3; ++i) {
        const auto v = tex(128, PSMCT32, false, false, (i + 1) & 1u);
        oracle(v, 0); load_clut(v, 0); emit_pre();
    }
    finish(); exact();
    check(cluts == ring_before + int(kClutSlots + 3), "slot wrap reused an invalid historical certificate");
    const auto last = tex(128, PSMCT32, false, false, (kClutSlots + 3) & 1u);
    load_clut(last, 0); finish(); exact();
    check(cluts == ring_before + int(kClutSlots + 3), "current-slot reuse failed after slot wrap");
    std::printf("clut-reuse: 1902 requests -> 1 dispatch; raw 512-entry palettes, alias/copy/pending-draw order, reset, slot wrap exact\n");
}
void clut_locale_observe() {
    const auto *locale = std::getenv("AT1_CLUT_LOCALE");
    check(locale != nullptr, "synthetic locale fixture root not supplied");
    // Indexing alone never opens the unrelated keys used by this witness.
    // Require the generated files to pass the real DDS consumer as well.
    for (const auto &entry : std::filesystem::directory_iterator(locale)) {
        std::ifstream file(entry.path(), std::ios::binary);
        const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
        const auto image = at1::hd::parse_dds(bytes);
        check(image.width == 1 && image.height == 1 && image.format == 4 &&
              image.blocks.size() == 1 && image.blocks.front() == 0x80070503u,
              "synthetic locale DDS must contain the exact RGBA texel");
    }
    g_hd.configure("", locale);
    check(g_hd.enabled() && g_hd.indexed() == 2, "not the synthetic locale-only asset set");
    g_battle_probe.enable_original_tracking(true);
    const bool observe = std::getenv("PS2_CLUT_OBSERVE_REUSE") && std::getenv("PS2_HITCH_LOG");
    const bool reuse = !observe && !clut_batch_reference();
    const auto tex = [](unsigned cbp, unsigned csa, bool csm2 = false) {
        return 512ull | 1ull << 14 | std::uint64_t(PSMT4) << 20 | std::uint64_t(cbp) << 37 |
            std::uint64_t(csm2) << 55 | std::uint64_t(csa) << 56;
    };
    const auto a = tex(128, 3), b = tex(256, 5, true);
    const std::uint64_t tc = 1u | 2u << 6 | 4u << 12;
    feed(state(PSMT4, 512, 1, 0, 0, 1, 1), {0});
    feed(state(PSMCT32, 128, 1, 0, 0, 8, 2), bytes(64, 31));
    feed(state(PSMCT32, 256, 1, 32, 4, 16, 1), bytes(64, 45));
    finish();
    const auto call = [&](std::uint64_t t, std::uint64_t lut, bool expect) {
        const auto old_slot = g_clut_slot, old = g_clut_observation.serial == g_serial ? g_clut_observation.would_reuse : 0u;
        const auto hd = g_hd.palette_observation(), bp = g_battle_probe.palette_observation();
        const auto hits = g_clut_reused;
        load_clut(t, lut);
        const auto hit = reuse && expect;
        check(g_clut_slot == (old_slot + unsigned(!hit)) % kClutSlots && g_clut_reused == hits + unsigned(hit),
              "physical palette slot did not match its generation proof");
        check(g_clut_observation.would_reuse == old + unsigned(observe && expect), "unexpected candidate count");
        if (hit) check(hd == g_hd.palette_observation() && bp == g_battle_probe.palette_observation(),
                       "reuse hit changed a CPU mirror");
        else check(hd.revision < g_hd.palette_observation().revision && bp.revision < g_battle_probe.palette_observation().revision,
                   "real load did not advance both mirror revisions");
    };
    const auto sample = [](auto &c, std::uint64_t t, bool valid, unsigned value = 0) {
        at1::hd::SnapshotStatus status{};
        const auto shot = c.snapshot({t, 0, 0, g_clut_slot, false}, &status);
        check(valid ? shot && shot->pixels == std::vector<std::uint32_t>{value}
                    : !shot && status == at1::hd::SnapshotStatus::unknown_palette, "mirror consumer saw wrong entry/validity");
    };
    call(a, 0, false); call(a, 0, true);
    call(b, tc, false); call(b, tc, true);
    finish();
    if (reuse) check(observed_cluts.size() == 2 && observed_cluts[0] != observed_cluts[1],
                     "reuse lost a different partial load or recorded the duplicate");
    else check(observed_cluts.size() == 4 && observed_cluts[0] == observed_cluts[1] && observed_cluts[2] == observed_cluts[3],
               "partial reload changed its 512 raw entries or never executed");
    for (auto *c : {&g_hd, &g_battle_probe}) {
        sample(*c, a, true, read_pixel(PSMCT32, 128, 1, 0, 0)); // inherited CSM1 bank
        sample(*c, b, true, read_pixel(PSMCT32, 256, 1, 32, 4));
        sample(*c, tex(256, 6), false); // inherited unknown bank
    }
    call(b, tc, true); // first request of new epoch counts once, rather than inheriting the old count
    const auto word = hd_locate(PSMCT32, 256, 1, 32, 4).word;
    g_battle_probe.invalidate(word * 4, word * 4 + 4); // same raw value, only one mirror's validity changed
    sample(g_battle_probe, b, true, read_pixel(PSMCT32, 256, 1, 32, 4)); // old palette is still latched
    call(b, tc, false);
    sample(g_battle_probe, b, false);
    sample(g_hd, b, true, read_pixel(PSMCT32, 256, 1, 32, 4));
    call(b, tc, true); // unchanged unknown entries also remain unknown
    sample(g_battle_probe, b, false);

    const auto before_bind = g_battle_probe.palette_observation();
    std::shared_ptr<const at1::resources::SourceCatalog> catalog = std::make_shared<at1::resources::SourceCatalog>();
    std::atomic_store(&battle::sources, catalog);
    battle::active = true;
    battle::battle_resource_served = true;
    call(b, tc, false); // real hd_bind_sources detects publication without a memory revision
    check(g_battle_probe.palette_observation().source_binding != before_bind.source_binding, "late source bind not exercised");
    battle::active = false;

    const auto alias = state(PSMCT24, 256, 1, 32, 4, 1, 1);
    const auto image = bytes(3, 87);
    feed(alias, image, true);
    call(b, tc, false);
    sample(g_hd, b, true, (read_pixel(PSMCT32, 256, 1, 32, 4) & 0xff000000u) |
                          image[0] | unsigned(image[1]) << 8 | unsigned(image[2]) << 16);
    call(b, tc, true);
    reset_source_writes(); call(b, tc, false);
    g_battle_probe.reset(); call(b, tc, false);

    g_pc_scene = true;
    for (bool depth : {false, true}) {
        auto &batch = g_batch;
        std::uint32_t shape[kPrimWords] = {}; shape[1] = 3;
        batch.prims.append(shape, kPrimWords); batch.setups.assign(kSetupWords, 0); batch.setups[22] = g_clut_slot;
        batch.fbp = depth ? 1024 : 256; batch.fbw = 1; batch.fpsm = PSMCT32;
        batch.zte = batch.zwrite = depth; batch.zbp = 256; batch.zpsm = PSMZ32;
        batch.minx = batch.maxx = 32; batch.miny = batch.maxy = 4;
        call(b, tc, false);
    }
    finish();

    reset_source_writes();
    const auto epoch = g_serial;
    const auto records = observed_cluts.size();
    for (std::uint32_t i = 0; i < 512; ++i) call(b, tc, i != 0);
    if (reuse) {
        call(b, tc, true);
        check(g_serial == epoch && g_clut_loads == 1, "duplicate requests consumed the physical submit budget");
        finish();
        check(observed_cluts.size() == records + 1, "duplicate palette requests executed extra GPU writes");
        std::printf("locale-reuse: tested both shadow consumers and retained palette across 513 requests\n");
        return;
    }
    finish_hook = [] { std::this_thread::sleep_for(std::chrono::milliseconds(40)); };
    ps2::hitch::GifWork work;
    {
        const ps2::hitch::GifWork::Message message(&work, ps2::hitch::Clock::now());
        load_clut(b, tc);
    }
    finish_hook = {};
    check(work.clut_full == 1 && g_serial == epoch + 1 && g_clut_loads == 1,
          "observe mode suppressed the actual saturated submit or triggering load");
    call(b, tc, true);
    finish();
    check(!g_clut_reused && observed_cluts.size() == records + 514,
          "observation changed the number of executed CLUT records across the full epoch");
}
void clut_bind_budget(bool native) {
    const auto *locale = std::getenv("AT1_CLUT_LOCALE");
    check(locale != nullptr, "synthetic locale fixture root not supplied");
    g_hd.configure("", locale);
    check(g_hd.locale_only_palette_tracking() && g_hd.source_keys() && !clut_batch_reference() && !observe_locale_clut(),
          "source-key locale fast paths are not enabled");
    constexpr unsigned a = 128, b = 256;
    const auto tex = [](unsigned cbp, unsigned csa, bool eight = false) {
        return std::uint64_t(eight ? PSMT8 : PSMT4) << 20 | std::uint64_t(cbp) << 37 | std::uint64_t(csa) << 56;
    };
    for (const auto bp : {a, b}) feed(state(PSMCT32, bp, 1, 0, 0, 16, 16), bytes(1024, bp));
    finish();

    const auto budget = clut_submit_load_limit();
    const auto prior_binding = g_hd.palette_observation().source_binding;
    const auto epoch = g_serial;
    const auto before = submits;
    const auto hits = g_clut_reused, rebounds = g_clut_native_rebound;
    const auto base_slot = g_clut_slot;
    std::vector<std::uint32_t> raw(kClutEntries);
    for (unsigned k = 0; k < raw.size(); ++k) put(g_clut, base_slot * kClutEntries + k, raw[k] = 0x81800000u + k);
    const auto load_expected = [&](unsigned bp, unsigned csa, bool eight) {
        for (unsigned k = 0; k < (eight ? 256u : 16u); ++k) {
            const auto j = eight ? (k & ~0x18u) | ((k & 8u) << 1) | ((k & 16u) >> 1) : k;
            raw[(eight ? 0 : csa * 16) + k] = read_pixel(PSMCT32, bp, 1, j % (eight ? 16 : 8), j / (eight ? 16 : 8));
        }
    };
    for (unsigned i = 0; i < budget; ++i) {
        const bool first_latch = native && i == 0;
        const unsigned bp = first_latch || !native ? a : b, csa = i & 1u;
        load_clut(tex(bp, csa, first_latch), 0);
        load_expected(bp, csa, first_latch);
        emit_pre(); // historical latch must not be blocked by an open CLUT run
    }
    const auto csa = (budget - 1) & 1u;
    const auto slot = g_clut_slot;
    check(g_clut_loads == budget && g_serial == epoch && slot == (base_slot + budget) % kClutSlots,
          "test did not fill one real palette epoch");
    if (native) {
        const auto &latch = native_clut_latch(a);
        check(latch.cbp == a && latch.slot != slot && latch.serial == epoch && latch.inheritance == g_clut_inheritance &&
              latch.hd == latch.shadow(g_hd) && latch.battle == latch.shadow(g_battle_probe) &&
              clut_pages_unchanged(latch.source_pages(), latch.seq), "historical native latch would not be eligible");
    } else {
        const std::uint32_t rec[10] = {slot, (slot+1)%kClutSlots, a, PSMCT32, 0, csa, 0, 0, 0, 0};
        check(!g_current_clut.legacy && current_clut_source_unchanged(rec) && g_current_clut.hd == g_hd.palette_observation() &&
              g_current_clut.battle == g_battle_probe.palette_observation(), "current locale slot would not be eligible");
    }

    std::shared_ptr<const at1::resources::SourceCatalog> catalog = std::make_shared<at1::resources::SourceCatalog>();
    std::atomic_store(&at1::resources::source_catalog, catalog);
    check(g_hd.palette_observation().source_binding == prior_binding, "publication bypassed render-owner binding");
    const auto owner = std::this_thread::get_id();
    bool saw_old_recording = false;
    // The old witness checks Finish synchronously. Posted jobs can finish
    // after the catalogue changes, so also observe the producer-side WGPU
    // recording boundary (the worker must not inspect the live shadow).
    gpu_boundary_hook = [&] {
        if (std::this_thread::get_id() != owner) return;
        check(g_hd.palette_observation().source_binding == prior_binding,
              "new catalogue was bound before the previous epoch recorded");
        saw_old_recording = true;
    };
    load_clut(tex(a, native ? 0u : csa, native), 0);
    post::drain();
    gpu_boundary_hook = {};
    check(saw_old_recording && submits == before + 1 && g_serial == epoch + 1 && g_clut_loads == 1 &&
          g_clut_slot == (slot + 1) % kClutSlots && g_hd.palette_observation().source_binding != prior_binding &&
          g_clut_reused == hits && g_clut_native_rebound == rebounds,
          "full epoch must submit before binding, then allocate exactly one new load");
    check(observed_cluts.size() == budget && observed_cluts.back() == raw, "old epoch palette changed");
    load_expected(a, native ? 0u : csa, native);
    finish();
    check(observed_cluts.size() == budget + 1 && observed_cluts.back() == raw, "triggering load lost palette inheritance");
    std::printf("clut-bind-budget: %s mode=%d budget=%u old catalogue at recording, new catalogue after handoff\n",
                native ? "native-latch" : "locale-slot", post::mode(), budget);
}
void clut_budget(unsigned limit) {
    g_surface = reinterpret_cast<WGPUSurface>(1);
    g_surface_width = 1280; g_surface_height = 720;
    set_scheduled_presentation(true);
    const DisplaySource src{0, 10, 0, 0, 0, 640, 448, false, {}};
    check(present(src, 90, 0), "initial source was not handled");
    post::drain();
    const auto before = submits;
    const auto field = g_field;

    g_pc_scene = true;
    observe_scene_palettes = true;
    const auto tex = [](unsigned csa) {
        return std::uint64_t(PSMT4) << 20 | 128ull << 37 | std::uint64_t(csa) << 56;
    };
    const auto image = state(PSMCT24, 128, 1, 0, 0, 8, 2);
    constexpr unsigned seed = 0x81553322;
    std::vector<std::uint32_t> raw(512);
    for (unsigned i = 0; i < 512; ++i) put(g_clut, i, raw[i] = seed + i);
    for (unsigned i = 0; i < 16; ++i) write_pixel(PSMCT32, 128, 1, i & 7, i >> 3, 0x81A00000u + i);
    std::vector<std::vector<std::uint32_t>> expected;
    for (unsigned i = 0; i < limit; ++i) {
        const unsigned csa = i & 1;
        load_clut(tex(csa), 0);
        for (unsigned k = 0; k < 16; ++k) raw[csa * 16 + k] = 0x81A00000u + k;
        expected.push_back(raw);
    }
    const auto epoch = g_serial;
    const unsigned slot = g_clut_slot;
    load_clut(tex(1), 0); // same generation/slot: a request, but not an actual load
    post::drain();
    check(submits == before && g_clut_slot == slot && g_clut_reused == 1,
          "reusable request cut a full budget or advanced the slot");

    // The pending native draw must borrow the final palette of this batch, not the triggering one.
    std::uint32_t shape[kPrimWords] = {}; shape[1] = 3;
    g_batch.prims.append(shape, kPrimWords);
    g_batch.setups.assign(kSetupWords, 0); g_batch.setups[22] = slot;
    g_batch.fbp = 1024; g_batch.fbw = 1; g_batch.fpsm = PSMCT32;
    g_batch.minx = g_batch.miny = g_batch.maxx = g_batch.maxy = 0;
    const auto rgb = bytes(48, 91);
    feed(image, rgb, true);
    load_clut(tex(0), 0);
    post::drain();
    check(submits == before + 1 && g_serial == epoch + 1 && g_clut_loads == 1,
          "actual load beyond the budget did not start a new submission epoch");
    check(observed_cluts == expected && scene_palettes == decltype(scene_palettes){raw},
          "early submit changed CLUT/IMAGE/native draw order or inherited entries");
    check(g_field == field && g_picture.frame == 90 && ps2::native_pointer_source_frame(g_pending_present_source.load()) == 90 &&
          acknowledgements.empty() && pictures.empty(), "compute-only cut changed retained source ownership");

    for (unsigned k = 0; k < 16; ++k)
        raw[k] = 0x81000000u | std::uint32_t(rgb[k * 3]) | std::uint32_t(rgb[k * 3 + 1]) << 8 |
                 std::uint32_t(rgb[k * 3 + 2]) << 16;
    expected.push_back(raw);
    check(present(src, 91, 0), "next source was not handled");
    post::drain();
    check(submits == before + 2 && observed_cluts == expected && g_clut_loads == 0 &&
          g_clut_slot == slot + 1 && executed.back() == kDisplay && g_field == field + 1,
          "next source did not execute the triggering load after aliased IMAGE and before display");
    present_again(); post::drain();
    check(acknowledgements == decltype(acknowledgements){{90, false}, {91, true}} && pictures.size() == 1,
          "source supersession or successful presentation did not acknowledge exactly once");
    std::printf("clut-budget: mode=%d actual loads %u+1, raw 512-entry slots and source ACK exact\n", post::mode(), limit);
}
void aspect() {
    g_surface = reinterpret_cast<WGPUSurface>(1);
    g_surface_width = 1281; g_surface_height = 721; // also exercises integer centering
    DisplaySource src{0, 10, 0, 0, 0, 640, 448, false, {}};
    for (const bool preference : {false, true}) {
        for (int override : {-1, 0, 1}) {
            ps2::g_options.widescreen = preference;
            const bool requested_wide = override < 0 ? preference : override == 1;
            // This upload-only fixture has no admitted native scene. The
            // packed source scanout therefore stays 4:3 for either request.
            const auto expected = ps2::native_video::fit(1281, 721, false);
            const auto frame = (std::uint64_t{1} << 40) + pictures.size() + 1;
            check(present(src, frame, override), "aspect override changed handled bool");
            check(!g_picture.widescreen && g_picture.source_viewport_matches == !requested_wide,
                  "canonical fallback retained the requested wide source geometry");
            check(ps2::g_options.widescreen == preference, "per-frame aspect wrote the host preference");
            ps2::g_options.widescreen = !preference; // queued job must not consult this newer preference
            post::drain();
            check(!pictures.empty(), "aspect fixture never submitted the picture");
            const auto &actual = pictures.back();
            check(actual.rect.x == expected.x && actual.rect.y == expected.y && actual.rect.width == expected.width && actual.rect.height == expected.height,
                  "viewport did not preserve this frame's sealed aspect");
            check(actual.width == std::uint32_t(expected.width) && actual.height == std::uint32_t(expected.height), "blit params and viewport have different aspect");
            check(acknowledgements.back() == std::pair<std::uint64_t, bool>(frame, true), "aspect override broke exact present acknowledgement");
        }
    }
    std::printf("aspect mode=%d pictures=%zu (-1/0/1, both preferences, canonical 4:3 fallback, immutable queued viewport/blit)\n", post::mode(), pictures.size());
}
void submission_pressure() {
    const unsigned depth = LiveSubmissions::limit();
    observed_fence_budget = depth;
    const DisplaySource src{0, 10, 0, 0, 0, 640, 448, false, {}};
    const auto enqueue = [&] { push_display(src, display_params(src, 0)); submit(); };
    hold_fences = true;
    for (unsigned i = 0; i < depth; ++i) enqueue();
    post::drain();
    check(unsigned(submits) == depth && oldest_waits.empty(), "live queue throttled before reaching its limit");
    // No surface acquire to throttle the source; partial completion must free
    // only one slot. Multiple wraps also catch stale or newest-index waits.
    for (unsigned i = 0; i < 3 * depth; ++i) enqueue();
    post::drain();
    check(oldest_waits.size() == 3 * depth, "full queue did not wait once per new submission");
    for (std::size_t i = 0; i < oldest_waits.size(); ++i)
        check(oldest_waits[i] == i + 1, "did not block on the oldest fence");

    g_surface = reinterpret_cast<WGPUSurface>(1);
    g_surface_width = 1280; g_surface_height = 720;
    set_scheduled_presentation(true);
    check(present(src, 91, 0), "scheduled source was not handled");
    post::drain();
    check(acknowledgements.empty() && pictures.empty(), "source seal tried an early present");
    present_again(); post::drain();
    check(acknowledgements == decltype(acknowledgements){{91, true}}, "fenced presentation lost its source ACK");
    present_again(); post::drain();
    check(acknowledgements.size() == 1 && pictures.size() == 2, "fenced repeat changed the source token");

    empty_on_wait = true;
    const auto before = oldest_waits.size();
    for (unsigned i = 0; i < depth; ++i) enqueue();
    post::drain();
    check(oldest_waits.size() == before + 1, "an empty-queue result did not free all slots");
    hold_fences = false;
    enqueue(); post::drain(); // nonblocking poll reports queue empty
    hold_fences = true;
    const auto recovered = oldest_waits.size();
    for (unsigned i = 0; i < depth; ++i) enqueue();
    post::drain();
    check(oldest_waits.size() == recovered, "idle poll left stale occupancy in the live queue");
    g_present_capture.configure(WGPUTextureUsage_CopySrc, WGPUTextureFormat_RGBA8Unorm);
    check(g_present_capture.armed(), "capture fixture did not arm an exact later source");
    observed_fence_budget = 1;
    empty_on_wait = false;
    enqueue(); post::drain();
    check(oldest_waits.size() == recovered + depth, "arming exact capture must retire the existing backlog before new work");
    present_again(); post::drain();
    check(oldest_waits.size() == recovered + depth + 1, "capture must keep one GPU submission in flight before acquire");
    std::printf("submission-pressure: mode=%d depth=%u indexed waits=%zu\n", post::mode(), depth, oldest_waits.size());
}
void repeat_pending_work() {
    namespace hp = host_presentation;
    g_surface = reinterpret_cast<WGPUSurface>(1);
    g_surface_width = 2560; g_surface_height = 1440;
    g_scale = 4;
    hp::boundary.configure(240);
    set_scheduled_presentation(true);
    const DisplaySource src{0, 10, 0, 0, 0, 640, 448, false, {}};
    check(present(src, 91, 0), "scheduled source was not handled");
    post::drain();
    const auto update = state(PSMCT32, 128, 1, 0, 0, 1, 1);
    check(blit_writes == 0, "compute-only source submit staged a swapchain uniform");
    // The same destination forces separate ordered upload dispatches. These
    // are the next source's work, not a dependency of the retained scanout.
    constexpr int edits = 768;
    for (std::uint32_t i = 1; i <= edits; ++i) {
        std::vector<std::uint8_t> value(sizeof i);
        std::memcpy(value.data(), &i, sizeof i);
        feed(update, value);
    }
    const auto before_submits = submits;
    const auto before_arena_bytes = arena_upload_bytes;
    const auto before_field = g_field;
    const auto before_stats = hp::boundary.snapshot();
    constexpr int repeats = 3;
    for (int i = 0; i < repeats; ++i) {
        const auto deadline = hp::Clock::now() + std::chrono::seconds(1);
        while (!hp::boundary.ready() && hp::Clock::now() < deadline) std::this_thread::yield();
        present_again(); post::drain();
        check(submits == before_submits + i + 1, "each admitted repeat must queue exactly one presentation submit");
        check(uploads == 0 && arena_upload_bytes == before_arena_bytes,
              "repeat submitted pending guest transfers or their arena staging with the retained scanout");
    }
    check(g_field == before_field && hp::boundary.snapshot().presents == before_stats.presents + repeats &&
          acknowledgements == decltype(acknowledgements){{91, true}}, "repeat changed source cadence or pointer ownership");
    check(blit_writes == 1, "identical retained blits still staged redundant uniform writes");
    check(maps == 0 && buffer_copies == 0, "ordinary repeated presentation triggered a readback");
    check(present(src, 92, 0), "next scheduled source was not handled"); post::drain();
    check(submits == before_submits + repeats + 1 && uploads == edits &&
          read_pixel(PSMCT32, 128, 1, 0, 0) == edits && executed.back() == kDisplay,
          "source submit lost, reordered or duplicated pending guest transfers");
    check(blit_writes == 1, "next source staged a uniform before its first presentation");
    const auto repeat = [&] {
        hp::boundary.configure(0);
        present_again(); post::drain();
    };
    repeat();
    check(blit_writes == 2 && word(g_blit_params, 2) == g_picture.blit[2] &&
          acknowledgements == decltype(acknowledgements){{91, true}, {92, true}},
          "new field tuple did not reach the swapchain submit and retire its own ACK");
    g_surface_width = 1600; g_surface_height = 900;
    look = 1u;
    repeat();
    check(blit_writes == 3 && word(g_blit_params, 5) == std::uint32_t(pictures.back().rect.width) &&
          word(g_blit_params, 6) == std::uint32_t(pictures.back().rect.height) &&
          word(g_blit_params, 7) == ps2::native_video::presentation_options(look, g_render_percent != 0),
          "live target/host look did not invalidate the identical-blit certificate");
}
void scene_post(bool chunk = false, bool trace = false, bool overlap = false, bool capture = false) {
    if (capture) {
        g_present_capture.configure(WGPUTextureUsage_CopySrc,WGPUTextureFormat_RGBA8Unorm);
        check(g_present_capture.armed(),"expected an armed exact-frame capture");
    }
    g_pc_scene = true;
    constexpr auto before_pixel = 0x32547698u, after_pixel = 0x76543210u;
    const auto image = state(PSMCT32, 128, 1, 0, 0, 1, 1);
    feed(image, {0x98, 0x76, 0x54, 0x32});
    emit_pre();
    auto &b = g_batch;
    std::uint32_t point[kPrimWords]{}; point[1] = 3;
    const auto shared=buffer(4);
    put(shared,0,before_pixel);
    scene_draw_observer = [=] {
        check(read_pixel(PSMCT32,128,1,0,0) == before_pixel,
              "native draw was not encoded between the two source-memory writes");
        check(word(shared,0)==before_pixel,"immediate queue write overtook a pending prefix");
    };
    const unsigned draws=chunk ? 1u : 3u;
    for (unsigned i=0;i<draws;++i) {
        b.prims.append(point, kPrimWords);
        b.setups.assign(kSetupWords, 0);
        b.fbp = 1024; b.fbw = 1; b.fpsm = PSMCT32;
        b.minx = b.maxx = b.miny = b.maxy = 0;
        flush_batch();
    }
    feed(image, {0x10, 0x32, 0x54, 0x76});
    flush_all();
    const auto staged_before = arena_upload_bytes;
    const auto staging_bytes = g_arena.size() * sizeof(std::uint32_t);
    check(staging_bytes > 0 && g_shapes.begin == draws*kPrimWords, "mix must retain a CPU shape and stage source data");
    const auto owner = std::this_thread::get_id();
    const bool posting = post::enabled();
    force_scene_chunk = chunk;
    std::mutex mutex;
    std::condition_variable ready;
    bool prefix_entered=false, owner_recording=false;
    const bool expected_overlap=posting && overlap;
    finish_hook = [&] {
        const bool worker = posting && (!chunk || submits != 0 || expected_overlap);
        check((std::this_thread::get_id() != owner) == worker, "mixed scene used the wrong submit owner");
        if (expected_overlap && !submits) {
            std::unique_lock lock(mutex);
            prefix_entered=true;
            ready.notify_all();
            check(ready.wait_for(lock,std::chrono::seconds(2),[&] {return owner_recording;}),
                  "mixed prefix didn't overlap encoder creation and recording");
        } else {
            check(scene_closed == worker, "native scene recording lifetime crossed handoff");
        }
        if (trace) std::this_thread::sleep_for(std::chrono::milliseconds(4));
    };
    if (overlap) scene_cut_hook=[&] {
        if (expected_overlap) {
            std::unique_lock lock(mutex);
            check(ready.wait_for(lock,std::chrono::seconds(2),[&] {return prefix_entered;}),
                  "mixed prefix did not reach its Finish worker");
            check(submits==0,"prefix submitted itself before the owner reached the next encoder");
            owner_recording=true;
            ready.notify_all();
        }
        wt::write(g_queue,shared,0,&after_pixel,sizeof after_pixel);
        check(submits==1 && word(shared,0)==after_pixel,
              "shared queue write did not retire the prefix exactly once");
    };
    submit(); post::drain();
    scene_cut_hook={};
    check(scene_closed && scene_draws == int(draws) && uploads == 2 && submits == (chunk ? 2 : 1),
          "mixed source work was lost or replayed");
    check(arena_upload_bytes == staged_before + staging_bytes, "mixed submit must stage the arena once without its CPU shape records");
    std::vector<Pipeline> order{kUpload};
    order.insert(order.end(),draws,kSceneDraw);order.push_back(kUpload);
    check(scene_encode_calls==1,"empty native markers split adjacent draws before the next upload");
    check(executed == order &&
          read_pixel(PSMCT32,128,1,0,0) == after_pixel,
          "mixed source submission order or final bytes changed");
    check(!hw::scene_pending(), "mixed scene leaked its recording into the next submit");
    finish_hook = {};
}
void prepare_next_source() {
    check(post::enabled(),"test requires the asynchronous worker");
    g_pc_scene=true;
    constexpr auto older=0x81a3b4c5u, newer=0x80706050u;
    constexpr unsigned bp=128;
    const auto image=state(PSMCT32,bp,1,0,0,1,1);
    feed(image,{0xc5,0xb4,0xa3,0x81});
    flush_all();

    const auto owner=std::this_thread::get_id();
    std::mutex mutex;
    std::condition_variable wake;
    bool entered=false, planned=false;
    std::atomic<unsigned> finishes{0};
    finish_hook=[&] {
        check(std::this_thread::get_id()!=owner,"expected both sources to use the worker");
        if (finishes.fetch_add(1)!=0) return;
        std::unique_lock lock(mutex);
        entered=true;
        wake.notify_all();
        if (!wake.wait_for(lock,std::chrono::seconds(2),[&] {return planned;}))
            std::abort(); // no timing-based overlap inference
    };
    submit();
    const auto tex=[](unsigned csa) {return (std::uint64_t(PSMT4)<<20) | (std::uint64_t(bp)<<37) | (std::uint64_t(csa)<<56);};
    load_clut(tex(0),0);
    emit_pre();
    std::uint32_t point[kPrimWords]{}; point[1]=3;
    auto &b=g_batch;
    b.prims.append(point,kPrimWords);b.setups.assign(kSetupWords,0);b.setups[22]=g_clut_slot;
    b.fbp=1024;b.fbw=1;b.fpsm=PSMCT32;b.minx=b.maxx=b.miny=b.maxy=0;
    observe_scene_palettes=true;
    flush_batch();
    load_clut(tex(1),0);
    emit_pre();
    feed(image,{0x50,0x60,0x70,0x80});
    flush_all();
    check(g_clut_loads==2 && !g_commands.empty(),"next source must reach palette planning");
    scene_pending_hook=[&] {
        std::unique_lock lock(mutex);
        if (planned) return;
        check(wake.wait_for(lock,std::chrono::seconds(2),[&] {return entered;}),
              "previous buffer never reached the worker");
        check(submits==0,"prior Finish retired before next source preparation");
        planned=true;wake.notify_all();
    };
    submit();post::drain();
    scene_pending_hook={};finish_hook={};
    check(planned && finishes==2 && submits==2 && uploads==2 && scene_draws==1 && cluts==2,
          "CPU preparation lost or repeated ordered work");
    check((executed==std::vector<Pipeline>{kUpload,kLoadClut,kSceneDraw,kLoadClut,kUpload}) &&
          scene_palettes.size()==1 && scene_palettes[0][0]==older &&
          read_pixel(PSMCT32,bp,1,0,0)==newer,
          "next-source prep changed the palette source or upload ordering");
    std::puts("next source planned before previous Finish; palette and upload order kept");
}

void scene_prefix_post(bool paired,unsigned suffix=0,bool pressure=false) {
    const bool expected_post=post::enabled() && !paired;
    const bool surface=suffix>=5;
    const bool expected_prefinish=expected_post && suffix && suffix!=4 && suffix!=5;
    const bool expected_failure=expected_prefinish && (suffix==2 || suffix==3);
    if (pressure) {
        hold_fences=true;
        observed_fence_budget=LiveSubmissions::limit();
    }
    paired=post::enabled() && paired;
    constexpr unsigned count=3;
    constexpr unsigned bp=128;
    const auto tex=[](unsigned csa) { return std::uint64_t(PSMT4)<<20 | std::uint64_t(bp)<<37 | std::uint64_t(csa)<<56; };
    g_pc_scene=true;
    observe_scene_palettes=true;
    force_scene_chunk=true;
    std::vector<std::uint32_t> raw(kClutEntries);
    for (unsigned i=0;i<raw.size();++i) put(g_clut,g_clut_slot*kClutEntries+i,raw[i]=0x81820000u+i);
    for (unsigned i=0;i<16;++i) write_pixel(PSMCT32,bp,1,i&7u,i>>3,0x89b14300u+i);
    std::vector<std::vector<std::uint32_t>> expected;
    std::vector<Pipeline> expected_order;
    for (unsigned i=0;i<count;++i) {
        load_clut(tex(i),0);
        emit_pre();
        for (unsigned k=0;k<16;++k) raw[i*16+k]=0x89b14300u+k;
        expected.push_back(raw);
        expected_order.insert(expected_order.end(),{kLoadClut,kSceneDraw});

        std::uint32_t point[kPrimWords]{}; point[1]=3;
        auto &b=g_batch;
        b.prims.append(point,kPrimWords);
        b.setups.assign(kSetupWords,0); b.setups[22]=g_clut_slot;
        b.fbp=1024;b.fbw=1;b.fpsm=PSMCT32;
        b.minx=b.maxx=b.miny=b.maxy=0;
        flush_batch();
    }
    const auto owner=std::this_thread::get_id();
    const auto before=submits;
    const auto staged=arena_upload_bytes;
    const auto bytes=g_arena.size()*sizeof(std::uint32_t);
    const auto original_frame=g_field;
    const auto source=ps2::native_pointer_source(2,91);
    if (suffix) {
        g_pending_present_source.store(source);
        test_motion_seal=91;
        motion::request=test_motion_seal;
        motion::layout=4;
    }
    const auto view=surface ? reinterpret_cast<WGPUTextureView>(3) : nullptr;
    if (surface) {
        start_present(g_pending_present_source.exchange(0));
        g_surface=reinterpret_cast<WGPUSurface>(1);
        g_surface_width=1280;g_surface_height=720;
        post::g_present_texture=reinterpret_cast<WGPUTexture>(2);
        post::g_blit_pending=true;post::g_blit[5]=960;post::g_blit[6]=720;
    }
    std::mutex mutex;
    std::condition_variable ready;
    unsigned entered=0,allowed=0,cuts=0,inline_finishes=0,final_finishes=0;
    finish_hook=[&] {
        const bool worker=std::this_thread::get_id()!=owner;
        if (scene_closed || (!worker && cuts==count)) {
            check(worker==(post::enabled() && !expected_prefinish),"suffix Finish used the wrong CPU owner");
            if (expected_prefinish) {
                std::lock_guard lock(mutex);
                check(entered==count && allowed==count-1 && submits==before+int(count)-1 &&
                      !g_live_submissions.seal_index,"render Finish overlapped a late prefix without submitting");
                allowed=count;
                ready.notify_all();
                refuse_finish=suffix==2;
            }
            ++final_finishes;
        } else if (worker) {
            std::unique_lock lock(mutex);
            const auto prefix=++entered;
            ready.notify_all();
            if (!ready.wait_for(lock,std::chrono::seconds(2),[&]{return allowed==prefix;}))
                std::abort(); // no inline wait can masquerade as overlap
            refuse_finish=expected_prefinish && suffix==3 && prefix==count;
        } else ++inline_finishes;
    };
    scene_cut_hook=[&] {
        ++cuts;
        if (pressure && expected_post && cuts==observed_fence_budget+1) {
            check(g_live_submissions.size==observed_fence_budget && oldest_waits.empty(),
                  "renderer blocked on credit before starting the next encoder");
        }
        if (!expected_post) return;
        std::unique_lock lock(mutex);
        check(ready.wait_for(lock,std::chrono::seconds(2),[&]{return entered==cuts;}),
              "closed prefix did not reach the existing Finish worker");
        check(submits==before+int(cuts)-1 && acknowledgements.empty(),
              "unretired worker prefix submitted or acknowledged a source");
        if ((!expected_prefinish && !surface) || cuts!=count) {
            allowed=cuts;
            ready.notify_all();
        }
        if (suffix==4 && cuts==count) {
            lock.unlock();
            post::drain(); // a cold scene stage already paid the prefix wait
        }
    };
    unsigned recorded=0;
    if (surface) present_record_hook=[&] {
        std::lock_guard lock(mutex);
        check(std::this_thread::get_id()==owner && entered==count && allowed==count-1 &&
              submits==before+int(count)-1 && pictures.empty() && acknowledgements.empty(),
              "recording the surface waited for or submitted the last in-flight prefix");
        ++recorded;
        if (!expected_prefinish) {
            allowed=count;
            ready.notify_all();
        }
    };
    const unsigned expected_prefixes=paired ? count/2 : count;
    submit_hook=[&] {
        const bool final=submits==before+int(expected_prefixes);
        const bool worker=std::this_thread::get_id()!=owner;
        check(worker==(final && post::enabled()),"queue order or final sole submit owner changed");
    };
    std::atomic<bool> owner_returned{false};
    bool worker_waited=false;
    if (pressure) indexed_wait_hook=[&] {
        if (submits!=before+int(expected_prefixes)) {
            check(std::this_thread::get_id()==owner,"prefix credit escaped the render owner");
            return;
        }
        check((std::this_thread::get_id()!=owner)==expected_post,
              "last credit was acquired by the wrong submit owner");
        if (expected_post) {
            const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(2);
            while (!owner_returned.load(std::memory_order_acquire)) {
                if (std::chrono::steady_clock::now()>=until) std::abort();
                std::this_thread::yield();
            }
            worker_waited=true;
        }
    };
    bool refused=false;
    try { submit(view,surface ? 91 : 0); }
    catch (const std::runtime_error &error) {
        if (!expected_failure) throw;
        refused=std::string_view(error.what())==
            (suffix==2 ? "Cannot finish mandatory native scene suffix" : "Cannot finish mandatory native scene prefix");
    }
    owner_returned.store(true,std::memory_order_release);
    post::drain();
    finish_hook={};
    scene_cut_hook={};
    submit_hook={};indexed_wait_hook={};
    present_record_hook={};
    post::g_present_texture=nullptr;
    if (expected_failure) {
        check(refused && submits==before+int(count)-1 && !g_live_submissions.seal_index &&
              g_pending_present_source.load()==source && acknowledgements.empty(),
              "failed prefix/suffix submitted a final seal or acknowledged the source");
        std::puts("canonical suffix: null Finish suppressed the remaining queue outcomes");
        return;
    }
    check(cuts==count && final_finishes==1 && submits==before+int(expected_prefixes)+1 &&
          entered==(expected_post ? count : 0) &&
          inline_finishes==(expected_post ? 0 : expected_prefixes),
          "optional prefix acquire changed physical fence count or inline control");
    check(arena_upload_bytes==staged+bytes && cluts==int(count) && scene_draws==int(count),
          "source parameters or CLUT work was duplicated or lost");
    check(executed==expected_order && scene_palettes==expected && observed_cluts==expected,
          "worker Finish changed CLUT dispatch order, draw position or raw inherited bytes");
    check(!hw::scene_pending() && g_field==original_frame,"mandatory prefix altered source authority");
    if (surface) {
        check(recorded==1 && pictures.size()==1 && pictures[0].width==960 && pictures[0].height==720,
              "present did not use the exact ordered suffix and blit parameters once");
        check(acknowledgements==decltype(acknowledgements){{source,true}},
              "successful surface submit did not acknowledge the exact timeline token once");
    } else {
        check(acknowledgements.empty() && pictures.empty(),"compute-only prefix tried to present");
    }
    if (pressure) {
        const auto excess=count+1>observed_fence_budget ? count+1-observed_fence_budget : 0;
        check(worker_waited==(expected_post && excess!=0),
              "worker did not wait for final credit after the render owner returned");
        check(oldest_waits.size()==excess && submits-retired<=observed_fence_budget,
              "deferred credit changed the GPU in-flight limit or skipped an indexed wait");
    }
    if (suffix)
        check(g_pending_present_source.load()==(surface ? 0 : source) &&
              g_live_submissions.seal_frame==test_motion_seal &&
              g_live_submissions.seal_index==WGPUSubmissionIndex(submits),
              "only the last exact POST fence may carry the real source token");
    std::printf("canonical prefix: mode=%d posted=%u inline=%u exact CLUT, %d indexed outcomes\n",
                post::mode(),entered,inline_finishes,submits-before);
}
void hazards() {
    const auto a = bytes(256, 500), b = bytes(256, 501);
    const auto pair = [&](const State &first, const State &second) {
        feed(first, a); feed(second, b); flush_all();
        check(g_commands.size() == 2 && g_commands[0].pipeline == kUpload && g_commands[1].pipeline == kUpload,
              "physical VRAM aliases were put in one unordered upload dispatch");
        submit(); post::drain();
    };
    // 4 MiB wrap: different base pointers and disjoint unwrapped byte ranges.
    pair(state(PSMCT32, 16352, 1, 0, 32, 8, 8), state(PSMCT32, 0, 1, 0, 0, 8, 8));
    // Same base/format, disjoint rectangles, but x crosses the buffer's page pitch.
    pair(state(PSMCT32, 0, 1, 64, 0, 8, 8), state(PSMCT32, 0, 1, 0, 32, 8, 8));
    // IMAGE chunks sharing an id are not independent when coordinates wrap.
    const auto s = state(PSMCT32, 0, 1, 0, 2047, 64, 2);
    auto data = bytes(512, 502);
    image_begin(s); image_data(data.data(), 256); image_data(data.data() + 256, 256); flush_all();
    check(g_commands.size() == 2, "coordinate-wrapped chunks bypassed the upload hazard boundary");
    submit(); post::drain();
    std::printf("hazards upload-dispatches=%d (physical wrap, page pitch, coordinate wrap)\n", uploads);
}
}

// Disabled optional consumers: the production upload/planner/submit code remains
// unmodified. Fail loudly if the fixture accidentally enters another renderer.
namespace ps2 { Options g_options; std::uint64_t frame_count() { return 1; } std::uint32_t video_options() { return fake::look; } }
#ifdef AT1_HSE_SCENE_FIXTURE
namespace ps2::gs { std::uint64_t input_source_frame() noexcept {return 2;} }
#endif
#ifndef AT1_FIXTURE_REAL_QUEUE
namespace ps2::hitch { double thread_cpu_ms() { return 0; } }
namespace ps2::gs::queue { void notify(std::atomic<unsigned> &) { fake::forbidden(); } }
#endif
namespace ps2 {
void native_pointer_presented(std::uint64_t frame, bool success) { fake::acknowledgements.push_back({frame, success}); }
void native_pointer_presented(std::uint64_t frame, bool success, bool) { native_pointer_presented(frame,success); }
void native_pointer_presented(std::uint64_t frame, bool success, bool viewport, const ::at1::dialogue_scene::Receipt &) {
    native_pointer_presented(frame,success,viewport);
}
void native_pointer_presented(std::uint64_t frame,bool success,bool viewport,const ::at1::dialogue_scene::Receipt &side,desktop_input::GeometryReceipt) {
    native_pointer_presented(frame,success,viewport,side);
}
}
namespace ps2::gs::gpu::stat {
bool g_on = false;
void state_loaded() {}
void shape(const State &, std::uint64_t, const Vertex *, int, std::uint32_t, int, int, int, int,
           std::uint64_t, std::uint64_t) { fake::forbidden(); }
void upload(std::uint32_t, std::uint32_t, std::uint32_t, int, int, std::uint32_t, std::uint32_t, std::uint64_t) { fake::forbidden(); }
void local_copy(std::uint32_t, std::uint32_t, std::uint32_t, int, int, std::uint32_t, std::uint32_t) { fake::forbidden(); }
void batch(std::uint32_t, const char *) { fake::forbidden(); }
void clut_load() { fake::forbidden(); }
}

// These tests pass canonical retained pictures through the real submit owner,
// but never construct a native color/depth pair. Keep the optional replay
// owner unreachable instead of faking a successful recording or receipt.
namespace at1::wgpu_scene {
ScenePlayback::ScenePlayback(WGPUDevice,std::int64_t delay) : delay_ns_(delay) { fake::unexpected_motion(); }
ScenePlayback::~ScenePlayback() = default;
MotionPresenter::MotionPresenter(WGPUDevice device) : playback_(device,0), owner_(0) { fake::unexpected_motion(); }
void MotionPresenter::reset() noexcept { fake::unexpected_motion(); }
void MotionPresenter::expire_outputs(std::int64_t) noexcept { fake::unexpected_motion(); }
bool MotionPresenter::paired() const noexcept { fake::unexpected_motion(); }
bool MotionPresenter::arm_midpoint(std::int64_t, std::int64_t, std::int64_t) noexcept { fake::unexpected_motion(); }
bool MotionPresenter::publish(const MotionSource &, MotionScene::Lease, bool) { fake::unexpected_motion(); }
ScenePlayback::SourceTicket MotionPresenter::publish(const MotionSource &, const EffectRenderer &, const AuthoredPose &,
    const effect_author::Group &, hse_source::Opacity) { fake::unexpected_motion(); }
bool HeldSceneTarget::disjoint(const HeldSceneTarget &) const noexcept { fake::unexpected_motion(); }
HeldSceneTarget::Lease HeldSceneTarget::retain(PoseTarget,std::uint64_t,WGPUTexture,WGPUTexture,std::uint32_t,float) {
    fake::unexpected_motion();
}
}

namespace ps2::gs::gpu::hw {
bool g_memlog = false;
bool scene_pending() {
    if (fake::scene_pending_hook) fake::scene_pending_hook();
    return fake::scene_cursor < fake::scene_ops.size();
}
bool scene_before(std::uint32_t at) { return scene_pending() && fake::scene_ops[fake::scene_cursor].at <= at; }
bool scene_init(Context &) { fake::forbidden(); return false; }
void scene_batch(const SceneBatch &b, bool, std::uint32_t, std::span<const std::uint32_t>) {
    fake::check(!fake::scene_prepared && b.prim_count && b.setups, "invalid native scene input");
    if (fake::scene_input_observer) fake::scene_input_observer(b);
    fake::scene_ops.push_back({fake::scene_at, b.setups[22], fake::scene_draw_observer});
}
FringePosition scene_fringe_position(const FringeMaterial &, const std::uint32_t *) { fake::forbidden(); return {}; }
void scene_writer(std::uint64_t, std::uint64_t, std::uint32_t, const std::uint32_t *, SceneUploadParams, SceneUploadOrigin) {
    // This boundary does not simulate native texture updates.

}
void scene_begin_uploads() {}
void scene_end_uploads() {}
SceneCanvas scene_canvas(const native_ui_bridge::Target &, const at1::native_ui::Canvas &,
                         std::uint32_t) { fake::forbidden(); return {}; }
void scene_extent(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, bool) {}
void scene_extent(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, bool, float) {}
bool scene_unclipped_visible(const std::uint32_t *, const std::uint32_t *, int, const char **reason) {
    if (reason) *reason = "fixture";
    return false;
}
void scene_audit_wide_refusal(WideRefusal, const char *, std::uint64_t, std::uint32_t,
                              const std::array<std::uint32_t,5> &) { fake::forbidden(); }
ScenePicture scene_picture(const SceneDisplay &, bool, bool) {
    // No texture is produced by the recording fixture. Exercise the packed
    // scanout path without treating it as a fallback renderer.
    return {};
}
void scene_party_finish_source(std::uint64_t,bool) {}
void scene_motion_capture(bool enabled) noexcept { if (enabled) fake::unexpected_motion(); }
bool scene_motion_capturing() noexcept { return false; }
void scene_motion_audit(std::uint64_t) noexcept {} // no native scene to inspect
std::optional<SceneMotionFrame> take_scene_motion(std::uint64_t frame,std::uint64_t layout) noexcept {
    if (frame && frame==fake::test_motion_seal && layout==4)
        return SceneMotionFrame{.picture=frame,.layout=layout};
    fake::unexpected_motion();
}
::at1::wgpu_scene::EffectRenderer &scene_motion_renderer() noexcept { fake::unexpected_motion(); }
void scene_seal(WGPUBuffer, std::uint32_t) { fake::forbidden(); }
SceneTexture scene_seal_texture(SceneTextureDestination, void *) { fake::forbidden(); return {}; }
void scene_reset(bool source_replaced) {
    if (!fake::scene_reset_observer) fake::forbidden();
    fake::scene_reset_observer(source_replaced);
}
void scene_position(std::uint32_t at) { fake::scene_at = at; }
void scene_prepare(WGPUBuffer) {
    fake::check(scene_pending() && !fake::scene_prepared, "unexpected native scene prepare");
    for (const auto &op : fake::scene_ops) {
        const auto kind = detail::scene_command_at(op.at);
        fake::check(kind == SceneCommand::raster || kind == SceneCommand::frozen_raster,
                    "scene work lost its position in the production command stream");
    }
    fake::scene_prepared = true;
    fake::scene_closed = false;
}
void scene_submitted() {
    fake::check(fake::scene_prepared && !scene_pending(), "native work not retired at handoff");
    fake::scene_closed = true;
    fake::scene_prepared = false;
    fake::scene_ops.clear();
    fake::scene_cursor = 0;
}
std::uint64_t scene_encounter_field(SceneColorTarget) { return 0; }
bool has_dirty_surfaces() { return fake::native_dirty_pages.any(); }
bool copy_resident_attachment(WGPUCommandEncoder,WGPUComputePassEncoder &,unsigned,bool,
                              WGPUBuffer,std::uint64_t,const unsigned *,const unsigned *,unsigned,
                              const std::bitset<512> &,const std::bitset<512> &) { fake::forbidden(); return false; }
bool copy_native_attachment(WGPUCommandEncoder,WGPUComputePassEncoder &,WGPUBuffer,
                            const unsigned *,unsigned,const std::bitset<512> &) { fake::forbidden(); return false; }
WGPUBuffer gather_native_palette(WGPUCommandEncoder,WGPUComputePassEncoder &,WGPUBuffer,
                                unsigned,unsigned,unsigned,const std::bitset<512> &) { fake::forbidden(); return nullptr; }
bool dirty_surfaces_touch(const std::bitset<512> &pages) { return (fake::native_dirty_pages & pages).any(); }
bool scene_palette_batch_disjoint(std::uint32_t,const std::bitset<512> &) { fake::forbidden(); return false; }
void export_dirty_surfaces(WGPUCommandEncoder enc, const std::bitset<512> *required) {
    fake::check(!enc->compute_open, "native memory export was encoded inside a transfer pass");
    const auto pages = required ? fake::native_dirty_pages & *required : fake::native_dirty_pages;
    texture_import::versions.write(pages);
    fake::native_dirty_pages &= ~pages;
}
void source_memory_written() { texture_import::invalidate(); }
void source_memory_written(const std::bitset<512> &pages) { texture_import::versions.write(pages); }
void source_palette_written(const std::uint32_t *record) { texture_import::versions.latch(record); }
WGPUComputePassEncoder scene_encode(WGPUCommandEncoder &enc, std::uint32_t after, WGPUComputePassEncoder pass,
                                   WGPUBindGroup, SceneEncodeChunks *chunks,
                                   std::span<const ScenePaletteLatch> latches) {
    fake::check(latches.empty(), "ordered packed palette lives in the real WGPU fixture");
    fake::check(fake::scene_prepared, "native scene work encoded before preparation");
    if (scene_before(after)) ++fake::scene_encode_calls;
    if (scene_before(after) && pass) {
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
        pass = nullptr;
    }
    while (scene_before(after)) {
        const auto op = fake::scene_ops[fake::scene_cursor++];
        fake::native_dirty_pages |= std::exchange(fake::next_scene_dirty_pages, {});
        enc->ops.push_back([op] {
            if (op.observe) op.observe();
            fake::executed.push_back(kSceneDraw);
            ++fake::scene_draws;
            if (fake::observe_scene_palettes) {
                std::vector<std::uint32_t> raw(512);
                for (std::uint32_t k = 0; k < 512; ++k)
                    raw[k] = fake::word(g_clut, op.slot * 512 + k);
                fake::scene_palettes.push_back(std::move(raw));
            }
        });
        if (fake::force_scene_chunk) {
            fake::check(chunks && chunks->split && !pass, "no closed native prefix boundary");
            chunks->split(chunks->context,enc);
            if (fake::scene_cut_hook) fake::scene_cut_hook();
        }
    }
    return pass;
}
void memlog_report(void *, void *, std::uint64_t) { fake::forbidden(); }
}
extern "C" {
WGPUBuffer wgpuDeviceCreateBuffer(WGPUDevice, const WGPUBufferDescriptor *d) { fake::gpu_boundary(); return fake::buffer(d->size); }
void wgpuBufferRelease(WGPUBuffer b) {
    fake::gpu_boundary();
    fake::check(b->map != WGPUBufferImpl::pending && b->map != WGPUBufferImpl::mapped, "released an in-flight readback buffer");
} // retired references stay alive until this short-lived process exits
WGPUBindGroup wgpuDeviceCreateBindGroup(WGPUDevice, const WGPUBindGroupDescriptor *d) {
    fake::gpu_boundary();
    auto owner = std::make_unique<WGPUBindGroupImpl>(); const auto g = owner.get();
    for (std::size_t i = 0; i < d->entryCount; ++i) g->buffers[d->entries[i].binding] = d->entries[i].buffer;
    fake::owned_groups.push_back(std::move(owner));
    return g;
}
void wgpuBindGroupAddRef(WGPUBindGroup) { fake::unexpected_motion(); }
void wgpuBindGroupRelease(WGPUBindGroup) { fake::gpu_boundary(); }
void wgpuBindGroupLayoutRelease(WGPUBindGroupLayout) { fake::forbidden(); }
void wgpuComputePipelineRelease(WGPUComputePipeline) { fake::forbidden(); }
void wgpuRenderPipelineRelease(WGPURenderPipeline) { fake::forbidden(); }
void *wgpuBufferGetMappedRange(WGPUBuffer,std::size_t,std::size_t) { fake::forbidden(); return nullptr; }
std::uint64_t wgpuBufferGetSize(WGPUBuffer) { fake::forbidden(); return 0; }
WGPUBindGroupLayout wgpuComputePipelineGetBindGroupLayout(WGPUComputePipeline,std::uint32_t) { fake::forbidden(); return nullptr; }
WGPUBindGroupLayout wgpuRenderPipelineGetBindGroupLayout(WGPURenderPipeline,std::uint32_t) { fake::forbidden(); return nullptr; }
void wgpuQueueWriteBuffer(WGPUQueue, WGPUBuffer b, std::uint64_t offset, const void *data, std::size_t size) {
    fake::gpu_boundary();
    if (b == ps2::gs::gpu::g_blit_params) ++fake::blit_writes;
    if (b == ps2::gs::gpu::g_cache) { ++fake::cache_writes; fake::cache_bytes += size; }
    if (b == ps2::gs::gpu::g_data) fake::arena_upload_bytes += size;
    if (size) std::memcpy(b->data() + offset, data, size);
}
WGPUCommandEncoder wgpuDeviceCreateCommandEncoder(WGPUDevice, const WGPUCommandEncoderDescriptor *) { fake::gpu_boundary(); return new WGPUCommandEncoderImpl; }
WGPUComputePassEncoder wgpuCommandEncoderBeginComputePass(WGPUCommandEncoder e, const WGPUComputePassDescriptor *) {
    fake::check(!e->compute_open, "nested compute pass"); e->compute_open = true;
    return new WGPUComputePassEncoderImpl{e};
}
void wgpuComputePassEncoderSetPipeline(WGPUComputePassEncoder p, WGPUComputePipeline v) { p->pipeline = v; }
void wgpuComputePassEncoderSetBindGroup(WGPUComputePassEncoder p, std::uint32_t, WGPUBindGroup g, std::size_t n, const std::uint32_t *offset) {
    p->group = g; p->offset = n ? *offset : 0;
}
void wgpuComputePassEncoderDispatchWorkgroups(WGPUComputePassEncoder p, std::uint32_t x, std::uint32_t y, std::uint32_t) {
    const auto group = p->group; const auto pipeline = p->pipeline; const auto offset = p->offset;
    p->encoder->ops.push_back([=] { fake::compute(group, pipeline, offset, x, y); });
}
void wgpuComputePassEncoderEnd(WGPUComputePassEncoder p) { p->encoder->compute_open = false; }
void wgpuComputePassEncoderRelease(WGPUComputePassEncoder p) { delete p; }
WGPUCommandBuffer wgpuCommandEncoderFinish(WGPUCommandEncoder e, const WGPUCommandBufferDescriptor *) {
    fake::gpu_boundary();
    if (fake::finish_hook) fake::finish_hook();
    fake::check(!e->compute_open, "finish before compute pass ended");
    if (std::exchange(fake::refuse_finish,false)) return nullptr;
    return new WGPUCommandBufferImpl{std::move(e->ops)};
}
void wgpuQueueSubmit(WGPUQueue, std::size_t count, const WGPUCommandBuffer *cmd) {
    fake::gpu_boundary();
    if (fake::submit_hook) fake::submit_hook();
    if (fake::hold_fences)
        fake::check(WGPUSubmissionIndex(fake::submits + 1) - fake::retired <= fake::observed_fence_budget, "submitted past the live fence bound");
    ++fake::submits;
    for (std::size_t i = 0; i < count; ++i) for (auto &op : cmd[i]->ops) op();
}
WGPUSubmissionIndex wgpuQueueSubmitForIndex(WGPUQueue queue, std::size_t count, const WGPUCommandBuffer *cmd) {
    wgpuQueueSubmit(queue, count, cmd);
    return WGPUSubmissionIndex(fake::submits);
}
void wgpuCommandBufferRelease(WGPUCommandBuffer b) { delete b; }
void wgpuCommandEncoderRelease(WGPUCommandEncoder e) { delete e; }
void wgpuCommandEncoderClearBuffer(WGPUCommandEncoder e, WGPUBuffer b, std::uint64_t offset, std::uint64_t size) {
    fake::check(!e->compute_open && offset+size<=b->bytes.size(),"ordered dense clear bounds or pass");
    e->ops.push_back([=]{ std::memset(b->data()+offset,0,size); });
}
void wgpuCommandEncoderCopyBufferToTexture(WGPUCommandEncoder e, const WGPUTexelCopyBufferInfo *, const WGPUTexelCopyTextureInfo *, const WGPUExtent3D *) {
    fake::check(!e->compute_open, "native effect publication encoded inside an open compute pass");
}
void wgpuCommandEncoderCopyBufferToBuffer(WGPUCommandEncoder e, WGPUBuffer from, std::uint64_t off, WGPUBuffer to, std::uint64_t dst, std::uint64_t size) {
    fake::check(!e->compute_open, "readback copy encoded inside an open compute pass");
    e->ops.push_back([=] {
        fake::check(to->map == WGPUBufferImpl::unmapped || to->map == WGPUBufferImpl::failed, "copy submitted to a mapped buffer");
        fake::check(off + size <= from->bytes.size() && dst + size <= to->bytes.size(), "buffer copy out of bounds");
        std::memcpy(to->data() + dst, from->data() + off, size);
        to->copy_submit = fake::submits;
        ++fake::buffer_copies;
        fake::copy_records.push_back({from, to, off, dst, size, fake::submits});
    });
}
WGPUFuture wgpuBufferMapAsync(WGPUBuffer b, WGPUMapMode, std::size_t offset, std::size_t size, WGPUBufferMapCallbackInfo cb) {
    fake::check(b->map == WGPUBufferImpl::unmapped || b->map == WGPUBufferImpl::failed, "duplicate map of a busy buffer");
    fake::check(b->copy_submit > 0 && offset + size <= b->bytes.size(), "map preceded its copy submit");
    const bool download = b == ps2::gs::gpu::g_readback || b == ps2::gs::gpu::g_pending.buffer;
    if (download) fake::check(ps2::gs::gpu::post::try_idle(), "download map preceded post::drain");
    b->map = WGPUBufferImpl::pending; ++fake::maps;
    fake::pending_maps.push_back({b, cb, download ? fake::next_map_status : WGPUMapAsyncStatus_Success});
    if (download) fake::next_map_status = WGPUMapAsyncStatus_Success;
    if (!fake::defer_maps) fake::complete_maps();
    return {};
}
const void *wgpuBufferGetConstMappedRange(WGPUBuffer b, std::size_t offset, std::size_t) {
    fake::check(b->map == WGPUBufferImpl::mapped, "CPU read before map completion");
    if (fake::null_range) { fake::null_range = false; return nullptr; }
    return b->data() + offset;
}
void wgpuBufferUnmap(WGPUBuffer b) { fake::check(b->map == WGPUBufferImpl::mapped, "unmap without completed map"); b->map = WGPUBufferImpl::unmapped; ++fake::unmaps; }
#ifndef AT1_HSE_SCENE_FIXTURE
namespace fake {
struct WorkDone { WGPUSubmissionIndex index; WGPUQueueWorkDoneCallbackInfo callback; };
std::deque<WorkDone> work_done;
}
WGPUFuture wgpuQueueOnSubmittedWorkDone(WGPUQueue, WGPUQueueWorkDoneCallbackInfo cb) {
    if (fake::hold_fences) fake::work_done.push_back({WGPUSubmissionIndex(fake::submits),cb});
    else cb.callback(WGPUQueueWorkDoneStatus_Success, {}, cb.userdata1, cb.userdata2);
    return {};
}
#endif
WGPUBool wgpuDevicePoll(WGPUDevice, WGPUBool wait, const WGPUSubmissionIndex *index) {
    fake::gpu_boundary();
    if (index && fake::hold_fences) {
        fake::check(wait && *index == fake::retired + 1, "expected a blocking wait on the next outstanding fence");
        if (fake::indexed_wait_hook) fake::indexed_wait_hook();
        fake::oldest_waits.push_back(*index);
    }
    if (wait) { ++fake::blocking_polls; fake::complete_maps(); }
    if (!fake::hold_fences || (wait && (!index || fake::empty_on_wait))) fake::retired = fake::submits;
    else if (wait && index) fake::retired = *index;
#ifndef AT1_HSE_SCENE_FIXTURE
    while (!fake::work_done.empty() && fake::work_done.front().index<=fake::retired) {
        const auto cb=fake::work_done.front().callback;
        fake::work_done.pop_front();
        cb.callback(WGPUQueueWorkDoneStatus_Success, {}, cb.userdata1, cb.userdata2);
    }
#endif
    return fake::retired == WGPUSubmissionIndex(fake::submits);
}
void wgpuInstanceProcessEvents(WGPUInstance) { fake::complete_maps(); }
namespace fake { void (*before_surface_present)() = nullptr; }
WGPUStatus wgpuSurfacePresent(WGPUSurface) {
    fake::gpu_boundary();
    if (fake::before_surface_present) fake::before_surface_present();
    return WGPUStatus_Success;
}
void wgpuSurfaceGetCurrentTexture(WGPUSurface, WGPUSurfaceTexture *s) {
    fake::gpu_boundary();
    if (fake::hold_fences)
        fake::check(WGPUSubmissionIndex(fake::submits) - fake::retired < fake::observed_fence_budget, "acquired a surface image before freeing a submission slot");
    s->status = WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal; s->texture = reinterpret_cast<WGPUTexture>(2);
}
WGPUTextureView wgpuTextureCreateView(WGPUTexture, const WGPUTextureViewDescriptor *) { return reinterpret_cast<WGPUTextureView>(3); }
WGPUTexture wgpuDeviceCreateTexture(WGPUDevice,const WGPUTextureDescriptor *) { fake::unexpected_motion(); }
void wgpuSurfaceConfigure(WGPUSurface, const WGPUSurfaceConfiguration *) {}
void wgpuTextureViewRelease(WGPUTextureView) {}
void wgpuTextureRelease(WGPUTexture) {}
// Final-present capture is opt-in and not part of this upload/VRAM fixture.
std::uint32_t wgpuTextureGetWidth(WGPUTexture) { std::abort(); }
std::uint32_t wgpuTextureGetHeight(WGPUTexture) { std::abort(); }
WGPUTextureFormat wgpuTextureGetFormat(WGPUTexture) { std::abort(); }
WGPUTextureUsage wgpuTextureGetUsage(WGPUTexture) { std::abort(); }
void wgpuCommandEncoderCopyTextureToBuffer(WGPUCommandEncoder, const WGPUTexelCopyTextureInfo *,
                                          const WGPUTexelCopyBufferInfo *, const WGPUExtent3D *) { std::abort(); }
WGPUQuerySet wgpuDeviceCreateQuerySet(WGPUDevice, const WGPUQuerySetDescriptor *d) {
    auto q = std::make_unique<WGPUQuerySetImpl>(); q->count = d->count;
    const auto result = q.get(); fake::owned_queries.push_back(std::move(q)); return result;
}
void wgpuCommandEncoderResolveQuerySet(WGPUCommandEncoder e, WGPUQuerySet q, std::uint32_t first, std::uint32_t count, WGPUBuffer target, std::uint64_t offset) {
    fake::check(!e->compute_open && first + count <= q->count, "invalid diagnostic query resolve");
    e->ops.push_back([=] { std::memset(target->data() + offset, 0, count * 8); }); // no GPU timing claim
}
WGPURenderPassEncoder wgpuCommandEncoderBeginRenderPass(WGPUCommandEncoder e, const WGPURenderPassDescriptor *) { return new WGPURenderPassEncoderImpl{e}; }
void wgpuRenderPassEncoderSetViewport(WGPURenderPassEncoder p, float x, float y, float w, float h, float, float) {
    p->rect = {int(x), int(y), int(w), int(h)};
}
void wgpuRenderPassEncoderSetScissorRect(WGPURenderPassEncoder, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) { fake::forbidden(); }
void wgpuRenderPassEncoderSetPipeline(WGPURenderPassEncoder, WGPURenderPipeline) {}
void wgpuRenderPassEncoderSetBindGroup(WGPURenderPassEncoder, std::uint32_t, WGPUBindGroup, std::size_t, const std::uint32_t *) {}
void wgpuRenderPassEncoderDraw(WGPURenderPassEncoder p, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
    if (fake::present_record_hook) fake::present_record_hook();
    const auto rect = p->rect;
    p->encoder->ops.push_back([=] { fake::pictures.push_back({rect, fake::word(ps2::gs::gpu::g_blit_params, 5), fake::word(ps2::gs::gpu::g_blit_params, 6)}); });
}
void wgpuRenderPassEncoderEnd(WGPURenderPassEncoder) {}
void wgpuRenderPassEncoderRelease(WGPURenderPassEncoder p) { delete p; }
WGPUComputePipeline wgpuDeviceCreateComputePipeline(WGPUDevice, const WGPUComputePipelineDescriptor *) { fake::forbidden(); return nullptr; }
WGPUShaderModule wgpuDeviceCreateShaderModule(WGPUDevice, const WGPUShaderModuleDescriptor *) { fake::forbidden(); return nullptr; }
void wgpuDevicePushErrorScope(WGPUDevice, WGPUErrorFilter) { fake::forbidden(); }
WGPUFuture wgpuDevicePopErrorScope(WGPUDevice, WGPUPopErrorScopeCallbackInfo) { fake::forbidden(); return {}; }
void wgpuShaderModuleRelease(WGPUShaderModule) { fake::forbidden(); }
}
int main(int argc, char **argv) {
    try {
        fake::check(argc == 2, "expected one fixture case");
        fake::init();
        const std::string test(argv[1]);
        if (test == "bulk") fake::bulk();
        else if (test == "resident-images") fake::resident_images();
        else if (test == "rendered-image-pages") fake::rendered_page_provenance();
        else if (test == "ring") fake::ring();
        else if (test == "rendered-pages") fake::rendered_pages();
        else if (test == "ordering") fake::ordering();
        else if (test == "wrapped-reader-order") fake::wrapped_reader_order();
        else if (test == "wrapped-feedback") fake::wrapped_feedback();
        else if (test == "wrapped-draw-order") fake::wrapped_draw_order();
        else if (test == "readback") fake::readback(false);
        else if (test == "readback-profile") fake::readback(true);
        else if (test == "clut-reuse") fake::clut_reuse();
        else if (test == "clut-locale-observe") fake::clut_locale_observe();
        else if (test == "clut-bind-budget-locale") fake::clut_bind_budget(false);
        else if (test == "clut-bind-budget-native") fake::clut_bind_budget(true);
        else if (test == "clut-budget") fake::clut_budget(512);
        else if (test == "clut-budget-96") fake::clut_budget(96);
        else if (test == "aspect") fake::aspect();
        else if (test == "submission-pressure") fake::submission_pressure();
        else if (test == "repeat-pending-work") fake::repeat_pending_work();
        else if (test == "scene-post") fake::scene_post();
        else if (test == "scene-chunk") fake::scene_post(true);
        else if (test == "scene-chunk-trace") fake::scene_post(true, true);
        else if (test == "prepare-next-source") fake::prepare_next_source();
        else if (test == "scene-chunk-overlap") fake::scene_post(true, false, true);
        else if (test == "scene-chunk-default-trace") fake::scene_post(true, true, true);
        else if (test == "scene-chunk-capture") fake::scene_post(true, false, false, true);
        else if (test == "scene-prefix-pressure") fake::scene_prefix_post(false,0,true);
        else if (test == "scene-prefix-post") fake::scene_prefix_post(false);
        else if (test == "scene-prefix-coalesced") fake::scene_prefix_post(true);
        else if (test == "scene-suffix-prefinish") fake::scene_prefix_post(false,1);
        else if (test == "scene-surface-overlap") fake::scene_prefix_post(false,5);
        else if (test == "scene-surface-prefinish") fake::scene_prefix_post(false,6);
        else if (test == "scene-suffix-null") fake::scene_prefix_post(false,2);
        else if (test == "scene-suffix-prefix-null") fake::scene_prefix_post(false,3);
        else if (test == "scene-suffix-already-ready") fake::scene_prefix_post(false,4);
        else if (test == "live-trace") {
            fake::finish_hook = [] { std::this_thread::sleep_for(std::chrono::milliseconds(4)); };
            fake::feed(fake::state(ps2::gs::PSMCT32, 128, 1, 0, 0, 1, 1), fake::bytes(4, 1));
            fake::finish();
            fake::check(fake::uploads == 1, "observer changed source dispatch");
            if (ps2::tail_trace::defer_slow_steps()) ps2::tail_trace::slow_journal().finish(stderr);
        }
        else if (test == "hazards") fake::hazards();
        else if (test == "image-shadow") fake::transfer_shadow(false);
        else if (test == "copy-shadow") fake::transfer_shadow(true);
        else if (test == "physical-wrap-shadow") fake::physical_wrap_shadow();
        else fake::forbidden();
        std::printf("GPU upload batching CPU: PASS (%s; %d assertions)\n", argv[1], fake::checks);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "GPU upload batching CPU: FAIL: %s\n", e.what());
        return 1;
    }
}
