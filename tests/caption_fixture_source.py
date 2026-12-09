"""Build the current leaf caption predecessor from exact original AOT input."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_ui_text_units as ui
import instrument_widescreen_units as wide
from ui_source_oracle import assert_native_list_preserves_source


def native_packet_predecessor(source):
    begin, end = 'L_001147E8:\n', 'L_00114A28:\n'
    assert source.count(begin) == source.count(end) == 1
    a, b = source.index(begin), source.index(end)
    body = source[a:b]
    sites = [site for site in wide.VALUE_SITES if site[1:4] == ('0005', 0x1147e8, 0x114a28)]
    assert len(sites) == 2
    for _, _, _, _, base, offset, expression in sites:
        store = f'    st64((c.r[{base}].w[0] + {offset}u), c.r[14].d[0]);\n'
        assert body.count(store) == 1
        body = body.replace(store, wide.observed_store(store, wide.SESSION + '.' + expression), 1)
    predecessor = source[:a] + body + source[b:]
    # The leaf receives the canonical UI additions. Retain an independent
    # byte-for-byte check that every predecessor statement survives them.
    composed = ui.instrument_native_list(predecessor)
    assert_native_list_preserves_source(predecessor,composed,ui,help_layout=True)
    return composed
