"""Contributors can diagnose and repair broken documentation with the public CLI."""
from pathlib import Path
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]


def test_check_and_repair_documentation_links(tmp_path):
    docs = tmp_path / 'docs'
    docs.mkdir()
    (docs / 'guide.md').write_text('# Сборка\n', encoding='utf-8')
    guide = tmp_path / 'README.md'
    guide.write_text('[Build](docs/guide.md#stale)\n`python tools/build.py`\n', encoding='utf-8')

    def check():
        return subprocess.run([sys.executable, ROOT / 'tools/check_docs.py', '--root', tmp_path],
                              capture_output=True, text=True)

    result = check()
    assert result.returncode != 0
    assert 'docs/guide.md#stale' in result.stdout and 'tools/build.py' in result.stdout
    (tmp_path / 'tools').mkdir()
    (tmp_path / 'tools/build.py').touch()
    guide.write_text('[Build](docs/guide.md#сборка)\n`python tools/build.py`\n', encoding='utf-8')
    result = check()
    assert result.returncode == 0, result.stdout
    assert '0 unresolved' in result.stdout
