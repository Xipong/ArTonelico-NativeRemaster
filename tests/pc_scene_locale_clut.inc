// Offscreen production CLUT commands and indexed sampling. Both runs use the
// same independent logical-pixel oracle; only observer mode disables reuse.
namespace locale_clut {
struct Case { const char *name; U psm, cpsm, csm, csa; };
constexpr Case cases[] = {
    {"direct-CT16", PSMCT16, PSMCT32, 0, 3},
    {"T8H", PSMT8H, PSMCT32, 0, 0},
    {"T4HL-CT16", PSMT4HL, PSMCT16, 0, 5},
    {"T4HH-CT16S", PSMT4HH, PSMCT16S, 0, 7},
    {"CSM2-wrap-T8H", PSMT8H, PSMCT16S, 1, 31},
    {"CSM2-wrap-T4HH", PSMT4HH, PSMCT32, 1, 31},
};
constexpr U cbp = 0x3000, cou = 2, cov = 4, requests = 1025;
constexpr U reader_tbp = 0x3400, reader_fbp = 0x190;
constexpr std::uint64_t texclut = 1u | (cou << 6) | (cov << 12);

bool eight(const Case &c) { return c.psm == PSMT8H; }

U source_pixel(const Case &c, U index, U revision) {
    return c.cpsm == PSMCT32 ? 0x80000000u | ((index * 193u + revision * 257u) & 0xffffffu)
                            : 0x8000u | ((index * 19u + revision * 37u) & 0x7fffu);
}

void upload(const Case &c, U revision) {
    const U entries = eight(c) ? 256 : 16;
    const U columns = c.csm ? entries : eight(c) ? 16 : 8;
    const U rows = entries / columns, bytes = c.cpsm == PSMCT32 ? 4 : 2;
    std::vector<std::uint8_t> pixels(entries * bytes);
    for (U i = 0; i < entries; ++i) {
        const U value = source_pixel(c, i, revision);
        for (U b = 0; b < bytes; ++b) pixels[i * bytes + b] = std::uint8_t(value >> (8 * b));
    }
    State s{};
    s.bitbltbuf = std::uint64_t(cbp) << 32 | 1ull << 48 | std::uint64_t(c.cpsm) << 56;
    s.trxpos = c.csm ? std::uint64_t(cou * 16) << 32 | std::uint64_t(cov) << 48 : 0;
    s.trxreg = columns | std::uint64_t(rows) << 32;
    image_begin(s);
    image_data(pixels.data(), pixels.size());
}

void apply_oracle(const Case &c, U revision, std::vector<U> &palette) {
    const U count = eight(c) ? 256 : 16;
    const U start = c.csm ? (c.csa * 16) & 511u : eight(c) ? 0 : (c.csa & 15u) * 16;
    for (U k = 0; k < count; ++k) {
        const U source = !c.csm && eight(c) ? (k & ~24u) | ((k & 8u) << 1) | ((k & 16u) >> 1) : k;
        palette[(start + k) & 511u] = source_pixel(c, source, revision);
    }
}

std::uint64_t tex0(const Case &c) {
    return std::uint64_t(c.psm) << 20 | std::uint64_t(cbp) << 37 | std::uint64_t(c.cpsm) << 51 |
           std::uint64_t(c.csm) << 55 | std::uint64_t(c.csa) << 56;
}

void draw_representative_reader(const Case &c, U x) {
    // The CLD was on a direct-color texture; a later indexed draw still
    // consumes its latched entries. Index 0 comes from the zeroed T4HL bank.
    State s{};
    s.prmodecont = s.colclamp = 1;
    s.prim = 0x116;
    auto &ctx = s.ctx[0];
    ctx.frame = reader_fbp | (1ull << 16);
    ctx.scissor = 63ull << 16 | 31ull << 48;
    ctx.zbuf = 1ull << 32;
    ctx.tex0 = (tex0(c) & ~(63ull << 20)) | reader_tbp | (1ull << 14) |
               (std::uint64_t(PSMT4HL) << 20) | (1ull << 34) | (1ull << 35);
    Vertex v[2]{};
    v[0].x = x * 16; v[1].x = (x + 1) * 16; v[1].y = 16;
    for (auto &p : v) p.r = p.g = p.b = p.a = 128;
    ++g_setup_generation;
    draw(s, v, 2);
}

void finish() {
    flush_all(); submit(); post::drain();
    wgpuDevicePoll(g_device, true, nullptr);
}

void verify(const Case &c, const std::vector<U> &expected, U checkpoint) {
    std::vector<U> mem, pal;
    U scale{};
    read_state(mem, scale, pal);
    require(scale == 1 && pal.size() == 512, "locale CLUT raw readback");
    for (U i = 0; i < 512; ++i) if (pal[i] != expected[i]) {
        std::cerr << c.name << " checkpoint=" << checkpoint << " entry=" << i
                  << " expected=" << expected[i] << " actual=" << pal[i] << '\n';
        throw std::runtime_error("locale CLUT palette or inherited entry differs");
    }
    if (c.psm == PSMCT16) {
        for (U x = 1; x <= checkpoint; ++x) {
            const U pixel = mem[address32(reader_fbp * 32, 1, x, 0) / 4];
            require((pixel & 0xffffffu) == (source_pixel(c, 0, x) & 0xffffffu),
                    "indexed draw sampled a stale locale CLUT");
        }
    }
}

void run() {
    require(g_scale == 1 && g_hd.locale_only_palette_tracking() && !clut_batch_reference(),
            "fixture requires original scale and only the generated locale override");
    auto info = WGPU_ADAPTER_INFO_INIT;
    wgpuAdapterGetInfo(g_adapter, &info);
    const bool vulkan = info.backendType == WGPUBackendType_Vulkan;
    wgpuAdapterInfoFreeMembers(info);
    require(vulkan, "locale CLUT fixture requires Vulkan");
    const bool control = observe_locale_clut();
    g_battle_probe.enable_original_tracking(true);
    for (const auto &c : cases) {
        std::vector<U> mem(kMemorySize / 4), pal(512);
        for (U i = 0; i < 512; ++i) pal[i] = 0x90f00000u + i;
        write_state(mem, 1, pal);
        upload(c, 1); finish();
        const auto initial_hits = g_clut_reused, initial_loads = g_dispatches[kLoadClut];
        const auto initial_requests = g_clut_requests, initial_submits = g_submits;
        for (U i = 0; i < requests; ++i) {
            texflush();
            load_clut(tex0(c), texclut);
            flush_all(); // one kLoadClut per physical load in this stream
        }
        if (c.psm == PSMCT16) draw_representative_reader(c, 1);
        finish();
        const auto expected_loads = control ? requests : 1u;
        require(g_clut_requests - initial_requests == requests && g_clut_reused - initial_hits == requests - expected_loads,
                "locale CLUT request/reuse accounting differs");
        require(g_dispatches[kLoadClut] - initial_loads == expected_loads,
                "locale CLUT physical dispatch accounting differs");
        const auto submitted = g_submits - initial_submits;
        apply_oracle(c, 1, pal); verify(c, pal, 1);

        // A new IMAGE to those same physical pages must reload the palette
        // before the next unchanged request can keep it.
        const auto hits = g_clut_reused;
        upload(c, 2);
        load_clut(tex0(c), texclut);
        require(g_clut_reused == hits, "changed palette source was reused");
        texflush(); load_clut(tex0(c), texclut);
        require(g_clut_reused == hits + (control ? 0u : 1u), "unchanged palette after IMAGE did not follow the selected mode");
        if (c.psm == PSMCT16) draw_representative_reader(c, 2);
        finish();
        apply_oracle(c, 2, pal); verify(c, pal, 2);
        std::cout << c.name << ": " << requests << " requests, " << expected_loads
                  << " physical loads, " << submitted << " submits, 1024 palette entries checked\n";
    }
    std::cout << "PASS locale CLUT " << (control ? "control" : "reuse") << ": six formats and real IMAGE changes\n";
}
} // namespace locale_clut
