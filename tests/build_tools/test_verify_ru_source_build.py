#!/usr/bin/env python3
"""Fast model/game-free guards for the isolated SOURCE verification runner."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import textwrap
import tempfile
import unittest
from unittest.mock import patch

import pytest

PATH = Path(__file__).resolve().parents[2] / 'tools/verify_ru_source_build.py'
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

    @unittest.skipUnless(os.name == 'nt', 'Executing Windows batch commands requires cmd.exe')
    def test_batch_delivers_arguments_directory_and_temp_to_each_child(self):
        work=self.root/'Owned Build';work.mkdir()
        temporary=self.root/'Private Temp';temporary.mkdir()
        recorder=self.root/'record child.py'
        recorder.write_text('''import json, os, pathlib, sys
with pathlib.Path('observed.jsonl').open('a') as out:
    out.write(json.dumps([sys.argv[1:], os.getcwd(), os.environ['TEMP'], os.environ['TMP']])+'\\n')
''')
        arguments=[['configure','-DNAME=two words','-DPS2_GAME_LIB='],
                   ['build','--parallel','4']]
        batch=self.root/'run.cmd'
        batch.write_bytes(runner.batch_text(work,
            [[sys.executable,str(recorder),*args] for args in arguments],temporary).encode())
        subprocess.run(['cmd.exe','/d','/c',str(batch)],cwd=self.root,
                       check=True,capture_output=True,timeout=30)
        rows=[json.loads(line) for line in (work/'observed.jsonl').read_text().splitlines()]
        self.assertEqual([row[0] for row in rows],arguments)
        for _,directory,temp,tmp in rows:
            self.assertEqual(Path(directory),work)
            self.assertEqual(Path(temp),temporary)
            self.assertEqual(Path(tmp),temporary)

    @unittest.skipUnless(os.name == 'nt', 'Executing Windows batch commands requires cmd.exe')
    def test_batch_reports_child_failure_and_stops_following_actions(self):
        failed=self.root/'fail.py';failed.write_text('raise SystemExit(7)\n')
        following=self.root/'following.py'
        following.write_text("from pathlib import Path\nPath('should-not-exist').touch()\n")
        batch=self.root/'run.cmd'
        batch.write_bytes(runner.batch_text(self.root,
            [[sys.executable,str(failed)],[sys.executable,str(following)]],self.root).encode())
        result=subprocess.run(['cmd.exe','/d','/c',str(batch)],cwd=self.root,
                              capture_output=True,timeout=30)
        self.assertEqual(result.returncode,7)
        self.assertFalse((self.root/'should-not-exist').exists())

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
        (source / 'tools/instrument_glyph_cache_units.py').write_text('# invented glyph dependency\n')
        (source / 'tools/instrument_hse_screen_writers.py').write_text('# invented HSE screen dependency\n')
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
        self.assertEqual(native['authored_effect_hooks']['glyph_instrumenter'],
                         runner.bound(source / 'tools/instrument_glyph_cache_units.py'))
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
        binding = final / 'authored_effect-hooks-binding.json'
        binding.write_bytes(binding.read_bytes() + b' ')
        with self.assertRaisesRegex(RuntimeError, 'authored_effect.*binding drift'):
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
                        path = obj / 'generated-texture_label' / dict(build.NATIVE_TRANSFORMS)['authored_effect']
                    else:
                        path = out / 'authored_effect-hooks-binding.json'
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


def test_real_source_runner_production_chain(tmp_path):
    receipt_path = os.environ.get('AT1_AOT_RECEIPT')
    if not receipt_path:
        pytest.skip('run with tests/run_portable.py --aot for the real SOURCE graph')
    aot_path = Path(os.environ['AT1_AOT_RECEIPT'])
    aot = json.loads(aot_path.read_text())
    project = PATH.parents[1]
    runtime = project / 'upstream/runtime'
    elf = Path(os.environ.get('AT1_ELF', project / 'game-data/boot.elf'))
    assert aot['status'] == 'passed' and aot['elf_sha256'] == runner.sha(elf)
    for name, digest in aot['sources'].items():
        assert runner.sha(project / name) == digest
    raw = aot_path.parent / 'generated-raw'
    build = runner.module(PATH.with_name('build_windows.py'), '_source_retail_build')
    obj, out = tmp_path / 'obj', tmp_path / 'out'
    obj.mkdir(); out.mkdir()
    native = {'build_profile': 'at1-native-pc-v1', 'elf_sha256': aot['elf_sha256'],
              'resource_manifest': build.resource_manifest_binding(project),
              'canonical_native_sources': build.validate_native_sources(runtime, texture_label_hooks=True)}
    final = runner.instrument_sources(build, project, runtime, raw, elf, obj, out, native)
    for mode, filename in build.NATIVE_TRANSFORMS:
        hooks = native[mode + '_hooks']
        assert Path(hooks['receipt']['path']).parent == final
        assert bool(hooks.get('binding')) == (mode not in build.NATIVE_API_TRANSFORMS)
        assert (out / filename).read_bytes() == (final / filename).read_bytes()
    assert build.validate_ui_profile_receipt(final, native, project)
    assert build.validate_texture_label_receipt(final, runtime, native, project)
    assert build.validate_slice_receipts(final, runtime, native, project)['authored_effect']
    binding = Path(native['authored_effect_hooks']['binding']['path'])
    binding.write_bytes(binding.read_bytes() + b' ')
    with pytest.raises(ValueError, match='input binding drift'):
        build.validate_slice_receipts(final, runtime, native, project)


if __name__ == '__main__':
    unittest.main()
