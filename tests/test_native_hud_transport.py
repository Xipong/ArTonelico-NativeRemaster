"""Real DMA/GIF owners with immutable HUD endpoint provenance and original fallback."""
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_native_hud_transport(tmp_path):
    from test_native_packet_transport import production_transport_source

    (tmp_path / 'native_packet_transport_runtime.hpp').write_text(production_transport_source())
    binary = tmp_path / 'native-hud-transport'
    built = subprocess.run([
        'g++', '-std=c++20', '-DPS2_GPU', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-function', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(tmp_path), '-I' + str(ROOT / 'native'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/src'),
        str(ROOT / 'tests/native_hud_transport_cpu.cpp'), '-o', str(binary),
    ], capture_output=True, text=True, timeout=90)
    assert built.returncode == 0, built.stdout + built.stderr
    run = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60,
                         env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert run.returncode == 0, run.stdout + run.stderr
    assert 'NATIVE_HUD_TRANSPORT PASS' in run.stdout
    print(run.stdout.strip())
