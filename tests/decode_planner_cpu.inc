// Included inside fake: exercise the production planner without dispatching
// shaders. All assertions concern decode ownership and admission, not pixels.
unsigned prepare_decode_batch(unsigned count, unsigned unique) {
    g_decode = true; g_dec_on = false; g_pc_scene = false; g_scale = 1;
    g_decoded_used = 0;
    g_batch.setups.assign(count * kSetupWords, 0);
    g_shapes.begin = g_shapes.words.used = 0;
    for (unsigned i = 0; i < count; ++i) {
        auto *s = g_batch.setups.data() + i * kSetupWords;
        s[0] = 2u | (i & 1u ? 8u : 0u); // different blend flags may share a decode
        s[1] = i; // destination is not part of the sampled texture
        s[12] = 0x1000u + i % unique; s[13] = 1; s[14] = PSMCT32;
        s[15] = 2u | (2u << 8); s[16] = PSMCT32; s[20] = 128; s[24] = ~0u;
    }
    const auto prims = std::max(count, kDecodePrims + 1);
    for (unsigned i = 0; i < prims; ++i) {
        std::uint32_t shape[kPrimWords]{};
        shape[0] = i % count;
        shape[3] = 7u | (7u << 16); // enough taps to admit every small texture
        g_shapes.append(shape, kPrimWords);
    }
    return prims;
}

