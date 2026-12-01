"""Portable source-tree identity tests in disposable real Git worktrees."""
from __future__ import annotations

import copy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

PROJECT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(PROJECT / 'tools'))
import source_tree_binding as binding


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

    def test_clean_nested_tree_has_all_sources_and_no_modified_sources(self):
        snapshot = binding.capture(self.root)
        self.assertEqual(snapshot['format'], 'at1-source-tree-v1')
        self.assertEqual(snapshot['root_prefix'], 'upstream/runtime')
        self.assertEqual(set(snapshot['files']), {'CMakeLists.txt', 'src/main.cpp'})
        self.assertEqual(snapshot['diff_sha256'], hashlib.sha256(b'').hexdigest())
        identity = binding.validate(self.root, snapshot)
        self.assertEqual(identity['modified_files'], {})
        self.assertEqual(identity['source_files'], snapshot['files'])
        self.assertEqual(identity['revision'], snapshot['base_revision'])
        self.assertRegex(identity['manifest_sha256'], r'^[0-9a-f]{64}$')
        top = binding.capture(self.repo)
        self.assertEqual(top['root_prefix'], '')
        self.assertIn('upstream/runtime/src/main.cpp', top['files'])

    def test_unrelated_parent_dirt_does_not_change_nested_identity(self):
        before = binding.capture(self.root)
        (self.repo / 'README.md').write_text('unrelated dirty parent\n')
        (self.repo / 'untracked.txt').write_text('unrelated untracked parent\n')
        (self.repo / 'upstream/other/CMakeLists.txt').write_text('unrelated component edit\n')
        self.git('add', 'README.md')
        self.assertEqual(binding.capture(self.root), before)
        self.assertEqual(binding.validate(self.root, before)['modified_files'], {})

    def test_tracked_untracked_and_staged_sources_are_bound(self):
        (self.root / 'src/main.cpp').write_text('int main() { return 1; }\n')
        (self.root / 'new.hpp').write_text('#pragma once\n')
        (self.root / 'src/с пробелом.cpp').write_text('// staged Unicode path\n')
        self.git('add', 'upstream/runtime/src/с пробелом.cpp')
        snapshot = binding.capture(self.root)
        identity = binding.validate(self.root, snapshot)
        self.assertEqual(set(identity['modified_files']),
                         {'src/main.cpp', 'new.hpp', 'src/с пробелом.cpp'})
        self.assertEqual(set(identity['source_files']), set(snapshot['files']))
        self.assertNotEqual(snapshot['diff_sha256'], hashlib.sha256(b'').hexdigest())

    def test_extra_source_and_ignored_build_products(self):
        snapshot = binding.capture(self.root)
        (self.root / 'scratch.o').write_bytes(b'ignored object')
        (self.root / 'ignored').mkdir()
        (self.root / 'ignored/cache.cpp').write_text('// ignored temporary\n')
        self.assertEqual(binding.capture(self.root), snapshot)
        (self.root / 'extra.cpp').write_text('// new source\n')
        with self.assertRaisesRegex(ValueError, 'inventory drift'):
            binding.validate(self.root, snapshot)

    def test_deleted_working_or_staged_files_are_refused(self):
        snapshot = binding.capture(self.root)
        (self.root / 'src/main.cpp').unlink()
        with self.assertRaisesRegex(ValueError, 'missing/unreadable'):
            binding.capture(self.root)
        self.git('add', '-u')
        with self.assertRaisesRegex(ValueError, 'deleted/renamed'):
            binding.validate(self.root, snapshot)

    def test_staged_rename_requires_a_committed_new_baseline(self):
        self.git('mv', 'upstream/runtime/src/main.cpp', 'upstream/runtime/src/renamed.cpp')
        with self.assertRaisesRegex(ValueError, 'deleted/renamed'):
            binding.capture(self.root)
        self.git('commit', '-qm', 'rename source')
        snapshot = binding.capture(self.root)
        self.assertIn('src/renamed.cpp', snapshot['files'])
        self.assertNotIn('src/main.cpp', snapshot['files'])
        self.assertEqual(binding.validate(self.root, snapshot)['modified_files'], {})

    def test_content_hash_and_diff_tampering_are_refused(self):
        snapshot = binding.capture(self.root)
        bad = copy.deepcopy(snapshot)
        bad['files']['src/main.cpp'] = '0' * 64
        with self.assertRaisesRegex(ValueError, 'content drift: src/main.cpp'):
            binding.validate(self.root, bad)
        bad = copy.deepcopy(snapshot)
        bad['diff_sha256'] = '0' * 64
        with self.assertRaisesRegex(ValueError, 'diff drift'):
            binding.validate(self.root, bad)
        (self.root / 'src/main.cpp').write_text('int changed;\n')
        with self.assertRaisesRegex(ValueError, 'content drift'):
            binding.validate(self.root, snapshot)

    def test_revision_and_root_prefix_drift_are_refused(self):
        snapshot = binding.capture(self.root)
        with self.assertRaisesRegex(ValueError, 'root prefix drift'):
            binding.validate(self.repo / 'upstream/other', snapshot)
        (self.repo / 'README.md').write_text('new parent revision\n')
        self.git('add', 'README.md')
        self.git('commit', '-qm', 'parent-only commit')
        with self.assertRaisesRegex(ValueError, 'revision drift'):
            binding.validate(self.root, snapshot)

    def test_symlink_files_roots_and_tracked_entries_are_refused(self):
        outside = self.base / 'outside.txt'
        outside.write_text('not source\n')
        link = self.root / 'external.hpp'
        link.symlink_to(outside)
        with self.assertRaisesRegex(ValueError, 'symlink'):
            binding.capture(self.root)
        link.unlink()
        root_link = self.base / 'root-link'
        root_link.symlink_to(self.root, target_is_directory=True)
        with self.assertRaisesRegex(ValueError, 'symlink'):
            binding.capture(root_link)
        link.symlink_to(outside)
        self.git('add', 'upstream/runtime/external.hpp')
        with self.assertRaisesRegex(ValueError, 'symlink'):
            binding.capture(self.root)

    def test_hidden_index_flags_do_not_hide_source_changes(self):
        for flag in ('assume-unchanged', 'skip-worktree'):
            with self.subTest(flag=flag):
                self.git('update-index', '--' + flag, 'upstream/runtime/src/main.cpp')
                with self.assertRaisesRegex(ValueError, 'index flags'):
                    binding.capture(self.root)
                self.git('update-index', '--no-' + flag, 'upstream/runtime/src/main.cpp')

    @unittest.skipUnless(hasattr(os, 'mkfifo'), 'FIFO fixture needs POSIX')
    def test_nonregular_untracked_file_is_refused_without_opening(self):
        os.mkfifo(self.root / 'pipe.cpp')
        with self.assertRaisesRegex(ValueError, 'not a regular file'):
            binding.capture(self.root)

    def test_manifest_schema_paths_and_duplicate_keys_are_strict(self):
        snapshot = binding.capture(self.root)
        for name in ('../escape.cpp', '/absolute.cpp', 'a\\b.cpp', 'src/../main.cpp'):
            bad = copy.deepcopy(snapshot)
            bad['files'][name] = '0' * 64
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'relative path'):
                binding.validate(self.root, bad)
        path = self.base / 'duplicate.json'
        path.write_text('{"format":"at1-source-tree-v1","format":"at1-source-tree-v1"}')
        with self.assertRaisesRegex(ValueError, 'duplicate'):
            binding.validate(self.root, path)
        for key, value in (('extra', True), ('format', 'legacy'), ('base_revision', True)):
            bad = copy.deepcopy(snapshot)
            bad[key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                binding.validate(self.root, bad)

    def test_capture_rejects_changes_during_enumeration(self):
        original = binding._file
        changed = False

        def mutate_after_read(root, name):
            nonlocal changed
            result = original(root, name)
            if not changed:
                changed = True
                (root / 'src/main.cpp').write_text('int concurrent_change;\n')
            return result

        with patch.object(binding, '_file', side_effect=mutate_after_read):
            with self.assertRaisesRegex(ValueError, 'changed during snapshot'):
                binding.capture(self.root)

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
