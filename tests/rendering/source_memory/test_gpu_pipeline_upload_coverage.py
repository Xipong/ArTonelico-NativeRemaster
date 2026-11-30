"""Execute the current upload pipeline against ordered VRAM writes.

The boundary models two legal schedules inside a dispatch. It does not fix
the number of dispatches, restate the planner, or execute real GPU shaders.
"""
import os
from pathlib import Path
import shlex
import subprocess

import pytest

from test_gpu_upload_batch import PROJECT, RUNTIME, WGPU


@pytest.fixture(scope="module")
def pipeline(tmp_path_factory):
    directory = tmp_path_factory.mktemp("upload-pipeline")
    gpu = RUNTIME / "runtime/src/gs/gpu"
    binary = directory / "gpu-pipeline-coverage"
    flags = [
        "-std=c++20", "-O2", "-ffp-contract=off", "-DPS2_GPU", "-DAT1_FIXTURE_REAL_QUEUE",
        "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
        "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
        "-Wno-missing-field-initializers", "-pthread"
    ]
    if os.environ.get("AT1_GPU_PIPELINE_SANITIZE") == "1":
        flags += ["-O1", "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-no-pie"]
    subprocess.run([
        *shlex.split(os.environ.get("CXX", "clang++")), *flags,
        "-I" + str(gpu), "-I" + str(RUNTIME / "runtime/src"),
        "-I" + str(RUNTIME / "runtime/include"), "-I" + str(RUNTIME / "engine/include"),
        "-I" + str(PROJECT / "native"), "-I" + str(WGPU / "include"),
        str(PROJECT / "tests/rendering/source_memory/gpu_pipeline_upload_coverage_cpu.cpp"),
        str(gpu / "at1_hd_textures.cpp"), str(RUNTIME / "runtime/src/gs/queue.cpp"),
        "-o", str(binary)
    ], check=True, timeout=180)
    return binary


@pytest.mark.parametrize("mode", [0, 1, 2])
@pytest.mark.parametrize("order", ["forward", "reverse"])
def test_uploads_preserve_vram_for_independent_dispatch_orders(pipeline, mode, order):
    env = {k: v for k, v in os.environ.items() if not k.startswith("PS2_")}
    env["PS2_GPU_SUBMIT_THREAD"] = str(mode)
    subprocess.run([str(pipeline), order], env=env, check=True, timeout=45)
