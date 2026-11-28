"""Source-bound main-menu geometry, optional private retail input; no game build."""
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import struct

ROOT = Path(__file__).resolve().parents[3]

def main():
    elf = Path(os.environ['AT1_RETAIL_ELF'])
    raw = elf.read_bytes()
    assert hashlib.sha256(raw).hexdigest() == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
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
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp)/'menu'
        subprocess.run([os.environ.get('CXX','g++'), '-std=c++20','-O1','-g',
                        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
                        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                        '-I'+str(ROOT/'native'),'-I'+str(include),
                        str(ROOT/'native/at1_widescreen.cpp'),
                        str(ROOT/'tests/rendering/geometry/widescreen_menu_cpu.cpp'),'-o',str(exe)],check=True)
        subprocess.run([str(exe),str(elf)],check=True,
                       env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_widescreen_menu(monkeypatch):
    import pytest
    elf = os.environ.get('AT1_RETAIL_ELF') or os.environ.get('AT1_ELF')
    if not elf:
        pytest.skip('requires AT1_RETAIL_ELF or AT1_ELF')
    monkeypatch.setenv('AT1_RETAIL_ELF', elf)
    main()


if __name__ == '__main__':
    main()
