"""Exact retail Qmap writer -> production DMA/GIF/GS kicks (Linux, no game)."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import hashlib
import os
import re
import subprocess

import pytest
from rendering.effects.test_battle_hse_gif import source
from rendering.presentation.test_gpu_present_ack import scope
from test_native_battle_pointer import part, wrap
from test_native_packet_transport import ROOT, RT


@pytest.mark.parametrize('unused', [None])
def test_qmap_atlas_writer(tmp_path, unused):
    private = ROOT.parents[1] / 'builds/ArTonelicoNative/private'
    raw = Path(os.getenv('AT1_QMAP_AOT', os.getenv('AT1_GENERATED',
               str(private/'generated/retail-2f0a3fe2-text-ascii'))))
    elf = Path(os.getenv('AT1_QMAP_ELF', os.getenv('AT1_ELF', str(ROOT/'game-data/boot.elf'))))
    if not (raw/'unit_0017.cpp').is_file() or not elf.is_file():
        pytest.skip('exact retail ELF and raw AOT unavailable')
    sys.path.insert(0,str(ROOT/'tools'))
    import resource_profile as profile
    from instrument_scene_units import QMAP_SIDE_GATES, instrument_qmap_atlas
    import instrument_texture_label_units as labels
    retail = elf.read_bytes()
    image = profile.validate_elf(retail, profile.load_profile())
    old = (raw/'unit_0017.cpp').read_text()
    new = instrument_qmap_atlas(old,image)
    assert 'before_material_upload' not in new
    assert new.count('ps2::at1_qmap_atlas::emit_quad_packet(c);') == 1
    assert new.count('ps2::at1_qmap_atlas::written_quad(c);') == 1
    assert new.count('ps2::at1_qmap_atlas::written_rect(c);') == 1
    assert new.count(QMAP_SIDE_GATES[11].replace('c.r[11].d[0] == 0ull)',
        'ps2::at1_qmap_atlas::reject_quad_horizontal(c, ps2::g_options.widescreen))')) == 1
    assert new.count('reject_sprite_horizontal(c, ps2::g_options.widescreen)') == 1
    assert new.count('ps2::at1_qmap_atlas::written_quad<3>(c);') == 1
    for kind in (2,4):
        assert new.count(f'ps2::at1_qmap_atlas::written_rect<{kind}>(c);') == 1
    assert 'route_side(c,' not in new
    with pytest.raises(ValueError, match='Qmap atlas AOT/ELF drift'):
        instrument_qmap_atlas(old.replace('c.budget -= 68;\nL_0015CAB8:', 'c.budget -= 69;\nL_0015CAB8:', 1),image)
    with pytest.raises(ValueError, match='Qmap atlas AOT/ELF drift at 0015C000'):
        instrument_qmap_atlas(old.replace('L_0015C000:\n    c.budget -= 2;', 'L_0015C000:\n    c.budget -= 3;', 1),image)
    writer = part(new,0x15c33c,0x15cad0)
    writer = re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)', r'test_callee(c,0x\1,\2)',writer)
    cpu = source().rsplit('\nint main(',1)[0]
    cpu = cpu.replace('if((s.prim&7u)!=4 || needed!=3)return;\n    Triangle t;',
                      '''if(!((s.prim&7u)==4 && needed==3) && !((s.prim&7u)==6 && needed==2))return;
    if (const auto q=atlas_dma::quad_kick::match(s,vertices,needed)) quad_endpoints.push_back(*q);
    Triangle t{};''')
    cpu = cpu.replace('std::vector<Triangle> triangles;',
                      'std::vector<Triangle> triangles;\nstd::vector<atlas_dma::quad_kick::Endpoint> quad_endpoints;')
    # Execute the production render/VU queue arms; queue pumping remains under
    # test control as in the existing actual GS assembly fixture.
    gs = (RT/'src/gs/gs.cpp').read_text()
    system = (RT/'src/system.cpp').read_text()
    for kind in ('kGifAtlas',):
        case_vu = scope(system, f'case gs::queue::{kind}: {{').split('{',1)[1].rsplit('}',1)[0].rsplit('break;',1)[0]
        case_render = scope(gs, f'case queue::{kind}: {{').split('{',1)[1].rsplit('}',1)[0].rsplit('break;',1)[0]
        cpu = cpu.replace('else if(item.type==ps2::gs::queue::kGifScene)',
                          f'else if(item.type==ps2::gs::queue::{kind}){{ using namespace ps2; '
                          'const ps2::gs::queue::Header h{item.type,unsigned(item.bytes.size()),item.arg0,item.arg1};'
                          'const auto *payload=item.bytes.data();if(vu){'+case_vu+'}else{'+case_render+'}}'
                          'else if(item.type==ps2::gs::queue::kGifScene)')
    fixture_path = Path(__file__).with_name('qmap_atlas_transport.inc')
    original_fixture = fixture_path.read_text()
    main_line = original_fixture[:original_fixture.index('int main(')].count('\n')+1
    fixture = original_fixture.replace('// ACTUAL WRITER',wrap('writer',writer))
    fixture = fixture.replace('// ACTUAL ORIGINAL WRITER',wrap('writer_original',re.sub(
        r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'test_callee(c,0x\1,\2)',part(old,0x15c33c,0x15cad0))))
    for suffix, text in (('original', old), ('native', new)):
        compact = part(text,0x15d848,0x15e034)
        compact = re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)', r'test_callee(c,0x\1,\2)',compact)
        fixture=fixture.replace(f'// compact_camera_{suffix}',wrap(f'compact_camera_{suffix}',
            'if(entry==57u)goto L_0015D910;\n'+compact))
    for name, text in (('sprite_original', old), ('sprite_wide', new)):
        sprite = re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)', r'test_callee(c,0x\1,\2)',
                        part(text,0x15c000,0x15c33c))
        fixture = fixture.replace(f'// {name}', wrap(name,'if(entry==14u)goto L_0015C324;\n'+sprite))
    # The full-precision rectangle crosses the real AOT unit boundary.
    # Execute both halves, excluding only the read-only Q38 telemetry hooks.
    from instrument_widescreen_units import Q38_STEPS, q38_transform, q38_step_call
    transformed, _ = q38_transform({name: (raw/name).read_bytes() for name in Q38_STEPS})
    sprite_unit = 'unit_0016.cpp'
    for suffix, text, target in (
        ('original', (raw/sprite_unit).read_text(), 'sprite_original'),
        ('native', transformed[sprite_unit].decode(), 'sprite_wide'),
    ):
        rect = text.split('L_0015BCB0:\n',1)[1].rsplit('\n}',2)[0]
        for _, step in Q38_STEPS[sprite_unit]:
            rect = rect.replace(q38_step_call(step), '')
            rect = rect.replace(q38_step_call(step).strip(), '')
        rect = rect.replace('[[clang::musttail]] return unit_0017(c, 1u, depth);',
                            f'return {target}(c, 1u, depth);')
        rect = rect.replace('[[clang::musttail]] return unit_0017(c, 14u, depth);',
                            f'return {target}(c, 14u, depth);')
        assert 'unit_0017(' not in rect and '.observe_q38(' not in rect
        name = f'camera_rect_0_{suffix}'
        fixture = fixture.replace(f'// {name}',wrap(name,rect))
    for kind, begin, end in ((2,0x15cad0,0x15d184),(4,0x15d184,0x15d848)):
        for suffix, text in (('original',old),('native',new)):
            rect = part(text,begin,end)
            rect = re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'test_callee(c,0x\1,\2)',rect)
            name = f'camera_rect_{kind}_{suffix}'
            fixture = fixture.replace(f'// {name}',wrap(name,rect))
    # Enter after the real compact sprite projection/flag accumulator to
    # compare the same stock-rejected source values in both packet writers.
    for kind, before_original, before_wide, end in (
        (2,'L_0015CE40:','L_0015CDD4:','L_0015D184:'),
        (4,'L_0015D514:','L_0015D514:','L_0015D848:'),
    ):
        for suffix, text in (('original', old), ('wide', new)):
            begin = before_original if suffix=='original' else before_wide
            compact = text.split(begin, 1)[1].split(end, 1)[0]
            gate = '    if (' + ('c.r[11].d[0] == 0ull)' if suffix=='original' else
                f'ps2::at1_qmap_atlas::reject_sprite_horizontal<{kind}>(c, ps2::g_options.widescreen))')
            start = compact.index(gate) - (len('    c.budget -= 2;\n') if suffix=='original' else 0)
            compact = re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)', r'test_callee(c,0x\1,\2)',
                             compact[start:])
            name=f'compact_sprite_{kind}_{suffix}'
            fixture = fixture.replace(f'// {name}',wrap(name,compact))
    for suffix, text in (('original', old), ('wide', new)):
        compact = text.split('L_0015DC14:',1)[1].split('L_0015E034:',1)[0]
        gate = '    if (' + ('c.r[11].d[0] == 0ull)' if suffix=='original' else
            'ps2::at1_qmap_atlas::reject_compact_quad_horizontal(c, ps2::g_options.widescreen))')
        start = compact.index(gate) - (len('    c.budget -= 2;\n') if suffix=='original' else 0)
        compact = re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)', r'test_callee(c,0x\1,\2)',
                         compact[start:])
        name=f'compact_quad_{suffix}'
        fixture=fixture.replace(f'// {name}',wrap(name,compact))
    # Run the exact consumer aperture predicate as well as the actual
    # GIF/GS assembly. Only supply the active output and framebuffer view.
    hwdraw=(RT/'src/gs/gpu/hwdraw.cpp').read_text()
    aperture = ('namespace wide_consumer {\n'
                'struct Chart { bool on=true,widescreen=true; unsigned width=1920,height=1080,'
                'logical_w=640,logical_h=448;float x_scale=.75f; };\n'
                'namespace live { Chart SC,scene_output; }\nusing namespace live;\n'
                'float f(std::uint32_t x) {return std::bit_cast<float>(x); }\n' +
                '\n'.join(scope(hwdraw, finder) for finder in (
                    'float scene_project_x(', 'bool scene_full_x_scissor(', 'bool scene_unclipped_visible(')) +
                '\n}\n')
    fixture=fixture.replace('// ACTUAL WIDE CONSUMER',aperture)
    flush_original = (raw/'unit_0001.cpp').read_text()
    production_flush = labels.instrument_flush(flush_original)
    assert labels.inverse_flush(production_flush) == flush_original
    assert 'at1_qmap_atlas::finish_empty' not in production_flush
    flush_native = production_flush
    flushes = ''
    routes = ((0x106a0c,0x106a98,(0x106a0c,0x106a38,0x106a44,0x106a4c,0x106a90)),
              (0x106b6c,0x106c68,(0x106b6c,0x106b98,0x106ba4,0x106bac,0x106bf0,0x106c14,0x106c20)))
    for route,(begin,end,entries) in enumerate(routes):
        for name,text in (('original',flush_original),('native',flush_native)):
            body = part(text,begin,end)
            body = re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'test_callee(c,0x\1,\2)',body)
            dispatch = 'switch(entry){'+''.join(f'case 0x{pc:x}:goto L_{pc:08X};' for pc in entries)+'default:throw std::runtime_error("flush entry");}\n'
            flushes += wrap(f'flush_{name}_{route}',dispatch+body,'return;\n')
    fixture = fixture.replace('// ACTUAL EMPTY FLUSHES',flushes)
    # The real Qmap caller first runs 159e0c. Its cached type-50/51 branch
    # need not write a state tag, so zero stock QW is a reachable source state.
    setup_unit = (raw/'unit_0016.cpp').read_text()
    setup = part(setup_unit,0x159e0c,0x159fb4)
    assert hashlib.sha256(setup.encode()).hexdigest() == '59e9645832aec58ed9db5cfcaa5dac636c2e92c27e4b32057d1af5e76f9c1b9f'
    setup_labels = set(re.findall(r'^(L_[0-9A-F]+):',setup,re.M))
    setup_entries = [(entry,label) for entry,label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);',setup_unit)
                     if label in setup_labels]
    setup_dispatch = 'dispatch_entry:switch(entry){'+''.join(f'case {entry}u:goto {label};' for entry,label in setup_entries)+'default:throw std::runtime_error("setup entry");}\n'
    setup = re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'test_callee(c,0x\1,\2)',setup)
    setup_table = re.search(r'const std::uint16_t entries_0016\[4096\] = \{.*?\n\};',setup_unit,re.S)
    assert setup_table
    fixture = fixture.replace('// ACTUAL CACHED SETUP',setup_table.group()+'\n'+wrap('cached_setup',setup_dispatch+setup))
    payload = tmp_path/'source.bin'
    payload.write_bytes(image.read(0x992c78,32) + image.read(0x4f56e0,20) + image.read(0x4f4ffc,20) + image.read(0x992a80,48)
                        + image.read(0x992cd8,32) + image.read(0x992c58,32) + image.read(0x562740,16) + image.read(0x561ac0,20)
                        + image.read(0x992c98,32) + image.read(0x992cb8,32))
    unit = tmp_path/'qmap.cpp'
    fixture = fixture.replace('\nint main(', f'\n#line {main_line} "{fixture_path}"\nint main(', 1)
    unit.write_text(cpu+'\n'+fixture)
    exe = tmp_path/'qmap'
    subprocess.run([os.environ.get('CXX','clang++'),'-std=c++20','-DPS2_GPU','-O1','-g',
                    '-fsanitize=undefined','-fno-sanitize-recover=all',
                    '-I'+str(RT/'include'),'-I'+str(RT/'src'),'-I'+str(RT/'src/gs'),'-I'+str(ROOT/'native'),
                    str(unit),'-o',str(exe)],check=True,timeout=120)
    subprocess.run([str(exe),str(payload)],check=True,timeout=45)


def test_qmap_lifetime_lease_hints(tmp_path):
    exe = tmp_path/'qmap-lease-hints'
    subprocess.run([os.environ.get('CXX','clang++'),'-std=c++20','-O2','-Wall','-Wextra','-Werror',
                    '-I'+str(RT/'include'),str(Path(__file__).with_name('qmap_lease_hints_cpu.cpp')),
                    '-o',str(exe)],check=True,timeout=45)
    subprocess.run([str(exe)],check=True,timeout=15)
