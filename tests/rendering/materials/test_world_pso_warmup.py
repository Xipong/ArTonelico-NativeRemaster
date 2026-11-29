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
        ROOT / "tests/vendor/wgpu-native/include",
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


@pytest.mark.parametrize("mode", ("serial", "batch", "batch-retry", "serial-retry", "batch-qa"))
def test_world_pipeline_startup(world_pso_probe, mode):
    env = dict(os.environ)
    env.pop("AT1_RENDER_WARM_KEYS", None)
    result = subprocess.run([world_pso_probe, mode], env=env, capture_output=True, text=True)
    assert result.returncode == 0, result.stderr
