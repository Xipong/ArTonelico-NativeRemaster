"""Source-bound main-menu geometry, optional private retail input; no game build."""
import hashlib
import os
from pathlib import Path
import sys
import tempfile
import struct

if __name__ == '__main__':
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from native_fixture_build import NativeProgram, ROOT, SANITIZERS, SECTIONS, run_native


def main():
    elf = Path(os.environ['AT1_RETAIL_ELF'])
    raw = elf.read_bytes()
    assert hashlib.sha256(raw).hexdigest() == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    phoff, = struct.unpack_from('<I', raw, 28)
    stride, count = struct.unpack_from('<HH', raw, 42)
    segments = [struct.unpack_from('<8I', raw, phoff + i * stride) for i in range(count)]
    assert [(off, va, filesz, memsz) for kind, off, va, _, filesz, memsz, _, _ in segments
            if kind == 1] == [(0x1000, 0x100000, 0x97a6b8, 0xc27c6a)]
    def word(addr): return struct.unpack_from('<I', raw, addr-0xff000)[0]
    def half(addr): return struct.unpack_from('<H', raw, addr-0xff000)[0]
    # Template operation type is at +12, not the atlas resource's first word.
    for i, base in enumerate((0x412270, 0x4122c0, 0x412220)):
        slot = 0x417c30+i*48
        assert word(slot) == base and half(slot+12) == 25
        assert word(slot+16) == 190
    assert word(0x417c30+144) == 0x411100
    assert half(0x417c30+156) == 15
    assert word(0x968110+25*4) == 0x117d6c
    assert word(0x968110+15*4) == 0x117164
    include = Path(os.environ.get('AT1_RUNTIME_INCLUDE', ROOT/'upstream/runtime/runtime/include'))
    program = NativeProgram(
        ('native/at1_widescreen.cpp', Path(__file__).with_name('widescreen_menu_cpu.cpp').resolve()),
        ('native', include.resolve(), 'upstream/runtime/engine/include'),
        ('-O1', '-g', *SECTIONS, '-Wl,--gc-sections', *SANITIZERS), compiler='g++', timeout=None,
    )
    with tempfile.TemporaryDirectory() as tmp:
        run_native(program.build(Path(tmp) / 'menu', jobs=1), elf, timeout=None,
                   environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'},
                   expect=('PASS: 589824 panel/text XYZ pairs, nine records, neighbors, row edges, movie/frame gates',))


def test_widescreen_menu(monkeypatch):
    import pytest
    elf = os.environ.get('AT1_RETAIL_ELF') or os.environ.get('AT1_ELF')
    if not elf:
        pytest.skip('requires AT1_RETAIL_ELF or AT1_ELF')
    monkeypatch.setenv('AT1_RETAIL_ELF', elf)
    main()


if __name__ == '__main__':
    main()
