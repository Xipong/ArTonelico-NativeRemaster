"""Complete pinned UI sprite author, resource selection and owned transport."""
from pathlib import Path
import os
import re
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_widescreen_units as wide


def test_retail_sprite_material_keeps_owned_image_and_palette(wide_stage, tmp_path):
    elf = Path(os.environ['AT1_ELF'])
    wide.elf_binding(elf)
    files = {name: (wide_stage / name).read_bytes() for name in wide.COMPOSITION_UNITS}
    transformed, _ = wide.composition_transform(files, True)
    original = files['unit_0005.cpp'].decode()
    observed = transformed['unit_0005.cpp'].decode()
    assert wide.composition_original('unit_0005.cpp', observed) == original

    def author(name, text):
        body = text[text.index('L_001147E8:\n'):text.index('L_00114A28:\n')]
        labels = re.findall(r'^L_([0-9A-F]+):', body, re.M)
        cases = ''.join(f'case 0x{pc}u: goto L_{pc};\n' for pc in labels)
        return (f'void {name}(Cpu &c,unsigned depth) {{\nswitch(c.pc) {{{cases}'
                'default: check(false,"unexpected author continuation");}\n' + body + '}\n')

    fixture = (ROOT / 'tests/ui/native_ui_texture_source_cpu.cpp').read_text()
    source = tmp_path / 'native-ui-texture-source.cpp'
    source.write_text(fixture.replace('/* RETAIL_AUTHORS */', author('original', original) + author('observed', observed)))
    binary = tmp_path / 'native-ui-texture-source'
    result = subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-misleading-indentation', '-Wno-unused-label', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer', '-no-pie', '-pthread',
        '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        str(source), str(ROOT / 'native/at1_widescreen.cpp'), '-o', str(binary),
    ], text=True, capture_output=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([str(binary), str(elf)], text=True, capture_output=True, timeout=60,
                            env=os.environ | {'ASAN_OPTIONS': 'detect_leaks=0'})
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'NATIVE_UI_TEXTURE_SOURCE PASS' in result.stdout
    print(result.stdout.strip())
