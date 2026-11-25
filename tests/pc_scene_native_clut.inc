// Real IMAGE, CLUT, packed raster and PC scene, with a raw slot oracle.
namespace native_clut_case {
constexpr U a = 0x3000, b = 0x3100, part = 0x3200, tbp = 0x3400, fbp = 0x1180;
constexpr U count = 192, index = 0x19;
constexpr U csm1_index(U k) { return (k & ~24u) | ((k & 8u) << 1) | ((k & 16u) >> 1); }
constexpr U rgba(U p, U i) { return 0x80000000 | ((p * 5663u + i * 193u) & 0xffffffu); }
constexpr std::uint64_t indexed(U cbp, U psm = PSMT8H, U csa = 0, bool csm2 = false) {
    return tbp | (1ull << 14) | (std::uint64_t(psm) << 20) | (3ull << 34) |
           (std::uint64_t(cbp) << 37) | (std::uint64_t(csm2) << 55) | (std::uint64_t(csa) << 56);
}
void image(U bp, U type, U w, U h, const void *bytes, std::size_t n, U x = 0, U y = 0) {
    State u{};
    u.bitbltbuf = std::uint64_t(bp) << 32 | 1ull << 48 | std::uint64_t(type) << 56;
    u.trxreg = w | std::uint64_t(h) << 32;
    u.trxpos = std::uint64_t(x) << 32 | std::uint64_t(y) << 48;
    image_begin(u);
    image_data(static_cast<const std::uint8_t *>(bytes), n);
}
void run() {
    std::vector<U> empty(kMemorySize / 4, 0x91402010u), seed(512);
    for (U i = 0; i < 512; ++i) seed[i] = 0x91000000u + i;
    State s{};
    s.prmodecont = s.colclamp = 1;
    s.texa = 128;
    auto &c = s.ctx[0];
    c.frame = fbp / 32 | 10ull << 16 | 1ull << 24;
    c.scissor = 639ull << 16 | 447ull << 48;
    c.zbuf = 1ull << 32;
    const auto rect = [&](U x, U y, U w, U h, U rgb = 0x808080u) {
        Vertex v[2]{};
        v[0].x = x * 16; v[0].y = y * 16; v[1].x = (x + w) * 16; v[1].y = (y + h) * 16;
        for (auto &p : v) { p.u = p.v = 8; p.r = rgb & 255; p.g = rgb >> 8 & 255; p.b = rgb >> 16 & 255; p.a = 128; }
        ++g_setup_generation; draw(s, v, 2);
    };
    const auto draw_sample = [&](U x, U y) { s.prim = 0x116; c.tex0 = indexed(a); rect(x, y, 1, 1); };
    g_battle_probe.enable_original_tracking(true);
    std::vector<U> vram_reference, palette_reference;
    std::vector<std::uint8_t> scene_reference;
    for (U round = 0; round < 5; ++round) {
        const bool original = round <= 1 || round == 4; // cold original, then ABBA
        g_clut_slot = g_clut_cursor = kClutSlots - 2; // real slot wrap in this submit
        write_state(empty, 1, seed);
        for (const auto bp : {a, b, part}) {
            std::array<U, 256> colors;
            for (U i = 0; i < colors.size(); ++i) colors[i] = rgba(bp, i);
            image(bp, PSMCT32, 16, 16, colors.data(), sizeof(colors));
        }
        const std::uint8_t byte = index;
        image(tbp, PSMT8H, 1, 1, &byte, 1);
        s.prim = 6; rect(0, 0, 640, 448, 0x123456);
        locale_clut::finish();
        const auto load = [&](std::uint64_t tex0, std::uint64_t texclut = 0) {
            // Turn off only historical reuse on the reference leg. No
            // production flag and no changes to shader or draw boundaries.
            if (original) native_clut_latch(U(tex0 >> 37) & 0x3fff).serial = 0;
            load_clut(tex0, texclut);
        };
        const auto clut0 = g_dispatches[kLoadClut], raster0 = g_dispatches[kRaster], hits0 = g_clut_native_rebound;
        const auto start = std::chrono::steady_clock::now();
        for (U i = 0; i < count; ++i) {
            load(indexed(i & 1 ? b : a));
            draw_sample(i, 8);
            flush_all();
        }
        using Clock = std::chrono::steady_clock;
        const auto recorded = Clock::now();
        submit(); post::drain();
        const auto submitted = Clock::now();
        wgpuDevicePoll(g_device, true, nullptr);
        const auto ms = [](auto elapsed) { return std::chrono::duration<double, std::milli>(elapsed).count(); };
        const auto calls = g_dispatches[kLoadClut] - clut0;
        require(calls == (original ? count : 2u) && g_dispatches[kRaster] - raster0 == count &&
                g_clut_native_rebound - hits0 == (original ? 0u : count - 2), "alternating latch dispatch/raster count");
        std::cout << "native CLUT round=" << round << " reference=" << original << " loads=" << calls
                  << " raster=" << count << " record_ms=" << ms(recorded - start)
                  << " submit_ms=" << ms(submitted - recorded) << " wait_ms=" << ms(Clock::now() - submitted) << '\n';

        const auto checked_load = [&](U bp, bool eligible) {
            const auto before = g_clut_native_rebound;
            load(indexed(bp));
            require(g_clut_native_rebound == before + unsigned(eligible && !original), "native latch boundary admission");
        };
        checked_load(a, false); // older submit cannot contribute
        checked_load(b, false);
        flush_all(); // the recorded chain has an actual dispatch boundary
        checked_load(a, true);
        load(indexed(part, PSMT4HL, 2, true), 1); // low-half CSM2 write inherits A, NOT preceding physical B
        draw_sample(0, 10);             // uses A at index 25 outside the edit
        flush_all();
        checked_load(b, true);
        draw_sample(1, 10);
        flush_all();
        const auto relocated = U{0x80887766};
        const auto at = csm1_index(index);
        image(a, PSMCT32, 1, 1, &relocated, sizeof relocated, at & 15u, at >> 4);
        checked_load(a, false); // even an unsent IMAGE revokes the historical A
        draw_sample(2, 10);
        flush_all();
        g_battle_probe.invalidate(address32(a, 1, at & 15u, at >> 4), address32(a, 1, at & 15u, at >> 4) + 4);
        checked_load(b, true);
        checked_load(a, false); // only an observer's known bits changed, not GPU VRAM
        at1::hd::SnapshotStatus status{};
        require(!g_battle_probe.snapshot({indexed(a), 128, 0, g_clut_slot, false}, &status) &&
                status == at1::hd::SnapshotStatus::unknown_palette, "reused stale CPU shadow validity");
        load(indexed(part, PSMT4HL, 31, true), 1); // visibly replace upper entries 496..511
        checked_load(b, false); // do not revive historical upper half from B
        draw_sample(3, 10);
        flush_all();

        const auto pic = hw::scene_picture({fbp, 10, PSMCT24, 0, 0, 640, 448, 0, false, false, round + 1}, true);
        require(pic.width && pic.height && pic.sprites > count, pic.reason);
        const U pitch = (pic.width * 4 + 255) & ~255u;
        const auto n = std::size_t(pitch) * pic.height;
        auto output = make_buffer(n, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        hw::scene_position(static_cast<U>(g_commands.size()));
        hw::scene_seal(output, pitch);
        locale_clut::finish();
        readback(output, n, [&](const char *data) {
            const auto *p = reinterpret_cast<const std::uint8_t *>(data);
            if (!round) scene_reference.assign(p, p + n);
            require(std::equal(p, p + n, scene_reference.begin(), scene_reference.end()), "native scene pixels differ");
        });
        wgpuBufferRelease(output);
        std::vector<U> frame, pal;
        U scale{};
        read_state(frame, scale, pal);
        const auto pixel = [&](U x, U y) { return frame[address32(fbp, 10, x, y) / 4] & 0xffffff; };
        for (U i = 0; i < count; ++i)
            require(pixel(i, 8) == (rgba(i & 1 ? b : a, at) & 0xffffff), "historical indexed reader changed");
        require(pixel(0, 10) == (rgba(a, at) & 0xffffff) && pixel(1, 10) == (rgba(b, at) & 0xffffff) &&
                pixel(2, 10) == (relocated & 0xffffff) && pixel(3, 10) == (rgba(b, at) & 0xffffff), "ordered reader lost latch/IMAGE contents");
        auto expected = seed;
        for (U i = 0; i < 256; ++i) expected[i] = rgba(b, csm1_index(i));
        for (U i = 0; i < 16; ++i) expected[496 + i] = rgba(part, i);
        require(scale == 1 && pal == expected, "full 512-entry palette differs after partial high-half write");
        if (!round) { vram_reference = frame; palette_reference = pal; }
        require(frame == vram_reference && pal == palette_reference, "reference VRAM/CLUT differs");

        checked_load(a, false);
        checked_load(b, false);
        // Real packed raster still open: it changes just the pixel which the
        // historical A latch would return. The canonical CLUT must see it.
        const auto old_frame = std::exchange(c.frame, a / 32 | 1ull << 16);
        s.prim = 6;
        rect(at & 15u, at >> 4, 1, 1, 0x053217);
        c.frame = old_frame;
        checked_load(a, false);
        read_state(frame, scale, pal);
        require(pal[index] == 0x80053217u && pal[496] == rgba(part, 0),
                "palette ignored outstanding packed color writer or lost inherited upper half");

        // A long unflushed run is one physical dispatch, even when there
        // are tempting cached parents followed by partial inherited writes.
        const auto before_chain = g_dispatches[kLoadClut];
        for (unsigned i = 0; i < 32; ++i) {
            load(indexed(a)); load(indexed(b)); load(indexed(a));
            load(indexed(part, PSMT4HL, 2, true), 1);
        }
        read_state(frame, scale, pal);
        require(g_dispatches[kLoadClut] == before_chain + 1 && pal[index] == 0x80053217u &&
                pal[32] == rgba(part, 0) && pal[496] == rgba(part, 0),
                "rebound fragmented a queued palette dispatch or changed inherited entries");
    }
    std::cout << "PASS native CLUT: reference parity for raw VRAM, 512 entries and PC scene; IMAGE, pending raster, CPU invalidation, inheritance and wrap\n";
}
} // namespace native_clut_case
