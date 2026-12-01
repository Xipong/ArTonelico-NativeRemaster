"""Documentation routing works without a build, retail data or network access."""
from pathlib import Path
import importlib.util
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('check_docs', ROOT / 'tools/check_docs.py')
docs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(docs)


class DocumentationLinks(unittest.TestCase):
    def test_source_tree_links_anchors_and_command_paths(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'docs').mkdir()
            (root / 'tools').mkdir()
            (root / 'tools/check.py').write_text('pass\n')
            (root / 'docs/current.md').write_text(
                '# Текущий `контракт`\n\n## Повтор\n\n## Повтор\n', encoding='utf-8')
            (root / 'README.md').write_text(
                '[Contract](docs/current.md#текущий-контракт)\n'
                '[Duplicate](docs/current.md#повтор-1)\n'
                '[External](https://example.invalid/not-fetched)\n'
                '```sh\npython3 -B tools/check.py\n```\n'
                '```text\n[Example only](missing.md#anchor)\n```\n', encoding='utf-8')
            self.assertEqual(docs.check(root), ([], 2, 1))
            with (root / 'README.md').open('a') as file:
                file.write('[Lost](docs/lost.md)\n[Stale](docs/current.md#old)\n'
                           '`python tools/gone.py`\n[Outside](../outside.md)\n')
            errors, links, commands = docs.check(root)
            self.assertEqual((len(errors), links, commands), (4, 5, 2))
            for diagnosis in ('missing link', 'missing anchor', 'missing command script', 'escapes repository'):
                self.assertTrue(any(diagnosis in error for error in errors), errors)

    def test_no_git_inventory_admits_only_scoped_docs_in_excluded_directories(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name, title in (('.github/AGENTS.md', 'CI'), ('game-data/AGENTS.md', 'Components')):
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(f'# {title}\n', encoding='utf-8')
            for name in ('.github/notes.md', 'game-data/notes.md'):
                (root / name).write_text('[Ignored neighbor](missing.md)\n', encoding='utf-8')
            agent = root / 'AGENTS.md'
            agent.write_text('[CI](.github/AGENTS.md#ci)\n[Data](game-data/AGENTS.md#components)\n',
                             encoding='utf-8')
            self.assertEqual(docs.check(root), ([], 2, 0))
            self.assertEqual(docs.repository_files(root),
                             {agent, root / '.github/AGENTS.md', root / 'game-data/AGENTS.md'})
            with agent.open('a') as file:
                file.write('[Other CI](.github/notes.md)\n[Other data](game-data/notes.md)\n')
            errors, links, commands = docs.check(root)
            self.assertEqual((links, commands), (4, 0))
            self.assertEqual(errors, ['AGENTS.md:3: link is not a source file: .github/notes.md',
                                      'AGENTS.md:4: link is not a source file: game-data/notes.md'])

    def test_suite_path_on_command_continuation_is_checked(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'tests').mkdir()
            (root / 'tests/run_portable.py').touch()
            (root / 'README.md').write_text(
                '```sh\npython tests/run_portable.py \\\n'
                '  --suite tests/rendering/test_stale.py\n```\n', encoding='utf-8')
            errors, _, commands = docs.check(root)
            self.assertEqual(commands, 2)
            self.assertEqual(errors, ['README.md:3: missing command script: tests/rendering/test_stale.py'])

    def test_headings_ignore_code_fences_and_keep_explicit_anchors(self):
        text = '# Alpha\n# Alpha\n## Alpha-1\n<a id="explicit"></a>\n```text\n# Hidden\n```\n'
        self.assertEqual(docs.heading_anchors(text), {'alpha', 'alpha-1', 'alpha-1-1', 'explicit'})

    def test_maintained_runtime_docs_are_checked_but_vendored_docs_are_not(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            runtime = root / 'upstream/runtime'
            runtime.mkdir(parents=True)
            (runtime / 'AGENTS.md').write_text('[Missing owner](gone.cpp)\n')
            vendor = runtime / 'third_party/library'
            vendor.mkdir(parents=True)
            (vendor / 'README.md').write_text('[Upstream guide](not-shipped.md)\n')
            errors, links, _ = docs.check(root)
            self.assertEqual(links, 1)
            self.assertEqual(errors, ['upstream/runtime/AGENTS.md:1: missing link: gone.cpp'])

    def test_new_docs_are_checked_and_ignored_local_files_cannot_mask_removed_links(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            subprocess.run(['git', 'init', '-q', str(root)], check=True)
            (root / '.gitignore').write_text('retired.md\n')
            (root / 'README.md').write_text('[Removed guide](retired.md)\n')
            (root / 'retired.md').write_text('# Left over in this workspace\n')
            subprocess.run(['git', '-C', str(root), 'add', '.gitignore', 'README.md'], check=True)
            (root / 'AGENTS.md').write_text('[New invalid link](missing.md)\n')
            errors, links, _ = docs.check(root)
            self.assertEqual(links, 2)
            self.assertEqual(errors, ['AGENTS.md:1: missing link: missing.md',
                                      'README.md:1: link is not a source file: retired.md'])


if __name__ == '__main__':
    unittest.main()
