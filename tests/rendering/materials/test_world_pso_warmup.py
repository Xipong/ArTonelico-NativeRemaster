"""Run the real scene PSO startup and draw cache against inert WebGPU entrypoints."""
from __future__ import annotations

import os
from pathlib import Path
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[3]


@pytest.fixture(scope="module")
def world_pso_probe(tmp_path_factory):
    work = tmp_path_factory.mktemp("world-psos")
    binary = work / "world-pso-warmup"
    runtime = ROOT / "upstream/runtime"
    source = (runtime / "runtime/src/gs/gpu/hwdraw.cpp").read_text()
    # Keep the production classification, descriptors, lookup and startup logic
    # together. The rest of the renderer owns GPU work outside this fixture.
    ranges = [
        ("WGPUStringView sv(", "bool scene_overbright_source_over("),
        ("struct Gpu {", "WGPUBuffer make_buffer("),
        ("WGPUBlendFactor factor_of(", "WGPUBindGroupLayout make_layout("),
        ("static bool warm_pipeline_key(", "static bool init_scene("),
    ]
    (work / "world_pso_warmup_production.inc").write_text(
        "\n".join(source[source.index(start):source.index(end, source.index(start))]
                  for start, end in ranges)
    )
    includes = [
        work,
        ROOT / "native",
        runtime / "runtime/include",
        runtime / "runtime/src",
        runtime / "engine/include",
        ROOT / "third_party/webgpu-headers/include",
    ]
    subprocess.run(
        [
            "g++", "-std=c++20", "-O1", "-pthread",
            *(f"-I{path}" for path in includes),
            str(Path(__file__).with_name("world_pso_warmup_cpu.cpp")), "-o", str(binary),
        ],
        check=True,
    )
    return binary


@pytest.mark.parametrize("mode", ("serial", "batch", "batch-retry", "serial-retry", "batch-qa", "localized"))
def test_world_pipeline_startup(world_pso_probe, mode):
    env = dict(os.environ)
    env.pop("AT1_RENDER_WARM_KEYS", None)
    result = subprocess.run([world_pso_probe, mode], env=env, capture_output=True, text=True)
    assert result.returncode == 0, result.stderr


def test_pipeline_diagnostics_report_results_and_stay_bounded(world_pso_probe):
    env = {key: value for key, value in os.environ.items() if not key.startswith(('PS2_', 'AT1_RENDER_'))}
    disabled = subprocess.run([world_pso_probe, 'diagnostics'], env=env, capture_output=True, text=True)
    assert disabled.returncode == 0, disabled.stderr
    assert '[hw-pipeline] site=' not in disabled.stderr
    for setting in ({'PS2_HW_PIPELINE_LOG': '1'}, {'PS2_HITCH_LOG': '30'}):
        result = subprocess.run([world_pso_probe, 'diagnostics'], env=env | setting,
                                capture_output=True, text=True)
        assert result.returncode == 0, result.stderr
        rows = [line for line in result.stderr.splitlines() if line.startswith('[hw-pipeline] site=')]
        assert 0 < len(rows) < 4096
        assert len(result.stderr) < 1024 * 1024
        assert any('result=failed' in row for row in rows)
        assert any('result=ok' in row for row in rows)
        assert all('frame=1310 command=4 primitive=2 setup=1 fbp=118 ' in row for row in rows)
        for row in rows:
            fields = dict(field.split('=', 1) for field in row.split() if '=' in field)
            assert float(fields['create_ms']) >= 0 and float(fields['poll_ms']) >= 0
