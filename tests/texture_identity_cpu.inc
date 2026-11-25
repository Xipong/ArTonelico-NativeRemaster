// Included inside fake: cached identity must match a fresh walk of the same
// physical memory stamps. These are CPU ownership checks, not shader tests.
using TextureSetup = std::array<std::uint32_t, kSetupWords>;

TextureSetup texture_setup(unsigned psm, unsigned bp, unsigned bw, unsigned tw, unsigned th) {
    TextureSetup s{};
    s[0] = 2; s[12] = bp; s[13] = bw; s[14] = psm; s[15] = tw | (th << 8);
    fmt_words(psm, bp, bw, s.data() + 25);
    return s;
}

std::uint64_t memo_key(const TextureSetup &s) {
    return mix64(mix64(mix64(s[12], s[13]), s[14]), s[15]);
}

bool identity_matches_fresh(const TextureSetup &s) {
    std::uint64_t cached = 0, fresh = 0;
    const bool cached_ok = texture_id(s.data(), cached);
    auto saved = std::move(g_tex_memo);
    g_tex_memo.clear();
    const bool fresh_ok = texture_id(s.data(), fresh);
    check(cached_ok == fresh_ok, "cached texture eligibility differs from a fresh walk");
    if (cached_ok) check(cached == fresh, "cached texture identity differs from a fresh walk");
    g_tex_memo = std::move(saved);
    return cached_ok; // ident is deliberately unspecified on an early false return
}

void identity_upload(const TextureSetup &s, unsigned x, unsigned y, unsigned width, unsigned height,
                     unsigned psm, std::uint64_t content) {
    const std::uint32_t rec[] = {s[12], s[13], psm, x, y, width, 0, width * height, 0, 0, ps2::gs::gpu::bits_per_pixel(psm)};
    id_upload(rec, content);
}

