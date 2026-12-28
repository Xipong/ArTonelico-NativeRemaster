"""Production SPU2 decode, DMA, PCM, Gaussian quality and checkpoint contracts."""
from functools import cache
import os
from pathlib import Path
import shlex
import shutil
import subprocess

import pytest
from native_fixture_build import core_includes

ROOT = Path(__file__).resolve().parents[2]


@pytest.fixture(scope="module")
def spu2_fixture(tmp_path_factory):
    work = tmp_path_factory.mktemp("spu2-contracts")
    runtime = Path(os.environ.get("AT1_RUNTIME", ROOT / "upstream/runtime"))
    compiler = shlex.split(os.environ.get("CXX") or shutil.which("c++") or "")
    assert compiler, "a C++20 compiler is required"
    sanitize = ["-fsanitize=undefined", "-fno-sanitize-recover=all"] if os.environ.get("AT1_AUDIO_SANITIZE") else []
    env = {key: value for key, value in os.environ.items() if not key.startswith("PS2_")}

    @cache
    def build(source):
        executable = work / ("native-spu2-" + source.replace("_", "-"))
        subprocess.run(
            [*compiler, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", *sanitize,
             "-I" + str(runtime / "runtime/src"), "-I" + str(runtime / "runtime/include"),
             *("-I" + str(path) for path in core_includes()),
             ROOT / f"tests/audio/native_spu2_{source}_cpu.cpp", "-o", executable],
            env=env, check=True, timeout=120)
        return executable

    return build, env


@pytest.mark.parametrize("case", ["decode", "dma", "pcm", "quality", "reverb_state"])
def test_native_spu2_contract(spu2_fixture, case):
    build, env = spu2_fixture
    command = [build("decode_pcm"), case] if case in {"decode", "pcm"} else [build(case)]
    result = subprocess.run(command, env=env, capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
