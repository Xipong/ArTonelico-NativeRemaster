"""Private original projector and packet writers; no embedded retail code."""
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]


def test_original_actor_visibility_and_packets(tmp_path):
    generated = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not generated or not elf.is_file():
        pytest.skip('exact original AT1_ELF and raw AT1_GENERATED required')
    sys.path.insert(0, str(ROOT / 'tools'))
    import instrument_widescreen_units as wide
    import instrument_scene_units as scene
    import instrument_texture_residency_units as residency
    import instrument_authored_effect_units as effects
    import instrument_hse_transform as hse_transform
    import instrument_hse_pose as hse_pose
    data = elf.read_bytes()
    assert len(data) == wide.ELF_SIZE and hashlib.sha256(data).hexdigest() == wide.ELF_SHA256
    raw = {n: (Path(generated) / n).read_text() for n in wide.VISIBILITY_UNITS}
    modified = {n: wide.visibility_transform(s, n) for n, s in raw.items()}
    motion = {n: scene.instrument_sprite_capture(s, n) for n, s in modified.items()}
    for owner, source in raw.items():
        assert wide.visibility_original(modified[owner], owner) == source
        with pytest.raises(ValueError):
            wide.visibility_transform(modified[owner], owner)
        for change in (modified[owner].replace('!ps2::at1_widescreen::session().native_sprite_visible(', 'ps2::at1_widescreen::session().native_sprite_visible(', 1),
                       modified[owner].replace('native_sprite_visible(c,', 'native_sprite_visible(c /*drift*/,', 1),
                       modified[owner].replace('c.budget -=', 'c.budget +=', 1)):
            with pytest.raises(ValueError):
                wide.visibility_original(change, owner)
        assert scene.inverse_sprite_capture(motion[owner]) == modified[owner]
        effects.authenticate_projected_hse(owner, motion[owner])
    entries = {}
    for owner, source in raw.items():
        unit = owner[5:9]
        entries.update({(unit, int(i)): label for i, label in
                        re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', source)})
    projector = raw['unit_000A.cpp'].split('L_00128F2C:\n', 1)[1].split('L_0012903C:\n', 1)[0]
    output = 'namespace original_projector { using namespace ps2; void run(Cpu &c) {\n' + projector + '} }\n'
    raw_scale=raw['unit_0009.cpp'].split('L_00127ABC:\n',1)[1]
    raw_scale=hse_transform.SCALE_START+raw_scale.split(hse_transform.SCALE_START,1)[1].split('L_00127BE8:\n',1)[0]
    identity=effects.body((Path(generated)/'unit_0090.cpp').read_text(),0x341f68,0x341f90)
    raw_scale=re.sub(r'if \(depth < kMaxDepth\) unit_0090\(c, 165u, depth \+ 1u\); else \{ c.pc = 0x00341F68u; return; \}',
                     'identity(c);',raw_scale)
    output+=('namespace original_hse_transform { using namespace ps2; static void identity(Cpu &c) {\n'+identity+
             '} void run(Cpu &c) {\n'+raw_scale+'\nL_00127BE8: return; } }\n')
    field_unit='unit_002D.cpp'
    raw_field=(Path(generated)/field_unit).read_text()
    from game_source_bindings import ElfImage
    _, update_begin, update_end, _, update_elf = scene.ACTOR_UPDATE_SPAN
    assert hashlib.sha256(ElfImage(data).read(update_begin, update_end-update_begin)).hexdigest()==update_elf
    updated_field=scene.instrument_actor_update(raw_field)
    for changed in (updated_field, raw_field.replace('L_001B43EC:\n','L_001B43EC:\n    c.budget -= 1;\n')):
        with pytest.raises(ValueError,match='actor simulation update source drift'):
            scene.instrument_actor_update(changed)
    for name,text in (('original_actor_update',raw_field),('native_actor_update',updated_field)):
        tick=scene.block(text,update_begin,update_end)
        tick=re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                    r'ps2::observe_actor_update(c, \1);',tick)
        output+='namespace '+name+' { using namespace ps2; void run(Cpu &c) {\n'+tick+'} }\n'
    native_field=hse_transform.instrument_unit(field_unit,raw_field)
    copy_128=effects.body((Path(generated)/'unit_0090.cpp').read_text(),0x341ef0,0x341f00)
    for name,text in (('original_field_billboard',raw_field),('native_field_billboard',native_field)):
        field=hse_pose.scope(text,0x1b5034,0x1b52c0)
        field=re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                     r'boundary(c, \1);',field)
        output+=('namespace '+name+' { using namespace ps2;\nvoid copy_position(Cpu &c) {\n'+copy_128+
                 '} void boundary(Cpu &c,unsigned pc) {\n'
                 'if(pc==0x341ef0)copy_position(c);\n'
                 'else if(pc==0x341f68)original_hse_transform::identity(c);\n'
                 'else ps2::observe_field_turn(c,pc);\n}\n'
                 'void run(Cpu &c) {\n'+field+'} }\n')
    with pytest.raises(ValueError,match='HSE transform source body drift'):
        hse_transform.instrument_unit(field_unit,raw_field.replace('L_001B5034:\n','L_001B5034:\n    // drift\n'))
    for unit,(entry,stop,_,_,_,source,_) in hse_transform.PRIVATE_PRODUCERS.items():
        original=(Path(generated)/unit).read_text()
        native=hse_transform.instrument_unit(unit,original)
        for variant,text in (('original',original),('native',native)):
            body=hse_pose.scope(text,entry,stop)
            body=re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                        r'boundary(c, \1);',body)
            output+=(f'namespace {variant}_{source} {{ using namespace ps2;\n'
                     'void boundary(Cpu &c,unsigned pc) {\n'
                     'if(pc==0x341f68)original_hse_transform::identity(c);\n'
                     'else observe_private_billboard_turn(c,pc);\n}\n'
                     'void run(Cpu &c) {\n'+body+'} }\n')
        with pytest.raises(ValueError,match='HSE transform source body drift'):
            hse_transform.instrument_unit(unit,original.replace(f'L_{entry:08X}:\n',f'L_{entry:08X}:\n    // drift\n'))
    battle_unit='unit_0036.cpp'
    pc,first,last,witness,_=hse_transform.SHARED_PRODUCERS[battle_unit][0]
    battle_source=(Path(generated)/battle_unit).read_text()
    start=battle_source.index(first,battle_source.index(f'\nL_{pc:08X}:\n'))
    battle_basis=battle_source[start:battle_source.index(last,start)]
    assert hashlib.sha256(battle_basis.encode()).hexdigest()==witness
    output+=('namespace original_hse_basis { using namespace ps2; void publish(Cpu &c) {\n'+battle_basis+'} }\n')
    sys.path[:0]=[str(ROOT/'tests'),str(ROOT/'tests/rendering/effects')]
    from test_effect_projected_hse import retail_trig_slices
    pose=hse_pose.scope(raw['unit_0009.cpp'],0x127ca4,0x127e40)
    pose+=hse_pose.scope(raw['unit_000A.cpp'],0x128080,0x128144)
    pose+=hse_pose.scope(raw['unit_000A.cpp'],0x12832c,0x1284f8)
    pose=re.sub(r'\[\[clang::musttail\]\] return unit_000A\(c, (\d+)u, depth\);',
                lambda m: 'goto '+entries['000A',int(m[1])]+';',pose)
    pose=re.sub(r'if \(depth < kMaxDepth\) unit_000A\(c, 54u, depth \+ 1u\); else \{ c.pc = 0x00128F2Cu; return; \} '
                r'if \(c.pc != 0x[0-9A-F]+u\) \[\[unlikely\]\] return;',
                'c.pc=c.r[31].w[0]; return;',pose)
    output+=('namespace original_pose { using namespace ps2; constexpr unsigned kMaxDepth=192;\n'+
             retail_trig_slices(generated)+'void run(Cpu &c,unsigned depth=0) {\n'+pose+
             '\nL_00128724: c.pc=0; return; } }\n')
    authored = {n: effects.graph_unit(n, text) for n, text in motion.items()}
    authored = {n: hse_transform.instrument_unit(n,text) for n,text in authored.items()}
    warm = {name: residency.instrument_unit(name, text, data) for name, text in motion.items()}
    authored = {name: hse_pose.instrument_unit(name,text) for name,text in authored.items()}
    motion = {name: hse_pose.instrument_unit(name,hse_transform.instrument_unit(name,text)) for name,text in motion.items()}
    warm = {name: hse_pose.instrument_unit(name,hse_transform.instrument_unit(name,text)) for name,text in warm.items()}
    for name, texts in (('original_actor', raw), ('native_actor', modified), ('motion_actor', motion),
                        ('resident_effect', authored), ('warm_actor', warm)):
        motion_owner = name in ('motion_actor', 'resident_effect', 'warm_actor')
        entry = 'L_00127CA4' if motion_owner else 'L_00127E40'
        first = texts['unit_0009.cpp'].split(entry + ':\n', 1)[1]
        tail = '    [[clang::musttail]] return unit_000A(c, 1u, depth);\n}\n\n}\n'
        assert first.endswith(tail)
        body = entry + ':\n' + first[:-len(tail)] + '    goto L_00128000;\n'
        rest = texts['unit_000A.cpp']
        end = 'L_001287D8' if name == 'warm_actor' else 'L_00128728'
        body += rest[rest.index('L_00128000:\n'):rest.index(end + ':\n')]
        if name != 'warm_actor':
            body += 'L_00128728:\n'
            if motion_owner:
                body += ('    ps2::at1_scene_capture::actor_scene::finish_part(c);\n'
                         '    ps2::at1_actor_projection::release(c);\n'
                         '    goto L_00128740;\nL_00128740:\n')
                if name == 'resident_effect':
                    assert 'L_00128740:\n' + effects.BATTLE_BODY_FINISH in rest
                    body += effects.BATTLE_BODY_FINISH
            body += '    return;\n'
        body = re.sub(r'\[\[clang::musttail\]\] return unit_(\w+)\(c, (\d+)u, depth\);',
                      lambda m: 'goto ' + entries[m[1], int(m[2])] + ';', body)
        body = re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                      r'material_call(c, \1);', body)
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        assert set(re.findall(r'goto (L_[0-9A-F]+)', body)) <= labels
        output += ('namespace ' + name + ' { using namespace ps2; void run(Cpu &c) { switch(c.pc) {' +
                   ''.join(f'case 0x{pc:08X}:goto L_{pc:08X};' for pc in ([pc for pc, _ in wide.VISIBILITY_SITES] + ([0x127ca4,0x127e84,0x127efc] if motion_owner else []))) +
                   'default:throw std::runtime_error("unknown actor continuation");}\n' + body + '} }\n')
    for name,text in (('original_hse',raw['unit_0009.cpp']),('resident_hse',authored['unit_0009.cpp'])):
        body=text[text.index('L_00126328:\n'):text.index('L_00126F18:\n')]
        body=re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                    r'material_call(c, \1);',body)
        output+=('namespace '+name+' { using namespace ps2; void run(Cpu &c) { switch(c.pc) {'+
                 ''.join(f'case 0x{pc:08X}:goto L_{pc:08X};' for pc in (0x126328,0x12670c,0x126784))+
                 'default:throw std::runtime_error("unknown HSE continuation");}\n'+body+'} }\n')
    surface=effects.graph_unit('unit_001E.cpp',(Path(generated)/'unit_001E.cpp').read_text())
    output+='namespace resident_surface { using namespace ps2; void run(Cpu &c) { switch(c.pc) {\n'
    for pc in (0x17b454,0x17b6cc,0x17bb2c,0x17bf44):
        hook=surface.split(f'\nL_{pc:08X}:\n',1)[1].splitlines()[0]
        assert '::begin(c,' in hook
        output+=f'case 0x{pc:08X}: {{ '+hook.replace(',depth)',',0)')+' break; }\n'
    output+='} throw std::runtime_error("surface entered retired vertex writer"); } }\n'
    body=effects.body(surface,0x17b1dc,0x17b348)
    body=re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                r'material_call(c, \1);',body)
    output+=('namespace resident_clear { using namespace ps2; void run(Cpu &c) { switch(c.pc) {'+
             ''.join(f'case 0x{pc:08X}:goto L_{pc:08X};' for pc in (0x17b1dc,))+
             'default:throw std::runtime_error("unknown clear continuation");}\n'+body+'} }\n')
    battle_source = (Path(generated) / wide.BATTLE_BURST_OWNER).read_text()
    battle_hooked = wide.battle_burst_invocation(battle_source.encode())
    assert wide.battle_burst_original(battle_hooked) == battle_source
    with pytest.raises(ValueError):
        wide.battle_burst_original(battle_hooked.replace(wide.BATTLE_CAMERA_FIT, '', 1))
    copy_view = (Path(generated) / 'unit_000B.cpp').read_text()
    copy_view = copy_view.split('L_0012CA6C:\n', 1)[1].split('\nL_', 1)[0]
    for name, source in (('original_battle_view', battle_source), ('native_battle_view', battle_hooked)):
        body = source.split('L_001CEF34:\n', 1)[1].split('L_001CF088:\n', 1)[0]
        body = re.sub(r'if \(depth < kMaxDepth\) unit_000B\(c, 36u, depth \+ 1u\); else \{ c.pc = 0x0012CA6Cu; return; \}',
                      'copy_view(c);', body)
        body = body[:body.rindex('    { c.r[31]')]
        output += ('namespace ' + name + ' { using namespace ps2; void copy_view(Cpu &c) {\n' +
                   copy_view + '} void run(Cpu &c) {\n' + body + '} }\n')
    (tmp_path / 'actor_visibility_aot.inc').write_text(output)
    binary = tmp_path / 'actor-visibility'
    compiler = os.environ.get('AT1_VISIBILITY_CXX', os.environ.get('CXX','clang++'))
    subprocess.run([compiler, '-std=c++20', '-mavx2', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-label', '-Wno-deprecated-declarations', '-Wno-misleading-indentation',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(ROOT / 'upstream/runtime/engine/include'),
                    '-I' + str(tmp_path), str(ROOT / 'native/at1_widescreen.cpp'),
                    str(ROOT / 'tests/rendering/geometry/native_actor_visibility_cpu.cpp'), '-o', str(binary)], check=True)
    subprocess.run([str(binary), str(elf)], check=True,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