void texture_identity() {
    for (const unsigned psm : {PSMCT32, PSMCT24, PSMCT16, PSMCT16S, PSMZ32, PSMZ24,
                               PSMZ16, PSMZ16S, PSMT8, PSMT4, PSMT8H, PSMT4HL, PSMT4HH}) {
        for (const unsigned bp : {0x2000u, 16380u}) {
            dec_reset();
            const auto s = texture_setup(psm, bp, 1, 7, 6);
            check(identity_matches_fresh(s), "clean texture was rejected");
            std::uint64_t first = 0, hit = 0;
            check(texture_id(s.data(), first), "warm texture was rejected");
            check(texture_id(s.data(), hit) && hit == first,
                  "unchanged texture changed its identity");
            const auto page = s[12] >> 5;
            const unsigned other = (page + 256) & 511u;
            stamp_pages({std::uint64_t(other) * 8192, std::uint64_t(other + 1) * 8192}, false);
            check(texture_id(s.data(), hit) && hit == first,
                  "unrelated page write changed texture identity");
            stamp_pages({std::uint64_t(page) * 8192, std::uint64_t(page + 1) * 8192}, false);
            check(identity_matches_fresh(s), "same-layout page write rejected clean texture");
            identity_upload(s, 0, 0, 1, 1, psm, 73);
            check(identity_matches_fresh(s), "same-layout block write rejected clean texture");
            everything_fresh();
            check(identity_matches_fresh(s), "epoch reset retained a stale identity");
            dec_reset();
            check(identity_matches_fresh(s), "decode reset retained a stale identity");
        }
    }

    // TBW below TW aliases rows; an unaligned base also wraps 4 MiB. The
    // digest must retain duplicate block visits, while pages are a set.
    dec_reset();
    const auto wrapped = texture_setup(PSMCT32, 16380, 1, 7, 6);
    check(identity_matches_fresh(wrapped), "wrapped aliased texture was rejected");
    std::array<bool, 512> seen{};
    for (unsigned y = 0; y < 64; ++y) for (unsigned x = 0; x < 128; ++x)
        seen[address32(wrapped[12], wrapped[13], x, y) >> 13] = true;
    std::vector<std::uint16_t> physical;
    for (unsigned p = 0; p < seen.size(); ++p) if (seen[p]) physical.push_back(p);
    for (const unsigned p : physical) {
        dec_reset();
        check(identity_matches_fresh(wrapped), "wrapped aliased texture was rejected");
        stamp_pages({std::uint64_t(p) * 8192, std::uint64_t(p + 1) * 8192}, true);
        check(!identity_matches_fresh(wrapped), "draw to a wrapped page left a stale decoded texture");
    }
    dec_reset();
    for (const unsigned writer : {PSMCT24, PSMT8H}) {
        std::uint64_t before = 0, after = 0;
        check(texture_id(wrapped.data(), before), "wrapped texture was rejected before writing");
        identity_upload(wrapped, 0, 0, 8, 8, writer, 123 + writer);
        check(identity_matches_fresh(wrapped) && texture_id(wrapped.data(), after) && before != after,
              "physical high-byte/RGB alias did not invalidate the texture");
    }

    dec_reset();
    const auto small = texture_setup(PSMCT32, 0x2000, 1, 3, 3);
    check(identity_matches_fresh(small), "small texture was rejected");
    const auto page = small[12] >> 5;
    stamp_pages({std::uint64_t(page) * 8192, std::uint64_t(page + 1) * 8192}, true);
    std::uint64_t ident = 0;
    check(!texture_id(small.data(), ident), "drawn page was offered as a decoded texture");
    identity_upload(small, 8, 0, 8, 8, PSMCT32, 500); // another block, same physical page
    check(!identity_matches_fresh(small), "unrelated block upload cleared texture picture state");
    identity_upload(small, 0, 0, 8, 8, PSMCT32, 501);
    check(identity_matches_fresh(small), "complete source block upload did not restore the texture");
    check(texture_id(small.data(), ident), "restored texture was rejected");
    const auto identical = ident;
    identity_upload(small, 0, 0, 8, 8, PSMCT32, 501);
    check(texture_id(small.data(), ident) && ident == identical,
          "identical upload changed the block-content identity");

    // Force a hash-slot collision without depending on a hash brute force.
    // Every geometry field must reject the foreign entry before fast paths.
    for (unsigned field = 12; field <= 15; ++field) {
        dec_reset();
        const auto a = texture_setup(PSMCT32, 0x2000, 1, 6, 6);
        auto b = a;
        if (field == 12) b[field] += 64;
        else if (field == 13) b[field] = 2;
        else if (field == 14) b[field] = PSMCT16S;
        else b[field] = 7 | (5 << 8);
        fmt_words(b[14], b[12], b[13], b.data() + 25);
        check(texture_id(a.data(), ident), "collision source was rejected");
        g_tex_memo[memo_key(b)] = g_tex_memo.at(memo_key(a));
        check(identity_matches_fresh(b), "clean hash collision reused foreign geometry");
        if (field == 12) {
            const auto p = a[12] >> 5;
            stamp_pages({std::uint64_t(p) * 8192, std::uint64_t(p + 1) * 8192}, true);
            g_tex_memo[memo_key(b)] = g_tex_memo.at(memo_key(a));
            check(identity_matches_fresh(b), "foreign drawn-page collision rejected clean geometry");
        }
    }
    dec_reset();
    const auto zero = texture_setup(PSMCT32, 0, 0, 0, 0);
    g_tex_memo[memo_key(zero)] = TexMemo{};
    check(identity_matches_fresh(zero), "zero descriptor confused fresh entry with populated topology");

    // Palette identity remains separate: texel pages can stay warm while a
    // selected palette group invalidates its retained decoded material.
    for (const unsigned psm : {PSMT8, PSMT4}) {
        dec_reset();
        auto s = texture_setup(psm, 0x2000, 1, 4, 4);
        s[17] = psm == PSMT4 ? 3 : 0;
        const auto plan = [&] {
            const auto prims = prepare_decode_batch(1, 1);
            g_dec_on = true;
            std::copy(s.begin(), s.end(), g_batch.setups.begin());
            plan_decodes(prims);
            return g_batch.setups[24];
        };
        const auto original = plan();
        check(g_decodes.size() == 1, "palette fixture failed to populate kept material");
        check(texture_id(s.data(), ident), "palette fixture texture was rejected");
        const auto texture = ident, old_palette = palette_id(s.data());
        if (psm == PSMT4) {
            g_id.slot[0][7] = fresh_id();
            check(palette_id(s.data()) == old_palette && plan() == original && g_decodes.empty(),
                  "unused four-bit palette group invalidated the material");
        }
        g_id.slot[0][s[17]] = fresh_id();
        check(texture_id(s.data(), ident) && ident == texture,
              "palette-only change affected texel identity");
        check(palette_id(s.data()) != old_palette && plan() != original && g_decodes.size() == 1,
              "changed palette reused a stale retained decode");
    }
}
