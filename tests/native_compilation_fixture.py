"""Retail diagnostic products and isolated edits through the production compiler."""
from copy import deepcopy
from functools import lru_cache
import os
from pathlib import Path
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT / 'tools') not in sys.path:
    sys.path.insert(0, str(ROOT / 'tools'))


@lru_cache(maxsize=24)
def _compiled(raw, elf, translator, entries, through):
    from native_compilation import compile_native_sources
    return compile_native_sources(raw, elf, ROOT / 'upstream/runtime', translator=translator,
                                  entries=entries, through=through)


def compile_sources(raw, elf, **options):
    from native_compilation import compile_native_sources
    return compile_native_sources(raw, elf, ROOT / 'upstream/runtime',
        translator=Path(os.environ['AT1_TRANSLATOR']), entries=Path(os.environ['AT1_ENTRIES']), **options)


def compilation(through='screen', *, raw=None, elf=None):
    raw = raw or os.environ.get('AT1_GENERATED')
    elf = elf or os.environ.get('AT1_ELF')
    translator, entries = os.environ.get('AT1_TRANSLATOR'), os.environ.get('AT1_ENTRIES')
    if not all((raw, elf, translator, entries)):
        pytest.skip('requires authenticated retail AT1_GENERATED, AT1_ELF, AT1_TRANSLATOR and AT1_ENTRIES')
    return _compiled(Path(raw), Path(elf), Path(translator), Path(entries), through)


def compile_until(output, through, *, raw=None, elf=None):
    product = compilation(through, raw=raw, elf=elf)
    product.write(Path(output))
    return deepcopy(product.stages[through])


def emit_features(source, elf, modes, *, stages=None):
    """Use production instruction plans with bounded CPU fixture consumers."""
    from native_plan import generate_native
    return generate_native(modes, source.original, source.raw, elf,
        Path(os.environ['AT1_TRANSLATOR']), Path(os.environ['AT1_ENTRIES']),
        stages=stages or modes)


def transform_stage(module, files, elf, *, original=None, **options):
    """Exercise an edit algorithm in isolation; this is never an admitted product."""
    from aot_stage import Compilation, SourceEdit
    source = Compilation(original or files, {}, {})
    with source.editing():
        return module.transform(SourceEdit(files), Path(elf), **options)


def write_stage_fixture(module, source, output, elf, **options):
    from aot_stage import COMPILATION_RECEIPT, RAW_RECEIPT, read_inputs, publish
    files = read_inputs(source)
    files.pop(RAW_RECEIPT, None)
    files.pop(COMPILATION_RECEIPT, None)
    result, metadata = transform_stage(module, files, elf, **options)
    publish(Path(output), result)
    return metadata


def assert_raw_mutations_rejected(tmp_path, mutations, *, raw=None, elf=None):
    """Keep source corruption cases at the one admission boundary."""
    import shutil
    from native_compilation import compile_native_sources
    raw = Path(raw or os.environ['AT1_GENERATED'])
    elf = Path(elf or os.environ['AT1_ELF'])
    source = Path(tmp_path) / 'raw-mutations'
    shutil.copytree(raw, source)
    for name, body in mutations:
        path = source / name
        before = path.read_bytes()
        try:
            path.write_bytes(body)
            with pytest.raises(ValueError, match='raw translation producer/inventory'):
                compile_native_sources(source, elf, ROOT / 'upstream/runtime')
        finally:
            path.write_bytes(before)


def planned_sources(raw, elf, modes, *, output=None, stages=None):
    """Use production decoder plans while preserving raw for independent oracles."""
    source = compilation('text', raw=raw, elf=elf)
    files, _ = emit_features(source, elf, modes, stages=stages)
    if output is not None:
        for name, value in files.items():
            if name.endswith('.hpp') and name != 'units.hpp':
                (Path(output) / name).write_bytes(value)
    return {name: value.decode('ascii') for name, value in files.items() if name.endswith('.cpp')}
