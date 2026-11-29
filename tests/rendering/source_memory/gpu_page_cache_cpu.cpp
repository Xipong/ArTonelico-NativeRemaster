// Real complete gpu.cpp + GS address/pixel/transfer helpers. WebGPU only is fake.
#define AT1_FIXTURE_REAL_QUEUE
#define main upload_fixture_main
#include "../../gpu_upload_batch_cpu.cpp"
#undef main

namespace page_test {
using namespace fake;
constexpr std::uint32_t at = 8192, size = 8192;
std::mutex present_mutex;
std::condition_variable present_changed;
bool present_released, present_timed_out;

void hold_host_blit() {
    std::unique_lock lock(present_mutex);
    present_timed_out = !present_changed.wait_for(lock, std::chrono::seconds(2), [] { return present_released; });
}

void setup(unsigned scale = 1) {
    g_mode = Mode::primary;
    g_current_mode = Mode::primary;
    g_download_page.owner = std::this_thread::get_id();
    g_device = reinterpret_cast<WGPUDevice>(1);
    g_queue = reinterpret_cast<WGPUQueue>(1);
    g_scale = scale;
    g_vram = buffer(std::size_t(kMemorySize) * scale * scale);
    if (scale == 1) g_vram->external = ps2::gs::memory();
    g_readback = buffer(std::size_t(kMemorySize) * scale * scale);
    rebuild_group();
    defer_maps = true;
    // Every byte/high byte and every sample differ. Only sample0 may be reused.
    for (std::uint32_t k = 0; k < kMemorySize / 4; ++k)
        for (unsigned s = 0; s < scale * scale; ++s) put(g_vram, k * scale * scale + s, (k * 0x9E3779B9u) ^ (s * 0x712358ADu));
}
std::vector<std::uint8_t> expected(std::uint32_t off = at, std::uint32_t n = size) {
    std::vector<std::uint8_t> out(kMemorySize, 0xCC);
    for (std::uint32_t j = 0; j < n; ++j)
        out[off + j] = g_vram->data()[(std::size_t(off + j) / 4) * g_scale * g_scale * 4 + (off + j) % 4];
    return out;
}
void sync_exact(std::uint32_t off = at, std::uint32_t n = size) {
    std::vector<std::uint8_t> actual(kMemorySize, 0xCC);
    download(actual.data(), off, n);
    const auto oracle = expected(off, n); // pending GPU writes execute at the real submit boundary
    check(actual == oracle, "full raw range/destination differs from uncached sample0 oracle");
}
void cold(unsigned scale, bool enabled) {
    setup(scale);
    const auto before = maps, unmap_before = unmaps, copy_before = buffer_copies;
    for (unsigned i = 0; i < 4; ++i) sync_exact();
    const int physical = enabled ? 1 : 4;
    check(maps - before == physical && unmaps - unmap_before == physical && buffer_copies - copy_before == physical,
          "four repeated pages did not use the expected physical maps/copies/unmaps");
    check(resolves == (scale == 1 ? 0 : physical), "cache hit resolved a page or scale4 skipped sample0 resolve");
    std::printf("cold scale=%u enabled=%d maps=%d copies=%d\n", scale, enabled, maps, buffer_copies);
}
void async() {
    setup(); sync_exact();
    auto oracle = expected();
    std::vector<std::uint8_t> actual(kMemorySize, 0xCC);
    const auto before = maps, unmapped = unmaps;
    check(download_async(actual.data(), at, size, 71), "CPU snapshot request refused");
    check(g_pending.busy && g_pending.ready && g_pending.cpu_snapshot && maps == before, "async cache hit did not create the existing completed slot");
    check(actual == std::vector<std::uint8_t>(kMemorySize, 0xCC), "CPU snapshot wrote before collect");
    check(!finish_download(72) && g_pending.busy, "mismatched serial consumed CPU snapshot");
    // Real intervening writer invalidates reuse, not the already admitted ticket.
    feed(state(PSMCT32, at / 256, 1, 0, 0, 1, 1), bytes(4, 3)); finish();
    check(finish_download(71) && actual == oracle, "CPU ticket changed to a later writer snapshot");
    check(unmaps == unmapped && !finish_download(71), "CPU snapshot was unmapped or finished twice");
    sync_exact();
    // Next request auto-collects an already completed slot, with exact old destination.
    actual.assign(kMemorySize, 0xCC);
    std::vector<std::uint8_t> second(kMemorySize, 0xCC);
    check(download_async(actual.data(), at, size, 73), "first auto-collect request refused");
    check(download_async(second.data(), at, size, 74), "second auto-collect request refused");
    check(actual == expected() && g_pending.serial == 74, "auto-collect lost old destination/serial");
    check(finish_download(74) && second == expected(), "auto-collect next snapshot differs");
    // Cold real map: busy must refuse before changing slot/buffer/destination.
    reset_downloads(true);
    actual.assign(kMemorySize, 0xCC);
    check(download_async(actual.data(), at, size, 75), "cold async refused");
    const auto held = g_pending.buffer;
    check(!download_async(second.data(), at + size, size * 2, 76) && g_pending.buffer == held && g_pending.serial == 75,
          "busy refusal replaced a real map ticket");
    check(!finish_download(76), "mismatched real map serial was consumed");
    check(finish_download(75) && actual == expected(), "cold async full-page data differs");
}
void late() {
    setup();
    std::vector<std::uint8_t> actual(kMemorySize, 0xCC);
    const auto old = expected();
    check(download_async(actual.data(), at, size, 81), "cold async refused");
    const auto revision = g_pending.copy_key.revision;
    feed(state(PSMCT32, at / 256, 1, 0, 0, 1, 1), bytes(4, 23));
    flush_all();
    std::atomic<bool> entered{false}, release{false};
    const auto before_submit = submits;
    if (post::mode()) finish_hook = [&] {
        entered.store(true);
        while (!release.load()) std::this_thread::yield();
    };
    submit();
    if (post::mode()) {
        while (!entered.load()) std::this_thread::yield();
        check(submits == before_submit && g_commands.empty(), "handoff fixture did not delay real QueueSubmit after owner clear");
    }
    check(page_key(at).revision != revision, "encoded write did not revise its page before handoff");
    release.store(true);
    post::drain();
    finish_hook = {};
    check(finish_download(81) && actual == old, "late map did not deliver its admitted old snapshot");
    check(!g_download_page.valid, "late map was promoted under a new revision");
    const auto before = maps;
    sync_exact(); check(maps == before + 1, "late stale promotion produced a cache hit");
}
void errors() {
    setup();
    for (bool asynchronous : {false, true}) for (bool null : {false, true}) {
        reset_downloads(true);
        std::vector<std::uint8_t> actual(kMemorySize, 0xCC);
        if (null) null_range = true;
        else next_map_status = WGPUMapAsyncStatus_Error;
        if (asynchronous) {
            check(download_async(actual.data(), at, size, 91), "map-error async was not admitted");
            check(!finish_download(91), "map-error/null range certified successful completion");
        } else download(actual.data(), at, size);
        check(actual == std::vector<std::uint8_t>(kMemorySize, 0xCC) && !g_download_page.valid,
              "map failure/null range changed destination or certified cache");
        const auto before = maps;
        sync_exact(); check(maps == before + 1, "map failure/null range prevented physical baseline fallback");
    }
}
void writers() {
    setup(); sync_exact();
    const auto miss = [&] { const auto before = maps; sync_exact(); check(maps == before + 1, "intervening pending/submitted work reused stale bytes"); };
    const auto hit = [&] { const auto before = maps; sync_exact(); check(maps == before, "unrelated work invalidated a retained page"); };
    // All overlapping byte planes invalidate, independently of their format.
    for (const auto psm : {PSMCT32, PSMCT24, PSMT8H, PSMZ32}) {
        feed(state(psm, at / 256, 1, 0, 0, 1, 1), bytes(psm == PSMCT24 ? 3 : psm == PSMT8H ? 1 : 4, 42 + psm));
        check(!g_pre.empty(), "writer fixture did not leave a pending pre-op"); miss();
    }
    feed(state(PSMCT32, 1024, 1, 0, 0, 1, 1), bytes(4, 144)); finish(); hit();
    State copy{}; copy.bitbltbuf = 1024u | std::uint64_t(1) << 16 | std::uint64_t(at / 256) << 32 | std::uint64_t(1) << 48;
    copy.trxreg = 1u | std::uint64_t(1) << 32; local_copy(copy); miss();
    reset_source_identities(); load_clut(std::uint64_t(PSMT4) << 20 | std::uint64_t(128) << 37, 0); finish(); hit();
    // Native color/depth pages are not yet packed. A disjoint dirty plane is
    // harmless; an overlapping one must export before a new certificate.
    native_dirty_pages.set(200); hit();
    native_dirty_pages.set(at / size); miss();
    // The production batch is emitted to the native scene owner at submit.
    g_pc_scene = true;
    std::uint32_t shape[kPrimWords] = {}; shape[1] = 3;
    auto &b = g_batch;
    b.prims.append(shape, kPrimWords); b.setups.assign(kSetupWords, 0); b.setups[22] = g_clut_slot;
    b.fbp = at / 256; b.fbw = 1; b.fpsm = PSMZ32; b.minx = b.miny = b.maxx = b.maxy = 0;
    next_scene_dirty_pages.set(at / size);
    miss(); check(scene_draws == 1, "pending native draw did not execute");
    g_pc_scene = false;
    // Incomplete IMAGE bytes/lead bits cannot certify a hit after flush_all.
    image_begin(state(PSMCT32, 128, 1, 0, 0, 1, 1));
    const std::uint8_t one = 0xFF; image_data(&one, 1); miss();
    g_image.pending.clear(); g_image.lead_bits = 3; miss(); g_image = {};
    post::g_blit_pending = true; miss(); check(!post::g_blit_pending, "baseline lost pending blit boundary");
}
void lifecycle() {
    setup(); sync_exact();
    const auto miss = [&] { const auto before = maps; sync_exact(); check(maps == before + 1, "lifecycle/resource change reused stale cache"); };
    const auto hit = [&] { const auto before = maps; sync_exact(); check(maps == before, "read-only lifecycle work invalidated cached bytes"); };
    std::vector<std::uint32_t> saved, clut; unsigned scale = 0;
    read_state(saved, scale, clut);
    check(saved.size() == kMemorySize / 4 && scale == 1 && clut.size() == kClutEntries, "full state read shape changed"); hit();
    saved[at / 4] ^= 0xDEADBEEFu;
    write_state(saved, 1, clut); miss();
    // Surface-only changes preserve both immutable bytes and admitted transfers.
    std::vector<std::uint8_t> actual(kMemorySize, 0xCC);
    const auto old = expected();
    check(download_async(actual.data(), at, size, 101), "surface CPU ticket refused");
    g_video_limits.maxTextureDimension2D = 16384;
    configure_surface();
    check(finish_download(101) && actual == old, "surface configure canceled a valid transfer"); hit();
    // Hard reset/load cancellation drains old callback WITHOUT writing or promoting.
    for (bool cpu : {false, true}) {
        if (!cpu) reset_downloads(true); else sync_exact();
        actual.assign(kMemorySize, 0xCC);
        check(download_async(actual.data(), at, size, 102), "cancel request refused");
        reset_downloads(true);
        pump();
        check(!finish_download(102) && !g_download_page.valid && pending_maps.empty(), "canceled epoch retained callback/ticket/cache");
        check(actual == std::vector<std::uint8_t>(kMemorySize, 0xCC), "canceled ticket wrote late to mirror");
        miss();
    }
    check(download_async(actual.data(), at, size, 103), "soft reset ticket refused");
    reset_downloads(false);
    check(finish_download(103), "soft reset canceled an admitted transfer"); miss();
    // Scale/resource key change and complete scaled state save remain baseline.
    setup(4); miss();
    read_state(saved, scale, clut);
    check(scale == 4 && saved.size() == std::size_t(kMemorySize / 4) * 16 &&
          std::memcmp(saved.data(), g_vram->data(), saved.size() * 4) == 0, "save no longer reads all scaled samples");
    hit();
}
void refusals() {
    setup(); sync_exact();
    for (const auto &[offset, n] : {std::pair{at, 4096u}, {at + 4, size}, {at, size * 2}, {0u, kMemorySize}, {kMemorySize - size, size}}) {
        const auto before = maps;
        sync_exact(offset, n); check(maps == before + 1, "unknown/nonexact range hit cache");
    }
    // End-aligned page itself is supported, a second request can hit.
    auto before = maps; sync_exact(kMemorySize - size); check(maps == before, "last nonwrapping page not reusable");
    check(!page_cache_scope(kMemorySize - 4, size) && !page_cache_scope(0xFFFFE000u, size), "wrapped/overflow range admitted");
    sync_exact();
    const auto refused = [&] { auto n = maps; sync_exact(); check(maps == n + 1, "unsupported backend/owner route hit cache"); };
    g_mode = Mode::off; refused(); g_mode = Mode::primary;
    g_download_page.owner = {}; refused(); g_download_page.owner = std::this_thread::get_id();
}
#ifdef AT1_PAGE_GS_HOOKS
void gs_lifecycle() {
    setup();
    // Real device VRAM is independent of the CPU mirror that hard reset clears.
    std::memcpy(g_vram->bytes.data(), g_vram->data(), kMemorySize);
    g_vram->external = nullptr;
    for (bool cpu : {false, true}) {
        reset_downloads(true);
        if (cpu) sync_exact();
        std::vector<std::uint8_t> actual(kMemorySize, 0xCC);
        check(download_async(actual.data(), at, size, 151), "GS reset ticket refused");
        ps2::gs::g_transfer_stale = true;
        ps2::gs::render_reset(); // original function, only unrelated GPU startup is inert
        pump();
        check(!finish_download(151) && !ps2::gs::g_transfer_stale && !g_download_page.valid,
              "GS hard reset retained canceled download authority");
        check(actual == std::vector<std::uint8_t>(kMemorySize, 0xCC) &&
              std::all_of(ps2::gs::memory(), ps2::gs::memory() + kMemorySize, [](auto b) { return b == 0; }),
              "GS reset ticket wrote after mirror clear");
    }
    sync_exact();
    std::vector<std::uint8_t> actual(kMemorySize, 0xCC);
    check(download_async(actual.data(), at, size, 152), "soft reset CPU ticket refused");
    ps2::gs::soft_reset();
    check(finish_download(152) && actual == expected() && !g_download_page.valid,
          "GS soft reset canceled old transfer or kept reuse authority");
    ps2::state::Writer saved;
    ps2::gs::render_state(saved); // real save: full mirror, scaled VRAM and CLUT
    for (bool cpu : {false, true}) {
        put(g_vram, at / 4, 0xABCD1234u); // test boundary changes the fake resource before a new real copy
        reset_downloads(true);
        if (cpu) sync_exact();
        actual.assign(kMemorySize, 0xCC);
        check(download_async(actual.data(), at, size, 153), "GS load ticket refused");
        ps2::gs::g_transfer_stale = true;
        ps2::state::Reader loaded(saved.out.data(), saved.out.size());
        ps2::gs::render_state(loaded); // actual load preamble + write_state cancellation
        pump();
        check(!finish_download(153) && !ps2::gs::g_transfer_stale && ps2::gs::g_seen_ranges.empty() && !g_download_page.valid,
              "GS load retained canceled ticket/ranges/cache");
        check(actual == std::vector<std::uint8_t>(kMemorySize, 0xCC), "GS load old ticket wrote late");
        sync_exact();
        check(word(g_vram, at / 4) != 0xABCD1234u, "GS load did not restore saved native words");
    }
}
#endif
void sequence(unsigned scale, bool native_bank = false) {
    setup(scale);
    if (native_bank) {
        // Keep fake device VRAM independent so copying a source page to the
        // general CPU mirror is observable even at native scale.
        std::memcpy(g_vram->bytes.data(), g_vram->data(), kMemorySize);
        g_vram->external = nullptr;
        std::memset(ps2::gs::memory(), 0xCC, kMemorySize);
        g_surface = reinterpret_cast<WGPUSurface>(1);
        g_surface_width = 1280;
        g_surface_height = 720;
        set_scheduled_presentation(true);
        const DisplaySource source{0,10,0,0,0,640,448,false,{}};
        check(present(source, 91, 0), "initial source was not sealed");
        post::drain();
    }
    ps2::gs::queue::render().start(1u << 20); // actual queue selects repeated-range async path
    ps2::gs::g_seen_ranges.clear();
    const auto start = maps;
    unsigned transactions = 0;
    // Original row-major source/packing functions, distinct TRXPOS every tile:
    // historical packed-rectangle cache is not involved in this source proof.
    for (unsigned y = 0; y < 448; y += 16) for (unsigned x = 0; x < 640; x += 16) {
        // Force a real bank switch within the transaction and resume that
        // bank after an ordered GPU write. The output must not be a frozen
        // frame taken at the start of the loop.
        const unsigned sbp = native_bank && y >= 224 ? 140 * 32 : 0;
        if (native_bank && y == 16 && x == 0) {
            const auto key = page_key(0, kNativeCaptureBankBytes);
            check(g_native_capture_bank.valid, "capture not available before presentation");
            if (post::enabled()) before_surface_present = hold_host_blit;
            present_again();
            // A pending host blit does not own or write any captured byte.
            // The read must complete before the test releases Present.
            const auto raw = native_capture_page(0, at);
            {
                std::lock_guard lock(present_mutex);
                present_released = true;
            }
            present_changed.notify_one();
            post::drain();
            before_surface_present = nullptr;
            check(!raw.empty() && !present_timed_out, "cached bank waited for the host presentation worker");
            check(pictures.size() == 1, "controlled native blit never reached the device boundary");
            check(page_key_current(key) && g_native_capture_bank.valid &&
                  std::equal(raw.begin(),raw.end(),g_vram->data()+at),
                  "a presentation-only blit invalidated captured VRAM");
        }
        if (native_bank && y == 336 && x == 0) {
            auto change = state(PSMCT32, sbp, 10, 0, y, 1, 1);
            feed(change, bytes(4, 7));
            flush_all();
            submit();
            post::drain();
            // The fake upload shader writes through the GS CPU swizzle
            // helpers. Keep its device result in the independent buffer.
            const auto address = ps2::gs::page_address(sbp, 10, 0, y, 64, 32) + ps2::gs::g_off32[y & 31][0];
            std::memcpy(g_vram->data() + address, ps2::gs::memory() + address, 4);
            std::memset(ps2::gs::memory() + address, 0xCC, 4);
        }
        auto &s = ps2::gs::g_state;
        s.bitbltbuf = sbp | std::uint64_t(10) << 16 | std::uint64_t(PSMCT24) << 24;
        s.trxpos = x | std::uint64_t(y) << 16;
        s.trxreg = 16u | std::uint64_t(16) << 32;
        s.trxdir = 1;
        ps2::gs::g_transfer = {}; ps2::gs::g_transfer.active = true; ps2::gs::g_carried = 0;
        const auto first = ps2::gs::page_address(sbp, 10, x, y, 64, 32);
        const ps2::gs::at1_new_game_transition::ReadbackSlice marker{sbp,x,y};
        if (native_bank) ps2::gs::g_native_capture_source = &marker;
        ps2::gs::download_source(s);
        ps2::gs::g_native_capture_source = nullptr;
        ps2::gs::exact_download();
        if (!native_bank) {
            const auto oracle = expected(first, size);
            check(std::equal(oracle.begin() + first, oracle.begin() + first + size, ps2::gs::memory() + first),
                  "unqualified GS source lost full raw page bytes");
        }
        std::vector<std::uint8_t> packed(768), wanted;
        for (unsigned py = y; py < y + 16; ++py) for (unsigned px = x; px < x + 16; ++px) {
            const auto raw = ps2::gs::page_address(sbp, 10, px, py, 64, 32) + ps2::gs::g_off32[py & 31][px & 63];
            const auto value = word(g_vram, std::size_t(raw / 4) * scale * scale);
            for (unsigned b = 0; b < 3; ++b) wanted.push_back(std::uint8_t(value >> (b * 8)));
        }
        // Uneven FIFO chunks exercise 24-bit carry without changing packing.
        ps2::gs::render_read_image(packed.data(), 1);
        check(ps2::gs::g_transfer.x == 6 && ps2::gs::g_transfer.y == 0 && ps2::gs::g_carried == 2,
              "first FIFO qword did not retain the split RGB pixel");
        ps2::gs::render_read_image(packed.data() + 16, 2);
        check(ps2::gs::g_transfer.x == 0 && ps2::gs::g_transfer.y == 1 && !ps2::gs::g_carried,
              "row boundary did not retire the partial pixel");
        ps2::gs::render_read_image(packed.data() + 48, 45);
        check(packed == wanted && !ps2::gs::g_transfer.active && !ps2::gs::g_carried,
              "GS FIFO tile/carry final state differs from uncached oracle");
        ++transactions;
    }
    const auto physical = native_bank ? 3 : page_cache_enabled() ? 280 : 1120;
    check(transactions == 1120 && maps - start == physical, "the 1120 original requests used the wrong number of physical maps");
    if (native_bank) {
        check(g_native_capture_bank.maps == 3 && g_native_capture_bank.pages == 1121,
              "native capture did not own all 1120 original consumers");
        check(std::all_of(ps2::gs::memory(), ps2::gs::memory() + kMemorySize, [](auto b) { return b == 0xCC; }),
              "owned CT24 tiles wrote the general GS mirror");
        check(native_capture_page(0, kNativeCaptureBankBytes).empty(), "native capture accepted a foreign bank");
        const auto offset = kNativeCaptureBankBytes + 8192;
        const auto raw = native_capture_page(kNativeCaptureBankBytes, offset);
        check(raw.size() == size && std::equal(raw.begin(), raw.end(), g_vram->data() + offset),
              "second bank no longer reusable");

        // An unauthorized retarget cannot borrow the old mirror reader
        // or consume the owned tile's pending carry.
        namespace gs = ps2::gs;
        const unsigned sbp = kNativeCaptureBankBytes / 256;
        const gs::at1_new_game_transition::ReadbackSlice marker{sbp, 64, 0};
        auto &state = gs::g_state;
        state.bitbltbuf = marker.color_format | sbp;
        state.trxpos = 64;
        state.trxreg = marker.extent;
        state.trxdir = 1;
        gs::g_transfer = {.active = true};
        gs::g_carried = 0;
        gs::g_native_capture_source = &marker;
        gs::download_source(state);
        gs::g_native_capture_source = nullptr;
        std::vector<std::uint8_t> actual(768), wanted;
        for (unsigned y = 0; y < 16; ++y)
            for (unsigned x = 64; x < 80; ++x) {
                const auto *pixel = g_vram->data() + offset + gs::g_off32[y][x & 63];
                wanted.insert(wanted.end(), pixel, pixel + 3);
            }
        gs::render_read_image(actual.data(), 1);
        state.trxreg = 16u | std::uint64_t(8) << 32;
        bool refused = false;
        try { gs::render_read_image(actual.data() + 16, 23); }
        catch (const std::logic_error &) { refused = true; }
        check(refused && gs::g_native_capture_tile->cursor==16 && gs::g_carried==2,
              "retarget consumed or replaced the owned CT24 cursor");
        state.trxreg = marker.extent;
        gs::render_read_image(actual.data() + 16, 47);
        check(actual == wanted && !gs::g_transfer.active && !gs::g_carried &&
              std::all_of(gs::memory(), gs::memory()+kMemorySize, [](auto b){return b==0xCC;}) && maps - start == physical,
              "rejected retarget altered the native cursor or the physical mirror");
    }
    const auto mapped_bytes = physical * (native_bank ? kNativeCaptureBankBytes : size);
    std::printf("sequence scale=%u transactions=%u maps=%d bytes=%u\n", scale, transactions, maps - start, mapped_bytes);
}
void capture_headless() {
    setup(4);
    namespace gs=ps2::gs;
    std::memset(gs::memory(),0xCC,kMemorySize);
    std::vector<std::uint8_t> legacy(kMemorySize,0xCC);
    check(download_async(legacy.data(),at,size,42) && g_pending.busy,"independent source ticket refused");
    const unsigned bank=kNativeCaptureBankBytes, offset=bank+8192;
    const auto raw=native_capture_page(bank,offset);
    const auto oracle=expected(offset,size);
    check(raw.size()==size && std::equal(raw.begin(),raw.end(),oracle.begin()+offset),
          "native headless resolve changed physical sample-zero bytes");
    check(finish_download(42) && legacy==expected(),"capture disturbed the independent guest readback");

    gs::State s{};
    using Slice=gs::at1_new_game_transition::ReadbackSlice;
    const Slice marker{bank/256,64,0};
    s.bitbltbuf=marker.color_format|marker.source_block;
    s.trxpos=64; s.trxreg=marker.extent; s.trxdir=1;
    hw::source_memory_written();
    next_map_status=WGPUMapAsyncStatus_Error;
    gs::g_native_capture_source=&marker;
    bool refused=false;
    try { gs::download_source(s); }
    catch (const std::runtime_error &) { refused=true; }
    gs::g_native_capture_source=nullptr;
    check(refused && !gs::g_native_capture_tile && gs::g_seen_ranges.empty() &&
          std::all_of(gs::memory(),gs::memory()+kMemorySize,[](auto b){return b==0xCC;}),
          "failed native capture attempted the mirror reader");
}
void rollover() {
    setup(); sync_exact();
    g_download_page.observed_epoch = std::numeric_limits<std::uint64_t>::max();
    const auto before = maps; sync_exact(); sync_exact();
    check(g_download_page.exhausted && !g_download_page.valid && maps == before + 2, "revision rollover reused an ABA identity");
}
}

