using namespace ps2::gs::gpu;
using namespace ps2::gs::gpu::hw;
using namespace ps2::gs::gpu::hw::live;

static void test_wrapped_copy_to_retained_scene() {
    unsigned color_handles[2]{};
    constexpr unsigned retained_bp = 0x1180;
    scene_extent(2560, 1440, 640, 448, true);
    const auto sprite_bank = [&](unsigned bp, unsigned id, unsigned page, unsigned handle) {
        SC.gen = std::make_unique<Gen>(Gen{id});
        SC.gen->w = 2560; SC.gen->h = 1440;
        SC.gen->logical_w = 640; SC.gen->logical_h = 448;
        SC.gen->widescreen = true;
        SC.gen->color_view = reinterpret_cast<At1HalTextureView>(&color_handles[handle]);
        SC.valid = true;
        SC.fbp = bp; SC.fbw = 10; SC.fpsm = 1;
        SC.sprites = 1;
        SC.color_pages.reset(); SC.color_pages.set(page);
    };
    const auto display = [](unsigned bp, std::uint64_t frame) {
        return SceneDisplay{bp, 10, 1, 0, 0, 640, 448, 0, false, false, frame};
    };
    const auto selected = [&](unsigned bp, unsigned frame, unsigned id) {
        const auto p = scene_picture(display(bp, frame), true, true);
        assert(p.width == 2560 && p.height == 1440 && p.sprites == 1 && p.audit_bank == id);
    };
    sprite_bank(retained_bp, 43, 270, 0);
    selected(retained_bp, 60, 43);
    scene_retain_work(true);
    sprite_bank(64, 42, 2, 1);
    scene_extent(2560, 1440, 640, 448, true);
    const auto *retained = native_targets.at(target_key(0,retained_bp,10,1)).gen.get();
    selected(retained_bp, 61, 43);

    const auto copy = [&](unsigned x, unsigned y, unsigned w, unsigned h,
                          std::initializer_list<unsigned> pages, bool touches_retained) {
        const State command{(std::uint64_t(retained_bp) << 32) | (10ull << 48) | (1ull << 56),
                            (std::uint64_t(x) << 32) | (std::uint64_t(y) << 48),
                            (std::uint64_t(h) << 32) | w};
        g_commands = {{kPriorWork, 1, 1, 0}};
        render_writes.reset(); identity_writes.reset(); LV.ops.clear();
        local_copy(command);
        assert(g_commands.size() == 3 && g_commands[1].pipeline == kCopyRead &&
               g_commands[2].pipeline == kCopyWrite);
        assert(LV.ops.size() == (touches_retained ? 2u : 1u));
        const auto &write = LV.ops.front();
        assert(write.kind == LOp::SourceWrite && write.after == g_commands.size());
        std::bitset<512> expected, covered;
        for (auto page : pages) expected.set(page);
        for (unsigned page = 0; page < covered.size(); ++page)
            covered.set(page, write.memory_coverage->page(page));
        assert(render_writes == expected && identity_writes == expected && covered == expected);
        if (touches_retained) {
            const auto &import = LV.ops.back();
            assert(import.kind == LOp::MemoryImport && import.g == retained && import.after == write.after);
            assert(import.memory_coverage == write.memory_coverage);
            assert(import.memory_layout.partial && import.memory_layout.color && !import.memory_layout.depth);
            assert(!import.motion_host_import); // local feedback cannot prove replayable host bytes
        }
    };
    // Adjacent to the wrap, the destination misses the retained bank. One
    // more pixel wraps X to zero and reaches the bank without revoking it.
    copy(2047, 416, 1, 1, {301}, false);
    copy(2047, 416, 2, 1, {270, 301}, true);
    selected(retained_bp, 62, 43);
    selected(64, 62, 42);
    // Wrap both coordinate axes and the physical 4 MiB address space.
    copy(2047, 2047, 2, 2, {140, 171, 258, 289}, false);
    scene_submitted();
    selected(retained_bp, 63, 43);
    scene_extent(2557, 1439, 640, 448, true);
    assert(!scene_picture(display(retained_bp, 64), true).width);
    assert(!scene_picture(display(64, 64), true).width);
    scene_submitted();
}

static void test_invalid_bank_retires_after_selection() {
    native_targets.clear();
    SC.gen = std::make_unique<Gen>(Gen{99});
    auto &dead = native_targets[target_key(0,32,1,0)];
    dead.gen = std::make_unique<Gen>(Gen{11});
    auto &kept = native_targets[target_key(0,64,1,0)];
    kept.gen = std::make_unique<Gen>(Gen{12});
    kept.awaiting_source = true;
    SC.selection = dead.gen.get();
    scene_submitted();
    assert(native_targets.size() == 2);
    SC.selection = nullptr;
    scene_submitted();
    assert(native_targets.size() == 1 && native_targets.begin()->second.gen->id == 12);
}

static void test_depth_only_transfer_keeps_published_color() {
    for (auto *bank:retained_scenes()) bank->invalidate();
    SC.gen=std::make_unique<Gen>(Gen{101});
    SC.valid=true;
    SC.color_pages.reset();SC.color_pages.set(1);
    SC.depth_pages.reset();SC.depth_pages.set(2);
    const auto held=std::make_shared<int>(1);
    SC.gen->sealed_color=held;
    auto coverage=std::make_shared<native_memory::Coverage>();
    coverage->range(2*8192,2*8192+4,0);
    scene_import_transfer(coverage,true);
    assert(LV.ops.size()==2 && LV.ops.back().kind==LOp::MemoryImport);
    assert(LV.ops.back().g==SC.gen.get() && !LV.ops.back().memory_layout.color &&
           LV.ops.back().memory_layout.depth);
    scene_submitted();
}

int main() {
    test_wrapped_copy_to_retained_scene();
    test_depth_only_transfer_keeps_published_color();
    test_invalid_bank_retires_after_selection();
    std::puts("PASS wrapped local copy, retained scene and attachment pool");
}
