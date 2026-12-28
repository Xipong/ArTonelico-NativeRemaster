"""Portable source-tree identity tests in disposable real Git worktrees."""
from __future__ import annotations

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[2]


class SourceTreeBindingTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.base = Path(self.temporary.name)
        self.repo = self.base / 'checkout'
        self.repo.mkdir()
        self.git('init', '-q')
        self.git('config', 'user.name', 'Source binding test')
        self.git('config', 'user.email', 'source-binding@example.invalid')
        self.git('config', 'commit.gpgsign', 'false')
        self.git('config', 'core.autocrlf', 'false')
        self.root = self.repo / 'upstream/runtime'
        self.root.mkdir(parents=True)
        (self.root / 'src').mkdir()
        (self.root / 'CMakeLists.txt').write_text('project(test-runtime)\n')
        (self.root / 'src/main.cpp').write_text('int main() { return 0; }\n')
        (self.repo / '.gitignore').write_text('*.o\nignored/\n')
        (self.repo / 'README.md').write_text('parent project\n')
        (self.repo / 'upstream/other').mkdir()
        (self.repo / 'upstream/other/CMakeLists.txt').write_text('project(test-other)\n')
        self.git('add', '.')
        self.git('commit', '-qm', 'base source')

    def git(self, *args):
        return subprocess.run(['git', '-C', str(self.repo), *args], check=True,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout

    def test_embedded_runtime_is_bound_and_rejects_edits_and_wrong_checkouts(self):
        sys.path.insert(0, str(PROJECT / 'tools'))
        try:
            from source_tree_binding import capture, validate
        finally:
            sys.path.pop(0)
        core = self.root / 'core'
        self.git('init', '-q', str(core))

        def dependency(*args):
            return self.git('-C', str(core), '-c', 'user.name=Core',
                            '-c', 'user.email=core@example.invalid', '-c', 'commit.gpgsign=false', *args)

        owner = core / 'cpu.hpp'
        owner.write_text('int instruction();\n')
        dependency('add', 'cpu.hpp')
        dependency('commit', '-qm', 'core')
        pin = dependency('rev-parse', 'HEAD').decode().strip()
        self.git('update-index', '--add', '--cacheinfo', '160000,' + pin + ',upstream/runtime/core')
        self.git('commit', '-qm', 'pin core')
        snapshot = capture(self.root)
        self.assertIn('core/cpu.hpp', snapshot['files'])
        validate(self.root, snapshot)
        owner.write_text('int other();\n')
        with self.assertRaises(ValueError):
            capture(self.root)
        dependency('commit', '-qam', 'different core')
        with self.assertRaises(ValueError):
            capture(self.root)
        dependency('checkout', '-q', '--detach', pin)
        validate(self.root, snapshot)

    def test_clean_build_identity_matches_a_reviewed_tree_and_rejects_staged_edits(self):
        sys.path.insert(0, str(PROJECT / 'tools'))
        try:
            from source_tree_binding import capture, clean_identity, validate
        finally:
            sys.path.pop(0)
        self.assertEqual(clean_identity(self.root), validate(self.root, capture(self.root)))

        path = self.root / 'src/main.cpp'
        original = path.read_bytes()
        path.write_text('int staged;')
        self.git('add', str(path))
        path.write_bytes(original)
        with self.assertRaisesRegex(ValueError, 'runtime source is modified'):
            clean_identity(self.root)

    def test_staged_and_untracked_sources_are_verified_after_relocation(self):
        source = self.root / 'src/дополнение.cpp'
        source.write_text('int value = 2;\n')
        self.git('add', '--', str(source))
        (self.root / 'added.hpp').write_text('#pragma once\n')
        output = self.base / 'binding.json'
        script = PROJECT / 'tools/source_tree_binding.py'

        def invoke(operation, root, option):
            return subprocess.run([sys.executable, script, operation, '--root', root, option, output],
                                  capture_output=True, text=True)

        result = invoke('snapshot', self.root, '--output')
        self.assertEqual(result.returncode, 0, result.stderr)
        expected = output.read_bytes()
        relocated = self.base / 'checkout with spaces'
        self.repo.rename(relocated)
        root = relocated / 'upstream/runtime'
        result = invoke('check', root, '--binding')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)['modified_files'], 2)
        (root / 'added.hpp').write_text('// unapproved change\n')
        self.assertNotEqual(invoke('check', root, '--binding').returncode, 0)
        self.assertEqual(output.read_bytes(), expected)

    def test_cli_requires_fresh_external_output_and_check_is_read_only(self):
        script = PROJECT / 'tools/source_tree_binding.py'

        def run(*args):
            return subprocess.run([sys.executable, str(script), *map(str, args)],
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

        internal = self.root / 'binding.json'
        result = run('snapshot', '--root', self.root, '--output', internal)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('outside the source root', result.stderr)
        self.assertFalse(internal.exists())
        output = self.base / 'binding.json'
        result = run('snapshot', '--root', self.root, '--output', output)
        self.assertEqual(result.returncode, 0, result.stderr)
        expected = output.read_bytes()
        index = (self.repo / '.git/index').read_bytes()
        # A content-identical file with stale stat data must not cause git diff
        # to rewrite the source checkout's index during a read-only check.
        (self.root / 'src/main.cpp').touch()
        result = run('check', '--root', self.root, '--binding', output)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)['modified_files'], 0)
        self.assertEqual(output.read_bytes(), expected)
        self.assertEqual((self.repo / '.git/index').read_bytes(), index)
        self.assertNotEqual(run('snapshot', '--root', self.root, '--output', output).returncode, 0)
        self.assertEqual(output.read_bytes(), expected)


if __name__ == '__main__':
    unittest.main()
