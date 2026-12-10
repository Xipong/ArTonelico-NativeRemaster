"""Exercise the Japanese rest menu with multiple pages of pending Talk Matters."""
import os
from pathlib import Path
import sys

from story_admission_source import ROOT, run_fixture

sys.path.insert(0, str(ROOT / 'tools'))
from aot_slices import block
from native_compilation_fixture import compilation


def test_rest_session_keeps_all_selected_talk_matters(raw_aot, tmp_path):
    native = compilation('resource', raw=raw_aot).files['unit_007B.cpp'].decode()
    event = (raw_aot / 'unit_007B.cpp').read_text()
    flags = (raw_aot / 'unit_0022.cpp').read_text()
    cpp = '#include "at1_campaign_source.hpp"\n' + (ROOT / 'tests/items_pointer_fixture.cpp').read_text().split('constexpr unsigned R=')[0]
    cpp += r"""
void unit_007B(Cpu&,unsigned,unsigned);
void unit_0022(Cpu&,unsigned,unsigned);
void unit_0026(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected clock lookup"); }
"""
    for name, unit, lo, hi in [
        ('stock', event, 0x2edbd0, 0x2edc4c),
        ('fixed', native, 0x2edbd0, 0x2edc4c),
        ('next_page', event, 0x2edc4c, 0x2edc7c),
        ('close_rest', event, 0x2eddc4, 0x2eddf4),
        ('pending', event, 0x2ee310, 0x2ee398),
        ('play', event, 0x2ee4e4, 0x2ee54c),
        ('commit_topic', flags, 0x18adb8, 0x18af14),
        ('update_talk_total', flags, 0x18b08c, 0x18b16c),
    ]:
        cpp += f'void {name}(Cpu& c,unsigned depth) {{\n{block(unit, lo, hi)}}}\n'
    cpp += (ROOT / 'tests/rest_talk_history.cpp').read_text()
    run_fixture(tmp_path, cpp, Path(os.environ['AT1_ELF']))
