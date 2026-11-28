"""Pinned retail 106a0c and 106b6c helper/yield/skip joins; controlled DMA provenance only."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import unittest
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_texture_label_units as hook


def test_actual_alternate_flush_lifecycle():
    raw = os.environ.get('AT1_GENERATED')
    if not raw:
        raise unittest.SkipTest('source-pinned retail AOT required')
    source = (Path(raw) / 'unit_0001.cpp').read_text()
    native = hook.instrument_flush(source)
    assert 'L_00106A0C:\n' + hook.FLUSH_INSERTION not in native
    assert 'L_00106A90:\n' + hook.FLUSH_INSERTION in native
    assert 'L_00106B6C:\n' + hook.FLUSH_INSERTION not in native
    assert 'L_00106BF4:\n' + hook.FLUSH_INSERTION in native
    assert hook.inverse_flush(native) == source
    assert "at1_qmap_atlas::arm" not in native
    with unittest.TestCase().assertRaises(ValueError):
        hook.instrument_flush(native)
    # Terminal join itself is inside the authenticated source span.
    with unittest.TestCase().assertRaises(ValueError):
        hook.instrument_flush(source.replace('L_00106A90:\n', 'L_00106A90:\n    c.budget -= 1;\n'))
    with unittest.TestCase().assertRaises(ValueError):
        hook.instrument_flush(source.replace('L_00106BF0:\n', 'L_00106BF0:\n    c.budget -= 1;\n'))
    bodies = ''
    entries = (('frame', (0x106a0c, 0x106a38, 0x106a44, 0x106a4c, 0x106a90), 0x106a98),
               ('battle', (0x106b6c, 0x106b98, 0x106ba4, 0x106bac, 0x106bf0, 0x106c14, 0x106c20), 0x106c68))
    for route, pcs, end in entries:
        for name, text in [('original', source), ('native', native)]:
            body = text[text.index(f'L_{pcs[0]:08X}:\n'):text.index(f'L_{end:08X}:\n')]
            dispatch = ''.join(f'case 0x{pc:x}:goto L_{pc:08X};' for pc in pcs)
            bodies += (f'void {name}_{route}(Cpu &c,unsigned entry){{ unsigned depth=0; switch(entry){{'
                       + dispatch + 'default:throw std::runtime_error("entry");}\n' + body + '}\n')
    cpp = (ROOT / 'tests/ui/alternate_caption_flush_cpu.cpp').read_text().replace('// ACTUAL_ALTERNATE_FLUSH', bodies)
    with tempfile.TemporaryDirectory() as tmp:
        p = Path(tmp)
        # The sliced fixture supplies its own headers. Check the actual emitted
        # translation unit too, so it must declare every symbol it introduces.
        (p / 'unit_0001.cpp').write_text(native)
        includes = ['-I' + str(ROOT / path) for path in
                    ('native', 'upstream/runtime/runtime/include', 'upstream/runtime/engine/include')]
        r = subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++20', '-DPS2_GPU', '-fsyntax-only',
                            *includes, '-I' + raw, str(p / 'unit_0001.cpp')], capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + r.stderr
        (p / 'test.cpp').write_text(cpp)
        cmd = ['g++', '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie', *includes, str(p / 'test.cpp'), '-o', str(p / 'test')]
        r = subprocess.run(cmd, capture_output=True, text=True)
        assert r.returncode == 0, r.stdout + r.stderr
        r = subprocess.run([str(p / 'test')], capture_output=True, text=True, env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
        assert r.returncode == 0, r.stdout + r.stderr
        print(r.stdout)

if __name__ == "__main__":
    test_actual_alternate_flush_lifecycle()
