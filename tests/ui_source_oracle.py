"""Bounded UI execution fixtures share the production decoded feature compiler."""
from functools import lru_cache
from pathlib import Path
import os


@lru_cache(maxsize=None)
def ui_features(raw=None, elf=None, dialogue=False):
    from native_compilation_fixture import compilation, emit_features
    elf = Path(elf or os.environ['AT1_ELF'])
    source = compilation('text', raw=raw, elf=elf)
    modes = ('fastboot', 'text', *(('dialogue_pointer',) if dialogue else ()), 'ui_text')
    files, metadata = emit_features(source, elf, modes)
    return files, metadata['ui_text']


def write_ui_text_fixture(output, *, raw, elf, dialogue=False):
    from aot_stage import publish
    files, metadata = ui_features(raw, elf, dialogue)
    publish(output, files)
    return metadata


def observer_prefix(pc, files, original):
    """Slice actual emitted observers before a retained original instruction.

    This is only a fixture boundary for controlling native versus raw execution;
    it does not author an alternative observer or accept a modified producer.
    """
    from aot_slices import unit_file
    name = unit_file(pc)
    label = f'L_{pc:08X}:\n'
    stock = original[name].decode().split(label, 1)[1].splitlines(keepends=True)[0]
    native = files[name].decode().split(label, 1)[1]
    assert stock.strip() and stock in native
    return native[:native.index(stock)]


@lru_cache(maxsize=None)
def wide_features(raw=None, elf=None, *, texture_readiness=False):
    """Compile the actual observers; retain raw independently for CPU oracles."""
    from native_compilation_fixture import compilation, emit_features
    elf = Path(elf or os.environ['AT1_ELF'])
    source = compilation('text', raw=raw, elf=elf)
    modes = ('widescreen', 'texture_readiness') if texture_readiness else ('widescreen',)
    files, _ = emit_features(source, elf, modes)
    return source.original, files
