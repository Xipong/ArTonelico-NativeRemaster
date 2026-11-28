"""Fresh-output AOT binding, exact inline seams and real private no-game slices."""
from __future__ import annotations
import copy
import importlib.util
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess
import sys
import pytest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('instrument_widescreen_units', ROOT / 'tools/instrument_widescreen_units.py')
wide = importlib.util.module_from_spec(spec)
spec.loader.exec_module(wide)
PRIVATE = Path(os.environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))


def retail_inputs():
    return (Path(os.environ.get('AT1_ELF') or PRIVATE / 'retail-files/SLPS_256.04'),
            Path(os.environ.get('AT1_WIDE_GENERATED') or PRIVATE / 'generated/retail-2f0a3fe2-text-ascii'))


def retail_cxx():
    override = shlex.split(os.environ.get('CXX', ''))
    if override:
        return override
    compiler = shutil.which('clang++') or shutil.which('g++')
    assert compiler, 'requires existing C++20 compiler'
    return [compiler]


def synthetic_scene_body(owner):
    """Invent entry/resume statements for the current native owner boundaries."""
    spans = wide.SCENE_LIST_SPANS[owner]
    labels = sorted({pc for lo, hi, _ in spans for pc in (lo, lo + 4, hi)})
    return ''.join(f'L_{pc:08X}:\n    c.legacy += 1;\n' for pc in labels)


def put_sources(folder):
    folder.mkdir()
    (folder / 'units.hpp').write_text('#pragma once\n')
    (folder / 'registry.cpp').write_text('#include "units.hpp"\n// unchanged registry\n')
    (folder / 'unit_0090.cpp').write_text('#include "units.hpp"\nvoid unit3() {\nL_00342450:\n' +
        wide.ANCHOR_3D + 'L_003424D8:\n    c.pc = 1;\n}\n')
    (folder / 'unit_0028.cpp').write_text('#include "units.hpp"\nvoid unit2() {\nL_001A24E0:\n' +
        wide.PREFIX_2D + wide.SIX_2D + wide.TAIL_2D + '    c.pc = 2;\nL_001A2558:\n}\n')
    # Minimal invented statement fixtures, NOT copied retail function bodies.
    (folder / 'unit_0003.cpp').write_text(
        '#include "units.hpp"\nL_0010F6A4:\n'
        + '    st64((c.r[13].w[0] + 8u), c.r[14].d[0]);\n' * 3
        + '    st32((c.r[16].w[0]), c.r[15].w[0]);\n'
          '    c.r[16].d[0] = ld64((c.r[29].w[0] + 16u));\nL_0010F7E0:\n')
    for unit in ('0005', '0006', '000C'):
        text = '#include "units.hpp"\n'
        regions = {}
        for _, owner, lo, hi, base, offset, _ in wide.VALUE_SITES:
            if owner == unit:
                regions.setdefault((lo, hi), []).append(
                    f'    st64((c.r[{base}].w[0] + {offset}u), c.r[14].d[0]);\n')
        for (lo, hi), lines in regions.items():
            if unit == '0006':
                lines.append('    st64((c.r[19].w[0] + 88u), c.r[17].d[0]);\n')
            text += f'L_{lo:08X}:\n' + ''.join(lines) + f'L_{hi:08X}:\n'
        if unit == '0005':
            text += ('L_00114490:\nL_0011449C:\n'
                     '    st64((c.r[13].w[0] + 48u), c.r[15].d[0]);\n'
                     '    st64((c.r[13].w[0] + 64u), c.r[15].d[0]);\nL_00114720:\nL_00114914:\n' + wide.GAUGE_TINT_LABEL)
        if unit == '0006':
            text += wide.GAUGE_TYPE0_LABEL + wide.GAUGE_TYPE0_CALL_ANCHOR + 'L_00118B90:\n'
        if unit == '000C':
            for _, src in wide.FALLBACK_SITES:
                text += (f'    ld128((c.r[{src}].w[0]) & ~15u, c.r[15]);\n'
                         '    st128((c.r[14].w[0] + 16u) & ~15u, c.r[15]);\n')
        (folder / f'unit_{unit}.cpp').write_text(text)
    tiles = {}
    for pc, start, end, base, src, offset in wide.BATTLE_HUD_TILES:
        store = f'st64((c.r[{base}].w[0] + {offset}u), c.r[{src}].d[0]);'
        if pc == 0x1205c0:
            line = ('    { const bool t = c.r[23].d[0] != c.r[15].d[0]; '
                    + store + '  if (t) { goto L_00120724; } }\n')
        else:
            line = '    '+store+'\n'
        tiles.setdefault((start, end), []).append(line)
    (folder / 'unit_0008.cpp').write_text('#include "units.hpp"\nL_00120C80:\n' + ''.join(
        f'    st64((c.r[15].w[0] + {offset}u), c.r[{src}].d[0]);\n' for _, src, offset in wide.TILED_SITES) + 'L_00120CB0:\n' + ''.join(
        f'L_{start}:\n'+''.join(stores)+f'L_{end}:\n' for (start,end),stores in tiles.items()))
    (folder / 'unit_0009.cpp').write_text('#include "units.hpp"\n'
        'L_00126844:\n'
        '    set32(c.r[14], c.r[15].w[0] - c.r[13].w[0]);\n'
        '    st32((c.r[12].w[0] + 64u), c.r[14].w[0]);\n'
        '    set32(c.r[15], c.r[15].w[0] + c.r[13].w[0]);\n'
        '    st32((c.r[12].w[0] + 96u), c.r[15].w[0]);\n'
        '    c.budget -= 11;\n'
        'L_0012687C:\n'
        '    st32((c.r[12].w[0] + 68u), c.r[14].w[0]);\n'
        '    st32((c.r[12].w[0] + 100u), c.r[15].w[0]);\n')
    for owner in wide.VISIBILITY_UNITS:
        path = folder / owner
        source = path.read_text() if path.exists() else '#include "units.hpp"\n'
        for pc, unit in wide.VISIBILITY_SITES:
            if unit == owner:
                source += (f'L_{pc:08X}:\n    {{ const bool t = c.r[2].d[0] != 0ull; '
                           'if (t) { return; } }\n' + f'L_{pc+8:08X}:\n')
        if owner==wide.PORTRAIT_INVOKE_UNIT:
            source += ''.join(f'L_{pc:08X}:\n' for pc,_ in wide.PORTRAIT_INVOKE_SITES)
        path.write_text(source)
    (folder / 'unit_0013.cpp').write_text('#include "units.hpp"\n' + wide.MOVIE_ANCHOR +
        synthetic_scene_body('unit_0013.cpp'))
    (folder / 'unit_0014.cpp').write_text('#include "units.hpp"\n' + synthetic_scene_body('unit_0014.cpp'))
    (folder / wide.GAUGE_UNIT).write_text('#include "units.hpp"\n' + ''.join(
        f'L_{start:08X}:\n    // fake prep\n    c.budget -= {budget};\n'
        f'    {{ c.r[31].sd[0] = static_cast<std::int32_t>(0x{resume:08X}u); fake_draw(); }}\n'
        for start, resume, budget, _ in wide.GAUGE_SPANS) + 'L_001CAE58:\n')
    (folder / 'bootstrap-entries.txt').write_bytes(b'100000\n')
    (folder / 'producer.json').write_bytes(b'{"unchanged":"metadata"}\n')
    for owner in wide.PORTRAIT_UNIT_PINS:
        (folder / owner).write_text('#include "units.hpp"\n')
    (folder / wide.BATTLE_BURST_OWNER).write_text('#include "units.hpp"\n' + ''.join(
        f'L_{pc:08X}:\n' for pc, _ in wide.BATTLE_BURST_SITES))
    # Invent complete boundaries for the native corner/basis/projector stages.
    # These are dispatch seams, not retail bodies or a second implementation.
    (folder / 'unit_0016.cpp').write_text('#include "units.hpp"\n' +
        'case 183u: goto L_0015BCB0;\ncase 184u: goto L_0015BDC8;\ncase 185u: goto L_0015BF84;\n' +
        synthetic_scene_body('unit_0016.cpp') +
        'L_0015BCB0:\n    c.legacy += 1;\nL_0015BDC8:\n'
        '    vu::div(c.vu0, c.vu0.vf[0].w[3], c.vu0.vf[5].w[3]);\n    c.budget -= 1;\n'
        'L_0015BE58:\n    c.legacy += 1;\nL_0015BF84:\n    c.legacy += 1;\n'
        '    [[clang::musttail]] return unit_0017(c, 1u, depth);\n')
    (folder / 'unit_0017.cpp').write_text('#include "units.hpp"\n' + ''.join(
        f'L_{pc:08X}:\n' for pc, _ in wide.Q38_STEPS['unit_0017.cpp']))
    (folder / 'unit_0018.cpp').write_text('#include "units.hpp"\n' + ''.join(
        f'case {entry}u: goto L_{pc:08X};\n' for entry, pc in (
            (64, 0x161000), (65, 0x161040), (73, 0x1613c0), (74, 0x161400),
            (75, 0x161470), (76, 0x161548), (77, 0x161628), (78, 0x1616d0), (79, 0x161708))) +
        'L_00160F0C:\nL_00160FB8:\nL_00161000:\n    c.legacy += 1;\n'
        'L_00161040:\n    c.legacy += 1;\n'
        '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x00161080u); fake_call(); }\n'
        'L_00161080:\nL_00161094:\n'
        '    set32(c.r[15], c.r[16].w[0] + 16u);\n'
        '    ld128((c.r[15].w[0]) & ~15u, c.r[6]);\n'
        '    st128((c.r[19].w[0]) & ~15u, c.r[6]);\n'
        '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x00161314u); fake_call(); }\n'
        'L_00161314:\nL_001613C0:\n    c.legacy += 1;\nL_00161400:\n    c.legacy += 1;\n'
        'L_00161470:\n    c.legacy += 1;\nL_00161548:\n    c.legacy += 1;\n'
        'L_00161628:\n    c.legacy += 1;\n'
        '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001616D0u); fake_call(); }\n'
        'L_001616D0:\n    c.legacy += 1;\nL_00161708:\n    c.legacy += 1;\nL_0016180C:\n')
    loads = (
        '    ld128((c.r[16].w[0]) & ~15u, c.vu0.vf[16]);\n'
        '    ld128((c.r[16].w[0] + 16u) & ~15u, c.vu0.vf[17]);\n'
        '    ld128((c.r[16].w[0] + 32u) & ~15u, c.vu0.vf[18]);\n'
        '    ld128((c.r[16].w[0] + 48u) & ~15u, c.vu0.vf[19]);\n'
        '    set32(c.r[15], c.r[18].w[0] + 960u);\n'
        '    ld128((c.r[15].w[0]) & ~15u, c.vu0.vf[20]);\n'
        '    ld128((c.r[15].w[0] + 16u) & ~15u, c.vu0.vf[21]);\n'
        '    ld128((c.r[15].w[0] + 32u) & ~15u, c.vu0.vf[22]);\n'
        '    ld128((c.r[15].w[0] + 48u) & ~15u, c.vu0.vf[23]);\n'
    )
    for name, entry, continuation in (
        ('unit_000C.cpp', '001300B4', '    c.budget -= 9;\n'),
        ('unit_0037.cpp', '001DDC88', '    c.r[5].sd[0] = static_cast<std::int32_t>(0x00060000u);\n'),
    ):
        path = folder / name
        prefix = path.read_text() if path.exists() else '#include "units.hpp"\n'
        path.write_text(prefix + f'L_{entry}:\n' + loads + continuation)
    return folder


