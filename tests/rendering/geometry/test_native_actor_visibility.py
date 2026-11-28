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
    import instrument_battle_pointer_units as battle
    import instrument_scene_units as scene
    import instrument_authored_effect_units as effects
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
        prior = battle.transform_unit(owner, modified[owner]) if owner in battle.SITES else modified[owner]
        if owner in battle.SITES:
            assert battle.observer_original(owner, prior) == modified[owner]
        assert scene.inverse_sprite_capture(scene.instrument_sprite_capture(prior, owner)) == prior
        effects.authenticate_projected_hse(owner, scene.instrument_sprite_capture(prior, owner))
    entries = {}
    for owner, source in raw.items():
        unit = owner[5:9]
        entries.update({(unit, int(i)): label for i, label in
                        re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', source)})
    projector = raw['unit_000A.cpp'].split('L_00128F2C:\n', 1)[1].split('L_0012903C:\n', 1)[0]
    output = 'namespace original_projector { using namespace ps2; void run(Cpu &c) {\n' + projector + '} }\n'
    for name, texts in (('original_actor', raw), ('native_actor', modified), ('motion_actor', motion)):
        first = texts['unit_0009.cpp'].split('L_00127E40:\n', 1)[1]
        tail = '    [[clang::musttail]] return unit_000A(c, 1u, depth);\n}\n\n}\n'
        assert first.endswith(tail)
        body = 'L_00127E40:\n' + first[:-len(tail)] + '    goto L_00128000;\n'
        rest = texts['unit_000A.cpp']
        body += rest[rest.index('L_00128000:\n'):rest.index('L_00128728:\n')]
        body += 'L_00128728:\n'
        if name == 'motion_actor':
            assert rest.count('L_00128728:\n    ps2::at1_scene_capture::sprite_end(c);\n') == 1
            body += '    ps2::at1_scene_capture::sprite_end(c);\n'
        body += '    return;\n'
        body = re.sub(r'\[\[clang::musttail\]\] return unit_(\w+)\(c, (\d+)u, depth\);',
                      lambda m: 'goto ' + entries[m[1], int(m[2])] + ';', body)
        body = re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                      r'material_call(c, \1);', body)
        assert 'depth' not in body
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        assert set(re.findall(r'goto (L_[0-9A-F]+)', body)) <= labels
        output += ('namespace ' + name + ' { using namespace ps2; void run(Cpu &c) { switch(c.pc) {' +
                   ''.join(f'case 0x{pc:08X}:goto L_{pc:08X};' for pc, _ in wide.VISIBILITY_SITES) +
                   'default:throw std::runtime_error("unknown actor continuation");}\n' + body + '} }\n')
    (tmp_path / 'actor_visibility_aot.inc').write_text(output)
    binary = tmp_path / 'actor-visibility'
    compiler = os.environ.get('AT1_VISIBILITY_CXX', 'g++')
    subprocess.run([compiler, '-std=c++20', '-mavx2', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-label', '-Wno-deprecated-declarations', '-Wno-misleading-indentation',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(tmp_path), str(ROOT / 'native/at1_widescreen.cpp'),
                    str(ROOT / 'tests/rendering/geometry/native_actor_visibility_cpu.cpp'), '-o', str(binary)], check=True)
    subprocess.run([str(binary), str(elf)], check=True,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
