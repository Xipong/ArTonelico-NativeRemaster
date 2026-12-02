"""Retired repository entry points cannot silently become supported again."""
from pathlib import Path
import importlib.util
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('audit_repository', ROOT / 'tools/audit_repository.py')
audit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(audit)


def clean_tree(root: Path) -> None:
    for name in (*audit.REQUIRED_ENTRYPOINTS, *audit.REQUIRED_SCOPED_AGENTS):
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('fixture\n', encoding='utf-8')


class RepositoryHygiene(unittest.TestCase):
    def test_current_repository_has_only_current_entry_points(self):
        self.assertEqual(audit.check(ROOT), [])

    def test_retired_path_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            clean_tree(root)
            retired = root / 'upstream/runtime/scripts/replay.py'
            retired.parent.mkdir(parents=True, exist_ok=True)
            retired.write_text('pass\n', encoding='utf-8')
            self.assertIn(
                'retired path returned: upstream/runtime/scripts/replay.py',
                audit.check(root),
            )

    def test_no_git_inventory_checks_build_docs_but_ignores_root_outputs(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            clean_tree(root)
            for name in ('docs/build/source-bindings.md',
                         'build/.github/workflows/temporary.yml',
                         'out/.github/workflows/temporary.yml'):
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text('fixture\n', encoding='utf-8')
            self.assertEqual(audit.check(root), ['retired path returned: docs/build/source-bindings.md'])

    def test_root_notes_and_nested_workflows_are_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            clean_tree(root)
            (root / 'OLD_PLAN.md').write_text('stale\n', encoding='utf-8')
            workflow = root / 'upstream/runtime/.github/workflows/ci.yml'
            workflow.parent.mkdir(parents=True, exist_ok=True)
            workflow.write_text('name: stale\n', encoding='utf-8')
            errors = audit.check(root)
            self.assertIn('root documentation must live under docs/: OLD_PLAN.md', errors)
            self.assertIn('nested automation is not supported: upstream/runtime/.github/workflows/ci.yml', errors)


if __name__ == '__main__':
    unittest.main()
