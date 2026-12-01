"""Run the original JP retail AOT packet writer, not a reference reimplementation."""
import hashlib
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest
from retail_test_inputs import private_path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/'tools'))
from instrument_text_units import instrument_hymmnos_packets


def test_hymmnos_packet_writer(tmp_path):
    generated = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_WIDE_GENERATED', 'AT1_GENERATED')
    source = generated/'unit_0006.cpp' if generated else None
    elf = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
    if source is None or elf is None or not source.is_file() or not elf.is_file():
        pytest.skip('pinned JP retail AOT/ELF required')
    raw = source.read_bytes()
    assert hashlib.sha256(raw).hexdigest() == '1455e7f249d701dc09bfd907d0c158a4bf6ecf8fbe7746656a4a887282070934'
    old = raw.decode()
    blob = elf.read_bytes()
    new = instrument_hymmnos_packets(old, blob)
    with pytest.raises(ValueError, match='batch-count seam drift'):
        instrument_hymmnos_packets(new, blob)
    with pytest.raises(ValueError, match='unsupported Hymmnos packet ELF'):
        instrument_hymmnos_packets(old, b'wrong ELF')

    def extract(s, name):
        # The original cursor/budget/batch/UV/XYZ path, from the first emission
        # iteration to its terminal join. The list cache and preemption are
        # explicit fixture boundaries, not claims of gameplay or GS coverage.
        a, b = 'L_00119F44:', 'L_0011A1D8:'
        assert s.count(a) == s.count(b) == 1
        body = s[s.index(a):s.index(b)]
        assert set(re.findall(r'goto (L_[0-9A-F]+);', body)) <= set(re.findall(r'^(L_[0-9A-F]+):', body,re.M))
        return f'void {name}(Cpu &c) {{\n    constexpr unsigned depth = 0;\n    goto {a[:-1]};\n'+body+'\n}\n'

    (tmp_path/'hymmnos_packet_slices.hpp').write_text(extract(old,'legacy')+extract(new,'patched'))
    exe=tmp_path/'hymmnos_packets'
    # The retail AOT includes Clang's vector builtins through ps2/vu.hpp.
    # The portable suite also runs with CXX=g++ for its independent CPU tests.
    cxx = shlex.split(os.environ.get('AT1_HYMMNOS_CXX', 'clang++'))
    subprocess.run([*cxx,'-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-Wno-unused-label',
                    '-fsanitize=undefined','-fsanitize-trap=undefined',
                    '-I',str(ROOT/'upstream/runtime/runtime/include'),'-I',str(tmp_path),
                    str(ROOT/'tests/ui/native_hymmnos_packets_cpu.cpp'),'-o',str(exe)],check=True,timeout=120)
    subprocess.run([str(exe), str(elf)],check=True,cwd=tmp_path,timeout=30)
