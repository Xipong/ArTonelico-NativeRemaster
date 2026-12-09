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
def _compiled(raw, elf, through):
    from native_compilation import compile_native_sources
    return compile_native_sources(raw, elf, ROOT / 'upstream/runtime', through=through)


def compilation(through='screen', *, raw=None, elf=None):
    raw = raw or os.environ.get('AT1_GENERATED')
    elf = elf or os.environ.get('AT1_ELF')
    if not raw or not elf:
        pytest.skip('requires authenticated retail AT1_GENERATED and AT1_ELF')
    return _compiled(Path(raw), Path(elf), through)


def compile_until(output, through, *, raw=None, elf=None):
    product = compilation(through, raw=raw, elf=elf)
    product.write(Path(output))
    return deepcopy(product.stages[through])


def transform_stage(module, files, elf, *, original=None, **options):
    """Exercise an edit algorithm in isolation; this is never an admitted product."""
    from aot_stage import Compilation, SourceEdit
    source = Compilation(original or files, {}, {})
    with source.editing():
        return module.transform(SourceEdit(files), Path(elf), **options)


def write_stage_fixture(module, source, output, elf, **options):
    from aot_stage import RAW_RECEIPT, read_inputs, publish
    files = read_inputs(source)
    files.pop(RAW_RECEIPT, None)
    result, metadata = transform_stage(module, files, elf, **options)
    publish(Path(output), result)
    return metadata
