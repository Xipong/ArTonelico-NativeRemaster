"""Documentation routing works without a build, retail data or network access."""
from pathlib import Path
import importlib.util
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


if __name__ == '__main__':
    unittest.main()
