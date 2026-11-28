"""Complete retail producer composition -> bounded original AOT -> real GIF/GS."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import os
import re
import shlex
import subprocess

from test_instrumentation_composition import composed  # noqa: F401
from test_native_scene_side_clip import ROOT, RT, body
from test_pc_scene_sprite_owner import scope


def compile_slice(source, number, ranges, *, name=None, stop=None, cases=''):
    # Preserve each real fallthrough or trap exactly there. The final scene
    # handoff is the only deliberate stop (floor belongs to another test).
    code = ''
    for lo, hi in ranges:
        code += body(source, lo, hi)
        if stop == hi:
            code += f'L_{hi:08X}: goto L_001DDCD4;\n'
        else:
            code += 'unexpected();\n'
    labels = set(re.findall(r'^(L_[0-9A-F]+):', code, re.M))
    for label in set(re.findall(r'goto (L_[0-9A-F]+);', code)) - labels:
        code += f'{label}: unexpected();\n'
    entries = re.findall(r'^    (case \d+u: goto (L_[0-9A-F]+);)$', source, re.M)
    switches = '\n'.join(case for case, label in entries if label in labels)
    return (f'void {name or "unit_"+number}(Cpu &c, unsigned entry, unsigned depth) {{\n'
            'dispatch_entry: switch (entry) {\n'+switches+cases+'default: unexpected(); }\n'+code+'}\n')


def test_real_decor_quad_packets(composed, tmp_path):
    modules, receipts, stages, report = composed
    wide = modules['widescreen']
    assert receipts['widescreen']['hooks']['001573E8']['units'] == wide.DECOR_QUAD_UNITS
    raw, final = stages['raw'], stages['texture_label']
    src = lambda root, n: (root / f'unit_{n}.cpp').read_text()
    retail, player = src(raw,'0015'), src(final,'0015')
    old = body(retail, 0x157394, 0x157614)
    assert body(player, 0x157394, 0x157614).replace(
        wide.DECOR_QUAD_ADMISSION, 'c.r[2].d[0] != 0ull').replace(wide.BACKDROP_TAG_SOURCE, 'c.r[15]').replace(
        wide.field_fan_call(0x157394), '') == old
    assert body(player, 0x157394, 0x157614).count(wide.DECOR_QUAD_ADMISSION) == 1
    # Test-only override at the real completed projector seam, never part of PLAYER.
    probe = 'L_001573E8:\n'
    assert player.count(probe) == 1
    player = player.replace(probe, probe + '    decor_branch_probe(c);\n', 1)
    selector = src(final, '0016')
    entries = re.search(r'const std::uint16_t entries_0016\[4096\] = \{.*?\n\};', selector, re.S)
    callback = re.search(r'^    case (\d+u): goto L_0015AAF8;$', selector, re.M)
    assert entries and callback
    hwdraw = (RT/'src/gs/gpu/hwdraw.cpp').read_text()
    helpers = []
    for signature in ('float f(std::uint32_t u)', 'float scene_project_x(',
                      'bool scene_full_x_scissor(', 'bool scene_unclipped_visible('):
        helpers.append(scope(hwdraw,signature))
    (tmp_path/'decor_scene_visibility.inc').write_text(
        '#include "at1_camera_projection.hpp"\n#include "at1_scene_visibility.hpp"\n'
        'namespace scene_witness {\n'+helpers[0]+'\nnamespace live {\n'
        'namespace at1_scene_visibility = ps2::at1_scene_visibility;\n'
        'struct View { bool on=true; unsigned logical_w=64; float x_scale=1.f; }; View SC;\n'
        +scope(hwdraw,'struct SceneOutput {')+' scene_output;\n'
        +'\n'.join(helpers[1:3])+'\n}\n'+helpers[3]+'\n}\n')
    selector = selector.replace('unit_0015(c, 208u, depth + 1u)', 'unit_0015(c, use_original?0x10000u:208u, depth + 1u)')
    selector = selector.replace('unit_0015(c, 216u, depth + 1u)', 'unit_0015(c, use_original?0x10001u:216u, depth + 1u)')
    (tmp_path/'native_decor_aot.inc').write_text(
        entries[0]+f'\nconstexpr unsigned decor_callback_entry={callback[1]};\n'+''.join([
        compile_slice(player, '0015', [(0x157394, 0x157960)], cases=('case 0x10000: return original_unit_0015(c,208u,depth);'
                                                                   'case 0x10001: return original_unit_0015(c,216u,depth);')),
        compile_slice(retail, '0015', [(0x157394, 0x157960)], name='original_unit_0015'),
        compile_slice(selector, '0016', [
            (0x15873c,0x15884c), (0x159e0c,0x159fb4), (0x15aaa8,0x15ac68),
            (0x15b480,0x15b550), (0x15b550,0x15b730), (0x15bb44,0x15bb90)]),
        compile_slice(src(final, '0037'), '0037', [(0x1dd750,0x1ddb68),(0x1ddcd4,0x1ddd04)], stop=0x1ddb68),
        compile_slice(src(raw,'0003'), '0003', [(0x10d908,0x10d980),(0x10e194,0x10e264)],
                      cases=('case 227u: case 229u: case 231u: case 233u: return stage_state_setup(c);'
                             'case 92u: case 108u: return resolve_material(c,entry);')),
        compile_slice(src(raw,'0001'), '0001', [(0x10694c,0x106a0c)]),
    ]))
    bin = tmp_path/'decor-quad'
    cxx = shlex.split(os.environ.get('AT1_VISIBILITY_CXX', os.environ.get('CXX', 'g++')))
    subprocess.run([*cxx,'-std=c++20','-mavx2','-O1','-g','-DPS2_GPU',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                    '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
                    *['-I'+str(x) for x in (tmp_path,RT/'include',RT/'src',ROOT/'native')],
                    str(ROOT/'tests/rendering/geometry/native_decor_quad.cpp'),str(ROOT/'native/at1_widescreen.cpp'),
                    str(RT/'src/gs/gif.cpp'),str(RT/'src/gs/gs.cpp'),'-o',str(bin)],check=True,timeout=120)
    subprocess.run([str(bin),report['elf']],check=True,timeout=30,
                   env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