@pytest.fixture(scope='module')
def synthetic_elf(tmp_path_factory):
    path = tmp_path_factory.mktemp('wide-elf') / 'game.elf'
    data = bytearray(wide.ELF_SIZE)
    struct.pack_into('<I', data, 28, 52)
    struct.pack_into('<6I', data, 52, 1, 0x1000, 0x100000, 0x100000, 9938616, 12745834)
    for pc, word in wide.WORDS.items():
        struct.pack_into('<I', data, pc - 0xff000, word)
    path.write_bytes(data)
    return path, wide.sha(data)


@pytest.fixture
def bound(tmp_path, synthetic_elf, monkeypatch):
    elf, digest = synthetic_elf
    # Pin the invented ELF and complete units, then run the real binding,
    # statement and mutation gates. Retail tests below use unmodified pins.
    monkeypatch.setattr(wide, 'ELF_SHA256', digest)
    source = put_sources(tmp_path / 'raw')
    monkeypatch.setattr(wide, 'COMPOSITION_UNITS', {n: wide.sha((source/n).read_bytes()) for n in wide.COMPOSITION_UNITS})
    monkeypatch.setattr(wide, 'VISIBILITY_UNITS', {n: wide.sha((source/n).read_bytes()) for n in wide.VISIBILITY_UNITS})
    monkeypatch.setattr(wide, 'PORTRAIT_UNIT_PINS', {n: wide.sha((source/n).read_bytes()) for n in wide.PORTRAIT_UNIT_PINS})
    monkeypatch.setattr(wide, 'Q38_UNIT_PINS', {n: wide.sha((source/n).read_bytes()) for n in wide.Q38_UNIT_PINS})
    # Scene replay depends on complete retail units and is exercised
    # with the real production transform in test_native_scene_side_clip.py.
    monkeypatch.setattr(wide, 'scene_clip_transform', lambda files: (files[wide.SCENE_CLIP_OWNER], {}))
    (source / wide.SCENE_CLIP_OWNER).write_text('#include "units.hpp"\n')
    return source, elf, wide.snapshot(source, elf)


def contents(folder):
    return {p.name: p.read_bytes() for p in folder.iterdir()}


