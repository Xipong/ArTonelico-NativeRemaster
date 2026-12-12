"""All category card layouts and caller refusals through the retail packet authors."""
import re
from shop_packet_sources import ROOT, compile_and_run, panel_producers
from shop_wide_slices import fixture_slices


def main():
    elf, _, _, producers = panel_producers()
    for name in ('scaled_sprite', 'frame_init', 'strip_init'):
        del producers[name]
    # At the reviewed last XYZ store all four original quad vertices exist.
    # Replay those exact positions through the shipped screen-draw observer.
    store = '    st32((c.r[18].w[0] + 168u), c.r[30].w[0]);\n'
    assert producers['arrow'].count(store) == 1
    producers['arrow'] = producers['arrow'].replace(store, store + '    observe_quad(c);\n')
    bodies=''.join(f'void {n}(Cpu &c,unsigned depth){{\n'+body+'}\n' for n,body in producers.items())
    # The native renderer owns projection now. Capture the actual result of
    # each adjacent observer without replacing the producer's store in RAM.
    ordinary=re.compile(r'(st64\((\(c\.r\[\d+\]\.w\[0\] \+ \d+u\)), (c\.r\[\d+\]\.d\[0\])\);\s+)'
                        r'(ps2::at1_widescreen::session\(\)\.(?:party_panel_xyz|category_arrow_xyz|observe_tiled_panel)\([^;]+\));')
    bodies, observed = ordinary.subn(r'\1category_observe(\2, \3, \4);', bodies)
    assert observed == 12, f"expected six panel/arrow endpoint pairs, got {observed} stores"
    # Record the observer's actual return values while preserving its source
    # coordinates and its complete ownership/caller guard.
    native = (ROOT / 'native/at1_widescreen.cpp').read_text()
    observer = '(void)text_xyz(at1_ui_screen::xyz(draw.vertices[i]));'
    assert native.count(observer) == 1
    native = '#include <cstdint>\nvoid observe_quad_vertex(unsigned,std::uint64_t,std::uint64_t);\n' + native.replace(
        observer, '{ const auto xyz = at1_ui_screen::xyz(draw.vertices[i]); observe_quad_vertex(i, xyz, text_xyz(xyz)); }')
    fixture=(ROOT/'tests/category_widescreen_packets.cpp').read_text().replace('// PRODUCERS',fixture_slices(bodies))
    compile_and_run(fixture, elf, traced_widescreen=native)


def test_category_packets(wide_stage):
    main()

if __name__=='__main__':main()
