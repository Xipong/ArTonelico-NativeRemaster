"""Compare the bound HiP writer against retail AOT through channel 1 and VIF1."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'


def test_hip_matrix_ref_writer(tmp_path, monkeypatch):
    generated = os.environ.get('AT1_GENERATED')
    elf = os.environ.get('AT1_ELF')
    if not generated or not elf:
        pytest.skip('needs original AT1_GENERATED and AT1_ELF')
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_authored_effect_units as adapter

    adapter.authenticate_elf(Path(elf).read_bytes())
    name = adapter.HIP_MATRIX_UNIT
    generated = Path(generated)
    source = (generated / name).read_bytes().decode('ascii')
    lo, hi, _ = adapter.HIP_MATRIX_REF
    assert name in adapter.units_for(adapter.PRODUCTION)
    changed = adapter.graph_unit(name, source)
    assert changed.count('::write_matrix_ref(c);') == 1
    assert 'L_0032EE1C:' in changed and 'L_0032EF80:' in changed
    assert 'L_0032EF40:' not in changed and 'case 263u: goto L_0032EE44;' in changed
    # Earlier error paths retain their shared, original register restore.
    assert adapter.body(changed, hi, 0x32ef80) == adapter.body(source, hi, 0x32ef80)
    original_body = adapter.body(source, lo, hi)
    for edited, reason in (
        (source.replace(original_body, original_body.replace('0x7FFF0000u', '0x7FFE0000u', 1), 1), 'body drift'),
        (source.replace('case 263u: goto L_0032EE44;', 'case 263u: goto L_0032EE3C;', 1), 'entry drift'),
        (source.replace('case 263u: goto L_0032EE44;', 'case 263u: goto L_0032EED0;', 1), 'continuation'),
    ):
        with pytest.raises(ValueError, match=reason):
            adapter.graph_unit(name, edited)

    (tmp_path / 'hip_matrix_ref_original.inc').write_text(adapter.body(source, lo, 0x32ef80))
    (tmp_path / 'hip_matrix_ref_transformed.inc').write_text(adapter.body(changed, lo, 0x32ef80))
    full_unit = tmp_path / name
    full_unit.write_text(changed)
    cxx = shlex.split(os.environ.get('CXX', 'clang++'))
    common = cxx + ['-std=c++20', '-I' + str(RUNTIME / 'include'),
                    '-I' + str(RUNTIME.parent / 'engine/include'), '-I' + str(ROOT / 'native')]
    subprocess.run(common + ['-fsyntax-only', '-I' + str(generated), str(full_unit)], check=True, timeout=60)
    exe = tmp_path / ('hip-matrix-ref.exe' if sys.platform == 'win32' else 'hip-matrix-ref')
    subprocess.run(common + ['-O2', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-pthread',
                   '-I' + str(RUNTIME / 'src'), '-I' + str(tmp_path), str(ROOT / 'tests/hip_matrix_ref_cpu.cpp'),
                   *(str(RUNTIME / 'src' / s) for s in ('dmac.cpp', 'vif.cpp', 'gs/queue.cpp')),
                   '-o', str(exe)], check=True, timeout=120)
    run = subprocess.run([exe], capture_output=True, text=True, timeout=60)
    assert run.returncode == 0, run.stderr
    assert '2048 writer comparisons, 8 live DMA/VIF1 transfers' in run.stdout
