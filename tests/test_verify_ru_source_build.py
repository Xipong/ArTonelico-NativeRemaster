#!/usr/bin/env python3
"""Fast model/game-free guards for the isolated SOURCE verification runner."""
import importlib.util
import json
import os
from pathlib import Path
import textwrap
import tempfile
import unittest
from unittest.mock import patch

import pytest

from test_instrumentation_composition import composed

PATH = Path(__file__).resolve().parents[1] / 'tools/verify_ru_source_build.py'
SPEC = importlib.util.spec_from_file_location('source_check', PATH)
runner = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(runner)


class SourceVerificationGuards(unittest.TestCase):
    def setUp(self):
        if not os.environ.get('AGENT_RUN_DIR'):
            self.fail('run tests through agent-storage')
        self.tmp = tempfile.TemporaryDirectory(dir=os.environ['AGENT_RUN_DIR'])
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def test_batch_keeps_spaced_configure_and_build_in_one_mapping(self):
        text = runner.batch_text(r'\\wsl.localhost\Ubuntu\Owned Build', [
            [r'C:\SDK Space\cmake.exe', '-B', '.', '-DPS2_GAME_LIB=', '-DPS2_RUNTIME_LIB='],
            [r'C:\SDK Space\cmake.exe', '--build', '.', '--parallel', '4']],
            r'\\wsl.localhost\Ubuntu\Private Temp')
        self.assertEqual(text.count('pushd '), 1)
        self.assertIn('pushd "\\\\wsl.localhost\\Ubuntu\\Owned Build"\r\n', text)
        self.assertEqual(text.count('"C:\\SDK Space\\cmake.exe"'), 2)
        self.assertIn('-DPS2_GAME_LIB= -DPS2_RUNTIME_LIB=', text)
        self.assertLess(text.index('--build'), text.rindex('popd'))
        self.assertIn('set "TMP=%TEMP%"', text)

    def test_batch_refuses_expanding_or_control_characters(self):
        for value in ('x%TEMP%', 'x!RC!', 'x&exit', 'x\nexit', 'x^y'):
            with self.subTest(value=value), self.assertRaises(ValueError):
                runner.batch_text('C:\\work', [['tool.exe', value]], 'C:\\temp')

    def test_inventory_refuses_symlink_inputs(self):
        (self.root / 'plain').write_bytes(b'x')
        (self.root / 'link').symlink_to(self.root / 'plain')
        with self.assertRaisesRegex(ValueError, 'symlink'):
            runner.inventory(self.root)

    def test_compile_receipt_refuses_imported_archives(self):
        for imported in ('PS2_GAME_LIB', 'PS2_RUNTIME_LIB'):
            (self.root / 'CMakeCache.txt').write_text('\n'.join(
                key + ':FILEPATH=' + ('C:/old/lib.a' if key == imported else '')
                for key in ('PS2_GAME_LIB', 'PS2_RUNTIME_LIB')) + '\n')
            with self.subTest(imported=imported), self.assertRaisesRegex(ValueError, 'nonempty/imported'):
                runner.compile_contract(self.root, self.root, self.root)

    def test_compile_receipt_reconciles_units_and_fresh_objects(self):
        native, runtime, generated = [self.root / n for n in ('build', 'runtime', 'generated')]
        for path in (native, runtime, generated):
            path.mkdir()
        (generated / 'table.cpp').write_bytes(b'// generated fake')
        (native / 'CMakeCache.txt').write_text('PS2_GAME_LIB:FILEPATH=\nPS2_RUNTIME_LIB:FILEPATH=\nCMAKE_CACHEFILE_DIR:INTERNAL=Z:/mapped build\n')
        (native / 'hw_wgsl.cpp').write_bytes(b'// actual CMake-generated shader unit')
        commands = [{'file': 'C:/generated/table.cpp'},
                    {'file': 'C:/runtime/runtime/src/memory.cpp'},
                    {'file': 'C:/runtime/host/main.cpp', 'command': '-DAT1_EMBEDDED_PLAYER -DPS2_GPU -DPS2_WINDOW'},
                    {'file': 'C:/port_launcher.cpp', 'command': '-DAT1_EMBEDDED_PLAYER'},
                    {'file': 'Z:/mapped build/hw_wgsl.cpp'}]
        (native / 'compile_commands.json').write_text(json.dumps(commands))
        for name in ('libps2game.a', 'libps2runtime.a', 'build.ninja'):
            (native / name).write_bytes(b'new fake evidence')
        objects = native / 'CMakeFiles/ps2game.dir'
        objects.mkdir(parents=True)
        runtime_objects = native / 'CMakeFiles/ps2runtime.dir'
        runtime_objects.mkdir(parents=True)
        (runtime_objects / 'memory.cpp.obj').write_bytes(b'fake object')
        with patch.object(runner, 'win', side_effect=lambda p: 'C:/' + p.name):
            with self.assertRaisesRegex(ValueError, 'object count'):
                runner.compile_contract(native, runtime, generated)
            (objects / 'table.cpp.obj').write_bytes(b'fake object')
            result = runner.compile_contract(native, runtime, generated)
            commands[-1]['file'] = 'C:/foreign/hw_wgsl.cpp'
            (native / 'compile_commands.json').write_text(json.dumps(commands))
            with self.assertRaisesRegex(ValueError, 'foreign compile source'):
                runner.compile_contract(native, runtime, generated)
        self.assertEqual(result['generated_cpp_compiled'], 1)
        self.assertEqual(result['game_object_count'], 1)
        self.assertFalse(result['imported_game_archive'])

    def test_source_extraction_refuses_player_even_with_valid_verifier(self):
        archive = self.root / 'archive.zip'
        archive.write_bytes(b'not reached as ZIP')
        class Verifier:
            @staticmethod
            def verify_archive(path):
                return {'kind': 'player'}
        with self.assertRaisesRegex(ValueError, 'SOURCE archive'):
            runner.extract_source(archive, self.root / 'output', Verifier)

    def source_chain(self, name='chain'):
        """Invented CLI producers; the runner and identity validator are real.

        These compact files test execution/provenance, not retail admission.
        The model producer deliberately has no Python instrument() API.
        """
        root = self.root / name
        source, runtime, raw, obj, out = (root / part for part in ('source', 'runtime', 'raw', 'obj', 'out'))
        for path in (source / 'tools', runtime, raw, obj, out):
            path.mkdir(parents=True)
        elf = root / 'fixture.elf'
        elf.write_bytes(b'invented source-chain identity, not a retail executable')
        (raw / 'unit_0000.cpp').write_text('// invented input\n')
        build = runner.module(PATH.with_name('build_windows.py'), '_source_chain_build_' + name)
        stages = (('fastboot', 'fastboot-hooks-receipt.json'), ('fmv', 'at1-fmv-instrumentation.json'),
                  ('authored_effect', 'at1-authored-effect-instrumentation.json'),
                  ('native_model_author', 'at1-native_model_author-instrumentation.json'),
                  ('texture_label', 'at1-texture-label-instrumentation.json'))
        script = textwrap.dedent('''\
            import argparse, hashlib, json, shutil
            from pathlib import Path
            def sha(data): return hashlib.sha256(data).hexdigest()
            def files(root): return {p.name: sha(p.read_bytes()) for p in root.iterdir()}
            p=argparse.ArgumentParser()
            p.add_argument('operation', choices=('snapshot','apply'))
            for name in ('input','elf','binding','output'): p.add_argument('--'+name, type=Path)
            a=p.parse_args()
            before=files(a.input)
            data=(a.input/'unit_0000.cpp').read_bytes()+('// '+MODE+'\\n').encode()
            after={**before, 'unit_0000.cpp':sha(data)}
            record={'format':'invented-cli-producer-v1', 'mode':MODE, 'elf_sha256':sha(a.elf.read_bytes()),
                    'input':{'files':before}, 'files':after,
                    'units':{'unit_0000.cpp':{'before':before['unit_0000.cpp'], 'after':sha(data)}}}
            if a.operation=='snapshot':
                with a.binding.open('x') as f: json.dump(record,f,sort_keys=True)
            else:
                assert json.loads(a.binding.read_text())==record
                shutil.copytree(a.input,a.output)
                (a.output/'unit_0000.cpp').write_bytes(data)
                (a.output/RESULT).write_text(json.dumps(record,sort_keys=True))
            print(a.operation+' '+MODE)
            ''')
        for mode, result in stages[1:]:
            (source / 'tools' / ('instrument_' + mode + '_units.py')).write_text(
                'MODE=' + repr(mode) + '\nRESULT=' + repr(result) + '\n' + script)
        (source / 'tools/instrument_fastboot_units.py').write_text(textwrap.dedent('''\
            import shutil
            def instrument(source,destination,elf):
                shutil.copytree(source,destination)
                with (destination/'unit_0000.cpp').open('a') as f: f.write('// fastboot\\n')
                return {'format':'invented-api-producer-v1'}
            '''))
        (source / 'tools/instrument_effect_asset_units.py').write_text('# invented asset dependency\n')
        native = {'build_profile': 'at1-native-pc-v1', 'elf_sha256': runner.sha(elf),
                  'canonical_native_sources': {'native/at1_native_ui.hpp': 'a' * 64}}
        build.NATIVE_TRANSFORMS = stages
        # This test has no texture-label assets. Its source description is an
        # explicit fixture boundary; transform/receipt validation is unmocked.
        build.TEXTURE_LABEL_NATIVE_SOURCES = {}
        build.texture_label_source_files = lambda project: {
            'tools/instrument_texture_label_units.py': runner.bound(project / 'tools/instrument_texture_label_units.py')}
        return build, source, runtime, raw, elf, obj, out, native

    def test_source_chain_cli_receipts_and_final_sidecars(self):
        args = self.source_chain()
        build, source, runtime, raw, elf, obj, out, native = args
        final = runner.instrument_sources(*args)
        self.assertEqual(final, obj / 'generated-texture_label')
        self.assertNotIn('qualify_native_models', native)
        self.assertEqual(native['authored_effect_hooks']['asset_instrumenter'],
                         runner.bound(source / 'tools/instrument_effect_asset_units.py'))
        for mode, filename in build.NATIVE_TRANSFORMS:
            hooks = native[mode + '_hooks']
            self.assertEqual(hooks['receipt'], {'path': str(final / filename), **runner.bound(final / filename)})
            self.assertEqual((out / filename).read_bytes(), (final / filename).read_bytes())
            if mode == 'fastboot':
                self.assertNotIn('binding', hooks)
                continue
            label = mode + '-hooks-binding.json'
            self.assertEqual(hooks['binding'], {'path': str(final / label), **runner.bound(final / label)})
            self.assertEqual((out / label).read_bytes(), (final / label).read_bytes())
            self.assertEqual((out / ('transform-' + mode + '.log')).read_text().splitlines(),
                             ['snapshot ' + mode, 'apply ' + mode])
            record = json.loads((final / filename).read_text())
            self.assertFalse(any(name.endswith('-hooks-binding.json') for name in record['input']['files']))
            previous = Path(hooks['raw_generated'])
            self.assertEqual(record['units']['unit_0000.cpp']['before'], runner.sha(previous / 'unit_0000.cpp'))
        build.validate_transform_inputs(native, runtime)
        binding = final / 'native_model_author-hooks-binding.json'
        binding.write_bytes(binding.read_bytes() + b' ')
        with self.assertRaisesRegex(RuntimeError, 'native_model_author.*binding drift'):
            build.validate_transform_inputs(native, runtime)

    def test_source_chain_refuses_changed_predecessor_receipt_and_snapshot(self):
        for mutant, expected in (('predecessor', 'inputs changed.*intermediate generated input'),
                                 ('receipt', 'producer receipt changed in a successor'),
                                 ('snapshot', 'snapshot binding changed during composition')):
            with self.subTest(mutant=mutant):
                args = self.source_chain(mutant)
                build, source, runtime, raw, elf, obj, out, native = args
                def changed(mode, hooks, log):
                    if mode != 'texture_label':
                        return
                    if mutant == 'predecessor':
                        path = obj / 'generated-authored_effect/unit_0000.cpp'
                    elif mutant == 'receipt':
                        path = obj / 'generated-texture_label/at1-native_model_author-instrumentation.json'
                    else:
                        path = out / 'native_model_author-hooks-binding.json'
                    path.write_bytes(path.read_bytes() + b' ')
                with self.assertRaisesRegex((ValueError, RuntimeError), expected):
                    runner.instrument_sources(*args, completed=changed)

    def test_source_chain_requires_production_profile_and_bound_elf(self):
        args = self.source_chain()
        native = args[-1]
        for key, value in (('build_profile', 'at1-private-authored-effects-v1'), ('elf_sha256', '0' * 64)):
            with self.subTest(field=key):
                original = native[key]
                native[key] = value
                with self.assertRaisesRegex(ValueError, 'bound native PC profile'):
                    runner.instrument_sources(*args)
                native[key] = original


