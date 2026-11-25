#!/usr/bin/env python3
"""Emit an exact, private runtime patch for one material-origin census.

Does not edit the checkout. Apply only in an owned build checkout, inspect,
then capture the usual --source-binding. No AOT changes: requires the existing
--qualify-authored-effects resource ingress and ordered render source trace.

At runtime AT1_MATERIAL_CENSUS_SERIAL=<positive decimal> selects exactly one
GPU submit and its readers instead of the frame window. The asset journal
still uses AT1_MATERIAL_CENSUS. Without a valid AT1_RENDER_TAIL_TRACE range,
submit source is unknown (0); marker and EE are diagnostic context only.
"""
import argparse
import difflib
from pathlib import Path
import sys

ASSETS = 'upstream/runtime/runtime/src/at1_native_effect_assets.cpp'
GPU = 'upstream/runtime/runtime/src/gs/gpu/gpu.cpp'
HEADER = '#include "at1_material_origin_census.hpp"\n'

ASSET = '''// The existing source_id already authenticated caller, image id and descriptor.
// The caller's length is produced by 0x103aa4, before the original parser.
void capture_source(const Cpu &c, ImageId id, bool tim2) noexcept {
    namespace census = ps2::at1_material_origin_census;
    const auto w = census::window();
    if (!w.first) return;
    const auto ee = frame_count();
    if (ee > w.last) return;
    const auto address = c.r[4].w[0], descriptor = c.r[5].w[0], sp = c.r[29].w[0];
    if ((sp & 15) || !ram(sp, 4)) return;
    const auto size = ram32(sp);
    if (size < 8 || (tim2 ? size > census::payload_limit : size != tim_size) ||
        !ram(address, size) || overlap(address, size, sp, 4) || overlap(address, size, descriptor, stride)) return;
    if (ram32(address) != (tim2 ? 0x324d4954u : 0x10u)) return;
    census::capture_asset(ee, id.value, c.r[31].w[0], tim2, {PS2_RAM + address, size});
}
'''

RENDER_SCOPE = '''
// An explicitly invalid selector matches nothing, not the broader window.
std::optional<std::uint64_t> census_serial_selector() {
    static const auto selector = []() -> std::optional<std::uint64_t> {
        const auto *env = std::getenv("AT1_MATERIAL_CENSUS_SERIAL");
        if (!env || !*env) return std::nullopt;
        const std::string_view text(env);
        std::uint64_t serial{};
        const auto [end, error] = std::from_chars(text.data(), text.data()+text.size(), serial);
        return error == std::errc{} && end == text.data()+text.size() ? serial : 0;
    }();
    return selector;
}

// Reader volume cannot consume the command-order witness. Both streams cap
// rows independently; no scan of truncated command/CLUT/decode tails.
bool census_order_row() {
    static unsigned count{};
    constexpr unsigned limit = 16384;
    if (count == limit + 1) return false;
    if (count++ < limit) return true;
    std::fputs("[material-census] gap=submit-row-limit\\n", stderr);
    return false;
}
'''

