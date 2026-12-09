"""Relocated SOURCE compilation preserves code and binds the current source owners."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

from native_compilation_fixture import compilation

ROOT = Path(__file__).resolve().parents[1]


@pytest.mark.parametrize('role', ['ui_text', 'name_text', 'texture_label'])
def test_relocated_compiler_preserves_aot_and_current_source_identity(tmp_path, raw_aot, role):
    project = tmp_path / 'relocated project'
    for folder in ('tools', 'config', 'native', 'upstream/runtime'):
        shutil.copytree(ROOT / folder, project / folder,
                        ignore=shutil.ignore_patterns('__pycache__', '.git'))
    elf = Path(os.environ['AT1_ELF'])
    output = tmp_path / 'compiled'
    result = subprocess.run([sys.executable, '-B', project / 'tools/native_compilation.py',
                             '--input', raw_aot, '--elf', elf, '--output', output],
                            cwd=project, capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    product = compilation(raw=raw_aot, elf=elf)
    for name, expected in product.files.items():
        assert (output / name).read_bytes() == expected, name

    import build_windows as build
    from aot_stage import COMPILATION_RECEIPT
    record_path = output / COMPILATION_RECEIPT
    native = {'elf_sha256': product.raw['inputs']['elf'],
              'native_compilation': build.file_binding(record_path)}
    assert build.read_native_compilation(output, native, project) == json.loads(record_path.read_text())
    script = project / f'tools/instrument_{role}_units.py'
    with script.open('ab') as modified:
        modified.write(b'\n# changed source owner after compilation\n')
    with pytest.raises(ValueError, match='source provenance drift'):
        build.read_native_compilation(output, native, project)
