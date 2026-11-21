"""Pinned raw and text-stage inputs for retail CPU witnesses, never player output."""
import os
from pathlib import Path


import pytest


@pytest.fixture
def raw_aot(monkeypatch):
    raw = os.environ.get('AT1_SYSTEM_MENU_GENERATED') or os.environ.get('AT1_GENERATED')
    elf = os.environ.get('AT1_ELF')
    if elf:
        assert Path(elf).is_file(), f'ELF not found: {elf}'
    if raw:
        assert Path(raw).is_dir(), f'raw AOT directory not found: {raw}'
    if not raw or not elf:
        pytest.skip('requires pinned AT1_ELF and raw AOT units (portable --aot)')
    monkeypatch.setenv('AT1_SYSTEM_MENU_GENERATED', raw)
    return Path(raw)


@pytest.fixture
def wide_stage(tmp_path, monkeypatch):
    elf = os.environ.get('AT1_ELF')
    explicit = os.environ.get('AT1_WIDE_GENERATED')
    raw = os.environ.get('AT1_GENERATED')
    if elf:
        assert Path(elf).is_file(), f'ELF not found: {elf}'
    if explicit:
        stage = Path(explicit)
        assert stage.is_dir(), f'text-stage AOT directory not found: {stage}'
    elif raw:
        assert Path(raw).is_dir(), f'raw AOT directory not found: {raw}'
    if not elf or not (explicit or raw):
        pytest.skip('requires pinned AT1_ELF and text-stage AOT (or portable --aot)')
    if not explicit:
        # Only the serial portable runner supplies this fresh run-owned path;
        # a direct pytest invocation builds privately rather than writing by its inputs.
        stage = Path(os.environ.get('AT1_PORTABLE_TEXT_STAGE', tmp_path / 'text-stage'))
        if not (stage / 'at1-text-instrumentation.json').is_file():
            monkeypatch.syspath_prepend(str(Path(__file__).resolve().parents[1] / 'tools'))
            import instrument_text_units as text
            text.instrument(Path(raw), stage, Path(elf), text.snapshot(Path(raw), Path(elf)))
    monkeypatch.setenv('AT1_WIDE_GENERATED', str(stage))
    return stage


@pytest.fixture
def desktop_text_inputs(request, monkeypatch):
    """Desktop branch witnesses also accept the old explicitly supplied private bundle."""
    if not any(os.environ.get(key) for key in ('AT1_ELF', 'AT1_GENERATED', 'AT1_WIDE_GENERATED')):
        private = os.environ.get('AT1_PRIVATE_ROOT')
        if private:
            elf = Path(private) / 'retail-files/SLPS_256.04'
            stage = Path(private) / 'generated/retail-2f0a3fe2-text-ascii'
            if not elf.is_file() or not stage.is_dir():
                pytest.skip('private exact-retail ELF/text-stage AOT unavailable')
            monkeypatch.setenv('AT1_ELF', str(elf))
            monkeypatch.setenv('AT1_WIDE_GENERATED', str(stage))
    stage = request.getfixturevalue('wide_stage')
    return Path(os.environ['AT1_ELF']), stage