# Capture effective setups after decode planning, but before the batch's
# writes invalidate the existing original shadow. Exact side effects are in
# the post-cover submit below; a setup row alone is not execution evidence.
READERS = '''    namespace census = ps2::at1_material_origin_census;
    const auto census_window = census::window();
    const auto census_serial = census_serial_selector();
    const bool census_exact = census_serial && *census_serial && *census_serial == g_serial;
    const auto render_mark = tail_trace::source_frame; // current GS marker, NOT the final submit source
    const auto ee_mark = (census_serial ? census_exact : census_window.first != 0) ? frame_count() : 0;
    if (census_serial ? census_exact : (census_window.includes(render_mark) || census_window.includes(ee_mark))) {
        const auto reads_fb = pages(b.fbp,b.fbw,b.fpsm,b.minx,b.miny,b.maxx,b.maxy);
        const auto reads_z = pages(b.zbp,b.fbw,b.zpsm,b.minx,b.miny,b.maxx,b.maxy);
        static std::uint64_t offered_pixels = 0;
        for (std::size_t i = 0; i < b.setups.size()/kSetupWords && census::render_row(); ++i) {
            const auto *s = b.setups.data()+i*kSetupWords;
            const auto req = i < b.hd.size() ? &b.hd[i] : nullptr;
            const auto decode = std::find_if(g_decodes.begin(),g_decodes.end(),[&](const Decode &d){ return d.setup==i; });
            const auto indexed = (s[0]&2u) && (s[14]==0x13 || s[14]==0x14 || s[14]==0x1b || s[14]==0x24 || s[14]==0x2c);
            const char *proof = "not-probed";
            std::array<char,65> digest{};
            // Do not probe in-place readers, replacements, mip/region variants,
            // or a texture with a possible pending write to the sampled pages.
            if (indexed && decode != g_decodes.end()) {
                proof = "no-request";
                if (req && req->slot == s[22] && (req->tex0&0x3fff)==s[12] && ((req->tex0>>20)&63u)==s[14] &&
                    !req->mipmapped && !req->clamp &&
                    (s[15]&255u)<=10 && (s[15]>>8)<=10 && hd_offset==~0u) {
                    const auto width = 1u<<(s[15]&255u), height = 1u<<(s[15]>>8);
                    const auto pixels = std::uint64_t(width)*height;
                    const auto used = pages(s[12], s[13], s[14], 0, 0, width-1, height-1);
                    const auto valid = [](const Range &r){return r.lo<r.hi && r.hi<=kMemorySize;};
                    proof = "possible-writer-alias";
                    if (valid(used) && valid(reads_fb) && !used.overlaps(reads_fb.lo,reads_fb.hi) &&
                        (!b.zwrite || (valid(reads_z) && !used.overlaps(reads_z.lo,reads_z.hi)))) {
                        proof = "snapshot-budget";
                        if (pixels <= (8u<<20) - offered_pixels) {
                            offered_pixels += pixels;
                            proof = "unknown-or-overridden";
                            try {
                                const auto image = g_hd.snapshot(*req);
                                if (image && image->source.layer==at1::hd::OverrideLayer::none &&
                                    image->width==width && image->height==height && image->pixels.size()==pixels) {
                                    digest = census::hex(census::sha256({reinterpret_cast<const std::uint8_t *>(image->pixels.data()),
                                                                         image->pixels.size()*sizeof(std::uint32_t)}));
                                    proof = "rgba-shadow-only";
                                }
                            } catch (...) { proof = "snapshot-error"; }
                        }
                    }
                }
            }
            std::fprintf(stderr,"[material-census] kind=reader serial=%llu command=%zu setup=%zu ee=%llu marker=%llu"
                " textured=%u psm=%x tbp=%x tbw=%u dims=%x slot=%u cpsm=%x csa=%x decoded_offset=%u new_decode=%u"
                " tex0=%016llx texa=%016llx clamp=%016llx proof=%s rgba_le_sha256=%s\\n",
                census::number(g_serial),g_commands.size()-1,std::size_t(setup_offset)+i*kSetupWords,
                census::number(ee_mark),census::number(render_mark),unsigned(bool(s[0]&2u)),s[14],s[12],s[13],s[15],s[22],s[16],s[17],
                s[24],unsigned(decode!=g_decodes.end()),census::number(req?req->tex0:0),census::number(req?req->texa:0),
                census::number(req?req->clamp:0),proof,digest[0]?digest.data():"-");
        }
    }
'''