def test_retail_source_runner_tail(composed, tmp_path):
    """Real audio -> authored effect -> model -> labels through this runner.

    Reuse the session's fresh, authenticated composition for the preceding
    producers. No Windows compiler or executable is part of this assertion.
    """
    _, receipts, stages, report = composed
    project = PATH.parents[1]
    runtime = project / 'upstream/runtime'
    build = runner.module(PATH.with_name('build_windows.py'), '_source_retail_tail_build')
    build.NATIVE_TRANSFORMS = tuple(item for item in build.NATIVE_TRANSFORMS
                                   if item[0] in ('authored_effect', 'native_model_author', 'texture_label'))
    obj, out = tmp_path / 'obj', tmp_path / 'out'
    obj.mkdir();out.mkdir()
    native = {'build_profile': 'at1-native-pc-v1', 'elf_sha256': report['elf_sha256'],
              'resource_manifest': build.resource_manifest_binding(project),
              'canonical_native_sources': {name: build.digest(project / name) for name in
                  (*build.SLICE_NATIVE_SOURCES, *build.TEXTURE_LABEL_NATIVE_SOURCES, 'native/at1_native_ui.hpp')}}
    final = runner.instrument_sources(build, project, runtime, stages['audio'], Path(report['elf']), obj, out, native)
    for mode, filename in build.NATIVE_TRANSFORMS:
        assert json.loads((final / filename).read_text()) == receipts[mode]
        hooks = native[mode + '_hooks']
        assert Path(hooks['receipt']['path']).parent == final
        assert Path(hooks['binding']['path']).parent == final
        assert (out / filename).read_bytes() == (final / filename).read_bytes()
    # The session fixture already authenticated these two producers. Preserve
    # their exact original predecessor inventories for the production validator.
    for mode, filename in build.SLICE_RECEIPTS.items():
        record = receipts[mode]
        native[mode + '_hooks'] = {
            'script': build.file_binding(project / ('tools/instrument_' + mode + '_units.py')),
            'receipt': build.file_binding(final / filename),
            'raw_inputs': {'generated_files': {name: {'sha256': digest}
                for name, digest in record['input']['files'].items() if Path(name).suffix in build.CPP_SUFFIXES}}}
    native.update({mode + '_hooks': {} for mode in ('text', 'ui_text', 'name_text')})
    qualified = build.validate_slice_receipts(final, runtime, native, project)
    assert set(qualified) == {'format', 'resource', 'audio', 'authored_effect', 'native_model_author', 'decoder_sources'}
    missing = dict(native)
    missing.pop('native_model_author_hooks')
    with pytest.raises(ValueError, match='missing producer'):
        build.validate_slice_receipts(final, runtime, missing, project)
    hooks = native['native_model_author_hooks']
    binding, receipt = Path(hooks['binding']['path']), Path(hooks['receipt']['path'])
    before_binding, before_receipt = binding.read_bytes(), receipt.read_bytes()
    try:
        binding.write_bytes(before_binding + b' ')
        with pytest.raises(ValueError, match='input binding drift'):
            build.validate_slice_receipts(final, runtime, native, project)
        # Even coherent receipt+snapshot rebinding cannot change the preceding
        # producer's unit identity; this is stronger than a checksum-only test.
        changed = json.loads(before_receipt)
        changed['units'][next(iter(changed['units']))]['before'] = '0' * 64
        data = json.dumps(changed, sort_keys=True).encode()
        binding.write_bytes(data);receipt.write_bytes(data)
        rebound = json.loads(json.dumps(native))
        for field, path in (('binding', binding), ('receipt', receipt)):
            rebound['native_model_author_hooks'][field] = {'path': str(path), **build.file_binding(path)}
        with pytest.raises(ValueError, match='predecessor unit drift'):
            build.validate_slice_receipts(final, runtime, rebound, project)
    finally:
        binding.write_bytes(before_binding);receipt.write_bytes(before_receipt)
    build.validate_slice_receipts(final, runtime, native, project)
    print('SOURCE runner retail tail: 3 CLI producers, exact receipts, selected sidecars, 3 refusal controls')


if __name__ == '__main__':
    unittest.main()
