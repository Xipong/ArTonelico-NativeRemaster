"""Private retail model cull/callers. No ELF or generated game code is embedded."""
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]


def test_original_model_cull_and_callers(tmp_path):
    generated = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not generated or not elf.is_file():
        pytest.skip('exact original AT1_ELF and raw AT1_GENERATED required')
    sys.path.insert(0, str(ROOT / 'tools'))
    import instrument_widescreen_units as wide
    import instrument_text_units as text
    data = elf.read_bytes()
    assert len(data) == wide.ELF_SIZE and hashlib.sha256(data).hexdigest() == wide.ELF_SHA256
    digests = {
        '000B': 'b0e6a28749830c236883a1c58ee27d0d05a161338bd8b0cb74bc99532aba1aa6',
        '0013': wide.COMPOSITION_UNITS['unit_0013.cpp'],
        '0014': '0caf6b81a85f1db6e42d12d6c127fb5c06af2602ecb4899441ed2b2f459a8a61',
        '008E': 'd73ae8fc68d1a8660c10466b5370276ccb41071b6b29c0894ada163ef6dd21f5',
        '008F': '52d759c7dbeb77d99a95ad003109abb681addca819c889e8a5f6b2cea12a9c53',
        '0090': 'e8b4bb0aba3a9eb45fb597e37ed6b7d7a4d648de078ca522cb6974a094a3416f',
    }
    raw = {unit: (Path(generated) / f'unit_{unit}.cpp').read_text() for unit in digests}
    for unit, digest in digests.items(): assert hashlib.sha256(raw[unit].encode()).hexdigest() == digest
    assert hashlib.sha256(raw['0013'].encode()).hexdigest() == wide.COMPOSITION_UNITS['unit_0013.cpp']
    assert hashlib.sha256(raw['0014'].encode()).hexdigest() == '0caf6b81a85f1db6e42d12d6c127fb5c06af2602ecb4899441ed2b2f459a8a61'
    text_folder = tmp_path / 'text-aot'
    text.instrument(generated, text_folder, elf, text.snapshot(generated, elf))
    files = {n: (text_folder / n).read_bytes() for n in wide.COMPOSITION_UNITS}
    transformed, hooks = wide.composition_transform(files, apply=True)
    changed = transformed['unit_0013.cpp'].decode()
    sorted_changed = transformed[wide.SORTED_MODEL_UNIT].decode()
    assert wide.composition_original('unit_0013.cpp', changed) == raw['0013']
    assert wide.composition_original(wide.SORTED_MODEL_UNIT, sorted_changed) == raw['0014']
    assert {'0014FCEC', *wide.SORTED_MODEL_CHANGES} <= hooks.keys()
    assert wide.MODEL_VISIBILITY_NEW in changed and wide.MODEL_VISIBILITY_OLD not in changed
    assert sorted_changed.count(wide.SORTED_MODEL_INSERT_NATIVE) == 1
    assert 'sorted_model_depth(' not in sorted_changed
    with pytest.raises(ValueError):
        wide.composition_original(wide.SORTED_MODEL_UNIT, sorted_changed.replace('if (native_admission.reject)', 'if (!native_admission.reject)', 1))
    for drift in (changed.replace('!ps2::at1_widescreen::session().native_model_visible(', 'ps2::at1_widescreen::session().native_model_visible(', 1),
                  changed.replace('native_model_visible(c,', 'native_model_visible(c /*drift*/,', 1),
                  changed.replace('c.budget -=', 'c.budget +=', 1)):
        with pytest.raises(ValueError): wide.composition_original('unit_0013.cpp', drift)

    def span(unit, start, end):
        text = raw[unit]
        return text[text.index(f'L_{start:08X}:\n'):text.index(f'L_{end:08X}:\n')]

    parts = {
        'original_matrix': span('0014', 0x151898, 0x151a3c),
        'original_cull': span('0013', 0x14f4bc, 0x14f7c4),
        'original_sort': span('000B', 0x12ec28, 0x12ec9c),
        'original_model': span('0013', 0x14fccc, 0x14fd2c),
        'original_sorted': span('0014', 0x1500b8, 0x1505e8),
        'original_guardband': span('000B', 0x12c914, 0x12c970),
        'original_clip_matrix': span('0090', 0x341c70, 0x341cb8),
        'original_clip_bounds': span('0090', 0x342898, 0x342988),
        'original_clip_copy': span('0090', 0x341ef0, 0x341f00),
    }
    clip = raw['008E'][raw['008E'].index('L_0033BDF8:\n'):]
    tail = '    [[clang::musttail]] return unit_008F(c, 1u, depth);\n}\n\n}\n'
    assert clip.endswith(tail)
    parts['original_clip'] = clip[:-len(tail)] + span('008F', 0x33c000, 0x33c018)
    parts['native_model'] = changed[changed.index('L_0014FCCC:\n'):changed.index('L_0014FD2C:\n')]
    parts['native_sorted'] = sorted_changed[sorted_changed.index('L_001500B8:\n'):
                                           sorted_changed.index('L_001505E8:\n')]
    cop = (ROOT / 'upstream/runtime/runtime/src/cop.cpp').read_text()
    output = 'namespace ps2 {\n' + cop[cop.index('std::uint32_t cfc2('):cop.index('bool vu0_busy(')] + '}\n'
    for name, body in parts.items():
        body = re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                      r'model_call(c, \1);', body)
        assert not re.search(r'\bdepth\b', body)
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        assert set(re.findall(r'goto (L_[0-9A-F]+)', body)) <= labels
        resume = 'if (c.pc == 0x14fcec) goto L_0014FCEC;\n' if name in ('original_model', 'native_model') else ''
        output += 'namespace ' + name + ' { using namespace ps2; void run(Cpu &c) {\n' + resume + body + '} }\n'
    (tmp_path / 'model_visibility_aot.inc').write_text(output)
    sys.path.insert(0, str(ROOT / 'tests'))
    from native_model_shape_extract import write_shape_aot
    write_shape_aot(Path(generated), tmp_path / 'shape_packet_aot.inc')
    binary = tmp_path / 'model-visibility'
    compiler = os.environ.get('AT1_VISIBILITY_CXX', 'g++')
    subprocess.run([compiler, '-std=c++20', '-mavx2', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-label', '-Wno-deprecated-declarations', '-Wno-misleading-indentation',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(tmp_path), str(ROOT / 'native/at1_widescreen.cpp'),
                    str(ROOT / 'tests/native_model_visibility_cpu.cpp'), '-o', str(binary)], check=True)
    subprocess.run([str(binary), str(elf)], check=True,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
