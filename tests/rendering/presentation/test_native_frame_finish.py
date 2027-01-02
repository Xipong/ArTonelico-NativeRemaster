"""Compare both real frame-finish owners, including nested waits and resumes."""
from pathlib import Path

import pytest

from aot_slices import pc_dispatch, pc_function, retarget_aot_calls
from native_compilation_fixture import planned_sources
from aot_stage import source_block
from retail_render_probe import build_probe, check_case, retail_inputs
from native_plan import NativePlan
from native_screen_plan import cadence as plan_cadence


def test_world_map_entry_keeps_retail_quota():
    plan = NativePlan()
    plan_cadence(plan, bytes(0x240000))
    assert not any(0x2cef00 <= int(event[1], 16) <= 0x2cef04 for event in plan.events)


@pytest.fixture(scope='module')
def cadence(tmp_path_factory):
    raw, elf = retail_inputs()
    folder = tmp_path_factory.mktemp('frame-finish')
    original = (Path(raw)/'unit_0001.cpp').read_text()
    image = Path(elf).read_bytes()
    native = planned_sources(Path(raw), Path(elf), ('screen',), output=folder)
    translated = native['unit_0001.cpp']
    translated_wait = native['unit_008F.cpp']
    for pc, owner in ((0x152dcc, 0x106b50), (0x1cf6b0, 0x106b50), (0x1cd008, 0x106b6c)):
        word = int.from_bytes(image[pc-0xff000:pc-0xff000+4], 'little')
        assert word >> 26 == 3 and (word & 0x3ffffff)*4 == owner
    for unit in ('unit_0001.cpp', 'unit_000E.cpp', 'unit_0013.cpp', 'unit_0020.cpp', 'unit_008F.cpp', 'unit_0090.cpp'):
        source = (Path(raw)/unit).read_text()
        assert native[unit] != source
    lines = []
    for kind, text in (('raw', original), ('native', translated)):
        body = retarget_aot_calls(source_block(text, 0x106a0c, 0x106ca4))
        lines += pc_function(kind, body, 'throw std::runtime_error("unexpected frame continuation");')
    body = source_block(translated_wait, 0x33dc68, 0x33dd00)
    lines += ['void native_wait(Cpu &c,unsigned pc){',
              pc_dispatch(body, 'throw std::runtime_error("unexpected wait continuation");'), body, '}']
    (folder/'frame_finish_oracle.inc').write_text('\n'.join(lines)+'\n')
    binary = folder/'frame-finish'
    return build_probe(binary, elf, Path(__file__).with_name('native_frame_finish_cpu.cpp'))


@pytest.mark.parametrize('case', ['cadence', 'suspend', 'guards', 'event', 'world-map'])
def test_native_frame_finish(cadence, case):
    check_case(cadence, case, timeout=60)