namespace ps2::gs::external {
bool selected() { return false; }
void read_fifo(std::uint8_t *, std::uint32_t) { fake::forbidden(); }
#ifdef AT1_PAGE_GS_HOOKS
void reset(bool) { fake::forbidden(); }
#endif
}
#ifdef AT1_PAGE_GS_HOOKS
namespace ps2::gif { void render_reset() { fake::forbidden(); } }
namespace ps2::gs::raster { void reset() {} } // unrelated CPU raster boundary
#endif

int main(int argc, char **argv) {
    try {
        fake::check(argc == 2, "expected case"); fake::init();
        const std::string test(argv[1]);
        if (test == "cold1") page_test::cold(1, true);
        else if (test == "cold4") page_test::cold(4, true);
        else if (test == "baseline") page_test::cold(1, false);
        else if (test == "async") page_test::async();
        else if (test == "late") page_test::late();
        else if (test == "errors") page_test::errors();
        else if (test == "writers") page_test::writers();
        else if (test == "lifecycle") page_test::lifecycle();
        else if (test == "refusals") page_test::refusals();
#ifdef AT1_PAGE_GS_HOOKS
        else if (test == "gs-lifecycle") page_test::gs_lifecycle();
#endif
        else if (test == "sequence1") page_test::sequence(1);
        else if (test == "sequence4") page_test::sequence(4);
        else if (test == "capture-bank") page_test::sequence(1, true);
        else if (test == "capture-headless") page_test::capture_headless();
        else if (test == "rollover") page_test::rollover();
        else fake::forbidden();
        fake::post::drain();
        ps2::gs::readback_profile::render_boundary(1);
        std::printf("GPU page cache CPU: PASS (%s; mode=%d; %d checks)\n", argv[1], fake::post::mode(), fake::checks);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "GPU page cache CPU: FAIL: %s\n", e.what());
        return 1;
    }
}
