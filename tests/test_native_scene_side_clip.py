"""PLAYER widescreen transform -> original retail list/clip/emitter -> native GIF/GS.

No game launch, GPU or generated retail code in the checkout. Geometry and
resident texture metadata are controlled before the original list draw.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
RT = ROOT / 'upstream/runtime/runtime'
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_fastboot_units as fastboot  # pyright: ignore[reportMissingImports]
import instrument_text_units as text  # pyright: ignore[reportMissingImports]
import instrument_widescreen_units as wide  # pyright: ignore[reportMissingImports]


def body(text, lo, hi):
    return text[text.index(f'L_{lo:08X}:\n'):text.index(f'L_{hi:08X}:\n')]


def generate_slice(number, text, ranges, stubs=(), name=None):
    entries = dict(re.findall(r'^    case (\d+u): goto (L_[0-9A-F]+);$', text, re.M))
    source = '\nstd::abort();\n'.join(body(text, lo, hi) for lo, hi in ranges)
    labels = set(re.findall(r'^(L_[0-9A-F]+):', source, re.M))
    switches = ''.join(f'case {i}: goto {label};\n' for i, label in entries.items() if label in labels)
    outgoing = set(re.findall(r'goto (L_[0-9A-F]+);', source)) - labels
    assert not outgoing, (number, outgoing)
    return (f'void {name or "unit_" + number}(Cpu &c, unsigned entry, unsigned depth) {{\nswitch (entry) {{\n'
            + switches + ''.join(stubs) + 'default: std::abort();}\n' + source + '\nstd::abort();\n}\n')


def test_retail_scene_polygon_side_clip(tmp_path):
    seed = os.environ.get('AT1_WIDE_GENERATED')
    raw = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not (seed or raw) or not elf.is_file():
        pytest.skip('exact retail AT1_ELF and raw AT1_GENERATED (or bound AT1_WIDE_GENERATED) required')
    if seed:
        seed = Path(seed)
    else:
        seed = tmp_path / 'text'
        text.instrument(raw, seed, elf, text.snapshot(raw, elf))
    initial = wide.read_inputs(seed)
    # Reuse the private source receipt, not an ad-hoc snapshot blessing bytes.
    predecessor = json.loads(initial['at1-text-instrumentation.json'])
    assert predecessor['files'] == {n: wide.sha(data) for n, data in initial.items()
                                    if n != 'at1-text-instrumentation.json'}
    assert wide.elf_binding(elf)['sha256'] == wide.ELF_SHA256

    prepared = tmp_path / 'fastboot'
    fastboot.instrument(seed, prepared, elf)
    selected = wide.read_inputs(prepared)
    bound = wide.snapshot(prepared, elf)
    result = tmp_path / 'wide'
    emitted = wide.instrument(prepared, result, elf, bound)
    assert emitted['hooks']['00157A30']['resume_on_accept'] == '00157AA8'
    for unit in wide.SCENE_CLIP_UNITS:
        with pytest.raises(ValueError, match='pinned scene side clip unit drift'):
            wide.scene_clip_transform({**selected, unit: selected[unit] + b'// not the exact predecessor\n'})

    base = selected[wide.SCENE_CLIP_OWNER].decode()
    native = (result / wide.SCENE_CLIP_OWNER).read_text()
    assert emitted['files'][wide.SCENE_CLIP_OWNER] == wide.sha(native.encode())
    assert native.count(wide.SCENE_CLIP_FINISH) == 1
    assert native.count(wide.SCENE_CLIP_CULL_FINISH) == 1
    projection = body(native, 0x157aa8, 0x157d28).replace(wide.SCENE_CLIP_FINISH, '')
    assert (body(base, 0x154e90, 0x155170) == body(native, 0x154e90, 0x155170) and
            body(base, 0x157aa8, 0x157d28) == projection)
    assert hashlib.sha256(body(base, 0x157960, 0x157d28).encode()).hexdigest() == (
        '75a724496b5181b7e7747e9c075497d9c2c77b3732c5064d9bb5883f02858fa5')
    starts = native.index('// Bounded scene replay,')
    helpers = native[starts:native.index('void unit_0015(Cpu &', starts)]
    # Do not mistake the emitted private replay labels for original labels
    # when extracting the unchanged dispatcher and original emitter.
    native = native[:starts] + native[starts+len(helpers):]
    assert (body(native, 0x157a70, 0x157aa8).replace(wide.SCENE_CLIP_CULL_FINISH, wide.SCENE_CLIP_CULL) ==
            body(base, 0x157a70, 0x157aa8))
    out = [helpers]
    out += [generate_slice('0015', native, [(0x154e90,0x155170), (0x157960,0x157d28)],
                           stubs=['case 0x10000u: return original_unit_0015(c,230u,depth);\n'])]
    out += [generate_slice('0015', base, [(0x157960,0x157d28)], name='original_unit_0015')]
    clip = selected['unit_0016.cpp'].decode()
    # Adapt the harness's choice of control vs PLAYER at the one direct call;
    # the generated retail dispatch entry, all arguments and delays stay live.
    anchor = 'unit_0015(c, 230u, depth + 1u)'
    assert clip.count(anchor) == 1
    clip = clip.replace(anchor, 'unit_0015(c, use_original ? 0x10000u : 230u, depth + 1u)')
    out += [generate_slice('0016', clip, [(0x15884c,0x158b58), (0x15b730,0x15b7f8)], stubs=[
        'case 67u: case 115u: case 151u: return finish_list_setup(c,entry);\n'])]
    out += [generate_slice('0090', selected['unit_0090.cpp'].decode(), [(0x341cd8,0x341d00)])]
    out += [generate_slice('0001', initial['unit_0001.cpp'].decode(), [(0x10694c,0x106a0c)])]
    assert wide.sha(initial['unit_0003.cpp']) == wide.COMPOSITION_UNITS['unit_0003.cpp']
    out += [generate_slice('0003', initial['unit_0003.cpp'].decode(), [(0x10d908,0x10d980), (0x10e194,0x10e264)],
                           stubs=['case 92u: case 108u: return resolve_material(c,entry);\n'])]
    (tmp_path / 'scene_side_clip.inc').write_text(''.join(out))
    binary = tmp_path / 'scene-side-clip'
    cxx = shlex.split(os.environ.get('AT1_VISIBILITY_CXX', 'g++'))
    subprocess.run([*cxx, '-std=c++20', '-mavx2', '-O1', '-g', '-DPS2_GPU',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    *['-I'+str(p) for p in (tmp_path, RT/'include', RT/'src', ROOT/'native')],
                    str(ROOT/'tests/native_scene_side_clip.cpp'), str(RT/'src/gs/gs.cpp'),
                    str(RT/'src/gs/gif.cpp'), str(RT/'src/at1_widescreen.cpp'), '-o', str(binary)],
                   check=True, timeout=120)
    subprocess.run([str(binary), str(elf)], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
