"""Compare both real frame-finish owners, including nested waits and resumes."""
from pathlib import Path

import pytest

from aot_slices import pc_dispatch, pc_function, retarget_aot_calls
from retail_render_probe import build_probe, check_case, load_stage, retail_inputs


@pytest.fixture(scope='module')
def cadence(tmp_path_factory):
    raw, elf = retail_inputs()
    folder = tmp_path_factory.mktemp('frame-finish')
    stage = load_stage('instrument_frame_finish_units')
    original = (Path(raw)/'unit_0001.cpp').read_text()
    image = Path(elf).read_bytes()
    translated = stage.instrument_unit('unit_0001.cpp', original, image)
    original_wait = (Path(raw)/'unit_008F.cpp').read_text()
    translated_wait = stage.instrument_unit('unit_008F.cpp', original_wait, image)
    for pc, owner in ((0x152dcc, 0x106b50), (0x1cf6b0, 0x106b50), (0x1cd008, 0x106b6c)):
        word = int.from_bytes(image[pc-0xff000:pc-0xff000+4], 'little')
        assert word >> 26 == 3 and (word & 0x3ffffff)*4 == owner
    for unit in stage.SPANS:
        source = (Path(raw)/unit).read_text()
        assert stage.instrument_unit(unit, source, image) != source
    lines = []
    for kind, text in (('raw', original), ('native', translated)):
        body = retarget_aot_calls(stage.part(text, 0x106a0c, 0x106ca4))
        lines += pc_function(kind, body, 'throw std::runtime_error("unexpected frame continuation");')
    body = stage.part(translated_wait, 0x33dc68, 0x33dd00)
    lines += ['void native_wait(Cpu &c,unsigned pc){',
              pc_dispatch(body, 'throw std::runtime_error("unexpected wait continuation");'), body, '}']
    (folder/'frame_finish_oracle.inc').write_text('\n'.join(lines)+'\n')
    binary = folder/'frame-finish'
    return build_probe(binary, elf, Path(__file__).with_name('native_frame_finish_cpu.cpp'))


@pytest.mark.parametrize('case', ['cadence', 'suspend', 'guards', 'event'])
def test_native_frame_finish(cadence, case):
    check_case(cadence, case, timeout=60)