ORDER = '''    // Inspect the command records which will actually be handed to the normal
    // encoder, including the covered flags. Do not replay or read back GPU data.
    namespace census = ps2::at1_material_origin_census;
    const auto census_window = census::window();
    const auto census_serial = census_serial_selector();
    const bool census_exact = census_serial && *census_serial && *census_serial == g_serial;
    const auto render_mark = tail_trace::source_frame;
    const auto ee_mark = (census_serial ? census_exact : census_window.first != 0) ? frame_count() : 0;
    // Without an admitted tail range, trace_frame is zero or an EE-only
    // timing context. Use observed clocks for selection, never for source ID.
    const auto census_source = tail_trace::range().first ? trace_frame : 0;
    const bool census_selected = census_serial ? census_exact : census_source ? census_window.includes(census_source) :
        census_window.includes(render_mark) || census_window.includes(ee_mark);
    if (census_selected && census_order_row()) {
        std::fprintf(stderr,"[material-census] kind=submit source=%llu serial=%llu commands=%zu marker=%llu ee=%llu\\n",
                     census::number(census_source),census::number(g_serial),g_commands.size(),
                     census::number(render_mark),census::number(ee_mark));
        for (std::size_t ordinal = 0; ordinal < g_commands.size() && census_order_row(); ++ordinal) {
            const auto &cmd = g_commands[ordinal];
            const auto &p = g_param_records[cmd.param];
            const auto active = unsigned(!cmd.covered_clut && !cmd.covered_strips && !cmd.bank_clear.only_draw);
            std::fprintf(stderr,"[material-census] kind=command serial=%llu command=%zu pipeline=%s active=%u grid=%ux%u\\n",
                         census::number(g_serial),ordinal,kEntryPoints[cmd.pipeline],active,cmd.x,cmd.y);
            if (cmd.pipeline==kLoadClut) {
                // Existing queue_pre record stride (same as the shader).
                for (std::uint32_t i=0;i<p[1] && census_order_row();++i) {
                    const auto *s=g_arena.data()+p[0]+std::size_t(i)*12;
                    std::fprintf(stderr,"[material-census] kind=clut serial=%llu command=%zu record=%u active=%u"
                        " from=%u to=%u cbp=%x cpsm=%x csm=%u csa=%u eight=%u cbw=%u cou=%u cov=%u first=%u entries=%u\\n",
                        census::number(g_serial),ordinal,i,active,s[0],s[1],s[2],s[3],s[4],s[5],s[6],s[7],s[8],s[9],s[10]&65535u,s[10]>>16);
                }
            } else if (cmd.pipeline==kDecode) {
                for (std::uint32_t i=0;i<std::max(1u,p[3]) && census_order_row();++i) {
                    const auto *r = p.data() + (p[3] ? 5+i*4 : 0);
                    const auto *s = g_arena.data()+r[0];
                    std::fprintf(stderr,"[material-census] kind=decode serial=%llu command=%zu record=%u setup=%u"
                        " psm=%x tbp=%x slot=%u cpsm=%x csa=%x dst=%u words=%u\\n",
                        census::number(g_serial),ordinal,i,r[0],s[14],s[12],s[22],s[16],s[17],r[1],r[2]);
                }
            }
        }
    }
'''


def insert(text: str, anchor: str, extra: str, *, before=False) -> str:
    if text.count(anchor) != 1:
        raise ValueError(f'cannot bind exactly one census anchor: {anchor.strip()!r}')
    return text.replace(anchor, extra + anchor if before else anchor + extra, 1)


def inputs(root: Path):
    asset = (root / ASSETS).read_text(encoding='utf-8')
    gpu = (root / GPU).read_text(encoding='utf-8')
    if HEADER in asset or HEADER in gpu:
        raise ValueError('material census is already staged')
    a = insert(asset, '#include "ps2/memory.hpp"\n', '#include "ps2/system.hpp"\n' + HEADER)
    a = insert(a, '} // namespace\n\nbool Session::acquire(', ASSET, before=True)
    a = insert(a, '    const auto id = source_id(c, false);\n    if (!id) return;\n', '    capture_source(c, *id, false);\n')
    a = insert(a, '    if (id) session().begin_tim2(', '    if (id) capture_source(c, *id, true);\n', before=True)
    g = insert(gpu, '#include "ps2/os.hpp"\n', HEADER)
    g = insert(g, 'std::uint64_t g_serial = 1;\n', RENDER_SCOPE)
    g = insert(g, '    g_commands.back().native_zero_clear = producer.zero_clear;\n', READERS)
    coverage = ('    const auto covered_rgb24 = replace_rgb24_pair();\n'
                '    const auto covered_cluts = cover_direct_clut_loads();\n'
                '    const auto covered_strips = replace_surface_strips()+covered_rgb24;\n')
    g = insert(g, coverage, ORDER)
    return {ASSETS: (asset, a), GPU: (gpu, g)}


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path, help='project root with the current runtime sources')
    a = p.parse_args()
    for path, (old, new) in inputs(a.source).items():
        sys.stdout.writelines(difflib.unified_diff(old.splitlines(True), new.splitlines(True), f'a/{path}', f'b/{path}'))


if __name__ == '__main__':
    main()
