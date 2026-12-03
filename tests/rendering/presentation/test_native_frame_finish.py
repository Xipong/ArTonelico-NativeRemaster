"""Compare both real frame-finish owners, including nested waits and resumes."""
import importlib.util
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]


@pytest.fixture(scope='module')
def cadence(tmp_path_factory):
    raw, elf = os.environ.get('AT1_GENERATED'), os.environ.get('AT1_ELF')
    if not raw or not elf:
        pytest.skip('requires authenticated retail AT1_ELF and raw AT1_GENERATED')
    folder = tmp_path_factory.mktemp('frame-finish')
    sys.path.insert(0, str(ROOT/'tools'))
    spec = importlib.util.spec_from_file_location('frame_stage', ROOT/'tools/instrument_frame_finish_units.py')
    stage = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(stage)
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
        body = stage.part(text, 0x106a0c, 0x106ca4)
        body = re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',
                      r'callee(c,0x\1,\2,depth+1)', body)
        labels = re.findall(r'^L_([0-9A-F]{8}):$', body, re.M)
        lines += [f'void {kind}(Cpu &c,unsigned pc,unsigned depth=0){{',
                  'switch(pc){'+''.join(f'case 0x{pc}:goto L_{pc};' for pc in labels)+
                  'default:throw std::runtime_error("unexpected frame continuation");}', body, '}']
    body = stage.part(translated_wait, 0x33dc68, 0x33dd00)
    labels = re.findall(r'^L_([0-9A-F]{8}):$', body, re.M)
    lines += ['void native_wait(Cpu &c,unsigned pc){',
              'switch(pc){'+''.join(f'case 0x{pc}:goto L_{pc};' for pc in labels)+
              'default:throw std::runtime_error("unexpected wait continuation");}', body, '}']
    (folder/'frame_finish_oracle.inc').write_text('\n'.join(lines)+'\n')
    binary = folder/'frame-finish'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-attributes',
               '-I'+str(folder), '-I'+str(ROOT/'native'),
               '-I'+str(ROOT/'upstream/runtime/runtime/include'),
               str(Path(__file__).with_name('native_frame_finish_cpu.cpp')), '-o', str(binary)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    result = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout+result.stderr
    return binary, elf


@pytest.mark.parametrize('case', ['cadence', 'suspend', 'guards', 'event'])
def test_native_frame_finish(cadence, case):
    binary, elf = cadence
    result = subprocess.run([binary, elf, case], capture_output=True, text=True, timeout=60)
    assert result.returncode == 0 and f'PASS {case}' in result.stdout, result.stdout+result.stderr
