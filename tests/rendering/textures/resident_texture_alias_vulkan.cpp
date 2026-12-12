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
        draw(textured, vertices.data(), int(vertices.size()), {textured.ctx[0].tex0, {source_id,0,0}, {}});
        auto &batch = g_batch;
        need(batch.primitives.size() == 1 && batch.materials.size() == 1, "admit an HD sprite");
        auto &material = batch.materials.front();
        material.replacement = hd_replacement(image,0,0,2,2);
        need(bool(material.image) && bool(material.replacement), "bind native image and HD payload");
        hw::scene_position(static_cast<unsigned>(g_commands.size()));
        hw::scene_batch(scene_input(batch), batch.mip_selection);
        ++g_commands.draws;
        reset_batch();
        rectangle(x, 2, stamp_size, stamp_size, color);
    };
    auto &cache=hw::live::native_texture_decoder;
    need(cache.init(g_device,false),"initialize sampled texture residency budget");
    const auto add_pressure=[&] {
        // The two resident textures together exceed the 96 MiB cache.
        constexpr unsigned size=3584;
        const auto evictions=cache.cache_usage().budget_evictions;
        vulkan_test::Owned<At1VkEncoder,at1VkEncoderRelease> encoder(at1VkBeginEncoding(g_device));
        for(const auto rgba:{0x12345678u,0xdeadbeefu}) {
            auto image=std::make_shared<at1::hd::Image>();
            image->width=image->height=size;
            image->format=4;
            image->blocks=std::vector<std::uint32_t>(std::size_t(size)*size,rgba);
            need(bool(cache.acquire_replacement(image,false,encoder.get())),"admit competing HD payload");
        }
        const auto ticket=vulkan_test::submit_commands(g_device,encoder.get());
        need(at1VkDevicePoll(g_device,true,&ticket),"complete competing HD upload");
        need(cache.cache_usage().budget_evictions>evictions,"evict a cache-owned sampled texture");
    };
    // Two caption-style aliases have the same owner but different words.
    stamp(2,foreground_a,image_a);
    stamp(12,foreground_b,image_b);

    auto text = seed;
    text.ctx[0].xyoffset = std::uint64_t(1728 * 16) | (std::uint64_t(1824 * 16) << 32);
    auto tile=std::make_shared<HighGlyph>();
    tile->fill(255);
    const auto paint = [&](unsigned x, bool right, unsigned rgb) {
        constexpr unsigned y = 15, top = 0x0038db26;
        Canvas canvas{int(x), int(y), stamp_size, stamp_size, {}, 4};
        auto ink=std::make_shared<InkGeometry>();
        // One 96-texel outline covers eight logical pixels at this cell size.
        ink->glyphs.push_back({tile,0,0,128,128,right ? 48u : 0u,0,right ? 96u : 48u,96,rgb|0x80000000u});
        ink->glyphs.push_back({tile,2*1536,2*1536,128,128,0,0,48,48,top|0x80000000u});
        canvas.ink=std::move(ink);
        const char *reason = nullptr;
        if (!draw_native_ui(ps2::renderer::gpu::canvas_target(text.ctx[0]), canvas, &reason))
            throw std::runtime_error(std::string("resident outline canvas: ") + (reason ? reason : "unknown"));
        rectangle(x + (right ? 4u : 0u), y, 4, stamp_size, rgb);
        rectangle(x + 2, y + 2, 4, 4, top);
    };
    paint(2, false, foreground_a);
    paint(12, false, foreground_b);
    paint(22, true, foreground_a);
    submit();

    post::drain(); // return render ownership before using its cache
    add_pressure();
    stamp(22,foreground_b,image_b);
    stamp(32,foreground_a,image_a);
    paint(32, false, foreground_b);
    tile.reset();
    submit(); // no GPU wait between the old and new users of the caches
    post::drain(); // return ownership from the optional CPU submit worker before readback

    const vulkan_test::Readback pixels(g_device,sizeof expected);
    const auto encoder = at1VkBeginEncoding(g_device);
    copy_scene_color(encoder,pixels.get(),width*sizeof(unsigned));
    const auto commands = at1VkEncoderFinish(encoder);
    const auto producing=commands ? at1VkSubmit(g_device,1,&commands) : 0;
    need(producing,"submit resident material readback");
    hw::scene_submitted();
    at1VkCommandBufferRelease(commands);
    at1VkEncoderRelease(encoder);
    std::array<unsigned, expected.size()> actual{};
    need(pixels.read(sizeof actual,actual.data(),producing), "read resident material pixels");
    for (unsigned i = 0; i < actual.size(); ++i) {
        if ((actual[i] & 0x00ffffffu) != expected[i]) {
            std::cerr << "Resident pixel " << i % width << ',' << i / width << " got 0x" << std::hex
                      << (actual[i] & 0x00ffffffu) << " expected 0x" << expected[i] << std::dec << '\n';
            throw std::runtime_error("resident materials changed pixels after eviction or outline reuse");
        }
    }
    std::cout << "PASS resident materials: exact HD and outline pixels across eviction and two submissions\n";
}

}
}
