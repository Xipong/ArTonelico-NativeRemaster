"""Optional exact-retail differential for production Qmap entry owners."""
from pathlib import Path
import hashlib
import os
import re
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]
UNIT17_SHA = 'a45c3b39d4a3aef0d102bc0c763441f6d98a65f914a0147b7521bb05b469c599'


def test_qmap_local_corner_intake_matches_retail(tmp_path):
    elf = os.environ.get('AT1_ELF')
    units = os.environ.get('AT1_GENERATED')
    if not elf or not units:
        pytest.skip('requires exact retail AT1_ELF and raw AT1_GENERATED')
        return
    assert hashlib.sha256(Path(elf).read_bytes()).hexdigest() == (
        '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
    for unit, digest in {
        '0017': UNIT17_SHA,
        '0018': 'f2ccf6590ec6eee1fbdaeafbf409add7e93518990d2cc64007bc2558c4bc5def',
        '002C': '5ab82b5e3960fa302f0a616354a48c910ea43c8856fb85700cb2152246f67811',
    }.items():
        assert hashlib.sha256((Path(units) / f'unit_{unit}.cpp').read_bytes()).hexdigest() == digest, unit
    for name, unit, lo, hi, charge in (
        ('sprite', '0016', '0015BCB0', '0015BDC8', 70),
        ('quad', '0017', '0015C33C', '0015C4DC', 104),
    ):
        raw = (Path(units) / f'unit_{unit}.cpp').read_text()
        start, end = f'L_{lo}:\n', f'L_{hi}:\n'
        assert raw.count(start) == raw.count(end) == 1
        body = raw.split(start, 1)[1].split(end, 1)[0]
        assert body.endswith(f'    c.budget -= {charge};\n')
        assert not re.search(r'\b(?:goto|return)\b|prepare_source_corners', body)
        (tmp_path / f'retail_{name}_corner_source.inc').write_text(body)
    raw = (Path(units) / 'unit_0017.cpp').read_text()
    for name, lo, hi, charge in (
        ('compact_pair', '0015CAD0', '0015CC18', 82),
        ('compact_quad', '0015D848', '0015DA48', 78),
        ('compact_quad_resume', '0015D910', '0015DA48', 78),
        ('alpha_pair', '0015D184', '0015D2DC', 6),
    ):
        start, end = f'L_{lo}:\n', f'L_{hi}:\n'
        assert raw.count(start) == raw.count(end) == 1
        body = raw.split(start, 1)[1].split(end, 1)[0]
        assert body.endswith(f'    c.budget -= {charge};\n')
        body = body.replace('L_0015D910:\n', '')
        (tmp_path / f'retail_{name}_corner_source.inc').write_text(body)
    pair = raw.split('L_0015D0AC:\n',1)[1].split('L_0015D16C:\n',1)[0]
    assert pair == raw.split('L_0015D770:\n',1)[1].split('L_0015D830:\n',1)[0]
    (tmp_path / 'retail_compact_pair_packet.inc').write_text(pair)
    quad = raw.split('L_0015DF0C:\n',1)[1].split('L_0015E01C:\n',1)[0]
    (tmp_path / 'retail_compact_quad_packet.inc').write_text(quad)
    for unit, lo, ret, kind in (
        ('0017', '0015F428', '0015F4F4', 'record'),
        ('0018', '00161000', '00161080', 'list'),
        ('0018', '00161040', '00161080', 'resume'),
        ('0018', None, '00161314', 'selected'),
    ):
        raw = (Path(units) / f'unit_{unit}.cpp').read_text()
        start = f'L_{lo}:\n' if lo else (
            '    set32(c.r[15], c.r[16].w[0] + 16u);\n'
            '    ld128((c.r[15].w[0]) & ~15u, c.r[6]);\n'
            '    st128((c.r[19].w[0]) & ~15u, c.r[6]);\n')
        callback = f'    {{ c.r[31].sd[0] = static_cast<std::int32_t>(0x{ret}u);'
        assert raw.count(start) == raw.count(callback) == 1
        body = raw.split(start, 1)[1].split(callback, 1)[0]
        if not lo:
            body = start + body
        charge = {'record': 51, 'selected': 52}.get(kind, 16)
        assert body.endswith(f'    c.budget -= {charge};\n')
        body = body.replace('L_00161040:\n', '')
        assert not re.search(r'\b(?:goto|return)\b|field_.*_basis', body)
        (tmp_path / f'retail_qmap_{kind}_basis.inc').write_text(body)
    scene = (Path(units) / 'unit_002C.cpp').read_text()
    scene = scene.split('L_001B0218:\n',1)[1].split('L_001B02D8:\n',1)[0]
    call = '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001B02D8u);'
    assert scene.count(call)==1 and scene[:scene.index(call)].endswith('    c.budget -= 48;\n')
    (tmp_path/'retail_qmap_scene_basis.inc').write_text(scene[:scene.index(call)])
    retail = (Path(units) / 'unit_0017.cpp').read_text()
    start, end = 'L_0015C264:\n', 'L_0015C324:\n'
    assert retail.count(start) == retail.count(end) == 1
    emitter = retail.split(start, 1)[1].split(end, 1)[0]
    assert emitter.endswith('    c.budget -= 48;\n')
    (tmp_path / 'retail_sprite_packet.inc').write_text(emitter)
    start, end = 'L_0015C9A8:\n', 'L_0015CAB8:\n'
    assert retail.count(start) == retail.count(end) == 1
    emitter = retail.split(start, 1)[1].split(end, 1)[0]
    assert emitter.endswith('    c.budget -= 68;\n')
    (tmp_path / 'retail_quad_packet.inc').write_text(emitter)
    raw = (Path(units) / 'unit_0018.cpp').read_text()
    start, end = 'L_00161470:\n', 'L_00161548:\n'
    assert raw.count(start) == raw.count(end) == 1
    quad = raw.split(start, 1)[1].split(end, 1)[0]
    delay = 'if (t) { goto L_0016180C; }'
    assert quad.count(delay) == 1
    quad = quad.replace(delay, 'if (t) return;')
    (tmp_path / 'retail_asset_quad.inc').write_text(quad)
    start, end = 'L_00161708:\n', 'L_0016180C:\n'
    assert raw.count(start) == raw.count(end) == 1
    compact = raw.split(start, 1)[1].split(end, 1)[0]
    assert compact.endswith('    c.budget -= 65;\n')
    assert not re.search(r'\b(?:goto|return)\b|author_local_', compact)
    (tmp_path / 'retail_asset_compact_quad.inc').write_text(compact)
    pair, resume, end = 'L_00161628:\n', 'L_001616D0:\n', 'L_00161708:\n'
    assert raw.count(pair) == raw.count(resume) == raw.count(end) == 1
    plain = raw.split('L_00161548:\n', 1)[1].split(pair, 1)[0]
    assert plain.count(delay) == 1 and '    c.budget -= 56;\n' in plain
    (tmp_path / 'retail_asset_plain_pair.inc').write_text(plain.replace(delay, 'if (t) return;'))
    prefix, suffix = raw.split(pair, 1)[1].split(end, 1)[0].split(resume, 1)
    assert 'unit_0081(c, 203u,' in prefix.splitlines()[-1]
    (tmp_path / 'retail_asset_compact_pair.inc').write_text(prefix[:prefix.rindex('    {')])
    (tmp_path / 'retail_asset_compact_pair_finish.inc').write_text(suffix.replace(delay, 'if (t) return;'))
    init = (Path(units) / 'unit_0081.cpp').read_text()
    start, end = 'L_00305E94:\n', 'L_00305EC4:\n'
    assert init.count(start) == init.count(end) == 1
    (tmp_path / 'retail_asset_pair_init.inc').write_text(init.split(start, 1)[1].split(end, 1)[0])
    sprite, sprite_finish, end = 'L_001613C0:\n', 'L_00161400:\n', 'L_00161470:\n'
    assert raw.count(sprite) == raw.count(sprite_finish) == raw.count(end) == 1
    prefix, suffix = raw.split(sprite, 1)[1].split(end, 1)[0].split(sprite_finish, 1)
    assert prefix.endswith('    c.budget -= 16;\n') and suffix.count(delay) == 1
    (tmp_path / 'retail_asset_sprite.inc').write_text(prefix)
    (tmp_path / 'retail_asset_sprite_finish.inc').write_text(suffix.replace(delay, 'if (t) return;'))
    field = (Path(units) / 'unit_0026.cpp').read_text()
    start, end = 'L_00199650:\n', 'L_00199754:\n'
    assert field.count(start) == field.count(end) == 1
    camera = field.split(start, 1)[1].split(end, 1)[0]
    assert camera.endswith('    c.budget -= 65;\n')
    (tmp_path / 'retail_field_world_camera.inc').write_text(camera)
    start, end = 'L_0015F5C4:\n', 'L_0015F63C:\n'
    assert retail.count(start) == retail.count(end) == 1
    bounds = retail.split(start, 1)[1].split(end, 1)[0]
    assert bounds.count('L_0015F634:\n') == 1
    (tmp_path / 'retail_qmap_local_bounds.inc').write_text(bounds)
    start, end = 'L_0015F63C:\n', 'L_0015F730:\n'
    assert retail.count(start) == retail.count(end) == 1
    body = start + retail.split(start, 1)[1].split(end, 1)[0]
    assert body.count('unit_0017(c,') == 2
    (tmp_path / 'retail_qmap_local_list.inc').write_text(body.replace('unit_0017(c,', 'local_list_callback(c,'))
    registry = (Path(units) / 'unit_002C.cpp').read_text()
    for name, first, last, epilogue in (
        ('member', '001B0090', '001B00C4',
         'return RegistryMember::candidate;\n'
         'L_001B02EC:return RegistryMember::skip;\n'
         'L_001B02FC:return RegistryMember::end;\n'),
        ('bounds', '001B0138', '001B0194', 'L_001B0194:return false;\nL_001B01A4:return true;\n'),
    ):
        lo, hi = f'L_{first}:\n', f'L_{last}:\n'
        assert registry.count(lo) == registry.count(hi) == 1
        body = registry.split(lo, 1)[1].split(hi, 1)[0]
        (tmp_path / f'retail_field_registry_{name}.inc').write_text(body+epilogue)
    start, end = 'L_0015C4DC:\n', 'L_0015C56C:\n'
    assert retail.count(start) == retail.count(end) == 1
    projection = start + retail.split(start, 1)[1].split(end, 1)[0]
    assert projection.count('return;') == 1
    projection = projection.replace('return;', 'return false;')
    (tmp_path / 'retail_qmap_quad_projection.inc').write_text(projection+'L_0015C56C: return true;\n')
    compiler = shlex.split(os.environ.get('CXX') or 'clang++')
    include = ROOT / 'upstream/runtime/runtime/include'
    exe = tmp_path / 'qmap-corner-source'
    subprocess.run([*compiler, '-std=c++20', '-O2', '-mavx2',
                    '-Wall', '-Wextra', '-Werror', f'-I{include}', '-I'+str(ROOT/'native'), f'-I{tmp_path}',
                    ROOT / 'tests/rendering/geometry/qmap_corner_source_cpu.cpp', '-o', exe],
                   check=True, timeout=90)
    result = subprocess.run([exe], text=True, capture_output=True, timeout=25)
    assert result.returncode == 0, result.stdout + result.stderr
    assert '8192 exact quad projector' in result.stdout
    assert '8192 exact field registry' in result.stdout
    assert '8192 exact local roster' in result.stdout
    assert '8192 exact local list bounds' in result.stdout
    assert '8192 exact CPU, guest frame and watched store traces' in result.stdout
    assert '4096 exact camera' in result.stdout
    assert '16384 exact' in result.stdout
    assert 'compact corner intake: 16384 exact' in result.stdout
    assert 'compact emitters: 8192 exact' in result.stdout
    assert 'sprite emitter: 4096 exact packet' in result.stdout
    assert 'quad emitter: 4096 exact packet' in result.stdout
    assert 'kind0 author: 8192 exact asset' in result.stdout
    assert 'kind1 author: 8192 exact asset' in result.stdout
    assert 'kind2 author: 8192 exact asset' in result.stdout
    assert 'kind3 author: 8192 exact asset' in result.stdout
    assert 'kind4 author: 8192 exact asset' in result.stdout
    assert '20480 exact CPU/VU states' in result.stdout
    assert 'Qmap shared matrix: exact retail warm/cold' in result.stdout


def test_qmap_compact_projectors_match_retail(tmp_path):
    elf,units=os.environ.get('AT1_ELF'),os.environ.get('AT1_GENERATED')
    if not elf or not units:
        pytest.skip('requires exact retail AT1_ELF and raw AT1_GENERATED')
    assert hashlib.sha256(Path(elf).read_bytes()).hexdigest() == (
        '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
    raw=(Path(units)/'unit_0017.cpp').read_text()
    assert hashlib.sha256(raw.encode()).hexdigest() == UNIT17_SHA
    for kind,begin,end,clip in ((2,0x15cc18,0x15cca8,0x15cdd4),
                              (3,0x15da48,0x15dad8,0x15dc14),
                              (4,0x15d2dc,0x15d36c,0x15d498)):
        a,b=f'L_{begin:08X}:\n',f'L_{end:08X}:\n'
        projection=raw[raw.index(a):raw.index(b)]+b+'    return;\n'
        (tmp_path/f'retail_qmap_kind{kind}_project.inc').write_text(projection)
        a=f'L_{clip:08X}:\n'
        start=raw.index(a)
        if kind==4:
            body=raw[start:raw.index('L_0015D510:\n',start)]+'L_0015D514:\n'
        else:
            gate='    c.budget -= 2;\n    if (c.r[11].d[0] == 0ull)'
            body=raw[start:raw.index(gate,start)]
        (tmp_path/f'retail_qmap_kind{kind}_clip.inc').write_text(body+'    return;\n')
    compiler=shlex.split(os.environ.get('CXX') or 'clang++')
    include=ROOT/'upstream/runtime/runtime/include'
    exe=tmp_path/'qmap-compact-projection'
    subprocess.run([*compiler,'-std=c++20','-O2','-mavx2','-ffp-contract=off',
                    '-Wall','-Wextra','-Werror',f'-I{include}', '-I'+str(ROOT/'native'),f'-I{tmp_path}',
                    ROOT/'tests/rendering/geometry/qmap_compact_projection_cpu.cpp','-o',exe],check=True,timeout=90)
    result=subprocess.run([exe],capture_output=True,text=True,timeout=25)
    assert result.returncode==0,result.stdout+result.stderr
    assert '24576 exact projection/clip states' in result.stdout
