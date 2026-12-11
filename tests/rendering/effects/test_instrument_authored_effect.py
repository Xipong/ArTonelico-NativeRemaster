"""Authored effects compose in the real compiler; raw corruption fails admission."""
from contextlib import contextmanager
from hashlib import sha256
import importlib
import os
from pathlib import Path
import sys
from unittest.mock import patch

from native_compilation_fixture import assert_raw_mutations_rejected, compilation, compile_sources

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_authored_effect_units as effects


def test_authored_effect_binds_and_composes_without_owning_other_writers(tmp_path, raw_aot):
    import native_compilation as compiler

    elf = Path(os.environ['AT1_ELF'])
    predecessor = compilation('audio', raw=raw_aot, elf=elf)
    # The decoder emits hooks for every selected stage before the edit stages
    # run. An audio-only product therefore is not the actual authored edit's
    # input. Observe that boundary inside the unchanged production compiler.
    stage_inputs = {}
    native_imports = compiler.native_tool_imports

    @contextmanager
    def observe_inputs(directory):
        with native_imports(directory):
            module = importlib.import_module('instrument_authored_effect_units')
            transform = module.transform

            def observed(files, *args, **kwargs):
                assert not stage_inputs
                stage_inputs.update(files)
                return transform(files, *args, **kwargs)

            with patch.object(module, 'transform', observed):
                yield

    with patch.object(compiler, 'native_tool_imports', observe_inputs):
        product = compile_sources(raw_aot, elf, through='authored_effect')
    before, after = predecessor.files, product.files
    assert stage_inputs
    changes = product.stages['authored_effect']['units']
    assert set(changes) == effects.PRODUCTION_UNITS
    for name, binding in changes.items():
        assert stage_inputs[name] != after[name]
        assert binding == {'before': sha256(stage_inputs[name]).hexdigest(),
                           'after': sha256(after[name]).hexdigest()}
    # TIM source observers are emitted by the same decoder, before graph assembly.
    decoded = {'unit_0002.cpp', 'unit_0003.cpp'}
    assert after.keys() - before.keys() == {'at1_texture_upload_binding.hpp'}
    assert {name for name in before if after[name] != before[name]} == changes.keys() | decoded
    assert b'ps2::at1_native_effect_assets::pre_tim(c)' in after['unit_0002.cpp']
    assert b'ps2::at1_native_effect_assets::foreign_tim(c)' in after['unit_0003.cpp']
    assert b'ps2::at1_native_effect_assets::finish_tim2(c)' not in after['unit_0003.cpp']
    assert after['unit_0001.cpp'] == before['unit_0001.cpp']
    assert predecessor.original == product.original

    # Isolate only the edit algorithm to check unrelated predecessor bytes.
    # This synthetic input is never published as a compilation product.
    inputs = dict(before)
    inputs['unit_00A0.cpp'] = b'// unrelated producer must stay intact\n'
    observer = b'// independent predecessor observer\n'
    inputs['unit_001F.cpp'] = observer + inputs['unit_001F.cpp']
    saved = dict(inputs)
    composed, metadata = effects.transform(inputs, elf, original=predecessor.original)
    assert inputs == saved
    assert observer in composed['unit_001F.cpp']
    assert composed['unit_00A0.cpp'] == inputs['unit_00A0.cpp']
    assert set(metadata['units']) == changes.keys()
    for name in inputs.keys() - changes.keys():
        assert composed[name] == inputs[name]

    # Every former inverse-normalization case now reaches the same immutable
    # translator inventory admission as the player and SOURCE compiler.
    mutations = []
    raw = product.original

    def changed(name, anchor, replacement, *, source=None):
        original = raw[name] if source is None else source
        assert original.count(anchor) == 1
        value = original.replace(anchor, replacement, 1)
        assert value != original
        mutations.append((name, value))

    mutations.append(('units.hpp', raw['units.hpp'] + b'// changed identity\n'))
    mutations.append(('unit_001E.cpp', after['unit_001E.cpp']))
    for name, label, comment in (
        ('unit_001F.cpp', b'0017F244', b'changed call'),
        ('unit_0018.cpp', b'001633FC', b'changed age'),
        ('unit_000B.cpp', b'0012F228', b'changed sorter'),
        ('unit_0009.cpp', b'00127ABC', b'changed projected helper'),
        ('unit_000A.cpp', b'00128144', b'changed projected helper'),
        ('unit_000A.cpp', b'00128F2C', b'changed projected helper'),
        ('unit_001E.cpp', b'001799B0', b'changed helper'),
        ('unit_001F.cpp', b'0017E110', b'changed helper'),
        ('unit_001E.cpp', b'0017BB2C', b'changed author'),
    ):
        anchor = b'L_' + label + b':\n'
        changed(name, anchor, anchor + b'    /* ' + comment + b' */\n')
    for name, spans in effects.SOURCE_HELPERS.items():
        for lo, _, _ in spans:
            anchor = f'L_{lo:08X}:\n'.encode()
            changed(name, anchor, anchor + b'    /* changed arithmetic helper */\n')

    plain = b'const bool t = c.r[2].d[0] != 0ull;'

    def visibility(pc):
        return f'const bool t = !ps2::at1_widescreen::session().native_sprite_visible(c, 0x{pc:08X}u);'.encode()

    for name, pc in (('unit_0009.cpp', 0x127e40), ('unit_000A.cpp', 0x128144),
                     ('unit_000A.cpp', 0x1284f8)):
        assert before[name].count(visibility(pc)) == 1
        assert after[name].count(visibility(pc)) == 1
        for other_pc in {0x127e40, 0x128144, 0x1284f8} - {pc}:
            changed(name, visibility(pc), visibility(other_pc), source=before[name])
    projected = before['unit_000A.cpp']
    moved = projected.replace(visibility(0x128144), plain, 1)
    moved = moved.replace(visibility(0x1284f8), visibility(0x128144), 1)
    mutations.append(('unit_000A.cpp', moved))
    changed('unit_000A.cpp', b'::actor_scene::finish_part(c)', b'::actor_scene::begin(c)', source=projected)
    actor_hook = b'ps2::at1_scene_capture::actor_scene::prepare(c)'
    assert actor_hook in before['unit_0009.cpp'] and actor_hook in after['unit_0009.cpp']
    changed('unit_0009.cpp', actor_hook, actor_hook.replace(b'::actor_scene::prepare(c)', b'::actor_scene::submit(c)'),
            source=before['unit_0009.cpp'])
    assert_raw_mutations_rejected(tmp_path, mutations, raw=raw_aot, elf=elf)
    for name, original in raw.items():
        assert (raw_aot / name).read_bytes() == original
