"""Production SPU2 decode, DMA, PCM, Gaussian quality and checkpoint contracts."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]


@pytest.mark.parametrize(("case", "expected"), [
    pytest.param("decode", "3080/3080 passed", id="decode"),
    pytest.param("dma", "86/86 passed", id="dma"),
    pytest.param("pcm", "504/504 passed", id="pcm"),
    pytest.param("quality", "44/44 passed", id="quality"),
    pytest.param("reverb_state", "17/17 passed", id="reverb-state"),
])
def test_native_spu2_contract(tmp_path, case, expected):
    runtime = Path(os.environ.get("AT1_RUNTIME", ROOT / "upstream/runtime"))
    compiler = shlex.split(os.environ.get("CXX") or shutil.which("c++") or "")
    assert compiler, "a C++20 compiler is required"
    executable = tmp_path / ("native-spu2-" + case.replace("_", "-"))
    sanitize = ["-fsanitize=undefined", "-fno-sanitize-recover=all"] if os.environ.get("AT1_AUDIO_SANITIZE") else []
    command = [*compiler, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", *sanitize,
               "-I" + str(runtime / "runtime/src"), "-I" + str(runtime / "runtime/include"),
               str(ROOT / f"tests/audio/native_spu2_{case}_cpu.cpp"), "-o", str(executable)]
    env = {key: value for key, value in os.environ.items() if not key.startswith("PS2_")}
    subprocess.run(command, env=env, check=True, capture_output=True, text=True, timeout=120)
    result = subprocess.run([str(executable)], env=env, capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    assert expected in result.stdout
