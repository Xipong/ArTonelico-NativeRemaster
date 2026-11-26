"""Production item effects hooks against the original retail gameplay paths."""

import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest
import test_items_original_effects as reference

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_resource_units as hooks
from game_source_bindings import ElfImage


def test_native_item_effects(tmp_path, monkeypatch):
    source = os.environ.get('AT1_SYSTEM_MENU_GENERATED') or os.environ.get('AT1_GENERATED')
    if not source:
        pytest.skip('set AT1_GENERATED to the pinned retail AOT')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    monkeypatch.setenv('AT1_ELF', str(elf))
    source = Path(source)
    monkeypatch.setenv('AT1_SYSTEM_MENU_GENERATED', str(source))
    assert (ROOT / 'native/at1_item_effects.hpp').read_bytes() == (
        ROOT / 'upstream/runtime/runtime/include/at1_item_effects.hpp').read_bytes()
    files = {name: (source / name).read_bytes() for name, *_ in hooks.ITEM_EFFECT_BODIES}
    image = ElfImage(elf.read_bytes())
    hooks.validate_item_effects(files, image)
    for name, (pc, entry, _) in hooks.ITEM_EFFECT_HOOKS.items():
        body = files[name]
        label = f'L_{pc:08X}:\n'.encode()
        with pytest.raises(ValueError, match='body drift'):
            hooks.validate_item_effects({**files, name: body.replace(label, label + b'    // drift\n')}, image)
        with pytest.raises(ValueError, match='duplicate or missing'):
            hooks.validate_item_effects({**files, 'unit_duplicate.cpp': label}, image)
        direct_entry = f'case {entry}u: goto L_{pc:08X};'.encode()
        with pytest.raises(ValueError, match='direct entry drift'):
            hooks.validate_item_effects({**files, name: body.replace(direct_entry, b'')}, image)

    fixture = (ROOT / 'tests/items_original_effects.cpp').read_text()
    services, data = fixture.split('// GENERATED BODIES')
    services = services.split('\n', 1)[1] if services.startswith('namespace ps2') else services
    source_prefix, *_ = reference.source_parts()
    prefix = source_prefix + '#include "at1_item_effects.hpp"\n'
    prefix += 'namespace ps2 {void breakpoint(Cpu&,unsigned){throw std::runtime_error("original breakpoint");}}\n'
    counts = (
        'unsigned range_hits{}, vital_hits{}, inventory_hits{};\n'
        'namespace hits {\n'
        'bool healing_range(Cpu& c) {const bool hit=at1_item_effects::healing_range(c); range_hits+=hit; return hit;}\n'
        'bool apply_vital_delta(Cpu& c,unsigned depth) {const bool hit=at1_item_effects::apply_vital_delta(c,depth); vital_hits+=hit; return hit;}\n'
        'bool consume_inventory_delta(Cpu& c) {const bool hit=at1_item_effects::consume_inventory_delta(c); inventory_hits+=hit; return hit;}\n'
        '}\n'
    )

    def instrument(name, body):
        if name not in hooks.ITEM_EFFECT_HOOKS:
            return body
        return hooks.instrument_item_effects(body, name).replace('ps2::at1_item_effects::', 'hits::')

    generated = prefix + counts
    for name, transform in (('retail', None), ('native', instrument)):
        _, declarations, dispatch, bodies = reference.source_parts(transform)
        generated += 'namespace ' + name + ' {\n' + declarations + services + dispatch + bodies + '\n}\n'
    # Reuse existing isolated game data setup. Sound/animation remain in the
    # original callers and are compared through the existing service boundaries.
    setup = data.split('unsigned run(', 1)[0].replace(
        ' success_sound=fail_sound=animation_requests=0;',
        ' retail::success_sound=retail::fail_sound=retail::animation_requests=0;\n'
        ' native::success_sound=native::fail_sound=native::animation_requests=0;',
    )
    (tmp_path / 'native_item_effects_aot.inc').write_text(generated + setup)
    exe = tmp_path / 'native-item-effects'
    runtime = ROOT / 'upstream/runtime/runtime/include'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++ -mavx2')), '-std=c++20', '-O1', '-g',
        '-Wno-attributes', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
        '-no-pie', '-I' + str(tmp_path), '-I' + str(ROOT / 'native'), '-I' + str(runtime),
        str(ROOT / 'tests/native_item_effects_cpu.cpp'), '-o', str(exe),
    ], check=True, timeout=180)
    subprocess.run([str(exe), str(elf)], check=True, timeout=90,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
