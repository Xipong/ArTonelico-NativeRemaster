"""Native planar conversion is exercised through the production ADMA refill."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess


def test_native_spu2_pcm(tmp_path):
    project = Path(__file__).resolve().parents[2]
    runtime = Path(os.environ.get("AT1_RUNTIME", project / "upstream/runtime"))
    compiler = shlex.split(os.environ.get("CXX") or shutil.which("c++") or "")
    assert compiler, "a C++20 compiler is required"
    executable = tmp_path / "native-spu2-pcm"
    sanitize = ["-fsanitize=undefined", "-fno-sanitize-recover=all"] if os.environ.get("AT1_AUDIO_SANITIZE") else []
    command = [*compiler, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", *sanitize,
               "-I" + str(runtime / "runtime/src"), "-I" + str(runtime / "runtime/include"),
               str(project / "tests/audio/native_spu2_pcm_cpu.cpp"), "-o", str(executable)]
    env = {key: value for key, value in os.environ.items() if not key.startswith("PS2_")}
    subprocess.run(command, env=env, check=True, capture_output=True, text=True, timeout=120)
    result = subprocess.run([str(executable)], env=env, capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    assert "504/504 passed" in result.stdout
