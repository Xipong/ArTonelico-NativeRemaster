"""Final screen edits are part of the one native compilation product."""
from copy import deepcopy
import json
from pathlib import Path
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import build_windows as build
from aot_stage import COMPILATION_RECEIPT
from native_compilation_fixture import compilation


def test_bound_source_screen_transition(tmp_path):
    product = compilation()
    output = tmp_path / 'screen'
    product.write(output)
    path = output / COMPILATION_RECEIPT
    native = {'elf_sha256': product.raw['inputs']['elf'],
              'native_compilation': build.file_binding(path)}
    assert build.read_native_compilation(output, native) == product.record
    with pytest.raises(ValueError, match='fresh disjoint'):
        product.write(output)
    with pytest.raises(ValueError, match='selected receipt drift'):
        build.read_native_compilation(output, {'elf_sha256': native['elf_sha256']})
    record = deepcopy(product.record)
    record['sources']['upstream/runtime/runtime/include/at1_ui_screen.hpp'] = '0' * 64
    path.write_text(json.dumps(record))
    native['native_compilation'] = build.file_binding(path)
    with pytest.raises(ValueError, match='provenance drift'):
        build.read_native_compilation(output, native)