void decode_planner() {
    for (const unsigned count : {32u, 33u, 128u, 129u}) {
        const auto prims = prepare_decode_batch(count, count);
        plan_decodes(prims);
        check(g_decodes.size() == count, "distinct decode threshold lost an assignment");
        for (unsigned i = 0; i < count; ++i)
            check(g_batch.setups[i * kSetupWords + 24] == kCachedWords + i * 16,
                  "distinct decode threshold changed allocation order");
    }
    // Exercise both short scans and indexed batches, including table reuse
    // after a larger batch. First admitted offsets remain draw-order stable.
    for (const unsigned count : {8u, 32u, 33u, 96u, 256u, 8u, 33u}) {
        const unsigned unique = count / 2;
        const auto prims = prepare_decode_batch(count, unique);
        plan_decodes(prims);
        check(g_decodes.size() == unique, "duplicate materials planned extra decodes");
        for (unsigned i = 0; i < count; ++i)
            check(g_batch.setups[i * kSetupWords + 24] == kCachedWords + (i % unique) * 16,
                  "shared decode lost its first admitted offset");
        for (unsigned i = 0; i < unique; ++i)
            check(g_decodes[i].setup == i && g_decodes[i].words == 16,
                  "decode producer order or extent changed");
    }

    // Deliberately fill one probe chain: these forty exact material keys
    // share the low ten hash bits used by this 320-setup table. The first
    // 120 ordinary materials ensure the collision chain crosses indexing.
    const auto collision_prims = prepare_decode_batch(320, 160);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> bases;
    auto *first = g_batch.setups.data();
    for (unsigned seed = 0; seed < 65536 && bases.size() < 40; ++seed) {
        first[12] = seed & 16383u; first[22] = 1 + seed / 16384;
        std::uint64_t hash = first[0] & 32768u;
        for (const auto k : {12, 13, 14, 15, 16, 17, 20, 22}) hash = mix64(hash, first[k]);
        if (!(hash & 1023u)) bases.emplace_back(first[12], first[22]);
    }
    check(bases.size() == 40, "collision fixture did not form a long probe chain");
    for (unsigned i = 0; i < 320; ++i) {
        auto *s = g_batch.setups.data() + i * kSetupWords;
        const auto key = i % 160;
        s[12] = key < 120 ? 0x1000u + key : bases[key - 120].first;
        s[22] = key < 120 ? 0 : bases[key - 120].second;
    }
    plan_decodes(collision_prims);
    check(g_decodes.size() == 160, "colliding material keys were merged");
    for (unsigned i = 0; i < 320; ++i)
        check(g_batch.setups[i * kSetupWords + 24] == kCachedWords + (i % 160) * 16,
              "probe chain lost exact-key sharing or draw order");

    const auto prims = prepare_decode_batch(384, 1);
    for (unsigned i = 0; i < 384; ++i) {
        auto *s = g_batch.setups.data() + i * kSetupWords;
        s[12] += (i % 160 / 10) * 0x100u; // 160 keys also exercise the indexed path
        switch (i % 10) {
        case 1: s[12] += 32; break;
        case 2: ++s[13]; break;
        case 3: s[14] = PSMCT24; break;
        case 4: s[15] = 3u | (2u << 8); break;
        case 5: s[16] = PSMCT16; break;
        case 6: s[17] = 7; break;
        case 7: s[20] ^= 1; break;
        case 8: s[22] = 8; break;
        case 9: s[0] |= 32768u; break;
        }
    }
    // A duplicate still has to satisfy its own clamp/repeat admission. A
    // rejected earlier setup must not reserve or poison the later decode.
    for (const unsigned i : {0u, 320u}) {
        auto *s = g_batch.setups.data() + i * kSetupWords;
        s[7] = 2u << 24; s[18] = 4u << 16; // max U outside 4x4 texture
    }
    plan_decodes(prims);
    check(g_decodes.size() == 160, "one of the texture/AEM key fields was ignored");
    check(g_decodes.front().setup == 1 && g_decodes.back().setup == 160,
          "rejected first setup changed first successful admission order");
    for (unsigned i = 0; i < 384; ++i) {
        const auto offset = g_batch.setups[i * kSetupWords + 24];
        if (i == 0 || i == 320) check(offset == ~0u, "shared decode bypassed region eligibility");
        else {
            const auto first = i % 160 ? i % 160 : 160;
            check(offset == g_batch.setups[first * kSetupWords + 24], "exact texture key did not share");
            for (unsigned other = 1; other <= 160; ++other) if (other != first)
                check(offset != g_batch.setups[other * kSetupWords + 24], "different material keys aliased");
        }
    }

    // A native surface is ineligible even when an earlier ordinary setup
    // with exactly the same texture already owns a decoded offset.
    const auto native_prims = prepare_decode_batch(320, 160);
    g_pc_scene = true;
    g_shapes.words[200 * kPrimWords + 1] |= hw::kSceneRenderedTexture;
    plan_decodes(native_prims);
    check(g_decodes.size() == 160 && g_batch.setups[200 * kSetupWords + 24] == ~0u,
          "native surface borrowed an ordinary decoded texture");
    check(g_batch.setups[201 * kSetupWords + 24] == kCachedWords + 41 * 16,
          "native rejection poisoned a later ordinary setup");
    g_pc_scene = false;

    // The same index serves first-time retained decodes and later kept-cache
    // hits, not only transient picture allocations.
    dec_reset();
    const auto cached_batch = [] {
        const auto count = prepare_decode_batch(320, 160);
        g_dec_on = true;
        for (unsigned i = 0; i < 320; ++i) {
            auto *s = g_batch.setups.data() + i * kSetupWords;
            fmt_words(s[14], s[12], s[13], s + 25);
        }
        return count;
    };
    plan_decodes(cached_batch());
    check(g_decodes.size() == 160, "retained misses did not populate all exact materials");
    std::array<std::uint32_t, 160> retained{};
    for (unsigned i = 0; i < retained.size(); ++i) {
        retained[i] = g_batch.setups[i * kSetupWords + 24];
        check(retained[i] < kCachedWords, "retained decode used transient picture storage");
        check(g_batch.setups[(i + 160) * kSetupWords + 24] == retained[i], "retained miss did not share");
    }
    const auto hits = g_dec_count.found;
    plan_decodes(cached_batch());
    check(g_decodes.empty() && g_dec_count.found == hits + 160,
          "kept-cache batch decoded textures again or lost exact-key hits");
    for (unsigned i = 0; i < 320; ++i)
        check(g_batch.setups[i * kSetupWords + 24] == retained[i % 160], "kept-cache shared offset changed");

    // Exhausted transient storage cannot publish a failed assignment. The
    // next batch must retry normally with the newly available storage.
    const auto full_prims = prepare_decode_batch(80, 1);
    g_decoded_used = kDecodedWords;
    plan_decodes(full_prims);
    check(g_decodes.empty(), "full transient storage admitted a decode");
    for (unsigned i = 0; i < 80; ++i)
        check(g_batch.setups[i * kSetupWords + 24] == ~0u, "failed decode leaked an assignment");
    g_decoded_used = 0;
    plan_decodes(full_prims);
    check(g_decodes.size() == 1, "new batch retained an exhausted assignment");
}