@pytest.mark.parametrize('owner', sorted(wide.SCENE_LIST_SPANS))
def test_native_scene_entries_and_resumes_replace_the_complete_body(owner, tmp_path):
    original = synthetic_scene_body(owner)
    transformed = wide.scene_list_stage(original, owner)
    assert wide.scene_list_stage(transformed, owner, inverse=True) == original
    live = transformed.removeprefix(wide.SCENE_LIST_INCLUDE)
    assert 'c.legacy += 1;' not in ''.join(
        live[live.index(f'// AT1_NATIVE_SCENE_BEGIN {lo:08X} '):
             live.index(f'// AT1_NATIVE_SCENE_END {lo:08X} {hi:08X}')]
        for lo, hi, _ in wide.SCENE_LIST_SPANS[owner])
    methods = sorted({method.partition(',')[0] for _, _, method in wide.SCENE_LIST_SPANS[owner]})
    method_ids = {method: index + 1 for index, method in enumerate(methods)}
    families = {'': 0, 'decor': 1, 'backdrop': 2, 'floor': 3}
    entries = [(pc, method_ids[method.partition(',')[0]], families[method.partition(',')[2]])
               for lo, _, method in wide.SCENE_LIST_SPANS[owner] for pc in (lo, lo + 4)]
    mocks = '\n'.join(
        f'void {method}(Cpu &c, unsigned pc, unsigned depth' +
        (', unsigned family' if method == 'field_list' else '') + ') {' +
        f' ++c.calls; c.pc=pc; c.depth=depth; c.method={method_ids[method]}; c.family=' +
        ('family' if method == 'field_list' else '0') + '; }'
        for method in methods)
    dispatch = ''.join(f'case 0x{pc:08X}: goto L_{pc:08X};\n' for pc, _, _ in entries)
    expectations = ','.join(f'{{0x{pc:08X}, {method}, {family}}}' for pc, method, family in entries)
    unit = '''#include <array>
#include <cstdlib>
struct Cpu { unsigned calls{}, legacy{}, pc{}, depth{}, method{}, family{}; };
namespace ps2::at1_scene_lists {
constexpr unsigned decor=1, backdrop=2, floor=3;
''' + mocks + '''
}
void candidate(Cpu &c, unsigned pc, unsigned depth) {
switch(pc) {
''' + dispatch + '''default: std::abort();
}
''' + live + '''
}
int main() {
const unsigned cases[][3]={''' + expectations + '''};
for (const auto &item : cases) {
 Cpu c; candidate(c,item[0],7);
 if(c.calls!=1 || c.legacy || c.pc!=item[0] || c.depth!=7 || c.method!=item[1] || c.family!=item[2]) return 1;
}
}
'''
    source, binary = tmp_path / 'scene-owner.cpp', tmp_path / 'scene-owner'
    source.write_text(unit)
    subprocess.run([*retail_cxx(), '-std=c++20', '-O1', str(source), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
    # A missing unconditional return would execute the next continuation too.
    source.write_text(unit.replace('    return;\n', '', 1))
    subprocess.run([*retail_cxx(), '-std=c++20', '-O1', str(source), '-o', str(binary)], check=True)
    assert subprocess.run([str(binary)], check=False).returncode == 1
    first = wide.SCENE_LIST_SPANS[owner][0][0]
    corrupted = transformed.replace(f'(c, 0x{first:08X}u, depth', f'(c, 0x{first+4:08X}u, depth', 1)
    with pytest.raises(ValueError, match='inverse body drift'):
        wide.scene_list_stage(corrupted, owner, inverse=True)


def test_battle_hud_delay_slot_observes_both_branch_outcomes(bound, tmp_path):
    """Compile the emitted delay-slot seam; neither branch may skip its observer."""
    source, _, _ = bound
    transformed, _ = wide.composition_transform(contents(source), apply=True)
    unit = transformed['unit_0008.cpp'].decode()
    body = unit[unit.index('L_00120570:\n'):unit.index('L_00120620:\n')]
    condition = 'const bool t = c.r[23].d[0] != c.r[15].d[0];'
    store = 'st64((c.r[13].w[0] + 88u), c.r[14].d[0]);'
    observe = 'hud_panel_store(c, 0x49d7c8u, (c.r[13].w[0] + 88u)'
    assert body.count(condition) == 1
    assert body.index(condition) < body.index(store) < body.index(observe) < body.index('if (t)')
    cpp = tmp_path / 'delay-slot.cpp'
    cpp.write_text(r'''
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
union Register { std::uint64_t d[2]; std::uint32_t w[4]; };
struct Cpu { std::array<Register,32> r{}; };
std::array<std::uint64_t,2> packet{};
unsigned observations{}, stamps{};
void st64(std::uint32_t address,std::uint64_t value) {
    assert(address==0x148 || address==0x158);
    packet[address==0x158]=value;
}
namespace ps2::at1_widescreen {
struct Observer {
    std::uint64_t party_panel_xyz(Cpu &,std::uint32_t owner,std::uint64_t value) {
        assert(owner==0x49d7c8 && packet[observations]==value);
        ++observations;
        return value ^ 0x1234u; // The host result must not replace source bytes.
    }
    void hud_panel_store(Cpu &,std::uint32_t owner,std::uint32_t address,std::uint64_t value) {
        assert(owner==0x49d7c8 && address==(stamps ? 0x158u : 0x148u));
        assert(packet[stamps]==value);
        ++stamps;
    }
};
Observer &session() { static Observer value; return value; }
}
bool transformed(Cpu &c) {
''' + body + r'''
L_00120620: return false;
L_00120724: return true;
}
int main() {
    for (bool taken : {false,true}) {
        Cpu cpu{};
        cpu.r[13].w[0]=0x100;
        cpu.r[14].d[0]=0x0012003400560078ull;
        cpu.r[15].d[0]=0x009A00BC00DE00F0ull;
        cpu.r[23].d[0]=cpu.r[15].d[0]+taken;
        const auto before=cpu;
        observations=stamps=0;
        assert(transformed(cpu)==taken);
        assert(observations==2 && stamps==2);
        assert(packet[0]==cpu.r[15].d[0] && packet[1]==cpu.r[14].d[0]);
        assert(std::memcmp(&before,&cpu,sizeof cpu)==0);
    }
}
''')
    cxx = shutil.which('g++') or shutil.which('clang++')
    assert cxx, 'requires existing C++ compiler'
    binary = tmp_path / 'delay-slot'
    subprocess.run([cxx, '-std=c++20', '-O1', str(cpp), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)


def test_exact_transform_preserves_every_other_byte_and_original_projection(bound, tmp_path):
    source, elf, binding = bound
    before = contents(source)
    output = tmp_path / 'wide'
    result = wide.instrument(source, output, elf, binding)
    assert contents(source) == before
    assert binding['files'] == {n: wide.sha(b) for n, b in before.items()}
    assert binding['elf']['sha256'] == wide.sha(elf.read_bytes())
    assert len(binding['elf']['words']) == len(wide.WORDS)
    assert result['input'] == binding
    assert result['instrumenter_sha256'] == wide.sha((ROOT / 'tools/instrument_widescreen_units.py').read_bytes())
    assert result['adapter_sources'] == {name: wide.sha((ROOT / name).read_bytes()) for name in wide.ADAPTER_SOURCES}
    assert json.loads((output / wide.RECEIPT_NAME).read_text()) == result
    assert {n: wide.sha((output / n).read_bytes()) for n in before} == result['files']
    changed = {n for n in before if (output / n).read_bytes() != before[n]}
    assert changed == {'unit_0090.cpp', 'unit_0028.cpp', wide.BATTLE_BURST_OWNER,
                       *wide.COMPOSITION_UNITS, *wide.VISIBILITY_UNITS, *wide.Q38_STEPS, *wide.FLOOR_CAMERA_SITES}
    cameras = {owner: wide.floor_camera_original((output / owner).read_text(), owner)
               for owner in wide.FLOOR_CAMERA_SITES}
    assert cameras['unit_0037.cpp'] == before['unit_0037.cpp'].decode()
    assert wide.battle_burst_original((output / wide.BATTLE_BURST_OWNER).read_text()).encode() == before[wide.BATTLE_BURST_OWNER]
    assert set(result['hooks']) == {
        '003424C0', '001A2520', '0010F784', '0010F7BC', '00127E40', '00128144', '001284F8',
        '00114490', '001146EC', '0011471C', '00114914', '001149AC', '00114A00',
        '00114E98', '00114F14', '0011660C', '00118B58', '00115C58', '00115C8C', '0011A110', '0011A1B0',
        '00120C90', '00120C98', '00131E28', '00131ED8', '001329B4', '001329C8', '0014D554',
        '001CAD50', '001CADB4', '001CAE58', '00120590', '001205C0', '001209C8', '001209D0',
        *(f'{lo:08X}' for owner in ('unit_0013.cpp', 'unit_0014.cpp', 'unit_0016.cpp')
          for lo, _, _ in wide.SCENE_LIST_SPANS[owner]),
        '0015BCB0', '0015BF84', '00161000', '001613C0', '00161400', '00161470',
        '00161548', '00161628', '001616D0', '00161708',
        '001300B4', '001DDC88',
        *(f'{pc:08X}' for pc,_ in wide.PORTRAIT_INVOKE_SITES),
        *(f'{pc:08X}' for pc,_ in wide.BATTLE_BURST_SITES),
        *(f'{pc:08X}' for steps in wide.Q38_STEPS.values() for pc,_ in steps),
    }
    gauge = (output / wide.GAUGE_UNIT).read_text()
    assert gauge.count(wide.GAUGE_PREPARED_SOURCE) == 1
    assert gauge.index(wide.GAUGE_PREPARED_SOURCE) < gauge.index('    c.budget -= 18;')
    assert gauge.count(wide.GAUGE_FINISH_SOURCE) == 1
    assert gauge.removeprefix(wide.GAUGE_INCLUDE).replace(wide.GAUGE_PREPARED_SOURCE,'').replace(wide.GAUGE_FINISH_SOURCE,'').replace(
        '    ps2::at1_encounter_gauge::prepare_tint(c);\n', '    // fake prep\n').replace(
        '    ps2::at1_encounter_gauge::prepare_fill(c);\n', '    // fake prep\n') == before[wide.GAUGE_UNIT].decode()
    # The old field-marker patch remains retired. Only three authenticated
    # actor visibility conditions change in these complete source units.
    for owner in wide.VISIBILITY_UNITS:
        assert wide.visibility_original((output / owner).read_text(), owner) == before[owner].decode()
    # Strip only exact standalone and delay-slot observations. Every original UI store and
    # register operation, including packed glyph cache misses,
    # must remain byte-identical. The encounter preparation is a separate
    # existing native producer and is checked above.
    for owner in wide.COMPOSITION_UNITS:
        if owner == wide.GAUGE_UNIT:
            continue
        if owner == 'unit_0014.cpp':
            assert wide.composition_original(owner, (output / owner).read_text()) == before[owner].decode()
            continue
        restored = (cameras[owner] if owner in cameras else (output / owner).read_text()).removeprefix(wide.INCLUDE)
        if owner in ('unit_0003.cpp', 'unit_0005.cpp'):
            assert restored.startswith(wide.BATTLE_HUD_INCLUDE)
            restored = restored.removeprefix(wide.BATTLE_HUD_INCLUDE)
        if owner == 'unit_0003.cpp':
            restored = wide.party_bar_stage(restored, inverse=True)
        if owner == 'unit_0005.cpp':
            restored = wide.portrait_stage(restored, inverse=True)
            for hook in wide.BATTLE_SPRITE_STORES.values():
                assert restored.count(hook) == 1
                restored = restored.replace(hook, '', 1)
        if owner == 'unit_0013.cpp':
            restored = wide.model_visibility_stage(restored, inverse=True)
        if owner == 'unit_0008.cpp':
            delay_observation = ('\n    (void)ps2::at1_widescreen::session().party_panel_xyz(c, 0x49d7c8u, c.r[14].d[0]);\n'
                                 '    ps2::at1_widescreen::session().hud_panel_store(c, 0x49d7c8u, (c.r[13].w[0] + 88u), c.r[14].d[0]);')
            assert restored.count(delay_observation) == 1
            restored = restored.replace(delay_observation, '', 1)
        restored = re.sub(r'^    \(void\)ps2::at1_widescreen::session\(\)\.[^\n]+;\n', '', restored, flags=re.M)
        restored = re.sub(r'^    ps2::at1_widescreen::session\(\)\.hud_(?:panel|number|bar)_store\([^\n]+;\n', '', restored, flags=re.M)
        restored = restored.replace(wide.ARROW_QUAD_CALL, '').replace(wide.MOVIE_CALL, '')
        restored = restored.replace(wide.GAUGE_PACKET_CALL, '').replace(wide.GAUGE_TINT_CALL, '')
        if owner == 'unit_0006.cpp':
            restored = wide.encounter_type0_stage(restored,inverse=True)
        assert restored == before[owner].decode()
    text3 = (output / 'unit_0090.cpp').read_text()
    assert wide.DIV_1 + wide.CALL_3D + wide.DIV_2 in text3
    assert text3.count(wide.CALL_3D) == 1
    assert text3.removeprefix(wide.INCLUDE).replace(wide.CALL_3D, '') == before['unit_0090.cpp'].decode()
    text2 = (output / 'unit_0028.cpp').read_text()
    original = wide.PREFIX_2D + wide.SIX_2D + wide.TAIL_2D
    assert original + wide.CALL_2D in text2
    assert text2.count(wide.CALL_2D) == 1
    assert text2.removeprefix(wide.INCLUDE).replace(wide.CALL_2D, '') == before['unit_0028.cpp'].decode()
    assert 'replace_2d_six_words' not in text2
    assert result['hooks']['001A2520']['original_instructions_preserved']
    assert 'return' not in text2 and 'bind_cold_boot' not in text2 + text3



@pytest.mark.parametrize('drift', ['unit', 'header', 'metadata', 'extra', 'missing', 'binding'])
def test_all_input_bytes_and_exact_binding_are_required(bound, tmp_path, drift):
    source, elf, binding = bound
    names = {'unit': 'registry.cpp', 'header': 'units.hpp', 'metadata': 'producer.json', 'extra': 'extra.txt'}
    if drift in names:
        (source / names[drift]).write_bytes(b'changed\n')
    elif drift == 'missing':
        (source / 'producer.json').unlink()
    else:
        binding = {**binding, 'unexpected': True}
    before = contents(source)
    output = tmp_path / 'wide'
    with pytest.raises(ValueError, match='hash binding drift'):
        wide.instrument(source, output, elf, binding)
    assert not output.exists() and contents(source) == before


@pytest.mark.parametrize('drift,message', [
    ('missing', 'missing/duplicate'), ('duplicate', 'missing/duplicate'), ('cross_duplicate', 'missing/duplicate'),
    ('owner', 'owner'), ('first_div', '3D hook statement'), ('second_div', '3D hook statement'),
    ('six', '2D six-word'), ('tail_y', '2D six-word'), ('tail_z', '2D six-word'),
    ('boundary', 'boundaries'), ('duplicate_statements', 'duplicate 3D'), ('preamble', 'preamble'),
])
def test_even_a_fresh_snapshot_refuses_unknown_statements_labels_or_owners(bound, tmp_path, drift, message):
    source, elf, _ = bound
    p3, p2 = source / 'unit_0090.cpp', source / 'unit_0028.cpp'
    text = p3.read_text()
    if drift == 'missing':
        text = text.replace('L_00342450:', 'L_00342454:')
    elif drift == 'duplicate':
        text += 'L_00342450:\n'
    elif drift == 'cross_duplicate':
        (source / 'registry.cpp').write_text('L_00342450:\n')
    elif drift == 'owner':
        p3.rename(source / 'unit_0091.cpp')
    elif drift == 'first_div':
        text = text.replace(wide.DIV_1, wide.DIV_1.replace('[21]', '[22]'))
    elif drift == 'second_div':
        text = text.replace(wide.DIV_2, wide.DIV_2.replace('[20]', '[22]'))
    elif drift in ['six', 'tail_y', 'tail_z']:
        original = {'six': wide.SIX_2D, 'tail_y': wide.TAIL_2D.splitlines(keepends=True)[1],
                    'tail_z': wide.TAIL_2D.splitlines(keepends=True)[-1]}[drift]
        p2.write_text(p2.read_text().replace(original, original.replace('c.', 'changed.', 1)))
    elif drift == 'boundary':
        text = text.replace(wide.DIV_1, 'L_003424BC:\n' + wide.DIV_1)
    elif drift == 'duplicate_statements':
        (source / 'registry.cpp').write_text(wide.ANCHOR_3D)
    else:
        text = '// unknown prefix\n' + text
    if drift != 'owner':
        p3.write_text(text)
    with pytest.raises(ValueError, match=message):
        wide.snapshot(source, elf)
    assert not (tmp_path / 'wide').exists()


@pytest.mark.parametrize('kind', ['hash', 'word', 'glyph-word', 'mapping', 'truncated'])
def test_elf_full_hash_mapping_and_each_word_gate(bound, tmp_path, monkeypatch, kind):
    source, elf, _ = bound
    data = bytearray(elf.read_bytes())
    if kind == 'hash':
        data[-1] ^= 1
    elif kind == 'word':
        data[0x3424c4 - 0xff000] ^= 1
    elif kind == 'glyph-word':
        data[0x1329c8 - 0xff000] ^= 1
    elif kind == 'mapping':
        data[56] ^= 1
    else:
        data = data[:100]
    path = tmp_path / 'wrong.elf'
    path.write_bytes(data)
    if kind in ['word', 'glyph-word', 'mapping']:
        monkeypatch.setattr(wide, 'ELF_SHA256', wide.sha(data))
    with pytest.raises(ValueError, match={'hash': 'SHA-256', 'word': 'instruction drift', 'glyph-word': 'instruction drift',
                                         'mapping': 'mapping drift', 'truncated': 'SHA-256'}[kind]):
        wide.snapshot(source, path)


@pytest.mark.parametrize('kind', ['directory', 'file', 'link', 'parent_link', 'inside', 'ancestor', 'input_link', 'member_link', 'subdirectory'])
def test_fresh_nonoverlapping_nonsymlink_output_and_flat_input(bound, tmp_path, kind):
    source, elf, binding = bound
    output = tmp_path / 'wide'
    if kind == 'directory':
        output.mkdir()
    elif kind == 'file':
        output.write_bytes(b'owned by someone else')
    elif kind == 'link':
        output.symlink_to(tmp_path / 'missing')
    elif kind == 'parent_link':
        (tmp_path / 'alias').symlink_to(tmp_path, target_is_directory=True)
        output = tmp_path / 'alias/wide'
    elif kind == 'inside':
        output = source / 'wide'
    elif kind == 'ancestor':
        output = tmp_path
    elif kind == 'input_link':
        alias = tmp_path / 'alias'
        alias.symlink_to(source, target_is_directory=True)
        source = alias
    elif kind == 'member_link':
        (source / 'evil').symlink_to(elf)
    else:
        (source / 'nested').mkdir()
    with pytest.raises(ValueError, match='existing output|symlink|overlap|subdirectory'):
        wide.instrument(source, output, elf, binding)
    assert (source / 'unit_0090.cpp').read_bytes().count(wide.CALL_3D.encode()) == 0


def test_reinstrumentation_is_rejected_and_owned_partial_output_is_removed(bound, tmp_path, monkeypatch):
    source, elf, binding = bound
    output = tmp_path / 'wide'
    wide.instrument(source, output, elf, binding)
    with pytest.raises(ValueError, match='already widescreen'):
        wide.snapshot(output, elf)
    real_open = Path.open
    def failing_open(path, *args, **kwargs):
        if path.parent == tmp_path / 'partial' and path.name == 'unit_0090.cpp':
            raise OSError('injected write failure')
        return real_open(path, *args, **kwargs)
    monkeypatch.setattr(Path, 'open', failing_open)
    with pytest.raises(OSError, match='injected'):
        wide.instrument(source, tmp_path / 'partial', elf, binding)
    assert not (tmp_path / 'partial').exists() and output.is_dir()


def test_cli_snapshot_apply_refuses_overwrite_and_in_input_binding(bound, tmp_path, monkeypatch):
    source, elf, _ = bound
    binding, output = tmp_path / 'binding.json', tmp_path / 'wide'
    argv = ['instrument_widescreen_units.py', 'snapshot', '--input', str(source), '--elf', str(elf), '--binding', str(binding)]
    monkeypatch.setattr(sys, 'argv', argv)
    wide.main()
    with pytest.raises(FileExistsError):
        wide.main()
    monkeypatch.setattr(sys, 'argv', [argv[0], 'apply', *argv[2:], '--output', str(output)])
    wide.main()
    assert (output / wide.RECEIPT_NAME).is_file()
    monkeypatch.setattr(sys, 'argv', [*argv[:-1], str(source / 'binding.json')])
    with pytest.raises(SystemExit):
        wide.main()
    assert not (source / 'binding.json').exists()


@pytest.mark.parametrize('value', ['{"a":1,"a":2}', '{"a":NaN}', '{} {}'])
def test_binding_json_rejects_ambiguous_values(tmp_path, value):
    path = tmp_path / 'bad.json'
    path.write_text(value)
    with pytest.raises(ValueError):
        wide.load_binding(path)


def test_actual_private_transformed_slices_use_session_and_preserve_text_guards(tmp_path):
    """Execute production-generated hooks, not a separately hand-inserted callback."""
    elf, source = retail_inputs()
    include = ROOT / 'upstream/runtime/runtime/include'
    if not elf.is_file() or not source.is_dir():
        pytest.skip('requires private exact-retail ELF/AOT; never downloads game data')
    output = tmp_path / 'actual-wide'
    binding = wide.snapshot(source, elf)
    assert binding['files']['unit_0090.cpp'] == 'e8b4bb0aba3a9eb45fb597e37ed6b7d7a4d648de078ca522cb6974a094a3416f'
    assert binding['files']['unit_0028.cpp'] == 'abb3d488bd063d72309291d8f13f09873ae90608afe2aa00d7a0e539df4c12c4'
    result = wide.instrument(source, output, elf, binding)
    guards = []
    q38 = wide.q38_transform({name: (source/name).read_bytes() for name in wide.Q38_STEPS})[0]
    text_guard = re.compile(rb'if \(ps2::at1_text::observe\(c, 0x[0-9A-F]+u\)\) return;')
    for name in binding['files']:
        before, after = (source / name).read_bytes(), (output / name).read_bytes()
        before_guards = text_guard.findall(before)
        assert text_guard.findall(after) == before_guards, name
        guards.extend(before_guards)
        if name in wide.VISIBILITY_UNITS:
            assert wide.visibility_original(after.decode(), name).encode() == before
        elif name == wide.BATTLE_BURST_OWNER:
            assert wide.battle_burst_original(after.decode()).encode() == before
        elif name == wide.SCENE_CLIP_OWNER:
            assert after == wide.scene_clip_transform({n: (source/n).read_bytes() for n in wide.SCENE_CLIP_UNITS})[0]
        elif name == 'unit_0017.cpp':
            assert wide.q38_sprite_original(after.decode()).encode() == before
        elif name in wide.Q38_STEPS:
            # Field corners, projection/clip and list traversal now belong to
            # native authors. The complete bound replacement is required;
            # removing observer calls no longer reconstructs these units.
            assert after == q38[name]
        elif name not in ('unit_0090.cpp', 'unit_0028.cpp', *wide.COMPOSITION_UNITS):
            if name in wide.FLOOR_CAMERA_SITES:
                after = wide.floor_camera_original(after.decode(), name).encode()
            assert before == after
    assert len(guards) == 9
    assert result['input'] == wide.snapshot(source, elf)  # complete source unchanged
    text3 = (output / 'unit_0090.cpp').read_text()
    def part(lo, hi):
        return text3[text3.index(f'L_{lo:08X}:'):text3.index(f'L_{hi:08X}:')]
    body = ''.join(part(lo, hi) for lo, hi in [(0x341c70, 0x341cb8), (0x341f68, 0x341f90), (0x342450, 0x342788)])
    labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
    cases = [(i, label) for i, label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', text3) if label in labels]
    entry = dict((label, i) for i, label in cases)['L_00342450']
    switch = ''.join(f'case {i}u:goto {label};\n' for i, label in cases)
    body = body.replace('unit_0090(', 'native_unit(')
    text2 = (output / 'unit_0028.cpp').read_text()
    projection = text2[text2.index('L_001A24E0:\n') + len('L_001A24E0:\n'):]
    projection = projection.split('    set32(c.r[20], c.r[20].w[0] + 80u);', 1)[0]
    slices = tmp_path / 'actual-slices.cpp'
    slices.write_text('#include "at1_widescreen.hpp"\n#include "ps2/generated.hpp"\n#include <stdexcept>\nusing namespace ps2;\n'
        'void native_unit(Cpu &c, std::uint32_t entry, std::uint32_t depth){switch(entry){' + switch +
        'default:throw std::runtime_error("unselected edge");}\n' + body + '}\n' +
        f'void native_projection_3d(Cpu &c){{native_unit(c,{entry},0);}}\n' +
        'void native_projection_2d(Cpu &c){\n' + projection + '}\n')
    # Reuse the established real memory/CPU harness, replacing only its test main.
    harness = (ROOT / 'tests/native_widescreen_test.cpp').read_text().split('int main(', 1)[0]
    harness += r'''int main(int argc,char **argv){try{
    check(argc==2,"ELF required");std::ifstream input(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});load(elf);
    auto &patch=at1_widescreen::session();check(!patch.enabled(),"default must be disabled");
    auto c=camera_cpu();native_projection_3d(c);auto base_cpu=c;
    std::array<std::uint32_t,16> base{};std::memcpy(base.data(),g_ram+0x1700000,64);
    auto two=[&](float zoom){Cpu d{};d.budget=4567;d.pc=0x1a24e0;
        d.r[17].w[0]=0x1600000;d.r[20].w[0]=0x1610000;st32(0x16000e8,bits(zoom));
        native_projection_2d(d);check(ld32(0x1610090)==bits(zoom*1024),"X seam");
        check(ld32(0x16100a4)==bits(zoom*1024)&&ld32(0x16100b8)==bits(zoom*-1024),"continued Y/Z");
        check(d.budget==4567&&d.pc==0x1a24e0,"no early return/control mutation");};
    for(float z:{0.5f,1.0f,2.0f})two(z);
    check(patch.observation_3d_hits()==0&&patch.observation_2d_hits()==0,"disabled counters");
    std::string error;check(patch.bind_cold_boot(elf,error),error.c_str());
    c=camera_cpu();native_projection_3d(c);check(c.pc==base_cpu.pc&&c.budget==base_cpu.budget,"3D ABI/budget");
    std::array<std::uint32_t,16> result{};std::memcpy(result.data(),g_ram+0x1700000,64);
    check(base[0]==bits(2),"original M00");
    check(base==result,"original projection changed");
    check(std::memcmp(&c,&base_cpu,sizeof c)==0,"projection Cpu changed");
    for(float z:{0.5f,1.0f,2.0f})two(z);
    check(patch.observation_3d_hits()==1&&patch.observation_2d_hits()==3,"exact inline hook counts");
    std::cout<<"PASS production inline session hooks: disabled/original, 3D matrix, 3 zooms Y/Z continuation; no game/window\n";
    return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
'''
    main = tmp_path / 'harness.cpp'
    main.write_text(harness)
    cxx = retail_cxx()
    binary = tmp_path / 'actual-hooks'
    command = [*cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-unused-parameter',
               '-I' + str(ROOT / 'native'), '-I' + str(include), str(ROOT / 'native/at1_widescreen.cpp'),
               str(slices), str(main), '-o', str(binary)]
    compile_result = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert compile_result.returncode == 0, compile_result.stderr
    actual = subprocess.run([str(binary), str(elf)], capture_output=True, text=True, timeout=30)
    assert actual.returncode == 0, actual.stderr
    assert 'PASS production inline session hooks' in actual.stdout


@pytest.mark.parametrize('unit', ['0003', '0005', '0006', '0008', '000C', '0013', '0014'])
def test_composition_complete_unit_drift_is_refused_even_after_fresh_snapshot(bound, unit):
    source, elf, _ = bound
    p = source / f'unit_{unit}.cpp'
    p.write_bytes(p.read_bytes() + b'// unreviewed change\n')
    with pytest.raises(ValueError, match='pinned composition unit'):
        wide.snapshot(source, elf)


def test_actual_private_ui_geometry_movie_frames_and_composition(tmp_path):
    """Run transformed consumers to their real packet writes, with no GS/game loop."""
    elf, source = retail_inputs()
    include = ROOT / 'upstream/runtime/runtime/include'
    if not elf.is_file() or not source.is_dir():
        pytest.skip('private retail input required')
    sys.path.insert(0, str(ROOT / 'tools'))
    import instrument_fastboot_units as fastboot
    fast_first = tmp_path/'fast-first'
    fastboot.instrument(source, fast_first, elf)
    assert wide.sha((fast_first/'unit_0013.cpp').read_bytes()) == wide.FASTBOOT_0013_SHA256
    # Exact prior-seam normalization witness: stripping ONLY the four known
    # fastboot calls and include recovers the pinned complete raw unit. A byte
    # outside those insertions may not be blessed by taking a fresh snapshot.
    prior = (fast_first/'unit_0013.cpp').read_text()
    normalized = prior.removeprefix(fastboot.INCLUDE)
    for pc in [*fastboot.LABEL_FIRST, 0x14cf00]:
        assert normalized.count(fastboot.call(pc)) == 1
        normalized = normalized.replace(fastboot.call(pc), '', 1)
    assert wide.sha(normalized.encode()) == wide.COMPOSITION_UNITS['unit_0013.cpp']
    corrupt_prior = wide.read_inputs(fast_first)
    corrupt_prior['unit_0013.cpp'] += b'// unreviewed prior-stage drift\n'
    with pytest.raises(ValueError, match='pinned composition unit'):
        wide.composition_transform(corrupt_prior, apply=False)
    source = fast_first
    binding = wide.snapshot(source, elf)
    output = tmp_path / 'ui-generated'
    wide.instrument(source, output, elf, binding)
    cxx = retail_cxx()
    common = [*cxx, '-std=c++20', '-I' + str(ROOT / 'native'), '-I' + str(include)]
    syntax = subprocess.run([*common, '-fsyntax-only', '-I' + str(output),
        *(str(output/n) for n in wide.COMPOSITION_UNITS)], capture_output=True, text=True, timeout=120)
    assert syntax.returncode == 0, syntax.stderr
    # Compose actual dialogue-pointer first, and after widescreen, without
    # relaxing either helper's pinned bodies. No writes to baseline generated.
    sys.path.insert(0, str(ROOT / 'tools'))
    import instrument_dialogue_pointer_units as dialogue
    dfirst, wfirst = tmp_path/'dialogue-first', tmp_path/'wide-first'
    dialogue.instrument(source, dfirst, elf)
    wide.instrument(dfirst, wfirst, elf, wide.snapshot(dfirst, elf))
    both = tmp_path/'both'
    dialogue.instrument(output, both, elf)
    for n in [*wide.COMPOSITION_UNITS, 'unit_0090.cpp', 'unit_0028.cpp', 'unit_000F.cpp', 'unit_0010.cpp']:
        assert (wfirst/n).read_bytes() == (both/n).read_bytes()
    texts = {u: (output/f'unit_{u}.cpp').read_text() for u in ('0005','0008','000C','0013')}
    def part(u, lo, hi):
        text = texts[u]
        return text[text.index(f'L_{lo:08X}:'):text.index(f'L_{hi:08X}:')]
    def wrap(name, body, entries=''):
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        missing = set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels
        traps = ''.join(f'{l}:throw std::runtime_error("unselected edge {l}");\n' for l in sorted(missing))
        return f'void {name}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{{entries}\n{body}\nreturn;\n{traps}}}\n'
    body5 = ''.join(part('0005', lo, hi) for lo, hi in ((0x1147e8,0x114a28),(0x114a28,0x114a90),
        (0x114ccc,0x114f44),(0x1158f0,0x115948)))
    entry5 = {label: i for i,label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', texts['0005'])}
    selected = ['L_001147E8','L_00114A28','L_00114CCC','L_001158F0']
    dispatch = 'switch(entry){' + ''.join(f'case {entry5[l]}:goto {l};' for l in selected) + 'default:throw std::runtime_error("renderer entry");}'
    code = '#include "at1_battle_hud.hpp"\n#include "at1_widescreen.hpp"\n#include "at1_fastboot.hpp"\n#include "ps2/generated.hpp"\n#include <stdexcept>\nusing namespace ps2;\n'
    code += '''void native5(Cpu&,std::uint32_t,std::uint32_t);
void native_submit(Cpu&,std::uint32_t,std::uint32_t);
void unit_0005(Cpu &c,std::uint32_t e,std::uint32_t d){native5(c,e,d);}
void unit_0003(Cpu &c,std::uint32_t,std::uint32_t){c.pc=c.r[31].w[0];}
bool split_frames=false;std::uint64_t submit_frame=0;
ps2::at1_widescreen::FramePresentation submitted{};
void unit_0004(Cpu &c,std::uint32_t e,std::uint32_t){if(e!=119)throw std::runtime_error("texture flush");c.pc=c.r[31].w[0];}
void unit_0001(Cpu &c,std::uint32_t e,std::uint32_t){if(e!=259)throw std::runtime_error("packet flush");
 if(split_frames){auto &p=ps2::at1_widescreen::session();submitted=p.finish_frame(submit_frame);p.begin_frame(++submit_frame);}c.pc=c.r[31].w[0];}
int movie_mode=0,movie_calls=0;
void unit_008F(Cpu &c,std::uint32_t,std::uint32_t){c.pc=c.r[31].w[0];}
void unit_0099(Cpu &c,std::uint32_t,std::uint32_t){set32(c.r[2],movie_mode==1?3:0);c.pc=c.r[31].w[0];}
void unit_0098(Cpu &c,std::uint32_t e,std::uint32_t){if(e==323)st32(c.r[5].w[0],0x1900000);c.pc=c.r[31].w[0];}
void unit_009A(Cpu &c,std::uint32_t,std::uint32_t){c.pc=c.r[31].w[0];}
void unit_00A8(Cpu &c,std::uint32_t,std::uint32_t){c.pc=c.r[31].w[0];}
void unit_00B5(Cpu &c,std::uint32_t,std::uint32_t){set32(c.r[2],0x551100);c.pc=c.r[31].w[0];}
void unit_0013(Cpu &c,std::uint32_t e,std::uint32_t){if(e!=166)throw std::runtime_error("movie draw entry");++movie_calls;const auto ret=c.r[31].w[0];if(movie_mode!=2)native_submit(c,0,0);c.r[31].w[0]=ret;c.pc=movie_mode==2?0x1234:ret;}
'''
    code += wrap('native5', body5, dispatch)
    code += wrap('native_glyphs', part('000C',0x131c2c,0x131f14))
    code += wrap('native_fallback', part('000C',0x13288c,0x1329f4))
    code += wrap('native_corners', part('0008',0x120e4c,0x120ef4))
    code += wrap('native_tiles', part('0008',0x120c80,0x120cb0))
    code += wrap('native_movie', part('0013',0x14ce04,0x14cf30))
    code += wrap('native_submit', part('0013',0x14d548,0x14d55c))
    slices = tmp_path/'ui-slices.cpp'
    slices.write_text(code)
    harness = (ROOT/'tests/native_widescreen_test.cpp').read_text().split('int main(',1)[0]
    harness += r'''
#include "at1_fastboot.hpp"
void native5(Cpu&,std::uint32_t,std::uint32_t);
void native_glyphs(Cpu&,std::uint32_t,std::uint32_t);
void native_fallback(Cpu&,std::uint32_t,std::uint32_t);
void native_corners(Cpu&,std::uint32_t,std::uint32_t);
void native_tiles(Cpu&,std::uint32_t,std::uint32_t);
void native_movie(Cpu&,std::uint32_t,std::uint32_t);
namespace ps2 {
void breakpoint(Cpu&,std::uint32_t){throw std::runtime_error("breakpoint");}
bool take_native_movie_skip(){return false;} // this renderer fixture has no live input
}
extern int movie_mode,movie_calls;
extern bool split_frames;extern std::uint64_t submit_frame;
extern ps2::at1_widescreen::FramePresentation submitted;
using namespace ps2::at1_widescreen;
constexpr unsigned SP=0x1e00000,Q=0x1700000,BUF=0x1800000,CTX=0x1600000,T=0xc3fbd8;
unsigned gsx(int x){return unsigned((x+1728)*16);}
unsigned gsy(int y){return unsigned((y+1824)*16);}
unsigned corrected(unsigned x){return (3*x+32768)/4;}
std::vector<std::uint8_t> saved;
const char *stage="sprites";unsigned case_id=0;
void fixture(){std::memcpy(g_ram,saved.data(),saved.size());st32(Q,BUF);st32(Q+48,0);}
Cpu cpu(){Cpu c{};c.budget=1000000;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;c.r[4].w[0]=Q;return c;}
std::vector<std::uint8_t> packet(unsigned bytes){return {g_ram+BUF,g_ram+BUF+bytes};}
void compare(const std::vector<std::uint8_t> &base,const std::vector<std::uint8_t> &wide){
 check(base.size()==wide.size(),"packet size");
 if(base!=wide){for(unsigned i=0;i<base.size();++i)if(base[i]!=wide[i]){
  std::cerr<<stage<<" case="<<case_id<<" packet byte "<<i<<" expected="<<unsigned(base[i])<<" actual="<<unsigned(wide[i])<<'\n';break;}}
 check(base==wide,"native observation changed original packet bytes");
}
int main(int argc,char **argv){try{
 check(argc==2,"ELF");std::ifstream input(argv[1],std::ios::binary);
 std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});load(elf);
 auto &p=session();check(!p.begin_frame(1),"disabled frame");p.movie_packet();check(p.finish_frame(1).frame_id==0,"disabled tag");
 std::string error;check(p.bind_cold_boot(elf,error),error.c_str());
 auto &skip=ps2::at1_fastboot::session();check(skip.bind_cold_boot(elf,{g_ram,kRamSize},error),"combined fastboot bind");
 saved.assign(g_ram,g_ram+kRamSize);
 std::uint64_t frame=0;
 for(double x:{0.0,102.0,320.0,640.0,-10.0,700.0})
  check(screen_to_native_ui_x(native_ui_to_screen_x(x))==x,"pointer inverse 640-domain");
 // Full real packet builders, including source sprite offsets and BOTH vertices.
 for(unsigned n=0;n<10;++n)for(unsigned e:{24u,39u}){
  case_id=n*100+e;fixture();auto c=cpu();c.r[5].w[0]=0x410dd0+n*20;c.r[6].w[0]=gsx(102);c.r[7].w[0]=gsy(203);
  c.r[8].w[0]=186*16;c.r[9].w[0]=66*16;auto initial=c;
  native5(c,e,0);auto base=packet(80);auto original_cpu=c;
  fixture();c=initial;check(p.begin_frame(++frame),"frame begin");native5(c,e,0);
  compare(base,packet(80));check(std::memcmp(&c,&original_cpu,sizeof c)==0,"UI CPU ABI drift");
  auto f=p.finish_frame(frame);check(f.ui_vertices==2&&f.aspect==DisplayAspect::hor_plus_16_9,"panel coverage");
 }
 // Actual corner placement producer feeds the full low-level consumer, not a capture stub.
 auto corners=[&](){auto c=cpu();c.r[11].w[0]=CTX;st32(CTX,0x410dd0);st32(CTX+4,gsx(102));st32(CTX+8,gsy(203));
  st32(CTX+12,200*16);st32(CTX+16,80*16);st32(SP+32,Q);st32(SP+36,CTX);native_corners(c,0,0);};
 stage="corners";fixture();corners();auto corners_base=packet(320);fixture();p.begin_frame(++frame);corners();
 compare(corners_base,packet(320));check(p.finish_frame(frame).ui_vertices==8,"four corners");
 // Native tiled emitter: two rows, no origin/register scaling or UV changes.
 auto tiles=[&](){auto c=cpu();st32(SP+36,CTX);st32(CTX,0x410dd0);c.r[13].w[0]=BUF;c.r[19].w[0]=2;
  c.r[17].d[0]=std::uint64_t(gsx(126))|(std::uint64_t(gsy(203))<<16);c.r[16].d[0]=std::uint64_t(gsx(150))|(std::uint64_t(gsy(227))<<16);
  c.r[12].d[0]=std::uint64_t(24*16)<<16;native_tiles(c,0,0);};
 stage="tiles";fixture();tiles();auto tilebase=packet(128);fixture();p.begin_frame(++frame);tiles();
 compare(tilebase,packet(128));check(p.finish_frame(frame).ui_vertices==4,"tiled endpoints");
 // Actual native font batch math (two cached CP932 glyph slots; different X).
 auto glyphs=[&](){auto c=cpu();c.r[5].w[0]=T;c.r[6].w[0]=CTX;
  st32(CTX+2096,2);st16(T+22,384);st16(T+24,384);st16(T+174,100);st16(T+176,100);st16(CTX+60,100);st16(CTX+62,100);
  for(unsigned i=0;i<2;++i){st32(CTX+64+i*16,gsx(110)+i*384);st32(CTX+68+i*16,gsy(210));st32(CTX+72+i*16,i+10);}
  native_glyphs(c,0,0);return c;};
 stage="glyphs";fixture();auto baseline_cpu=glyphs();auto glyphbase=packet(128);fixture();p.begin_frame(++frame);auto wide_cpu=glyphs();
 compare(glyphbase,packet(128));check(std::memcmp(&baseline_cpu,&wide_cpu,sizeof(Cpu))==0,"glyph CPU/typewriter ABI");
 check(ld16(T+22)==384&&p.finish_frame(frame).ui_vertices==4,"font metric mutated");
 // Cache-miss packed GIF endpoints: separate 32-bit X/Y/Z lanes, no UV.
 auto fallback=[&](unsigned caller){auto c=cpu();c.r[31].w[0]=caller;c.r[5].w[0]=0x58ded0;c.r[6].w[0]=0x58dee0;
  st32(0x58ded0,gsx(110));st32(0x58ded4,gsy(210));st32(0x58dee0,gsx(134));st32(0x58dee4,gsy(234));native_fallback(c,0,0);};
 stage="fallback";fixture();fallback(0x1320ac);auto missbase=packet(64);fixture();p.begin_frame(++frame);fallback(0x1320ac);
 compare(missbase,packet(64));check(p.finish_frame(frame).ui_vertices==2,"cache miss");
 fixture();p.begin_frame(++frame);fallback(0x9999);check(packet(64)==missbase&&p.finish_frame(frame).ui_vertices==0,"foreign rectangle");
 // Resource/edge identity and all fixed-point residues, independent of counters.
 p.begin_frame(++frame);for(unsigned x=0;x<65536;++x){auto v=std::uint64_t(0xaabbccddeeff0000ull)|x;
  check(p.text_xyz(v)==((v&~65535ull)|corrected(x)),"fixed X/residue");check(p.panel_xyz(0x410dd1,v)==v,"misaligned resource");}
 p.finish_frame(frame);check(p.text_xyz(1)==1,"sealed frame not inert");
 // Real movie update branches: only actual strip submission tags that frame.
 for(int mode:{0,1,2}){fixture();movie_mode=mode;movie_calls=0;p.begin_frame(++frame);auto c=cpu();c.r[4].w[0]=CTX;native_movie(c,0,0);
  auto f=p.finish_frame(frame);check(f.movie_draws==unsigned(mode==0),"movie submission/EOF admission");
  check(f.aspect==(mode==0?DisplayAspect::native_4_3:DisplayAspect::hor_plus_16_9),"frame DAR");
  check(c.r[2].w[0]==unsigned(mode==1),"native movie/story result drift");}
 // Simulate presenter sealing the frame INSIDE queue submission. A post-draw
 // return hook would be too late and would incorrectly tag the following frame.
 fixture();movie_mode=0;split_frames=true;submit_frame=++frame;p.begin_frame(frame);
 auto split_cpu=cpu();split_cpu.r[4].w[0]=CTX;native_movie(split_cpu,0,0);
 check(submitted.frame_id==frame&&submitted.aspect==DisplayAspect::native_4_3,"late movie frame stamp");
 frame=submit_frame;check(p.finish_frame(frame).movie_draws==0,"movie tag leaked after submission");split_frames=false;
 fixture();p.begin_frame(++frame);p.movie_packet();check(p.text_xyz(1)==1,"movie UI double correction");
 auto movie=p.finish_frame(frame);p.begin_frame(++frame);check(p.finish_frame(frame).aspect==DisplayAspect::hor_plus_16_9,"stale movie tag");
 check(movie.aspect==DisplayAspect::native_4_3&&p.finish_frame(movie.frame_id).frame_id==0,"stale frame receipt");
 p.begin_frame(++frame);p.text_xyz(1);p.movie_packet();check(p.finish_frame(frame).aspect==DisplayAspect::unsupported_mixed,"mixed frame falsely accepted");
 check(!p.begin_frame(frame)&&p.finish_frame(frame).frame_id==0,"duplicate frame");
 p.begin_frame(++frame);p.movie_packet();check(p.finish_frame(frame+1).frame_id==0,"wrong seal");
 check(skip.phase()==ps2::at1_fastboot::Phase::waiting_title&&skip.skip_requests()==0,"story movie armed fastboot");
 std::cout<<"PASS actual UI endpoint packets, glyphs/fallback, tiled/corner geometry, movie frame DAR, native continuation; no game/GS\n";
 return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
'''
    main = tmp_path/'ui-harness.cpp'
    main.write_text(harness)
    binary = tmp_path/'ui-consumers'
    result = subprocess.run([*common, '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-unused-parameter',
        '-ffunction-sections', '-fdata-sections', str(ROOT/'native/at1_widescreen.cpp'),
        str(ROOT/'native/at1_fastboot.cpp'), str(ROOT/'native/at1_text_overlay.cpp'), str(ROOT/'native/at1_font_raster.cpp'), str(ROOT/'native/at1_ui_text.cpp'), str(ROOT/'native/at1_story_controls.cpp'),
        str(slices), str(main), '-Wl,--gc-sections', '-o', str(binary)], capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stderr
    actual = subprocess.run([str(binary), str(elf)], capture_output=True, text=True, timeout=30)
    assert actual.returncode == 0, actual.stderr
    assert 'PASS actual UI endpoint packets' in actual.stdout
