namespace ps2::renderer::gpu {
namespace {

void resident_material_pixels() {
    using namespace at1::native_ui;
    constexpr unsigned foreground_a = 0x00874c23, foreground_b = 0x00da94b2;
    constexpr unsigned background_color = 0x001d2935, stamp_size = 8;
    hw::scene_extent(width, height, width, height);
    auto seed = state(0, PSMCT24);
    seed.ctx[0].zbuf = (std::uint64_t(PSMZ16S & 15u) << 24) | (1ull << 32);
    queue_state(seed, make_sprite({0, 0, width, height}, background_color), 0);
    std::array<unsigned, width * height> expected;
    expected.fill(background_color);
    const auto rectangle = [&](unsigned x, unsigned y, unsigned w, unsigned h, unsigned color) {
        for (auto row = y; row < y + h; ++row)
            std::fill_n(expected.begin() + row * width + x, w, color);
    };

    auto textured = seed;
    textured.prim = 0x116u; // FST, DECAL, native original beneath the selected replacement
    textured.ctx[0].tex0 = (1ull << 14) | (1ull << 26) | (1ull << 30) | (1ull << 34) | (1ull << 35);
    constexpr std::uint64_t source_id = at1_tim2_transfer::kNativeSourceBit | 0xf1d52u;
    const std::array stock{0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u};
    publish_image({{source_id, 0, 0}, 2, 2, PSMCT32,
        {reinterpret_cast<const std::uint8_t *>(stock.data()), sizeof(stock)}});
    const auto payloads=std::make_shared<const std::array<std::vector<std::uint32_t>,2>>(
        std::array{std::vector<std::uint32_t>(4,foreground_a | 0x80000000u),
                   std::vector<std::uint32_t>(4,foreground_b | 0x80000000u)});
    const auto replacement=[&](unsigned index) {
        auto image=std::make_shared<at1::hd::Image>();
        image->width=image->height=2;
        image->format=4;
        image->blocks=at1::hd::BlockPayload(
            std::shared_ptr<const std::vector<std::uint32_t>>(payloads,&(*payloads)[index]));
        return image;
    };
    const auto image_a=replacement(0),image_b=replacement(1);
    const auto stamp = [&](unsigned x,unsigned color,const std::shared_ptr<const at1::hd::Image> &image) {
        ++g_setup_generation;
        const auto vertices = make_sprite({double(x), 2, stamp_size, stamp_size, .5, .5, 1, 1}, 0x808080u);
        draw(textured, vertices.data(), int(vertices.size()));
        auto &batch = g_batch;
        need(batch.prims.size() == kPrimWords && batch.materials.size() == 1, "admit an HD sprite");
        auto &material = batch.materials.front();
        material.image = bind_native_image(material.raster.data(), nullptr, {source_id, 0, 0});
        material.replacement = hd_replacement(image,0,0,2,2);
        need(bool(material.image) && bool(material.replacement), "bind native image and HD payload");
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        record_scene_input(batch, scene_input(batch, batch.prims.data(), 1));
        dispatch_linear(kSceneDraw, 1);
        reset_batch();
        rectangle(x, 2, stamp_size, stamp_size, color);
    };
    auto &cache=hw::live::native_texture_decoder;
    need(cache.init(g_device,false),"initialize sampled texture residency budget");
    const auto add_pressure=[&] {
        // The two resident textures together exceed the 96 MiB cache.
        constexpr unsigned size=3584;
        const auto evictions=cache.cache_usage().budget_evictions;
        for(const auto rgba:{0x12345678u,0xdeadbeefu}) {
            auto image=std::make_shared<at1::hd::Image>();
            image->width=image->height=size;
            image->format=4;
            image->blocks=std::vector<std::uint32_t>(std::size_t(size)*size,rgba);
            need(bool(cache.acquire_replacement(image,false)),"admit competing HD payload");
        }
        need(cache.cache_usage().budget_evictions>evictions,"evict a cache-owned sampled texture");
    };
    // Two caption-style aliases have the same owner but different words.
    stamp(2,foreground_a,image_a);
    stamp(12,foreground_b,image_b);

    auto text = seed;
    text.ctx[0].xyoffset = std::uint64_t(1728 * 16) | (std::uint64_t(1824 * 16) << 32);
    const auto coverage = [](unsigned w, unsigned h, bool right) {
        auto ink = std::make_shared<Ink>();
        ink->width = w;
        ink->height = h;
        ink->mode = InkMode::label;
        ink->samples.resize(std::size_t(w) * h * 16);
        for (unsigned y = 0; y < h * 4; ++y)
            for (unsigned x = 0; x < std::min(w * 4, stamp_size * 4); ++x)
                if ((x >= stamp_size * 2) == right)
                    ink->samples[std::size_t(y) * w * 4 + x] = 15;
        return ink;
    };
    auto overlay = std::make_shared<Ink>();
    overlay->width = overlay->height = 4;
    overlay->mode = InkMode::label;
    overlay->samples.assign(4 * 4 * 16, 15);
    const auto paint = [&](unsigned x, bool right, unsigned rgb, const std::shared_ptr<const Ink> &mask) {
        constexpr unsigned y = 15, top = 0x0038db26;
        Canvas canvas{int(x), int(y), stamp_size, stamp_size, {}, 4};
        canvas.ink_layers.push_back({mask, int(x), int(y), rgb | 0x80000000u});
        canvas.ink_layers.push_back({overlay, int(x) + 2, int(y) + 2, top | 0x80000000u});
        const char *reason = nullptr;
        if (!draw_native_ui(ps2::renderer::gpu::canvas_target(text.ctx[0]), canvas, &reason))
            throw std::runtime_error(std::string("resident layered canvas: ") + (reason ? reason : "unknown"));
        rectangle(x + (right ? 4u : 0u), y, 4, stamp_size, rgb);
        rectangle(x + 2, y + 2, 4, 4, top);
    };
    {
        auto mask = coverage(192, 128, false);
        paint(2, false, foreground_a, mask);
        paint(12, false, foreground_b, mask); // same mask, new placement and tint
    }
    // A canvas larger than the initial atlas rotates to a new page in the
    // same submission. Both earlier canvases still need the old page.
    paint(22, true, foreground_a, coverage(224, 160, true));
    submit();

    post::drain(); // return render ownership before using its cache
    add_pressure();
    stamp(22,foreground_b,image_b);
    stamp(32,foreground_a,image_a);
    paint(32, false, foreground_b, coverage(216, 160, false));
    overlay.reset();
    submit(); // no GPU wait between the old and new users of the caches
    post::drain(); // return ownership from the optional CPU submit worker before readback

    const auto pixels = make_buffer(sizeof(expected), At1VkBufferUsage_CopyDst | At1VkBufferUsage_CopySrc);
    const auto encoder = at1VkBeginEncoding(g_device);
    copy_scene_color(encoder, pixels, width * sizeof(unsigned));
    const auto commands = at1VkEncoderFinish(encoder);
    need(commands && at1VkSubmit(g_device, 1, &commands), "submit resident material readback");
    hw::scene_submitted();
    at1VkCommandBufferRelease(commands);
    at1VkEncoderRelease(encoder);
    std::array<unsigned, expected.size()> actual{};
    need(read_replay_buffer(pixels, sizeof(actual), actual.data()), "read resident material pixels");
    at1VkBufferRelease(pixels);
    for (unsigned i = 0; i < actual.size(); ++i) {
        if ((actual[i] & 0x00ffffffu) != expected[i]) {
            std::cerr << "Resident pixel " << i % width << ',' << i / width << " got 0x" << std::hex
                      << (actual[i] & 0x00ffffffu) << " expected 0x" << expected[i] << std::dec << '\n';
            throw std::runtime_error("resident materials changed pixels after eviction or atlas rotation");
        }
    }
    std::cout << "PASS resident materials: exact HD and layered-ink pixels across eviction, atlas rotation and two submissions\n";
}

}
}
