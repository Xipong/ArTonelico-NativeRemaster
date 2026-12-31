#!/usr/bin/env python3
"""Fast model/game-free guards for the isolated SOURCE verification runner."""
import importlib.util
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import textwrap
import tempfile
import unittest
import zipfile
from unittest.mock import patch

import pytest

PATH = Path(__file__).resolve().parents[2] / 'tools/verify_ru_source_build.py'
SPEC = importlib.util.spec_from_file_location('source_check', PATH)
runner = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(runner)


class SourceVerificationGuards(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(dir=os.environ.get('AGENT_RUN_DIR'))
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
        arguments=[['configure','-DNAME=two words','-DCMAKE_BUILD_TYPE=Release'],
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
        for value in ('x%TEMP%', 'x!RC!', 'x&exit', 'x\nexit', 'x^y', 'x"y'):
            with self.subTest(value=value), self.assertRaises(ValueError):
                runner.batch_text('C:\\work', [['tool.exe', value]], 'C:\\temp')

    def test_compile_contract_accepts_only_owned_pch_stubs(self):
        runtime = self.root / 'upstream/runtime'
        generated = self.root / 'generated'
        build = self.root / 'build'
        group = build / 'CMakeFiles/at1_scene_objects.dir'
        game = build / 'CMakeFiles/ps2game_camera.dir'
        for directory in (runtime, generated, group, game):
            directory.mkdir(parents=True)
        for path in (generated / 'unit.cpp', game / 'unit.cpp.obj', group / 'scene.cpp.obj',
                     build / 'CMakeCache.txt', build / 'build.ninja', build / 'libps2game.a',
                     build / 'libps2runtime.a', group / 'cmake_pch.hxx.cxx', game / 'cmake_pch.hxx.cxx'):
            path.touch()
        files = [self.root / 'native/port_launcher.cpp', runtime / 'host/window.cpp',
                 runtime / 'core/host/window/pacing.cpp', runtime / 'core/host/window/diagnostics.cpp',
                 runtime / 'core/host/window/audio.cpp',
                 generated / 'unit.cpp', game / 'cmake_pch.hxx.cxx', group / 'cmake_pch.hxx.cxx']
        plan = build / 'compile_commands.json'

        def verify():
            plan.write_text(json.dumps([{'file': str(f), 'command': '-DAT1_EMBEDDED_PLAYER'} for f in files]))
            with patch.object(runner, 'win', str):
                return runner.compile_contract(build, runtime, generated)

        self.assertEqual(verify()['runtime_object_count'], 1)
        files[-1] = group / 'other.cxx'
        files[-1].touch()
        with self.assertRaisesRegex(ValueError, 'foreign compile source'):
            verify()

    def source_chain(self, name='chain'):
        """Invented producers; the canonical runner and identity validator are real.

        These compact files test execution/provenance, not retail admission.
        """
        root = self.root / name
        source, runtime, raw, obj, out = (root / part for part in ('source', 'runtime', 'raw', 'obj', 'out'))
        for path in (source / 'tools', runtime, raw, obj, out):
            path.mkdir(parents=True)
        elf = root / 'fixture.elf'
        elf.write_bytes(b'invented source-chain identity, not a retail executable')
        (raw / 'unit_0000.cpp').write_text('// invented input\n')
        build = runner.module(PATH.with_name('build_windows.py'), '_source_chain_build_' + name)
        stages_api = build.load_tool(PATH.with_name('aot_stage.py'))
        stages = stages_api.NATIVE_STAGES
        native_plan = build.load_tool(PATH.with_name('native_plan.py'))
        self.planned_modes = stages
        transform_modes = tuple(mode for mode in stages if mode not in native_plan.GENERATED_STAGES)
        self.native_invocations = 0
        emitted = ''.join('// native ' + mode + '\n' for mode in self.planned_modes).encode()
        self.expected_source = ((raw / 'unit_0000.cpp').read_bytes() + emitted +
                                ''.join('// ' + mode + '\n' for mode in transform_modes).encode())
        # Only the ELF fixture boundary changes. The compiler, producer order,
        # immutable inventories and publication/reader validation are real.
        compiler = (PATH.with_name('aot_stage.py').read_text() +
                    '\nELF_SHA256 = ' + repr(runner.sha(elf)) +
                    '\nELF_SIZE = ' + str(elf.stat().st_size) + '\n')
        for dependency in PATH.parent.glob('*.py'):
            (source / 'tools' / dependency.name).write_bytes(dependency.read_bytes())
        for dependency in stages_api.AOT_TOOL_ROOTS:
            if not dependency.startswith('tools/'):
                (source / dependency).parent.mkdir(parents=True, exist_ok=True)
                (source / dependency).write_bytes((PATH.parents[1] / dependency).read_bytes())
        (source / 'tools/aot_stage.py').write_text(compiler)
        (raw / 'units.hpp').write_text('// invented declarations\n')
        translator, entries = root / 'translator', root / 'entries.txt'
        translator.write_bytes(b'invented native producer')
        entries.write_text('100000\n')
        runner.module(source / 'tools/aot_stage.py', '_fixture_raw_' + name).write_raw_translation_receipt(
            raw, {'elf': runner.sha(elf), 'translator': runner.sha(translator),
                  'entries': runner.sha(entries), 'flags': [], 'fixture': True})
        # The producer's fixture plan replaces retail qualification only.
        # Invocation identity, direct emission, inventory and publication use
        # the production native-plan adapter and SOURCE runner unchanged.
        plan = source / 'tools/native_plan.py'
        with plan.open('a') as stream:
            stream.write(textwrap.dedent('''\
                \ndef plan_for(modes, image, *, stages):
                    assert modes == stages
                    plan = ('invented native plan\\n' + '\\n'.join(modes) + '\\n').encode()
                    return plan, {mode: {'format': 'at1-native-plan-v1',
                                        'elf_sha256': sha(image), 'plan_sha256': sha(plan)}
                                  for mode in modes}, {}
                '''))

        raw_inventory = {path.name: path.read_bytes() for path in raw.iterdir() if path.suffix in ('.cpp', '.hpp')}
        def emit(command):
            self.assertEqual(command[:4], [str(translator), str(elf), '--entries', str(entries)])
            native = '--native-plan' in command
            if native:
                reference = Path(command[command.index('--raw-out') + 1])
                reference.mkdir()
                for name, body in raw_inventory.items():
                    (reference / name).write_bytes(body)
                self.native_invocations += 1
                self.assertEqual(Path(command[command.index('--native-plan') + 1]).read_bytes(),
                                 ('invented native plan\n' + '\n'.join(self.planned_modes) + '\n').encode())
            generated = Path(command[command.index('--out') + 1])
            generated.mkdir()
            for name, body in raw_inventory.items():
                (generated / name).write_bytes(body + (emitted if native and name == 'unit_0000.cpp' else b''))
        self.generation_options = {'translator': translator, 'entries': entries, 'run': emit}
        script = textwrap.dedent('''\
            from aot_stage import sha
            MODULES = ('tools/aot_stage.py',)
            def transform(stage, elf, **options):
                before = sha(stage['unit_0000.cpp'])
                data = stage['unit_0000.cpp'] + ('// '+MODE+'\\n').encode()
                files = {**stage, 'unit_0000.cpp':data}
                record = {'format':'invented-producer-v1', 'mode':MODE, 'elf_sha256':sha(elf.read_bytes()),
                          'units':{'unit_0000.cpp':{'before':before, 'after':sha(data)}}}
                return files, record
            ''')
        for mode in transform_modes:
            (source / 'tools' / ('instrument_' + mode + '_units.py')).write_text(
                'MODE=' + repr(mode) + '\n' + script)
        native = {'build_profile': 'at1-native-pc-v1', 'elf_sha256': runner.sha(elf)}
        return build, source, runtime, raw, elf, obj, native

    def test_source_compilation_and_evidence_share_one_receipt(self):
        args = self.source_chain()
        build, source, runtime, raw, elf, obj, native = args
        final = runner.instrument_sources(*args, **self.generation_options)
        self.assertEqual(final, obj / 'generated')
        path = final / 'at1-native-compilation.json'
        self.assertEqual(native['native_compilation'], {'path': str(path), **runner.bound(path)})
        self.assertEqual({p.name for p in final.iterdir()},
                         {'unit_0000.cpp', 'units.hpp', path.name})
        record = build.read_native_compilation(final, native, source)
        modes = list(build.load_tool(PATH.with_name('aot_stage.py')).NATIVE_STAGES)
        self.assertEqual(list(record['stages']), modes)
        self.assertEqual(self.native_invocations, 1)
        self.assertEqual((final / 'unit_0000.cpp').read_bytes(), self.expected_source)
        self.assertFalse(any(name.endswith('.json') for name in record['input']))
        self.assertEqual(record['input'], record['raw']['files'])
        self.assertEqual(record['output']['unit_0000.cpp'], runner.sha(final / 'unit_0000.cpp'))
        build.validate_transform_inputs(native)
        out = obj.parent / 'out'
        (out / 'source-verification.json').write_text(json.dumps(native))
        runner.write_evidence_archive(out, native)
        with zipfile.ZipFile(out / 'source-verification.zip') as archive:
            self.assertEqual(set(archive.namelist()), {'source-verification.json', path.name})
            self.assertEqual(archive.read(path.name), path.read_bytes())
        path.write_bytes(path.read_bytes() + b' ')
        with self.assertRaisesRegex(ValueError, 'native compilation receipt drift'):
            build.validate_transform_inputs(native)

    def test_source_compilation_refuses_modified_receipt_or_generated_output(self):
        for mutant, expected in (('receipt', 'selected receipt drift'),
                                 ('output', 'final generated inventory drift')):
            with self.subTest(mutant=mutant):
                args = self.source_chain(mutant)
                build, source, runtime, raw, elf, obj, native = args
                def changed(mode, metadata):
                    if mode == 'screen':
                        name = 'at1-native-compilation.json' if mutant == 'receipt' else 'unit_0000.cpp'
                        path = obj / 'generated' / name
                        path.write_bytes(path.read_bytes() + b' ')
                with self.assertRaisesRegex(ValueError, expected):
                    runner.instrument_sources(*args, **self.generation_options, completed=changed)

    def test_source_chain_requires_production_profile_and_bound_elf(self):
        args = self.source_chain()
        native = args[-1]
        for key, value in (('build_profile', 'at1-private-authored-effects-v1'), ('elf_sha256', '0' * 64)):
            with self.subTest(field=key):
                original = native[key]
                native[key] = value
                with self.assertRaisesRegex(ValueError, 'bound native PC profile'):
                    runner.instrument_sources(*args, **self.generation_options)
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
              'canonical_native_sources': build.validate_native_sources(runtime)}
    final = runner.instrument_sources(build, project, runtime, raw, elf, obj, native,
                                      translator=aot_path.parent / 'eerecomp',
                                      entries=raw / 'bootstrap-entries.txt')
    path = Path(native['native_compilation']['path'])
    assert path.parent == final
    record = build.read_native_compilation(final, native, project)
    assert list(record['stages']) == list(build.load_tool(PATH.with_name('aot_stage.py')).NATIVE_STAGES)
    assert build.validate_ui_profile_receipt(final, native, project)
    assert record['stages']['authored_effect'] and record['stages']['texture_label']
    path.write_bytes(path.read_bytes() + b' ')
    with pytest.raises(ValueError, match='selected receipt drift'):
        build.read_native_compilation(final, native, project)


if __name__ == '__main__':
    unittest.main()
