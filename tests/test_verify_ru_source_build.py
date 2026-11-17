#!/usr/bin/env python3
"""Fast model/game-free guards for the isolated SOURCE verification runner."""
import importlib.util
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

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

    def test_binding_verifies_content_and_canonical_relative_names(self):
        (self.root / 'good.hpp').write_bytes(b'original')
        binding = {'base_revision': runner.BASE, 'files': {'good.hpp': runner.sha(self.root / 'good.hpp')}}
        self.assertEqual(runner.check_binding(self.root, binding), 1)
        (self.root / 'good.hpp').write_bytes(b'tampered')
        with self.assertRaisesRegex(ValueError, 'binding mismatch'):
            runner.check_binding(self.root, binding)
        binding['files'] = {'../escape.hpp': '0' * 64}
        with self.assertRaisesRegex(ValueError, 'unsafe relative'):
            runner.check_binding(self.root, binding)


    def test_name_stage_is_optional_but_follows_ui_for_complete_module(self):
        self.assertEqual(runner.stages_for(self.root), runner.STAGES)
        header = self.root / 'runtime/include/at1_name_text.hpp'
        source = self.root / 'runtime/src/at1_name_text.cpp'
        header.parent.mkdir(parents=True)
        header.write_text('// source')
        with self.assertRaisesRegex(ValueError, 'partial'):
            runner.stages_for(self.root)
        source.parent.mkdir(parents=True)
        source.write_text('// source')
        self.assertEqual(runner.stages_for(self.root), (*runner.STAGES, 'name_text'))
        source.unlink()
        source.symlink_to(header)
        with self.assertRaisesRegex(ValueError, 'symlink'):
            runner.stages_for(self.root)

    def test_native_slices_are_atomic_and_last_after_names(self):
        paths=[self.root/'runtime'/sub/(stem+ext)
               for stem in ('at1_native_resources','at1_native_lzr','at1_native_music','at1_name_text')
               for sub,ext in (('include','.hpp'),('src','.cpp'))]
        paths[0].parent.mkdir(parents=True)
        paths[0].write_text('// header')
        with self.assertRaisesRegex(ValueError,'partial'):
            runner.stages_for(self.root)
        for path in paths:
            path.parent.mkdir(parents=True,exist_ok=True)
            path.write_text('// source')
        self.assertEqual(runner.stages_for(self.root),(*runner.STAGES,'name_text','resource','audio'))
        paths[1].unlink();paths[1].symlink_to(paths[0])
        with self.assertRaisesRegex(ValueError,'symlink'):
            runner.stages_for(self.root)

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
        (native / 'hw_sync_wgsl.cpp').write_bytes(b'// actual CMake-generated shader unit')
        commands = [{'file': 'C:/generated/table.cpp'},
                    {'file': 'C:/runtime/runtime/src/memory.cpp'},
                    {'file': 'Z:/mapped build/hw_sync_wgsl.cpp'}]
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
            commands[-1]['file'] = 'C:/foreign/hw_sync_wgsl.cpp'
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


if __name__ == '__main__':
    unittest.main()
