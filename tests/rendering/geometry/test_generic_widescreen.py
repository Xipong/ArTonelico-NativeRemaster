"""Exercise retail list alignment and geometry with the generated desktop producers."""
import os
from pathlib import Path
import sys

if __name__ == '__main__':
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from native_fixture_build import ROOT, SANITIZERS, SECTIONS, run_native
from rendering.geometry.geometry_probe import ASAN, HERE, WIDESCREEN, build_with_owners


def test_generic_widescreen(request, tmp_path, monkeypatch):
    if elf := os.environ.get('AT1_RETAIL_ELF'):
        monkeypatch.setenv('AT1_ELF', elf)
    if generated := os.environ.get('AT1_GENERATED_DIR'):
        monkeypatch.setenv('AT1_WIDE_GENERATED', generated)
    wide_stage = request.getfixturevalue('wide_stage')
    elf = Path(os.environ['AT1_ELF'])

    # Compile complete units. A call into an unrelated, unlinked guest routine
    # fails at runtime; there are no substitutes for the menu or text draw paths.
    runtime = ROOT / 'upstream/runtime'
    includes = [wide_stage, ROOT / 'native', runtime / 'engine/include',
                Path(os.environ.get('AT1_RUNTIME_INCLUDE', runtime / 'runtime/include')).resolve()]
    exe = build_with_owners(
        tmp_path / 'geometry', (wide_stage / 'unit_0005.cpp', wide_stage / 'unit_0006.cpp'),
        (HERE / 'generic_widescreen_cpu.cpp', WIDESCREEN), includes,
        owner_flags=('-ffp-contract=off',), probe_flags=(*SECTIONS, *SANITIZERS, '-Wl,--gc-sections'),
    )
    run_native(exe, elf, timeout=60, environment=ASAN,
               expect=('PASS: generic frame/scroll/highlight/icon/number geometry + caller/stack refusal',))


if __name__ == '__main__':
    import pytest
    raise SystemExit(pytest.main([__file__]))
