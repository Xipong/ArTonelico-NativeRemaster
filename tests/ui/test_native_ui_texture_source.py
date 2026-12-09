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
import instrument_screen_ui_units as native
import instrument_texture_residency_units as residency
from ui_source_oracle import assert_wide_screen_preserves_source


def run_retail_source_fixture(wide_stage, tmp_path, quad_output=None):
    elf = Path(os.environ['AT1_ELF'])
    wide.elf_binding(elf)
    files = wide.read_inputs(wide_stage)
    transformed, _ = wide.composition_transform(files, True)
    original = files['unit_0005.cpp'].decode()
    observed = transformed['unit_0005.cpp'].decode()
    assert_wide_screen_preserves_source('unit_0005.cpp',original,observed,wide)
    transformed = {name:native.instrument_unit(name,value.decode(),elf.read_bytes()).encode()
                   if name in native.SPANS else value for name,value in (files | transformed).items()}
    transformed = {name:residency.instrument_unit(name,value.decode(),elf.read_bytes()).encode()
                   if name in native.SPANS else value for name,value in transformed.items()}

    def author(name, text, first, last, prefix=''):
        body = prefix + text[text.index(f'L_{first:08X}:\n'):text.index(f'L_{last:08X}:\n')]
        labels = re.findall(r'^L_([0-9A-F]+):', body, re.M)
        cases = ''.join(f'case 0x{pc}u: goto L_{pc};\n' for pc in labels)
        return (f'void {name}(Cpu &c,unsigned depth) {{\nswitch(c.pc) {{{cases}'
                'default: check(false,"unexpected author continuation");}\n' + body + '}\n')

    fixture = (ROOT / 'tests/ui/native_ui_texture_source_cpu.cpp').read_text()
    source = tmp_path / 'native-ui-texture-source.cpp'
    authors=[]
    for role, contents in [('original', files), ('observed', transformed)]:
        unit=contents['unit_0005.cpp'].decode()
        authors.append(author(role+'_sprite',unit,0x1147e8,0x114a28))
        authors.append(author(role+'_stretched',unit,0x114ccc,0x114f44))
        authors.append(author(role+'_burst',unit,0x115a28,0x115cbc))
        unit4=contents.get('unit_0004.cpp',files['unit_0004.cpp']).decode()
        authors.append(author(role+'_record',unit4,0x111844,0x1119f0))
        prefix=contents.get('unit_0004.cpp',files['unit_0004.cpp']).decode()
        prefix=prefix[prefix.index('L_00113E98:\n'):prefix.index('L_00113F54:\n')]
        prefix=prefix.replace('[[clang::musttail]] return unit_0005(c, 19u, depth);','goto L_00114720;')
        prefix=prefix.replace('[[clang::musttail]] return unit_0005(c, 13u, depth);','goto L_0011449C;')
        prefix+='L_00113F54:\ncheck(false,"unexpected rotated/scaled author branch");return;\n'
        authors.append(author(role+'_mirrored',unit,0x11449c,0x114764,prefix))
        prefix=contents.get('unit_0004.cpp',files['unit_0004.cpp']).decode()
        prefix=prefix[prefix.index('L_00113E98:\n'):prefix.rindex('\n}\n\n}')]
        for entry,pc in ((19,0x114720),(13,0x11449c),(3,0x114010),(2,0x114004)):
            prefix=re.sub(r'\[\[clang::musttail\]\] return unit_0005\(c,\s*'+str(entry)+r'u,\s*depth\);',f'goto L_{pc:08X};',prefix)
        authors.append(author(role+'_quad',unit,0x114000,0x114764,prefix))
        unit8=contents.get('unit_0008.cpp',files['unit_0008.cpp']).decode()
        entries=dict(re.findall(r'^    case (\d+)u: goto (L_[0-9A-F]+);$',unit8,re.M))
        prefix=files['unit_0007.cpp'].decode()
        prefix=prefix[prefix.index('L_0011FDD0:\n'):prefix.rindex('\n}\n\n}')]
        prefix=re.sub(r'\[\[clang::musttail\]\] return unit_0008\(c, (\d+)u, depth\);',
                      lambda m:'goto '+entries[m[1]]+';',prefix)
        authors.append(author(role+'_tiled',unit8,0x120000,0x120f24,prefix))
    unit4=files['unit_0004.cpp'].decode()
    for name,first,last in [('rotate_x',0x113784,0x1137bc),('rotate_y',0x1137bc,0x1137f4)]:
        body=unit4[unit4.index(f'L_{first:08X}:\n'):unit4.index(f'L_{last:08X}:\n')]
        authors.append(f'void {name}(Cpu &c,unsigned) {{\n'+body+'}\n')
    source.write_text(fixture.replace('/* RETAIL_AUTHORS */', ''.join(authors)))
    binary = tmp_path / 'native-ui-texture-source'
    result = subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-iquote', ROOT / 'tests/ui', '-O0', '-g', '-ffp-contract=off', '-Wall', '-Wextra', '-Werror',
        '-Wno-misleading-indentation', '-Wno-unused-label', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer', '-no-pie', '-pthread',
        '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        '-I' + str(ROOT / 'upstream/runtime/engine/include'),
        '-I' + str(ROOT / 'tests/rendering/resources'), '-I' + str(ROOT / 'upstream/runtime/host'),
        '-I' + str(ROOT / 'tests'),
        str(source), str(ROOT / 'native/at1_widescreen.cpp'),
        str(ROOT / 'native/at1_texture_labels.cpp'), str(ROOT / 'native/at1_system_menu.cpp'),
        str(ROOT / 'native/at1_text_overlay.cpp'),
        '-o', str(binary),
    ], text=True, capture_output=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([str(binary), str(elf), *([str(quad_output)] if quad_output else [])],
                            text=True, capture_output=True, timeout=60,
                            env=os.environ | {'ASAN_OPTIONS': 'detect_leaks=0'})
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'NATIVE_UI_TEXTURE_SOURCE PASS' in result.stdout
    print(result.stdout.strip())


def test_retail_sprite_material_keeps_owned_image_and_palette(wide_stage, tmp_path):
    run_retail_source_fixture(wide_stage, tmp_path)
