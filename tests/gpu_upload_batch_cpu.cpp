// Actual production upload, cache ring, pre-op grouping, submit and download.
// Only the WebGPU C boundary is interpreted on the CPU; no graphics API opens.
#include "gs/gpu/gpu.cpp"
#include "gs/gs.cpp"
#include <functional>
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
std::size_t tile_backlog = 0;
WGPUMapAsyncStatus next_map_status = WGPUMapAsyncStatus_Success;
struct MapRequest { WGPUBuffer buffer; WGPUBufferMapCallbackInfo callback; WGPUMapAsyncStatus status; };
struct BufferCopy { WGPUBuffer from, to; std::uint64_t offset, destination, bytes; int submit; };
std::vector<MapRequest> pending_maps;
std::vector<BufferCopy> copy_records;
std::vector<std::unique_ptr<WGPUQuerySetImpl>> owned_queries;
std::uint64_t cache_bytes = 0, arena_upload_bytes = 0;
std::vector<std::vector<std::uint32_t>> observed_cluts, raster_palettes;
std::vector<Pipeline> executed;
bool palette_consumer = false;
bool mixed_scene = false, scene_prepared = false, scene_closed = false;
int scene_draws = 0;
struct Picture { ps2::native_video::Rect rect; std::uint32_t width, height; };
std::vector<Picture> pictures;
std::vector<std::pair<std::uint64_t, bool>> acknowledgements;
std::vector<std::unique_ptr<WGPUBufferImpl>> owned_buffers;
std::vector<std::unique_ptr<WGPUBindGroupImpl>> owned_groups;
void check(bool ok, const char *why) { ++checks; if (!ok) throw std::runtime_error(why); }
void forbidden() { throw std::runtime_error("unrelated hardware/worker route was executed"); }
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
    if (kind == kResolve) {
        // Boundary interpreter of resolve's first-sample load, NOT GPU/WGSL validation.
        ++resolves;
        for (std::uint32_t k = 0; k < x * y * 64 && prm(0) + k < kMemorySize / 4; ++k)
            put(group->buffers[5], prm(0) + k, word(group->buffers[0], (prm(0) + k) * g_scale * g_scale));
    } else if (kind == kRaster) {
        // Recording palette consumer only, NOT a CPU implementation of WGSL.
        check(palette_consumer, "unexpected raster consumer");
        const auto slot = word(data, prm(2) + 22);
        std::vector<std::uint32_t> raw(512);
        for (std::uint32_t k = 0; k < 512; ++k) raw[k] = word(group->buffers[4], slot * 512 + k);
        raster_palettes.push_back(std::move(raw));
    } else if (kind == kUpload) {
        ++uploads;
        for (std::uint32_t j = 0; j < prm(1); ++j) {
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
    for (int k = 0; k < kPipelines; ++k) g_pipelines[k] = reinterpret_cast<WGPUComputePipeline>(std::uintptr_t(k + 1));
    dec_reset();
}
void finish() { flush_all(); submit(); post::drain(); }
State state(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y, std::uint32_t w, std::uint32_t h) {
    State s{};
    s.bitbltbuf = std::uint64_t(bp) << 32 | std::uint64_t(bw) << 48 | std::uint64_t(psm) << 56;
    s.trxpos = std::uint64_t(x) << 32 | std::uint64_t(y) << 48;
    s.trxreg = w | std::uint64_t(h) << 32;
    return s;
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
void reference(const State &s, const std::vector<std::uint8_t> &b) {
    const auto psm = std::uint32_t(s.bitbltbuf >> 56), w = std::uint32_t(s.trxreg), h = std::uint32_t(s.trxreg >> 32);
    const auto bpp = ps2::gs::gpu::bits_per_pixel(psm);
    for (std::uint32_t k = 0; k < w * h; ++k)
        write_pixel(psm, std::uint32_t(s.bitbltbuf >> 32) & 16383u, std::uint32_t(s.bitbltbuf >> 48) & 63u,
                    (std::uint32_t(s.trxpos >> 32) + k % w) & 2047u, (std::uint32_t(s.trxpos >> 48) + k / w) & 2047u,
                    bits(b.data(), std::size_t(k) * bpp, bpp));
}
std::vector<std::uint8_t> snapshot() { return {ps2::gs::memory(), ps2::gs::memory() + kMemorySize}; }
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
void readback(bool profile) {
    defer_maps = true;
    g_device = reinterpret_cast<WGPUDevice>(1); // fake handle selects native pump()->DevicePoll(wait=true)
    if (profile) {
        const auto path = std::string(std::getenv("AGENT_OUT_DIR")) + "/readback-profile.txt";
        g_profile_out = std::fopen(path.c_str(), "w");
        check(g_profile_out != nullptr, "cannot open isolated profile output");
        g_profile_from = 0; g_profile_to = 2; g_timestamps = true;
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
        dec_reset();
        load_clut(std::uint64_t(PSMT4) << 20 | std::uint64_t(128) << 37, 0);
        const auto commands_before = executed.size();
        before = submits;
        actual.assign(kMemorySize, 0xCC);
        check(download_async(actual.data(), offset, size, 71), "async request refused while idle");
        check(executed.size() == commands_before + (scale == 1 ? 1 : 2) && executed[commands_before] == kLoadClut
              && (scale == 1 || executed.back() == kResolve), "download reordered or dropped its pending pre-op/resolve");
        assert_copy(before, scale == 1 ? g_vram : g_scratch, g_pending.buffer, offset, size, "async resolve and copy used more than one QueueSubmit");
        check(g_pending.busy && !g_pending.ready && pending_maps.size() == 1, "async did not retain a deferred pending map");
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
    if (profile) { std::fclose(g_profile_out); g_profile_out = nullptr; }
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
    dec_reset(); load_clut(t, 0); finish(); exact();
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
    palette_consumer = true; g_decode = false;
    auto &b = g_batch;
    std::uint32_t shape[kPrimWords] = {}; shape[1] = 3;
    b.prims.append(shape, kPrimWords); b.setups.assign(kSetupWords, 0); b.setups[22] = g_clut_slot;
    b.fbp = 128; b.fbw = 1; b.fpsm = PSMCT32; b.minx = b.miny = b.maxx = b.maxy = 0;
    const auto commands_before = executed.size(), draws_before = raster_palettes.size();
    load_clut(t, 0); finish(); exact();
    check(cluts == n + 3 && raster_palettes.size() == draws_before + 1 && raster_palettes.back() == expected,
          "pending draw was skipped or read a different historical palette");
    check(executed[commands_before] == kRaster && executed[commands_before + 1] == kLoadClut,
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
    g_dec_on = false; load_clut(last, 0); load_clut(last, 0); finish(); exact();
    check(cluts == ring_before + int(kClutSlots + 3) + 1, "untracked mode incorrectly skipped CLUT work");
    std::printf("clut-reuse: 1902 requests -> 1 dispatch; raw 512-entry palettes, alias/copy/pending-draw order, reset, slot wrap exact\n");
}
void clut_locale_reuse() {
    const auto *locale = std::getenv("AT1_CLUT_LOCALE");
    check(locale != nullptr, "self-contained locale fixture root not supplied");
    g_hd.enable_original_tracking(true);
    g_hd.configure("", locale);
    g_battle_probe.enable_original_tracking(true);
    check(g_hd.locale_only_palette_tracking() && g_hd.indexed() == 2 && g_hd.source_keys(),
          "synthetic locale did not exercise both replacement lookup styles");
    const bool reference_loads = observe_locale_clut();
    palette_consumer = true;
    g_decode = false;
    constexpr unsigned A = 128, B = 256, T = 512;
    const auto tex = [](unsigned cbp, unsigned csa, bool csm2 = false,
                        unsigned psm = PSMT4, unsigned cpsm = PSMCT32) {
        return std::uint64_t(T) | 1ull << 14 | std::uint64_t(psm) << 20 |
            std::uint64_t(cbp) << 37 | std::uint64_t(cpsm) << 51 |
            std::uint64_t(csm2) << 55 | std::uint64_t(csa) << 56;
    };
    const auto a = tex(A, 3), b = tex(B, 5, true), unknown = tex(B, 6);
    const std::uint64_t tc = 1u | 2u << 6 | 4u << 12;
    constexpr unsigned a_color = 0x80765432, b_color = 0x80112233, changed_color = 0x80e04020;
    const auto color_bytes = [](unsigned color) {
        return std::vector<std::uint8_t>{std::uint8_t(color), std::uint8_t(color >> 8),
                                       std::uint8_t(color >> 16), std::uint8_t(color >> 24)};
    };
    std::vector<std::uint32_t> expected(512);
    for (unsigned k = 0; k < 512; ++k) put(g_clut, k, expected[k] = 0x81a00000u + k);
    std::uint64_t fingerprint = 14695981039346656037ull;
    const auto digest = [&](std::uint64_t value) { fingerprint = (fingerprint ^ value) * 1099511628211ull; };
    const auto oracle = [&](std::uint64_t t, std::uint64_t lut) {
        const unsigned bp = (t >> 37) & 16383u, cpsm = (t >> 51) & 15u, psm = (t >> 20) & 63u;
        const bool eight = psm == PSMT8 || psm == PSMT8H, csm2 = (t >> 55) & 1u;
        const unsigned csa = (t >> 56) & 31u;
        for (unsigned k = 0; k < (eight ? 256u : 16u); ++k) {
            const unsigned j = eight ? (k & ~24u) | ((k & 8u) << 1) | ((k & 16u) >> 1) : k;
            const unsigned x = csm2 ? ((lut >> 6) & 63u) * 16 + k : eight ? j & 15u : k & 7u;
            const unsigned y = csm2 ? (lut >> 12) & 1023u : eight ? j >> 4 : k >> 3;
            const unsigned entry = csm2 ? (csa * 16 + k) & 511u : eight ? k : (csa & 15u) * 16 + k;
            expected[entry] = read_pixel(cpsm, bp, csm2 ? lut & 63u : 1u, x, y);
        }
    };
    const auto exact = [&](std::uint64_t t, std::uint64_t lut) {
        finish();
        oracle(t, lut);
        for (unsigned k = 0; k < 512; ++k) {
            const auto value = word(g_clut, g_clut_slot * 512 + k);
            check(value == expected[k], "locale reload changed raw palette/inherited entries");
            digest(value);
        }
        // Compare both public CPU consumers with the original-load run,
        // including entries that remain unknown. No private state is patched.
        for (auto *consumer : {&g_hd, &g_battle_probe}) for (unsigned csa = 0; csa < 16; ++csa) {
            at1::hd::SnapshotStatus status{};
            const auto shot = consumer->snapshot({tex(A, csa), 0, 0, g_clut_slot, false}, &status);
            digest(unsigned(status));
            if (shot) for (auto pixel : shot->pixels) digest(pixel);
        }
    };
    const auto sample = [&](at1::hd::Consumer &consumer, std::uint64_t t, bool valid, unsigned color = 0) {
        at1::hd::SnapshotStatus status{};
        const auto shot = consumer.snapshot({t, 0, 0, g_clut_slot, false}, &status);
        check(valid ? shot && shot->pixels == std::vector<std::uint32_t>{color}
                    : !shot && status == at1::hd::SnapshotStatus::unknown_palette,
              "CPU palette consumer changed raw value or knownness");
    };
    const auto request = [&](std::uint64_t t, std::uint64_t lut, bool eligible, const char *why) {
        const auto slot = g_clut_slot;
        const auto hits = g_clut_reused, calls = g_clut_requests;
        const auto hd = g_hd.palette_observation(), battle_stamp = g_battle_probe.palette_observation();
        load_clut(t, lut);
        const bool reused = eligible && !reference_loads;
        check(g_clut_requests == calls + 1 && g_clut_reused == hits + unsigned(reused), why);
        check(g_clut_slot == (slot + unsigned(!reused)) % kClutSlots,
              "locale slot transition differs from the physical command stream");
        if (reused) check(hd == g_hd.palette_observation() && battle_stamp == g_battle_probe.palette_observation(),
                          "reusing a palette changed a CPU consumer certificate");
    };
    const auto queue_raster = [&](unsigned fb, bool depth) {
        auto &batch = g_batch;
        std::uint32_t shape[kPrimWords] = {}; shape[1] = 3;
        batch.prims.append(shape, kPrimWords); batch.setups.assign(kSetupWords, 0); batch.setups[22] = g_clut_slot;
        batch.fbp = fb; batch.fbw = 1; batch.fpsm = PSMCT32;
        batch.zte = batch.zwrite = depth; batch.zbp = B; batch.zpsm = PSMZ32;
        batch.rx1 = -2;
        batch.minx = batch.maxx = 32; batch.miny = batch.maxy = 4;
    };

    feed(state(PSMT4, T, 1, 0, 0, 1, 1), {0});
    feed(state(PSMCT32, A, 1, 0, 0, 1, 1), color_bytes(a_color));
    feed(state(PSMCT32, B, 1, 32, 4, 1, 1), color_bytes(b_color));
    finish();
    request(a, 0, false, "first locale load must allocate");
    request(a, 0, true, "CSM1 partial palette should reuse"); exact(a, 0);
    request(b, tc, false, "CSM2 different bank must inherit the current palette");
    request(b, tc, true, "CSM2 partial palette should reuse"); exact(b, tc);
    for (auto *consumer : {&g_hd, &g_battle_probe}) {
        sample(*consumer, a, true, a_color);
        sample(*consumer, b, true, b_color);
        sample(*consumer, unknown, false);
    }
    texflush();
    request(b, tc, true, "TEXFLUSH changed no raw palette bytes or source generation"); exact(b, tc);

    // Keep a prior draw alive while an aliased CT24 upload changes the next
    // palette. The old draw keeps its complete historical slot and alpha.
    queue_raster(1024, false);
    const auto old = expected;
    feed(state(PSMCT24, B, 1, 32, 4, 1, 1), {0x20, 0x40, 0xe0}, true);
    request(b, tc, false, "pending aliased IMAGE cannot reuse"); exact(b, tc);
    check(raster_palettes.size() == 1 && raster_palettes.front() == old && expected[5 * 16] == changed_color,
          "aliased upload changed a historical draw or lost the new palette");
    sample(g_hd, b, true, changed_color); sample(g_battle_probe, b, true, changed_color);
    request(b, tc, true, "completed source upload should recertify"); exact(b, tc);

    const auto at = hd_locate(PSMCT32, B, 1, 32, 4).word * 4;
    for (auto *consumer : {&g_hd, &g_battle_probe}) {
        consumer->invalidate(at, at + 4);
        sample(*consumer, b, true, changed_color); // existing palette is still latched
        request(b, tc, false, "one CPU mirror changed knownness without changing GPU bytes"); exact(b, tc);
        sample(*consumer, b, false);
        request(b, tc, true, "unchanged unknown entries must remain unknown on reuse"); exact(b, tc);
    }

    // Neither catalog publication changes the owner's stamp until the real
    // bind runs. Exercise each consumer independently, then reuse its new state.
    battle::active = battle::battle_resource_served = true;
    for (auto *owner : {&g_hd, &g_battle_probe}) {
        const auto stamp = owner->palette_observation();
        std::shared_ptr<const at1::resources::SourceCatalog> catalog = std::make_shared<at1::resources::SourceCatalog>();
        if (owner == &g_hd) std::atomic_store(&at1::resources::source_catalog, catalog);
        else std::atomic_store(&battle::sources, catalog);
        check(owner->palette_observation() == stamp, "source publication bypassed the render-owner bind");
        request(b, tc, false, "new source binding must revoke a CPU palette certificate"); exact(b, tc);
        check(owner->palette_observation().source_binding != stamp.source_binding, "catalog was not bound before reuse admission");
        request(b, tc, true, "unchanged newly bound catalog should reuse"); exact(b, tc);
    }
    battle::active = false;

    // A rejected request at a saturated epoch must finish the old recording
    // before binding a newly published catalog. In the synchronous owner the
    // finish callback observes that boundary directly; posted jobs already
    // own fully encoded commands before the next binding is published.
    const auto epoch = g_serial;
    const auto prior_binding = g_hd.palette_observation().source_binding;
    for (unsigned i = 0; i < 512; ++i) {
        const auto t = tex(A, i & 1u);
        request(t, 0, false, "alternating banks must fill the real allocation budget");
        oracle(t, 0);
    }
    std::shared_ptr<const at1::resources::SourceCatalog> later_catalog = std::make_shared<at1::resources::SourceCatalog>();
    std::atomic_store(&at1::resources::source_catalog, later_catalog);
    const bool synchronous = !can_post();
    finish_hook = [=] {
        if (synchronous) check(g_hd.palette_observation().source_binding == prior_binding,
                               "new catalog was bound before the previous epoch finished");
    };
    request(tex(A, 1), 0, false, "full epoch must retain original submit-then-bind ordering");
    post::drain();
    finish_hook = {};
    check(g_serial == epoch + 1 && g_clut_loads == 1 &&
          g_hd.palette_observation().source_binding != prior_binding,
          "full epoch did not submit and bind exactly at the new load");
    exact(tex(A, 1), 0);
    request(b, tc, false, "restore the partial palette for source-writer cases"); exact(b, tc);

    for (bool depth : {false, true}) {
        queue_raster(depth ? 1024 : B, depth);
        const auto before = executed.size();
        request(b, tc, false, "open framebuffer or depth writer can change palette source"); exact(b, tc);
        check(executed.size() == before + 2 && executed[before] == kRaster && executed[before + 1] == kLoadClut,
              "pending source writer was not ordered before real CLUT fallback");
    }
    // Same-address copy and non-overlapping upload both refresh the mirror
    // stamp conservatively. The following identical request can reuse again.
    feed(state(PSMCT32, 2048, 1, 0, 0, 1, 1), color_bytes(a_color)); finish();
    request(b, tc, false, "unrelated mirror upload must use the conservative fallback"); exact(b, tc);
    request(b, tc, true, "unrelated upload fallback should recertify"); exact(b, tc);
    State copy{};
    copy.bitbltbuf = 2048u | 1ull << 16 | std::uint64_t(B) << 32 | 1ull << 48;
    copy.trxpos = 32ull << 32 | 4ull << 48; copy.trxreg = 1ull | 1ull << 32;
    local_copy(copy);
    request(b, tc, false, "local copy writes the CLUT source"); exact(b, tc);
    sample(g_hd, b, true, a_color); sample(g_battle_probe, b, true, a_color);

    for (auto *consumer : {&g_hd, &g_battle_probe}) {
        consumer->reset();
        request(b, tc, false, "consumer reset cannot retain an old palette certificate"); exact(b, tc);
        request(b, tc, true, "unknown reset shadow should recertify"); exact(b, tc);
    }
    const auto before_config = g_hd.palette_observation();
    g_hd.configure("", locale);
    check(g_hd.palette_observation().revision == before_config.revision &&
          g_hd.palette_observation().generation != before_config.generation,
          "pack generation-only transition was not exercised");
    request(b, tc, false, "pack generation change cannot reuse a stale certificate"); exact(b, tc);
    dec_reset(); request(b, tc, false, "decode state reset cannot reuse"); exact(b, tc);
    reset_downloads(false); request(b, tc, false, "soft GPU reset cannot reuse"); exact(b, tc);
    std::vector<std::uint32_t> saved(kMemorySize / 4), saved_clut(512);
    std::memcpy(saved.data(), ps2::gs::memory(), kMemorySize);
    for (unsigned k = 0; k < 512; ++k) saved_clut[k] = 0x82b00000u + k;
    write_state(saved, 1, saved_clut);
    expected = saved_clut;
    request(b, tc, false, "in-place state restore cannot reuse"); exact(b, tc);

    // Actual game TEX0 requests include direct textures and high-byte/nibble
    // indices. Their palette load is defined by CPSM/CSM/CSA, not a T4/T8 allowlist.
    for (const unsigned psm : {PSMCT16, PSMT8, PSMT8H, PSMT4, PSMT4HL, PSMT4HH})
        for (const unsigned cpsm : {PSMCT32, PSMCT16, PSMCT16S})
            for (bool csm2 : {false, true}) {
                const auto t = tex(A, csm2 ? 31 : 11, csm2, psm, cpsm);
                const std::uint64_t lut = 1u | 3u << 6 | 9u << 12;
                const bool eight = psm == PSMT8 || psm == PSMT8H;
                const auto index_psm = psm == PSMCT16 ? PSMT4 : psm;
                feed(state(index_psm, T, 1, 0, 0, 1, 1), {0});
                const unsigned width = csm2 ? (eight ? 256 : 16) : eight ? 16 : 8;
                const unsigned height = csm2 ? 1 : eight ? 16 : 2;
                feed(state(cpsm, A, 1, csm2 ? 48 : 0, csm2 ? 9 : 0, width, height),
                     bytes(width * height * (cpsm == PSMCT32 ? 4u : 2u), psm * 31u + cpsm * 7u + unsigned(csm2)));
                finish();
                request(t, lut, false, "different full CLUT source identity must load");
                texflush();
                request(t, lut, true, "trackable palette format must survive TEXFLUSH and reuse");
                exact(t, lut);
                const auto probe = (t & ~(63ull << 20)) | std::uint64_t(index_psm) << 20;
                constexpr std::uint64_t texa = 0x40ull | 0x80ull << 32;
                for (auto *consumer : {&g_hd, &g_battle_probe}) {
                    at1::hd::SnapshotStatus status{};
                    const auto shot = consumer->snapshot({probe, texa, 0, g_clut_slot, false}, &status);
                    digest(unsigned(status));
                    if (shot) for (const auto pixel : shot->pixels) digest(pixel);
                    // CSM2/CSA31 four-bit loads write the inaccessible upper
                    // bank; its untouched visible bank is still compared in
                    // the A/B fingerprint. All other probes read known data.
                    if (!csm2 || eight) {
                        const auto raw = expected[eight ? 0 : 11 * 16];
                        const auto color = cpsm == PSMCT32 ? raw : (raw & 31u) << 3 |
                            ((raw >> 5) & 31u) << 11 | ((raw >> 10) & 31u) << 19 |
                            ((raw & 0x8000u) ? 0x80000000u : 0x40000000u);
                        check(shot && shot->pixels == std::vector<std::uint32_t>{color},
                              "tracked palette format changed CPU color or knownness");
                    }
                }
            }

    // A source range spanning multiple physical pages near the 4MiB wrap
    // must reject a write to its last page, not just the page containing CBP.
    const auto wrapped = tex(16380, 31, true, PSMT8H, PSMCT16);
    const std::uint64_t wrapped_lut = 1u | 3u << 6 | 9u << 12;
    request(wrapped, wrapped_lut, false, "wrapped source first load"); exact(wrapped, wrapped_lut);
    feed(state(PSMCT16, 16380, 1, 303, 9, 1, 1), {0x34, 0x92});
    request(wrapped, wrapped_lut, false, "last physical source page changed"); exact(wrapped, wrapped_lut);

    // Reproduce command pressure rather than synthesizing elapsed time. The
    // reference needs four queue submissions for 2047 real records; reuse
    // retains one physical slot and never reaches the 512-load cut.
    finish(); dec_reset();
    const auto burst = tex(A, 0, false, PSMT8H, PSMCT16S);
    const auto serial = g_serial, hits = g_clut_reused;
    const auto records = observed_cluts.size();
    for (unsigned i = 0; i < 2047; ++i) {
        texflush();
        request(burst, 0, i != 0, "2047-request palette burst still emits avoidable work");
        emit_pre();
    }
    const auto burst_submits = g_serial - serial;
    exact(burst, 0);
    check(observed_cluts.size() - records == (reference_loads ? 2047u : 1u), "burst physical palette record count changed");
    check(burst_submits == (reference_loads ? 3u : 0u), "reused loads still force intermediate queue submissions");
    std::printf("clut-locale: fingerprint=%llu burst_loads=%zu burst_submits=%llu burst_reuses=%llu\n",
                static_cast<unsigned long long>(fingerprint), observed_cluts.size() - records,
                static_cast<unsigned long long>(burst_submits), static_cast<unsigned long long>(g_clut_reused - hits));
}

void clut_budget() {
    g_surface = reinterpret_cast<WGPUSurface>(1);
    g_surface_width = 1280; g_surface_height = 720;
    set_scheduled_presentation(true);
    const DisplaySource src{0, 10, 0, 0, 0, 640, 448, false, {}};
    check(present(src, 90, 0), "initial source was not handled");
    post::drain();
    const auto before = submits;
    const auto field = g_field;

    g_decode = false;
    palette_consumer = true;
    const auto tex = [](unsigned csa) {
        return std::uint64_t(PSMT4) << 20 | 128ull << 37 | std::uint64_t(csa) << 56;
    };
    const auto image = state(PSMCT24, 128, 1, 0, 0, 8, 2);
    constexpr unsigned seed = 0x81553322;
    std::vector<std::uint32_t> raw(512);
    for (unsigned i = 0; i < 512; ++i) put(g_clut, i, raw[i] = seed + i);
    for (unsigned i = 0; i < 16; ++i) write_pixel(PSMCT32, 128, 1, i & 7, i >> 3, 0x81A00000u + i);
    std::vector<std::vector<std::uint32_t>> expected;
    for (unsigned i = 0; i < 512; ++i) {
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

    // Open raster must borrow the 512th palette, not the triggering one.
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
          "513th actual load did not start a new submission epoch");
    check(observed_cluts == expected && raster_palettes == decltype(raster_palettes){raw},
          "early submit changed CLUT/IMAGE/raster order or inherited entries");
    check(g_field == field && g_picture.frame == 90 && g_pending_present_frame.load() == 90 &&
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
    std::printf("clut-budget: mode=%d actual loads 512+1, raw 512-entry slots and source ACK exact\n", post::mode());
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
            // canonical GS raster therefore stays 4:3 for either request.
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
    constexpr int depth = 2; // the production live-work bound, not the swapchain hint
    const DisplaySource src{0, 10, 0, 0, 0, 640, 448, false, {}};
    const auto enqueue = [&] { push_display(src, display_params(src, 0)); submit(); };
    hold_fences = true;
    for (int i = 0; i < depth; ++i) enqueue();
    post::drain();
    check(submits == depth && oldest_waits.empty(), "live queue throttled before reaching its limit");
    // No surface acquire to throttle the source; partial completion must free
    // only one slot. Multiple wraps also catch stale or newest-index waits.
    for (int i = 0; i < 3 * depth; ++i) enqueue();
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
    for (int i = 0; i < depth; ++i) enqueue();
    post::drain();
    check(oldest_waits.size() == before + 1, "an empty-queue result did not free all slots");
    hold_fences = false;
    enqueue(); post::drain(); // nonblocking poll reports queue empty
    hold_fences = true;
    const auto recovered = oldest_waits.size();
    for (int i = 0; i < depth; ++i) enqueue();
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
    std::printf("submission-pressure: mode=%d depth=%d indexed waits=%zu\n", post::mode(), depth, oldest_waits.size());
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
void scene_post() {
    feed(state(PSMCT32, 128, 1, 0, 0, 1, 1), {0x98, 0x76, 0x54, 0x32});
    flush_all();
    check(g_commands.size()==1 && g_commands.front().pipeline==kUpload,"missing canonical scene upload");
    g_pc_scene=mixed_scene=true;
    const auto owner=std::this_thread::get_id();
    const bool posting=post::enabled();
    finish_hook=[=] {
        check((std::this_thread::get_id()!=owner)==posting,"mixed scene used the wrong submit owner");
        check(scene_prepared && scene_closed==posting,"scene recording lifetime crossed handoff");
    };
    submit();
    post::drain();
    check(scene_closed && scene_draws==1 && uploads==1 && submits==1,"mixed scene operation was lost or replayed");
    check(!mixed_scene,"mixed scene leaked its recording into the next submit");
    g_pc_scene=false;
    finish_hook={};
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
#ifndef AT1_FIXTURE_REAL_QUEUE
namespace ps2::hitch { double thread_cpu_ms() { return 0; } }
#endif
namespace ps2 {
void native_pointer_presented(std::uint64_t frame, bool success) { fake::acknowledgements.push_back({frame, success}); }
void native_pointer_presented(std::uint64_t frame, bool success, bool) { native_pointer_presented(frame,success); }
}
namespace ps2::gs::gpu::stat {
bool g_on = false;
void state_loaded() {}
void upload(std::uint32_t, std::uint32_t, std::uint32_t, int, int, std::uint32_t, std::uint32_t, std::uint64_t) { fake::forbidden(); }
void local_copy(std::uint32_t, std::uint32_t, std::uint32_t, int, int, std::uint32_t, std::uint32_t) { fake::forbidden(); }
void batch(std::uint32_t, const char *) { fake::forbidden(); }
void clut_load() { fake::forbidden(); }
}

namespace ps2::gs::gpu::hw {
bool g_memlog = false;
bool scene_pending() { return fake::mixed_scene; }
bool scene_before(std::uint32_t) { return false; } // this fixture's native op follows the uploads
bool scene_init(Context &) { fake::forbidden(); return false; }
void scene_batch(const SceneBatch &, bool, std::uint32_t, std::span<const std::uint32_t>) { fake::forbidden(); }
FringePosition scene_fringe_position(const FringeMaterial &, const std::uint32_t *) { fake::forbidden(); return {}; }
void scene_writer(std::uint64_t, std::uint64_t, std::uint32_t, const std::uint32_t *, SceneUploadParams) { fake::forbidden(); }
void scene_begin_uploads() { fake::forbidden(); }
void scene_end_uploads() { fake::forbidden(); }
SceneCanvas scene_canvas(const native_ui_bridge::Target &, const at1::native_ui::Canvas &,
                         std::uint32_t, std::uint64_t, std::uint64_t) { fake::forbidden(); return {}; }
void scene_extent(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, bool) { fake::forbidden(); }
bool scene_unclipped_visible(const std::uint32_t *, const std::uint32_t *, int) { return false; }
ScenePicture scene_picture(const SceneDisplay &, bool, bool) { fake::forbidden(); return {}; }
void scene_seal(WGPUBuffer, std::uint32_t) { fake::forbidden(); }
void scene_reset() { fake::forbidden(); }
void scene_position(std::uint32_t) { fake::forbidden(); }
void scene_prepare(WGPUBuffer) { fake::check(fake::mixed_scene && !fake::scene_prepared,"unexpected scene prepare"); fake::scene_prepared=true; }
void scene_submitted() {
    fake::check(fake::mixed_scene && fake::scene_prepared && !fake::scene_closed,"unexpected scene recording cleanup");
    fake::scene_closed=true;
    fake::mixed_scene=false;
}
WGPUComputePassEncoder scene_encode(WGPUCommandEncoder enc, std::uint32_t after, WGPUComputePassEncoder pass, WGPUBindGroup) {
    fake::check(fake::scene_prepared && after==~0u && pass && enc->compute_open,"native op must follow canonical recording");
    enc->ops.push_back([] {
        fake::check(read_pixel(PSMCT32,128,1,0,0)==0x32547698,"native op ran before canonical upload");
        ++fake::scene_draws;
    });
    return pass;
}
void memlog_report(void *, void *, std::uint64_t) { fake::forbidden(); }
}
namespace ps2::gs::gpu::tiles {
bool threaded() { return false; } std::size_t backlog() { return fake::tile_backlog; } bool logging() { return false; }
Job *start(const std::uint32_t *, std::uint32_t) { fake::forbidden(); return nullptr; }
void close(Job *, const std::uint32_t *, std::uint32_t) { fake::forbidden(); }
void cancel(Job *) { fake::forbidden(); } void release(Job *) { fake::forbidden(); }
void build_waiting() {} Job *next_finished(bool) { return nullptr; }
void note_lists(const std::uint32_t *, const Lists &) { fake::forbidden(); }
Lists build_now(const std::uint32_t *prims, std::uint32_t count, Room room, void *ctx) {
    fake::check(fake::palette_consumer && count == 1 && prims[1] == 3, "unexpected tile-list fixture");
    const std::uint32_t one_point[] = {0, 0, 0, 1, 1, 0};
    std::memcpy(room(ctx, 6), one_point, sizeof one_point);
    return {1, 1, 6};
}
}
extern "C" {
WGPUBuffer wgpuDeviceCreateBuffer(WGPUDevice, const WGPUBufferDescriptor *d) { return fake::buffer(d->size); }
void wgpuBufferRelease(WGPUBuffer b) {
    fake::check(b->map != WGPUBufferImpl::pending && b->map != WGPUBufferImpl::mapped, "released an in-flight readback buffer");
} // retired references stay alive until this short-lived process exits
WGPUBindGroup wgpuDeviceCreateBindGroup(WGPUDevice, const WGPUBindGroupDescriptor *d) {
    auto owner = std::make_unique<WGPUBindGroupImpl>(); const auto g = owner.get();
    for (std::size_t i = 0; i < d->entryCount; ++i) g->buffers[d->entries[i].binding] = d->entries[i].buffer;
    fake::owned_groups.push_back(std::move(owner));
    return g;
}
void wgpuBindGroupRelease(WGPUBindGroup) {}
void wgpuQueueWriteBuffer(WGPUQueue, WGPUBuffer b, std::uint64_t offset, const void *data, std::size_t size) {
    if (b == ps2::gs::gpu::g_blit_params) ++fake::blit_writes;
    if (b == ps2::gs::gpu::g_cache) { ++fake::cache_writes; fake::cache_bytes += size; }
    if (b == ps2::gs::gpu::g_data) fake::arena_upload_bytes += size;
    if (size) std::memcpy(b->data() + offset, data, size);
}
WGPUCommandEncoder wgpuDeviceCreateCommandEncoder(WGPUDevice, const WGPUCommandEncoderDescriptor *) { return new WGPUCommandEncoderImpl; }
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
    if (fake::finish_hook) fake::finish_hook();
    fake::check(!e->compute_open, "finish before compute pass ended");
    return new WGPUCommandBufferImpl{std::move(e->ops)};
}
void wgpuQueueSubmit(WGPUQueue, std::size_t count, const WGPUCommandBuffer *cmd) {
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
    if (download) {
        if (const auto state = ps2::gs::gpu::post::g_state) {
            std::lock_guard<std::mutex> lock(state->mutex);
            fake::check(!state->busy, "download map preceded post::drain");
        }
    }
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
WGPUFuture wgpuQueueOnSubmittedWorkDone(WGPUQueue, WGPUQueueWorkDoneCallbackInfo cb) {
    cb.callback(WGPUQueueWorkDoneStatus_Success, {}, cb.userdata1, cb.userdata2); return {};
}
WGPUBool wgpuDevicePoll(WGPUDevice, WGPUBool wait, const WGPUSubmissionIndex *index) {
    if (index && fake::hold_fences) {
        fake::check(wait && *index == fake::retired + 1, "expected a blocking wait on the next outstanding fence");
        fake::oldest_waits.push_back(*index);
    }
    if (wait) { ++fake::blocking_polls; fake::complete_maps(); }
    if (!fake::hold_fences || (wait && (!index || fake::empty_on_wait))) fake::retired = fake::submits;
    else if (wait && index) fake::retired = *index;
    return fake::retired == WGPUSubmissionIndex(fake::submits);
}
void wgpuInstanceProcessEvents(WGPUInstance) { fake::complete_maps(); }
WGPUStatus wgpuSurfacePresent(WGPUSurface) { return WGPUStatus_Success; }
void wgpuSurfaceGetCurrentTexture(WGPUSurface, WGPUSurfaceTexture *s) {
    if (fake::hold_fences)
        fake::check(WGPUSubmissionIndex(fake::submits) - fake::retired < fake::observed_fence_budget, "acquired a surface image before freeing a submission slot");
    s->status = WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal; s->texture = reinterpret_cast<WGPUTexture>(2);
}
WGPUTextureView wgpuTextureCreateView(WGPUTexture, const WGPUTextureViewDescriptor *) { return reinterpret_cast<WGPUTextureView>(3); }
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
    const auto rect = p->rect;
    p->encoder->ops.push_back([=] { fake::pictures.push_back({rect, fake::word(ps2::gs::gpu::g_blit_params, 5), fake::word(ps2::gs::gpu::g_blit_params, 6)}); });
}
void wgpuRenderPassEncoderEnd(WGPURenderPassEncoder) {}
void wgpuRenderPassEncoderRelease(WGPURenderPassEncoder p) { delete p; }
WGPUComputePipeline wgpuDeviceCreateComputePipeline(WGPUDevice, const WGPUComputePipelineDescriptor *) { fake::forbidden(); return nullptr; }
void wgpuShaderModuleRelease(WGPUShaderModule) { fake::forbidden(); }
}
int main(int argc, char **argv) {
    try {
        fake::check(argc == 2, "expected one fixture case");
        fake::init();
        const std::string test(argv[1]);
        if (test == "bulk") fake::bulk();
        else if (test == "ring") fake::ring();
        else if (test == "ordering") fake::ordering();
        else if (test == "readback") fake::readback(false);
        else if (test == "readback-profile") fake::readback(true);
        else if (test == "clut-reuse") fake::clut_reuse();
        else if (test == "clut-locale-reuse") fake::clut_locale_reuse();
        else if (test == "clut-budget") fake::clut_budget();
        else if (test == "aspect") fake::aspect();
        else if (test == "submission-pressure") fake::submission_pressure();
        else if (test == "repeat-pending-work") fake::repeat_pending_work();
        else if (test == "scene-post") fake::scene_post();
        else if (test == "live-trace") {
            fake::finish_hook = [] { std::this_thread::sleep_for(std::chrono::milliseconds(4)); };
            fake::feed(fake::state(ps2::gs::PSMCT32, 128, 1, 0, 0, 1, 1), fake::bytes(4, 1));
            fake::finish();
            fake::check(fake::uploads == 1, "observer changed source dispatch");
        }
        else if (test == "hazards") fake::hazards();
        else fake::forbidden();
        std::printf("GPU upload batching CPU: PASS (%s; %d assertions)\n", argv[1], fake::checks);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "GPU upload batching CPU: FAIL: %s\n", e.what());
        return 1;
    }
}
